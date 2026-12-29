// Preserve the original Commander's draw order, t0/u0 binding hazards,
// resource ownership and cache clearing. Only the selected Dispatch calls
// run here; other callers of the shared history helper remain untouched.
#include "gpufx_layer12.h"
#include "gpufx_retire12.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include "../render_coverage.h"
#include <atomic>
#include <cstring>

namespace crew {
namespace {
using namespace layer12;
using Byte=unsigned char;
using PassFn=void(*)(Byte*,Byte*,Byte*,Byte*);
struct Site {unsigned call,pass,dispatch,shader;};
constexpr Site sites[]={{0x11E378D,0x11758B0,0x11759B1,0x240},{0x11E3932,0x1175A50,0x1175B51,0x190}};
constexpr Location code[]={
    {0x1175250,0x410,0x6779FC5C}, // binds the two original shader programs
    {0x11758B0,0x1A0,0xC2ECD415},{0x1175A50,0x1A0,0xA10F1376},
    {0x11E3774,0x1E,0x6D19D756},{0x11E3916,0x21,0xD99F459B},
    {0x112EB70,0x43,0x0A993FAC},{0x112F080,0xB0,0xE0B1BA3F}
};
std::atomic<bool> installed{};
// Publish permission and generation together. A queued command from an
// earlier world must not use a subsequent world's offline permission.
std::atomic<UINT64> session{};
bool Allowed(UINT64 captured) noexcept {
    return (captured&1) && session.load(std::memory_order_acquire)==captured;
}
struct Active {
    Role role;
    const Byte *shaders,*native,*target,*source;
    UINT64 sessionId;
    bool used=false;
};
thread_local Active* pending=nullptr;

template<class T> T* Field(const Byte* base,unsigned offset) noexcept {
    if(!base || !Readable(base+offset,sizeof(T*)))return nullptr;
    auto* item=At<T*>(base,offset);
    return item && Readable(item,sizeof(void*))?item:nullptr;
}
template<Role R>
void Pass(Byte* shaders,Byte* native,Byte* target,Byte* source) {
    const auto fn=reinterpret_cast<PassFn>(image+sites[unsigned(R)].pass);
    if(!installed.load(std::memory_order_acquire)){fn(shaders,native,target,source);return;}
    Active now{R,shaders,native,target,source,session.load(std::memory_order_acquire)};
    auto* old=pending;pending=&now;
    __try {fn(shaders,native,target,source);}
    __finally {pending=old;}
}

struct Counter {
    UINT64 frames=0,proof=0,native=0,fallback=0,approved=0,direct=0,prior=0,reused=0;
};
struct State {
    Renderer renderer;
    UINT64 epoch=0;
    UINT64 calls[2]{},skipped[2]{};
    Counter totals[2]{};
    bool TryRetire(ID3D11DeviceContext* dc) noexcept {return renderer.TryRetire(dc);}
    bool Handle(ID3D11DeviceContext* dc,Active& active,UINT x,UINT y,UINT z) noexcept {
        const auto i=unsigned(active.role);
        ++calls[i];
        epoch=active.sessionId>>1;
        if(!Allowed(active.sessionId)){++skipped[i];return false;}
        const char* label=i?"history":"alpha";
        Command c{};
        c.allowed=Allowed;c.session=active.sessionId;
        c.role=active.role;c.x=x;c.y=y;c.z=z;
        c.program=image+programs[i].rva;
        c.source=Field<ID3D11ShaderResourceView>(Field<Byte>(active.source,0x10),0x10);
        c.target=Field<ID3D11UnorderedAccessView>(Field<Byte>(active.target,0x10),0x18);
        c.shader=Field<ID3D11ComputeShader>(Field<Byte>(active.shaders,sites[i].shader),0);
        Stats s{};
        const bool match=dc && Field<ID3D11DeviceContext>(active.native,8)==dc;
        const bool consumed=match && renderer.Run(dc,c,s);
        if(s.issued) {
            const auto origin=sites[i].dispatch;
            if(s.original)coverage::Count(origin,coverage::Op::Dispatch,coverage::Path::Game11);
            coverage::Count(origin,coverage::Op::Dispatch,s.committed?coverage::Path::Native12:s.original?coverage::Path::Proof12:coverage::Path::Extra12);
            if(s.committed)coverage::Published(origin,coverage::Op::Dispatch,1,1);
        }
        auto& t=totals[i];
        ++t.frames;
        if(s.original) {
            ++t.proof;t.approved+=s.approved;
            Log("LAYER12 proof %s generation=%llu n=%llu extent=%ux%u fmt=10 groups=%ux%ux%u "
                "direct=%d/%d compared=%llu changedPixels=%llu different=%llu approved=%d status=%s hr=%08lX",
                label,epoch,t.proof,s.w,s.h,x,y,z,s.sourceDirect,s.priorDirect,s.compared,s.changed,
                s.different,s.approved,s.failure?s.failure:"identical",s.hr);
        } else if(s.committed) {
            ++t.native;t.direct+=s.sourceDirect;t.prior+=s.priorDirect;t.reused+=s.reused;
        } else ++t.fallback;
        if(s.original || (s.committed && t.native==1) || (!consumed && t.fallback<=3) || t.frames%300==0)
            Log("LAYER12 %s generation=%llu frames=%llu native=%llu proof=%llu fallback=%llu approved=%llu "
                "direct=%llu/%llu reused=%llu extent=%ux%u copies=%u/%u status=%s hr=%08lX calls=%llu skipped=%llu",
                label,epoch,t.frames,t.native,t.proof,t.fallback,t.approved,t.direct,t.prior,t.reused,
                s.w,s.h,s.copies11,s.copies12,!match?"context":s.failure?s.failure:s.original?"proof":"active",s.hr,
                calls[i],skipped[i]);
        return consumed;
    }
};
thread_local retire12::SessionOwner<State> state{"layers"};
void Collect(ID3D11DeviceContext* dc) noexcept {
    if(!pending)state.Collect(dc,session.load(std::memory_order_acquire));
}
template<Role R>
void STDMETHODCALLTYPE Dispatch(ID3D11DeviceContext* dc,UINT x,UINT y,UINT z) {
    auto* p=pending;
    if(p && !p->used && p->role==R && installed.load(std::memory_order_acquire)) {
        p->used=true;
        if(Allowed(p->sessionId) && state.Use(dc,p->sessionId,
            [&](State& run){return run.Handle(dc,*p,x,y,z);}))return;
    }
    dc->Dispatch(x,y,z);
    coverage::Count(sites[unsigned(R)].dispatch,coverage::Op::Dispatch,coverage::Path::Game11);
}

template<Role R>
bool Install() noexcept {
    const auto& site=sites[unsigned(R)];
    constexpr Byte dispatch[]={0x41,0xFF,0x92,0x48,0x01,0x00,0x00};
    Byte thunk[]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto fn=reinterpret_cast<std::uintptr_t>(&Dispatch<R>);
    std::memcpy(thunk+2,&fn,sizeof(fn));
    bool changed=false;
    const bool hooked=RedirectCall(image+site.call,image+site.pass,reinterpret_cast<void*>(&Pass<R>),changed) && changed &&
           edf::RedirectToCode(image+site.dispatch,dispatch,sizeof(dispatch),thunk,sizeof(thunk));
    if(hooked)coverage::Owner(site.dispatch);
    return hooked;
}
bool Verified() noexcept {
    if(!image)return false;
    for(const auto& loc:code)if(!Readable(image+loc.rva,loc.size) || !Matches(image+loc.rva,loc))return false;
    for(const auto& loc:programs)if(!Readable(image+loc.rva,loc.size) || !Matches(image+loc.rva,loc))return false;
    return true;
}
}
bool InstallNativeLayer12(bool enabled) noexcept {
    if(!enabled)return false;
    const bool verified=Verified();
    const bool alpha=verified && retire12::Listen(&Collect) && Install<Role::alpha>();
    const bool history=alpha && Install<Role::history>();
    installed.store(alpha && history,std::memory_order_release);
    Log("LAYER12 installed=%d verified=%d alpha=%d history=%d offlineOnly=1",alpha && history,verified,alpha,history);
    return alpha && history;
}
void SetNativeLayer12Offline(bool value) noexcept {
    auto old=session.load(std::memory_order_acquire);
    while(bool(old&1)!=value && !session.compare_exchange_weak(old,((old>>1)+1)*2+UINT64(value),
          std::memory_order_acq_rel,std::memory_order_acquire)) {}
}
void ResetNativeLayer12() noexcept {
    session.fetch_add(2,std::memory_order_release);
}
}
