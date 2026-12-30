// Caller-scoped indexed FXAA only. Leave the replay ring, camera and
// thermal hooks, D3D11 state cache, target setup and cleanup untouched.
#include "gpufx_fxaa12.h"
#include "gpufx_retire12.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include "../render_coverage.h"
#include <atomic>
#include <cstring>

namespace crew {
namespace {
using namespace fxaa12;
using Byte=unsigned char;
using Method=void(*)(Byte*,Byte*,Byte*,Byte*,Byte*);
constexpr UINT pass=0x11785F0,drawSite=0x1178849;
constexpr UINT callers[]={0x1126D88,0x112D1E7,0x1131F73};
constexpr Location checks[]={
    {pass,0x2DB,0xF0772C5E},{0x1178510,0xE0,0xC85F78EC},{0x11788D0,0x144,0x6BEBAAE2},
    {0x1126D66,0x27,0x094BF009},{0x112D1C0,0x2C,0x0A377276},{0x1131F50,0x28,0xDE3159D2}
};
std::atomic<bool> installed{};
std::atomic<UINT64> fxaaSession{};
bool Allowed(UINT64 id) noexcept {return (id&1) && fxaaSession.load(std::memory_order_acquire)==id;}
template<class T> T* Field(const Byte* p,UINT offset) noexcept {
    if(!p || !Readable(p+offset,sizeof(T*)))return nullptr;
    auto* value=At<T*>(p,offset);
    return value && Readable(value,sizeof(void*))?value:nullptr;
}
struct Pending {
    Byte *src,*dst,*material,*context;
    UINT64 session;
    bool seen=false;
};
thread_local Pending* pending=nullptr;
void Pass(Byte* src,Byte* dst,Byte* material,Byte* context,Byte* params) {
    const auto fn=reinterpret_cast<Method>(image+pass);
    if(!installed.load(std::memory_order_acquire)){fn(src,dst,material,context,params);return;}
    Pending current{src,dst,material,context,fxaaSession.load(std::memory_order_acquire)};
    auto* old=pending;pending=&current;
    __try {fn(src,dst,material,context,params);}
    __finally {pending=old;}
}

struct Batch {
    Renderer renderer;
    bool TryRetire(ID3D11DeviceContext* context) noexcept {return renderer.TryRetire(context);}
    UINT64 generation=0,calls=0,skip=0,frames=0,proofs=0,approved=0,native=0,fallback=0,reused=0,direct=0;
    bool Take(Pending& p,ID3D11DeviceContext* dc,UINT count,UINT start,INT base) noexcept {
        ++calls;
        generation=p.session>>1;
        if(!Allowed(p.session)){++skip;return false;}
        Draw d{};
        d.count=count;d.start=start;d.base=base;d.allowed=Allowed;d.session=p.session;
        d.program={{image+programs[0].rva,programs[0].bytes},{image+programs[1].rva,programs[1].bytes}};
        d.source=Field<ID3D11ShaderResourceView>(Field<Byte>(p.src,0x10),0x10);
        d.destination=Field<ID3D11RenderTargetView>(Field<Byte>(p.dst,0x10),8);
        d.vs=Field<ID3D11VertexShader>(Field<Byte>(p.material,8),0);
        d.ps=Field<ID3D11PixelShader>(Field<Byte>(p.material,0x28),0);
        d.sampler=Field<ID3D11SamplerState>(Field<Byte>(p.material,0x48),0);
        d.vb=Field<ID3D11Buffer>(Field<Byte>(p.material,0x78),0);
        d.ib=Field<ID3D11Buffer>(Field<Byte>(p.material,0xA0),0);
        d.layout=Field<ID3D11InputLayout>(Field<Byte>(p.material,0xA8),0);
        ui12::Evidence e{};
        const bool same=Field<ID3D11DeviceContext>(p.context,8)==dc;
        const bool taken=same && renderer.Run(dc,d,e);
        if(e.issued) {
            if(e.consumed && e.proof)coverage::Count(drawSite+4,coverage::Op::DrawIndexed,coverage::Path::Game11);
            coverage::Count(drawSite+4,coverage::Op::DrawIndexedInstanced,
                e.committed?coverage::Path::Native12:e.proof?coverage::Path::Proof12:coverage::Path::Extra12);
            if(e.committed)coverage::Published(drawSite+4,coverage::Op::DrawIndexedInstanced,1,1);
        }
        ++frames;
        const char* status=!same?"context":e.failure?e.failure:e.committed?"active":e.Exact()?"identical":"zero coverage";
        if(e.consumed && e.proof) {
            ++proofs;approved+=e.Exact();
            Log("FXAA12 proof generation=%llu n=%llu extent=%ux%u fmt=%u/%u samples=%u indices=%u direct=%d "
                "compared=%llu changed=%llu different=%llu approved=%d status=%s hr=%08lX",generation,proofs,
                e.width,e.height,e.source,e.colour,e.samples,count,e.directSource,e.bytes,e.changed,e.different,
                e.Exact(),status,e.hr);
        } else if(e.committed) {
            ++native;reused+=e.reused;direct+=e.directSource;
        } else ++fallback;
        if(e.proof || (e.committed && native==1) || (!taken && fallback<=3) || !(frames%300))
            Log("FXAA12 generation=%llu frames=%llu native=%llu proof=%llu fallback=%llu approved=%llu "
                "extent=%ux%u fmt=%u/%u samples=%u indices=%u direct=%llu reused=%llu status=%s hr=%08lX "
                "calls=%llu skipped=%llu",generation,frames,native,proofs,fallback,approved,e.width,e.height,
                e.source,e.colour,e.samples,count,direct,reused,status,e.hr,calls,skip);
        return taken;
    }
};
thread_local retire12::SessionOwner<Batch> batch{"fxaa"};
void Collect(ID3D11DeviceContext* dc) noexcept {
    if(!pending)batch.Collect(dc,fxaaSession.load(std::memory_order_acquire));
}
void STDMETHODCALLTYPE DrawIndexed(ID3D11DeviceContext* dc,UINT count,UINT start,INT base) {
    if(pending && !pending->seen) {
        pending->seen=true;
        if(Allowed(pending->session) && batch.Use(dc,pending->session,
            [&](Batch& run){return run.Take(*pending,dc,count,start,base);}))return;
    }
    dc->DrawIndexed(count,start,base);
    coverage::Count(drawSite+4,coverage::Op::DrawIndexed,coverage::Path::Game11);
}
bool VerifiedCode() noexcept {
    if(!image)return false;
    for(const auto& c:checks)if(!Readable(image+c.rva,c.bytes) || !Verified(image+c.rva,c))return false;
    for(const auto& p:programs)if(!Readable(image+p.rva,p.bytes) || !Verified(image+p.rva,p))return false;
    return true;
}
}
bool InstallNativeFXAA12(bool enabled) noexcept {
    if(!enabled)return false;
    const bool verified=VerifiedCode();
    // Preserve the original lea edx,[r9+6] immediately before the call.
    constexpr Byte original[]={0x41,0x8D,0x51,0x06,0xFF,0x50,0x60};
    Byte forward[]={0x41,0x8D,0x51,0x06,0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto method=reinterpret_cast<std::uintptr_t>(&DrawIndexed);
    std::memcpy(forward+6,&method,sizeof(method));
    bool active=verified && retire12::Listen(&Collect) && edf::RedirectToCode(image+drawSite,original,sizeof(original),forward,sizeof(forward));
    if(active)coverage::Owner(drawSite+4);
    for(auto site:callers) {
        bool changed=false;
        active=active && RedirectCall(image+site,image+pass,reinterpret_cast<void*>(&Pass),changed) && changed;
    }
    installed.store(active,std::memory_order_release);
    Log("FXAA12 installed=%d verified=%d offlineOnly=1",active,verified);
    return active;
}
void SetNativeFXAA12Offline(bool value) noexcept {
    auto old=fxaaSession.load(std::memory_order_acquire);
    while(bool(old&1)!=value && !fxaaSession.compare_exchange_weak(old,((old>>1)+1)*2+UINT64(value),
          std::memory_order_acq_rel,std::memory_order_acquire)) {}
}
void ResetNativeFXAA12() noexcept {
    fxaaSession.fetch_add(2,std::memory_order_release);
}
}
