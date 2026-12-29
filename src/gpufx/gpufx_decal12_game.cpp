// DecalManager owns its targets, camera, draw materials and depth
// convention. Replace only the compute invocation when its own program
// and each live binding match the independently certified image.
#include "gpufx_decal12.h"
#include "gpufx_retire12.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include "../render_coverage.h"
#include "../view.h"
#include <atomic>
#include <cstring>

namespace crew {
namespace {
using namespace decal12;
using Byte=unsigned char;
using Upload=void(*)(Byte*,Byte*,const void*);
constexpr UINT update=0x2D3026,upload=0x113F860,program=0x1F68FF0;
struct Check {UINT rva,size,hash;};
constexpr Check checks[]={
    // Leave 0x2D17B6 to InstallViewDepth. Its separate CPU guard ends
    // exactly at the first byte of the upload call below.
    {0x2D16D9,0xBD,0xB331A326},{0x2D17BB,0x1C,0x304E0E66},
    {0x2D2D51,0x640,0x80D48FB7},{0x2D3373,30,0x2DCE66D2},
    {upload,0x13,0xE2986F1F},{program,stock.size,stock.hash}
};
std::atomic<UINT64> session{};
std::atomic<bool> installed{};
std::atomic<bool> exportMarks{};
bool Allowed(UINT64 captured) noexcept {return (captured&1) && session.load(std::memory_order_acquire)==captured;}
template<class T> T* Field(const Byte* object,UINT offset) noexcept {
    if(!object || !Readable(object+offset,sizeof(T*)))return nullptr;
    auto* value=At<T*>(object,offset);
    return value && Readable(value,sizeof(void*))?value:nullptr;
}
struct Capture {
    Command c;
    Byte *native=nullptr,*pass=nullptr;
};
thread_local Capture pending;
void Update(Byte* cb,Byte* native,const void* source) {
    if(exportMarks.load(std::memory_order_acquire))ReleaseSurfaces();
    pending={};
    auto& c=pending.c;
    c.session=session.load(std::memory_order_acquire);c.allowed=Allowed;
    if(installed.load(std::memory_order_acquire) && c.Current() && native && cb &&
       Readable(cb-0xB8,0xE0) && source && Readable(source,constantBytes)) {
        auto* buffer=Field<ID3D11Buffer>(Field<Byte>(cb,8),0);
        if(buffer && buffer==Field<ID3D11Buffer>(Field<Byte>(cb,0x20),0)) {
            c.constants=buffer;pending.native=native;pending.pass=cb-0xB8;
            std::memcpy(c.data,source,constantBytes);
        }
    }
    reinterpret_cast<Upload>(image+upload)(cb,native,source);
}
struct Batch {
    Renderer renderer;
    UINT64 epoch=0,calls=0,skipped=0,frames=0,native=0,proof=0,approved=0,fallback=0,reused=0;
    bool leased=false;
    bool TryRetire(ID3D11DeviceContext* dc) noexcept {return !leased && renderer.TryRetire(dc);}
    bool Submit(ID3D11DeviceContext* dc,UINT x,UINT y,UINT z,UINT64 now) noexcept {
        auto current=pending;pending={};++calls;
        epoch=now>>1;
        if(!Allowed(now)){++skipped;return false;}
        ++frames;
        auto& c=current.c;
        std::size_t bytes=0;
        c.program=ActiveDecalCompute(bytes);
        c.length=bytes<=UINT_MAX?UINT(bytes):0;
        const bool valid=c.Current() && current.pass && dc && Field<ID3D11DeviceContext>(current.native,8)==dc;
        if(valid) {
            c.x=x;c.y=y;c.z=z;
            c.shader=Field<ID3D11ComputeShader>(Field<Byte>(current.pass,0xA0),0);
            for(UINT i=0;i<3;++i) {
                c.source[i]=Field<ID3D11ShaderResourceView>(current.native,0x2368+8*i);
                c.target[i]=Field<ID3D11UnorderedAccessView>(Field<Byte>(current.pass,0x48+0x20*i),0x18);
            }
        }
        Stats s;
        const bool taken=valid && c.program && renderer.Run(dc,c,s,exportMarks.load(std::memory_order_acquire));
        if(s.executed)coverage::Count(site,coverage::Op::Dispatch,s.committed?coverage::Path::Native12:
                                     s.original?coverage::Path::Proof12:coverage::Path::Extra12);
        if(s.executed && s.committed)coverage::Published(site,coverage::Op::Dispatch,1,1);
        if(s.original)coverage::Count(site,coverage::Op::Dispatch,coverage::Path::Game11);
        const char* status=!valid?"capture":!c.program?"depth pending":s.failure?s.failure:s.original?"proof":"active";
        if(s.original) {
            ++proof;approved+=s.approved;
            Log("DECAL12 proof generation=%llu n=%llu program=%u extent=%ux%u active=%ux%u groups=%ux%ux%u "
                "inputs=%u/%u/%u direct=%X compared=%llu changed=%llu/%llu/%llu different=%llu/%llu/%llu "
                "first=%u/%u,%u,%u/%X/%X approved=%d status=%s hr=%08lX",epoch,proof,c.length,s.w,s.h,
                s.activeW,s.activeH,x,y,z,s.formats[0],s.formats[1],s.formats[2],s.direct,s.compared,
                s.changed[0],s.changed[1],s.changed[2],s.different[0],s.different[1],s.different[2],
                s.plane,s.firstX,s.firstY,s.lane,s.reference,s.candidate,s.approved,status,s.hr);
        } else if(s.committed){++native;reused+=s.reused;}
        else ++fallback;
        if(s.original || (s.committed && native==1) || (!taken && fallback<=3) || frames%300==0)
            Log("DECAL12 generation=%llu frames=%llu native=%llu proof=%llu fallback=%llu approved=%llu "
                "program=%u extent=%ux%u active=%ux%u inputs=%u/%u/%u direct=%X reused=%llu copies=%u/%u "
                "bytes=%llu status=%s hr=%08lX calls=%llu skipped=%llu",
                epoch,frames,native,proof,fallback,approved,c.length,s.w,s.h,s.activeW,s.activeH,
                s.formats[0],s.formats[1],s.formats[2],s.direct,reused,s.copies11,s.copies12,s.resident,
                status,s.hr,calls,skipped);
        return taken;
    }
};
thread_local retire12::SessionOwner<Batch> batch{"decal"};
void Collect(ID3D11DeviceContext* dc) noexcept {
    const auto now=session.load(std::memory_order_acquire);
    if(pending.c.session!=now)pending={};
    if(auto* run=batch.Get();run && run->leased)return; // sorted marks list still holds its CPU reference
    batch.Collect(dc,now);
}
void STDMETHODCALLTYPE Dispatch(ID3D11DeviceContext* dc,UINT x,UINT y,UINT z) {
    if(exportMarks.load(std::memory_order_acquire))ReleaseSurfaces();
    const auto now=session.load(std::memory_order_acquire);
    if(installed.load(std::memory_order_acquire) &&
       batch.Use(dc,now,[&](Batch& run){return run.Submit(dc,x,y,z,now);}))return;
    pending={};
    dc->Dispatch(x,y,z);coverage::Count(site,coverage::Op::Dispatch,coverage::Path::Game11);
}
bool Verify() noexcept {
    if(!image)return false;
    for(const auto& c:checks)if(!Readable(image+c.rva,c.size) || !Matches(image+c.rva,Program{c.size,c.hash}))
        return false;
    return true;
}
}
void decal12::EnableMarks() noexcept {exportMarks.store(true,std::memory_order_release);}
const decal12::Surfaces& decal12::ActiveSurfaces() noexcept {
    static const Surfaces empty;
    auto* run=batch.Get();
    if(!run)return empty;
    run->leased=true;
    return run->renderer.Published();
}
void decal12::ReleaseSurfaces() noexcept {
    if(auto* run=batch.Get()){run->leased=false;run->renderer.Revoke();}
}
bool InstallNativeDecal12(bool enabled) noexcept {
    if(!enabled)return false;
    const bool verified=Verify();
    bool captured=false;
    constexpr Byte original[]={0xFF,0x90,0x48,0x01,0x00,0x00};
    Byte thunk[]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto fn=reinterpret_cast<std::uintptr_t>(&Dispatch);
    std::memcpy(thunk+2,&fn,sizeof(fn));
    const bool ok=verified && retire12::Listen(&Collect) && RedirectCall(image+update,image+upload,reinterpret_cast<void*>(&Update),captured) &&
        captured && edf::RedirectToCode(image+site,original,sizeof(original),thunk,sizeof(thunk));
    if(ok)coverage::Owner(site);
    installed.store(ok,std::memory_order_release);
    Log("DECAL12 installed=%d verified=%d upload=%d offlineOnly=1",ok,verified,captured);
    return ok;
}
void SetNativeDecal12Offline(bool value) noexcept {
    auto old=session.load(std::memory_order_acquire);
    while(bool(old&1)!=value && !session.compare_exchange_weak(old,((old>>1)+1)*2+UINT64(value),
          std::memory_order_acq_rel,std::memory_order_acquire)) {}
}
void ResetNativeDecal12() noexcept {session.fetch_add(2,std::memory_order_release);}
}
