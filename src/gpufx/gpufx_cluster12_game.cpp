// Observe b2 at the renderer's own upload. Leave light generation,
// insertion, sorting, per-view transforms, resource setup and teardown
// alone. The only replacement GPU call is the cluster Dispatch.
#include "gpufx_cluster12.h"
#include "gpufx_retire12.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include "../render_coverage.h"
#include <atomic>
#include <cstring>

namespace crew {
namespace {
using namespace cluster12;
using Byte=unsigned char;
using Upload=void(*)(Byte*,Byte*,const void*);
constexpr UINT update=0x112DAC6,upload=0x113F860;
constexpr Program checks[]={
    {0x1128FC2,0x91,0x4B82AD38},{0x11290C2,0x56,0xDAEDCD37},
    {0x112D270,0xDB0,0x131C637C},{0x112DE8D,30,0x30A14D0D},
    {upload,0x13,0xE2986F1F},{0x11614D0,0x68,0x62EE764B},shader
};
std::atomic<bool> installed{};
std::atomic<UINT64> session{};
bool Allowed(UINT64 captured) noexcept {return (captured&1) && session.load(std::memory_order_acquire)==captured;}
template<class T> T* Field(const Byte* p,UINT offset) noexcept {
    if(!p || !Readable(p+offset,sizeof(T*)))return nullptr;
    auto* value=At<T*>(p,offset);
    return value && Readable(value,sizeof(void*))?value:nullptr;
}
struct Capture {
    Byte *renderer=nullptr,*native=nullptr;
    UINT count=0;
    UINT64 id=0;
};
thread_local Capture current;
void Update(Byte* cb,Byte* native,const void* data) {
    current={};current.id=session.load(std::memory_order_acquire);
    if(installed.load(std::memory_order_acquire) && Allowed(current.id) && cb && native &&
       Readable(cb-0xB68,0xB90) && data==cb-0xB68+0x3B0) {
        auto* r=cb-0xB68;
        const UINT n=At<UINT>(r,0x3B0+countOffset);
        if(n<=maxLights && At<UINT64>(r,0x950)==n) {
            current.renderer=r;current.native=native;current.count=n;
        }
    }
    reinterpret_cast<Upload>(image+upload)(cb,native,data);
}
struct Batch {
    Renderer renderer;
    bool TryRetire(ID3D11DeviceContext* context) noexcept {return renderer.TryRetire(context);}
    UINT64 epoch=0,calls=0,skipped=0,frames=0,proof=0,approved=0,fallback=0,native=0,reused=0,empty=0,lights=0;
    UINT64 ticket[2]{},byKind[2]{},controls=0;
    bool published[2]{};
    bool Take(ID3D11DeviceContext* dc,UINT x,UINT y,UINT z,UINT64 active) noexcept {
        ++calls;
        const auto p=current;current={};
        epoch=active>>1;
        if(!Allowed(active)){++skipped;return false;}
        ++frames;
        Command c{};
        c.code=image+shader.rva;c.x=x;c.y=y;c.z=z;c.count=p.count;c.session=p.id;c.allowed=Allowed;
        const auto* r=p.renderer;
        const bool valid=r && Allowed(p.id) && dc && Field<ID3D11DeviceContext>(p.native,8)==dc &&
                         At<UINT64>(r,0x950)==p.count;
        if(valid) {
            c.cs=Field<ID3D11ComputeShader>(Field<Byte>(r,0xA28),0);
            c.cb[0]=Field<ID3D11Buffer>(Field<Byte>(r,0xB60),0);
            c.cb[1]=Field<ID3D11Buffer>(Field<Byte>(r,0xB88),0);
            c.lights=Field<ID3D11ShaderResourceView>(Field<Byte>(r,0xB38),8);
            for(UINT i=0;i<3;++i)c.out[i]=Field<ID3D11UnorderedAccessView>(Field<Byte>(r,0xA60+i*0x28),0x10);
        }
        Stats s;
        const bool taken=valid && renderer.Run(dc,c,s);
        if(s.executed)coverage::Count(site,coverage::Op::Dispatch,
            s.committed?coverage::Path::Native12:s.original?coverage::Path::Proof12:coverage::Path::Extra12);
        if(s.executed && s.committed)coverage::Published(site,coverage::Op::Dispatch,1,1);
        if(s.original)coverage::Count(site,coverage::Op::Dispatch,coverage::Path::Game11);
        if(s.controlExecuted)coverage::Count(coverage::Channel::clusters,coverage::Op::Dispatch,coverage::Path::Proof12);
        if(s.controlOriginal)coverage::Count(coverage::Channel::clusters,coverage::Op::Dispatch,coverage::Path::Proof11);
        const char* status=!valid?"capture":s.failure?s.failure:s.original?"proof":"active";
        const auto profile=unsigned(c.count!=0);
        const char* kind=profile?"populated":"empty";
        const bool publish=s.committed && !published[profile];
        if(s.original) {
            ++proof;approved+=s.approved;++byKind[profile];
            ticket[profile]=s.approved?proof:0;published[profile]=false;
            Log("CLUSTER12 proof generation=%llu n=%llu lights=%u host=%u native=%u groups=%ux%ux%u "
                "inputs=%u inputDifferent=%u returnedDifferent=%u compared=%u changed=%u/%u/%u "
                "different=%u first=%u/%08X/%08X approved=%d status=%s hr=%08lX kind=%s flagErrors=%u maskErrors=%u",
                epoch,proof,c.count,s.hostCount,s.nativeCount,x,y,z,s.inputCompared,s.inputDifferent,
                s.returnedDifferent,s.compared,s.changed[0],s.changed[1],s.changed[2],s.different,
                s.first,s.reference,s.candidate,s.approved,status,s.hr,kind,s.flagErrors,s.maskErrors);
            if(!profile) {
                const auto& q=s.control;
                controls+=s.controlOriginal;
                Log("CLUSTER12 control generation=%llu n=%llu kind=empty executed=%d reference=%d host=%u native=%u "
                    "inputs=%u inputDifferent=%u seedErrors=%u returnedDifferent=%u compared=%u changed=%u/%u/%u "
                    "different=%u flagErrors=%u maskErrors=%u approved=%d",
                    epoch,proof,s.controlExecuted,s.controlOriginal,q.hostCount,q.nativeCount,q.inputCompared,
                    q.inputDifferent,s.inputSeedErrors,q.returnedDifferent,q.compared,q.changed[0],q.changed[1],
                    q.changed[2],q.different,q.flagErrors,q.maskErrors,s.approved);
            }
        } else if(s.committed) {
            ++native;reused+=s.reused;empty+=c.count==0;lights+=c.count;
            if(publish) {
                published[profile]=true;
                Log("CLUSTER12 publish generation=%llu n=%llu kind=%s count=%u frame=%llu native=%llu "
                    "outputs=3 bytes=%u executed=%d original=%d control=%d",
                    epoch,ticket[profile],kind,c.count,frames,native,outputBytes,s.executed,s.original,
                    s.controlExecuted || s.controlOriginal);
            }
        } else ++fallback;
        if(s.original || publish || (!taken && fallback<=3) || frames%1800==0)
            Log("CLUSTER12 generation=%llu frames=%llu native=%llu proof=%llu fallback=%llu approved=%llu "
                "count=%u lights=%llu empty=%llu reused=%llu copies=%u/%u status=%s hr=%08lX calls=%llu skipped=%llu "
                "populated=%llu emptyProof=%llu populatedProof=%llu controls=%llu",
                epoch,frames,native,proof,fallback,approved,c.count,lights,empty,reused,s.copies11,s.copies12,
                status,s.hr,calls,skipped,native-empty,byKind[0],byKind[1],controls);
        return taken;
    }
};
thread_local retire12::SessionOwner<Batch> batch{"light-clusters"};
void Collect(ID3D11DeviceContext* dc) noexcept {
    const auto active=session.load(std::memory_order_acquire);
    if(current.id!=active)current={};
    batch.Collect(dc,active);
}
void STDMETHODCALLTYPE Dispatch(ID3D11DeviceContext* dc,UINT x,UINT y,UINT z) {
    const auto active=session.load(std::memory_order_acquire);
    if(installed.load(std::memory_order_acquire) &&
       batch.Use(dc,active,[&](Batch& run){return run.Take(dc,x,y,z,active);}))return;
    current={};
    dc->Dispatch(x,y,z);
    coverage::Count(site,coverage::Op::Dispatch,coverage::Path::Game11);
}
bool Verified() noexcept {
    if(!image)return false;
    for(auto p:checks)if(!Readable(image+p.rva,p.size) || !Matches(image+p.rva,p))return false;
    return true;
}
}
bool InstallNativeCluster12(bool enabled) noexcept {
    if(!enabled)return false;
    const bool verified=Verified();
    bool captured=false;
    constexpr Byte original[]={0xFF,0x90,0x48,0x01,0x00,0x00};
    Byte jump[]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto target=reinterpret_cast<std::uintptr_t>(&Dispatch);
    std::memcpy(jump+2,&target,sizeof(target));
    const bool ok=verified && retire12::Listen(&Collect) && RedirectCall(image+update,image+upload,reinterpret_cast<void*>(&Update),captured) &&
        captured && edf::RedirectToCode(image+site,original,sizeof(original),jump,sizeof(jump));
    if(ok)coverage::Owner(site);
    installed.store(ok,std::memory_order_release);
    Log("CLUSTER12 installed=%d verified=%d capture=%d offlineOnly=1",ok,verified,captured);
    return ok;
}
void SetNativeCluster12Offline(bool offline) noexcept {
    auto old=session.load(std::memory_order_acquire);
    while(bool(old&1)!=offline && !session.compare_exchange_weak(old,((old>>1)+1)*2+UINT64(offline),
          std::memory_order_acq_rel,std::memory_order_acquire)) {}
}
void ResetNativeCluster12() noexcept {session.fetch_add(2,std::memory_order_release);}
}
