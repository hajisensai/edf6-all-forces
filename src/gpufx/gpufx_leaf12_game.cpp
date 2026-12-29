// The transient 32-byte input may already be pooled by gpufx_efs_pool.
// Observe the original constant upload and the dispatch itself. The
// three native foliage draws and their wind geometry remain untouched.
#include "gpufx_leaf12.h"
#include "gpufx_retire12.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include "../render_coverage.h"
#include <atomic>
#include <cstring>

namespace crew {
namespace {
using namespace leaf12;
using Byte=unsigned char;
using Upload=void(*)(Byte*,Byte*,const void*);
constexpr UINT upload=0x113F860;
constexpr UINT updates[]={0x16AF06,0x16B42D};
constexpr Program checks[]={
    // Exclude only the pooled constructor call at 0x16AF29.
    {0x16AE40,0xE9,0x2503A4B3},{0x16AF2E,0x43B,0x801CC0C8},
    {0x16B370,0x506,0xD55CEBFB},{0x16C1A0,0x2F,0x70CE7430},
    {0x16C390,0x2F,0x80CF7987},{upload,0x13,0xE2986F1F},programs[0],programs[1]
};
std::atomic<bool> installed{};
std::atomic<UINT64> session{};
bool Allowed(UINT64 id) noexcept {return (id&1) && session.load(std::memory_order_acquire)==id;}
template<class T> T* Field(const Byte* p,UINT offset) noexcept {
    if(!p || !Readable(p+offset,sizeof(T*)))return nullptr;
    auto* value=At<T*>(p,offset);
    return value && Readable(value,sizeof(void*))?value:nullptr;
}
struct Captured {
    Command c;
    Byte *owner=nullptr,*context=nullptr;
};
thread_local Captured pending[2]{};
template<Kind K>
void Constants(Byte* cb,Byte* native,const void* bytes) {
    constexpr auto i=unsigned(K);
    auto& p=pending[i];p=Captured{};
    p.c.session=session.load(std::memory_order_acquire);
    if(installed.load(std::memory_order_acquire) && Allowed(p.c.session) &&
       cb && native && bytes && Readable(bytes,sizeof(p.c.constants))) {
        auto* bound=Field<ID3D11Buffer>(Field<Byte>(cb,0x20),0);
        if(bound && bound==Field<ID3D11Buffer>(Field<Byte>(cb,8),0)) {
            p.owner=cb-(K==Kind::billboard?0x40:0x48);p.context=native;
            p.c.kind=K;p.c.cb=bound;p.c.code=image+programs[i].rva;p.c.allowed=Allowed;
            std::memcpy(p.c.constants,bytes,sizeof(p.c.constants));
        }
    }
    reinterpret_cast<Upload>(image+upload)(cb,native,bytes);
}
struct Counter {
    UINT64 calls=0,skipped=0,frames=0,native=0,proof=0,approved=0,fallback=0,reused=0,elements=0,vertices=0;
};
struct Batch {
    Renderer renderer;
    bool TryRetire(ID3D11DeviceContext* context) noexcept {return renderer.TryRetire(context);}
    UINT64 generation=0;
    Counter counter[2]{};
    bool Take(Kind kind,ID3D11DeviceContext* dc,UINT x,UINT y,UINT z,UINT64 active) noexcept {
        const auto i=unsigned(kind);
        const auto site=sites[i];
        auto current=pending[i];pending[i]=Captured{};
        auto& t=counter[i];++t.calls;
        generation=active>>1;
        if(!Allowed(active)){++t.skipped;return false;}
        ++t.frames;
        auto& c=current.c;
        c.x=x;c.y=y;c.z=z;
        const bool valid=current.owner && c.Current() && Field<ID3D11DeviceContext>(current.context,8)==dc;
        if(valid) {
            const auto* group=Field<Byte>(current.owner,0);
            c.shader=Field<ID3D11ComputeShader>(Field<Byte>(group,0x38),0);
            c.target=Field<ID3D11UnorderedAccessView>(Field<Byte>(current.owner,kind==Kind::billboard?0x90:0x98),0x10);
        }
        Stats s;
        const bool taken=valid && renderer.Run(dc,c,s);
        if(s.executed)coverage::Count(site,coverage::Op::Dispatch,
            s.committed?coverage::Path::Native12:s.original?coverage::Path::Proof12:coverage::Path::Extra12);
        if(s.executed && s.committed)coverage::Published(site,coverage::Op::Dispatch,1,1);
        if(s.original)coverage::Count(site,coverage::Op::Dispatch,coverage::Path::Game11);
        const auto* name=kind==Kind::billboard?"billboard":"leaf";
        const auto* status=!valid?"upload":s.failure?s.failure:s.original?"proof":"active";
        if(s.original) {
            ++t.proof;t.approved+=s.approved;
            Log("LEAF12 proof %s generation=%llu n=%llu elements=%u vertices=%u groups=%u "
                "compared=%llu changed=%llu different=%llu first=%u/%X/%X approved=%d status=%s hr=%08lX",
                name,generation,t.proof,s.elements,s.vertices,x,s.compared,s.changed,s.different,
                s.first,s.reference,s.candidate,s.approved,status,s.hr);
        } else if(s.committed) {
            ++t.native;t.elements+=s.elements;t.vertices+=s.vertices;t.reused+=s.reused;
        } else ++t.fallback;
        if(s.original || (s.committed && t.native==1) || (!taken && t.fallback<=3) || !(t.frames%6000))
            Log("LEAF12 %s generation=%llu frames=%llu native=%llu proof=%llu fallback=%llu approved=%llu "
                "elements=%llu vertices=%llu reused=%llu bytes=%u tiles=%u copies=%u/%u "
                "status=%s hr=%08lX calls=%llu skipped=%llu",name,generation,t.frames,t.native,
                t.proof,t.fallback,t.approved,t.elements,t.vertices,t.reused,s.bytes,s.tiles,
                s.copies11,s.copies12,status,s.hr,t.calls,t.skipped);
        return taken;
    }
};
thread_local retire12::SessionOwner<Batch> batch{"leaf"};
void Collect(ID3D11DeviceContext* dc) noexcept {
    const auto active=session.load(std::memory_order_acquire);
    for(auto& capture:pending)if(capture.c.session!=active)capture={};
    batch.Collect(dc,active);
}
template<Kind K>
void STDMETHODCALLTYPE Dispatch(ID3D11DeviceContext* dc,UINT x,UINT y,UINT z) {
    const auto active=session.load(std::memory_order_acquire);
    if(installed.load(std::memory_order_acquire) &&
       batch.Use(dc,active,[&](Batch& run){return run.Take(K,dc,x,y,z,active);}))return;
    pending[unsigned(K)]={};
    dc->Dispatch(x,y,z);
    coverage::Count(sites[unsigned(K)],coverage::Op::Dispatch,coverage::Path::Game11);
}
template<Kind K>
bool Attach() noexcept {
    constexpr auto i=unsigned(K);
    bool changed=false;
    if(!RedirectCall(image+updates[i],image+upload,reinterpret_cast<void*>(&Constants<K>),changed) || !changed)return false;
    constexpr Byte expected[]={0xFF,0x90,0x48,0x01,0x00,0x00};
    Byte jump[]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto fn=reinterpret_cast<std::uintptr_t>(&Dispatch<K>);
    std::memcpy(jump+2,&fn,sizeof(fn));
    if(!edf::RedirectToCode(image+sites[i],expected,sizeof(expected),jump,sizeof(jump)))return false;
    coverage::Owner(sites[i]);return true;
}
bool Verified() noexcept {
    if(!image)return false;
    for(const auto& x:checks)if(!Readable(image+x.rva,x.size) || !Matches(image+x.rva,x))return false;
    return true;
}
}
bool InstallNativeLeaf12(bool enabled) noexcept {
    if(!enabled)return false;
    const bool verified=Verified();
    const bool a=verified && retire12::Listen(&Collect) && Attach<Kind::billboard>();
    const bool b=a && Attach<Kind::leaf>();
    installed.store(a && b,std::memory_order_release);
    Log("LEAF12 installed=%d verified=%d billboard=%d leaf=%d offlineOnly=1",a && b,verified,a,b);
    return a && b;
}
void SetNativeLeaf12Offline(bool value) noexcept {
    auto old=session.load(std::memory_order_acquire);
    while(bool(old&1)!=value && !session.compare_exchange_weak(old,((old>>1)+1)*2+UINT64(value),
          std::memory_order_acq_rel,std::memory_order_acquire)) {}
}
void ResetNativeLeaf12() noexcept {session.fetch_add(2,std::memory_order_release);}
}
