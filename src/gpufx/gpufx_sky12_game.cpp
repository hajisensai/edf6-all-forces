#include "gpufx_sky12.h"
#include "gpufx_retire12.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include "../render_coverage.h"
#include <atomic>
#include <cstring>

namespace crew {
namespace {
using namespace sky12;
using Byte=unsigned char;
using Method=void(*)(Byte*,Byte*,Byte*,Byte*,Byte*);
using Upload=void(*)(Byte*,Byte*,const void*);
constexpr UINT call=0x17BB33,pass=0x17BB90,upload=0x113F860,update=0x17C423;
constexpr Program checks[]={
    {0x17BA20,0x9A,0x65408371},{0x17BB1D,0x1B,0x465AD73E},{pass,0xBCE,0x8A66F5DE},
    {0x17C606,0x1E,0x0738DA61},{0x11614D0,0x68,0x62EE764B},{upload,0x13,0xE2986F1F},shader
};
std::atomic<bool> installed{};
std::atomic<UINT64> session{};
bool Allowed(UINT64 id) noexcept {return (id&1) && session.load(std::memory_order_acquire)==id;}
template<class T> T* Field(const Byte* p,UINT offset) noexcept {
    if(!p || !Readable(p+offset,sizeof(T*)))return nullptr;
    auto* v=At<T*>(p,offset);
    return v && Readable(v,sizeof(void*))?v:nullptr;
}
struct Active {
    Byte *material,*native,*output;
    Command command{};
    unsigned uploads=0;
    bool dispatched=false;
};
thread_local Active* pending=nullptr;

// Keep the CPU camera update and the original sun, halo and cube choices.
// The outer method skips rendering when the view has not loaded yet.
void Sky(Byte* material,Byte* scene,Byte* native,Byte* settings,Byte* target) {
    const auto stock=reinterpret_cast<Method>(image+pass);
    if(!installed.load(std::memory_order_acquire)){stock(material,scene,native,settings,target);return;}
    Active current{material,native,target};
    current.command.session=session.load(std::memory_order_acquire);current.command.allowed=Allowed;
    auto* old=pending;pending=&current;
    __try {stock(material,scene,native,settings,target);}
    __finally {pending=old;}
}
void Update(Byte* cb,Byte* native,const void* bytes) {
    if(auto* p=pending) {
        if(++p->uploads==1 && p->material && cb==p->material+0x20 && native==p->native &&
           p->command.Current() && Readable(bytes,kBytes)) {
            auto* buffer=Field<ID3D11Buffer>(Field<Byte>(cb,8),0);
            if(buffer && buffer==Field<ID3D11Buffer>(Field<Byte>(cb,0x20),0)) {
                p->command.constants=buffer;
                std::memcpy(p->command.data,bytes,kBytes);
            }
        }
    }
    reinterpret_cast<Upload>(image+upload)(cb,native,bytes);
}
struct Batch {
    Renderer renderer;
    UINT64 epoch=0,calls=0,skipped=0,frames=0,native=0,proof=0,approved=0,fallback=0,reused=0;
    bool busy=false;
    bool TryRetire(ID3D11DeviceContext* dc) noexcept {return !busy && renderer.TryRetire(dc);}
    bool Handle(Active& p,ID3D11DeviceContext* dc,UINT x,UINT y,UINT z) noexcept {
        if(busy)return false;
        struct Guard {bool& flag;~Guard(){flag=false;}} guard{busy};
        busy=true;
        ++calls;
        auto& c=p.command;
        if(epoch!=(c.session>>1)) {
            if(!renderer.TryRetire(dc)){++skipped;return false;}
            epoch=c.session>>1;
        }
        if(!c.Current()){++skipped;return false;}
        c.program=image+shader.rva;c.x=x;c.y=y;c.z=z;
        c.cs=Field<ID3D11ComputeShader>(Field<Byte>(p.material,8),0);
        c.sampler=Field<ID3D11SamplerState>(Field<Byte>(p.material,0x50),0);
        c.output=Field<ID3D11UnorderedAccessView>(Field<Byte>(p.output,0x10),0x18);
        for(UINT i=0;i<3;++i)c.inputs[i]=Field<ID3D11ShaderResourceView>(p.native,0x2380+i*8);
        const bool valid=p.uploads==1 && c.constants && Field<ID3D11DeviceContext>(p.native,8)==dc;
        Stats s;
        const bool consumed=valid && renderer.Run(dc,c,s);
        if(s.executed)coverage::Count(site,coverage::Op::Dispatch,
            s.committed?coverage::Path::Native12:s.original?coverage::Path::Proof12:coverage::Path::Extra12);
        if(s.original)coverage::Count(site,coverage::Op::Dispatch,coverage::Path::Game11);
        ++frames;
        const char* status=!valid?"upload":s.failure?s.failure:s.original?"proof":"active";
        if(s.original) {
            ++proof;approved+=s.approved;
            Log("SKY12 proof generation=%llu n=%llu extent=%ux%u fmt=%u groups=%ux%ux%u inputs=%X "
                "views=%u/%u/%u sizes=%u/%u/%u mips=%u/%u/%u compared=%llu changedPixels=%llu "
                "different=%llu first=%u,%u,%u/%08X/%08X approved=%d status=%s hr=%08lX",
                epoch,proof,s.w,s.h,s.format,x,y,z,s.mask,s.inputs[0],s.inputs[1],s.inputs[2],
                s.sizes[0],s.sizes[1],s.sizes[2],s.mips[0],s.mips[1],s.mips[2],
                s.compared,s.changed,s.different,s.firstX,s.firstY,s.channel,s.reference,s.candidate,
                s.approved,status,s.hr);
        } else if(s.committed){++native;reused+=s.reused;}
        else ++fallback;
        if(s.original || (s.committed && native==1) || (!consumed && fallback<=3) || !(frames%300))
            Log("SKY12 generation=%llu frames=%llu native=%llu proof=%llu fallback=%llu approved=%llu "
                "extent=%ux%u fmt=%u inputs=%X views=%u/%u/%u direct=%X partial=%d copies=%u/%u reused=%llu "
                "bytes=%llu status=%s hr=%08lX calls=%llu skipped=%llu",
                epoch,frames,native,proof,fallback,approved,s.w,s.h,s.format,s.mask,s.inputs[0],s.inputs[1],
                s.inputs[2],s.direct,s.partial,s.copies11,s.copies12,reused,s.resident,status,s.hr,calls,skipped);
        return consumed;
    }
};
using Owner=retire12::ThreadOwner<Batch>;
thread_local Owner batch;
void Collect(ID3D11DeviceContext* dc) noexcept {
    if(pending)return;
    Owner::Collect(dc);
    const auto now=session.load(std::memory_order_acquire);
    if(batch && (!(now&1) || batch->epoch!=(now>>1)))batch.Retire(dc);
}
void STDMETHODCALLTYPE Dispatch(ID3D11DeviceContext* dc,UINT x,UINT y,UINT z) {
    if(auto* p=pending)if(!p->dispatched) {
        p->dispatched=true;
        if(auto* run=p->command.Current()?batch.Acquire(dc):batch.Get())
            if(run->Handle(*p,dc,x,y,z))return;
    }
    dc->Dispatch(x,y,z);
    coverage::Count(site,coverage::Op::Dispatch,coverage::Path::Game11);
}
bool Verify() noexcept {
    if(!image)return false;
    for(const auto& c:checks)if(!Readable(image+c.rva,c.size) || !Matches(image+c.rva,c))return false;
    return true;
}
}
bool InstallNativeSky12(bool enabled) noexcept {
    if(!enabled)return false;
    const bool verified=Verify();
    constexpr Byte original[]={0xFF,0x90,0x48,0x01,0x00,0x00};
    Byte thunk[]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto dst=reinterpret_cast<std::uintptr_t>(&Dispatch);
    std::memcpy(thunk+2,&dst,sizeof(dst));
    bool outer=false,cb=false;
    const bool active=verified && retire12::Listen(&Collect) && RedirectCall(image+call,image+pass,reinterpret_cast<void*>(&Sky),outer) && outer &&
        RedirectCall(image+update,image+upload,reinterpret_cast<void*>(&Update),cb) && cb &&
        edf::RedirectToCode(image+site,original,sizeof(original),thunk,sizeof(thunk));
    if(active)coverage::Owner(site);
    installed.store(active,std::memory_order_release);
    Log("SKY12 installed=%d verified=%d outer=%d upload=%d offlineOnly=1",active,verified,outer,cb);
    return active;
}
void SetNativeSky12Offline(bool offline) noexcept {
    auto old=session.load(std::memory_order_acquire);
    while(bool(old&1)!=offline && !session.compare_exchange_weak(old,((old>>1)+1)*2+UINT64(offline),
          std::memory_order_acq_rel,std::memory_order_acquire)) {}
}
void ResetNativeSky12() noexcept {session.fetch_add(2,std::memory_order_release);}
}
