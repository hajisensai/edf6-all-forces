// 0x1130A30 owns the contiguous main light pass. Preserve its AO call,
// resource setup, commander's state cache, shader choice and unbinding.
// Only the two mutually exclusive Dispatch sites are redirected.
#include "gpufx_lighting12.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include "../render_coverage.h"
#include <atomic>
#include <cstring>

namespace crew {
namespace {
using namespace lighting12;
using Byte=unsigned char;
using PassFn=void(*)(Byte*,Byte*,Byte*);
void* stock=nullptr;
std::atomic<bool> installed{};
std::atomic<UINT64> session{};
bool Allowed(UINT64 captured) noexcept {
    return (captured&1) && session.load(std::memory_order_acquire)==captured;
}
struct Active {
    const Byte *resources,*native,*settings;
    UINT64 sessionId;
    bool used=false;
};
thread_local Active* pending=nullptr;

template<class T> T* Field(const Byte* base,UINT off) noexcept {
    if(!base || !Readable(base+off,sizeof(T*)))return nullptr;
    auto* item=At<T*>(base,off);
    return item && Readable(item,sizeof(void*))?item:nullptr;
}

void Pass(Byte* resources,Byte* native,Byte* settings) {
    const auto fn=reinterpret_cast<PassFn>(stock);
    if(!installed.load(std::memory_order_acquire)){fn(resources,native,settings);return;}
    Active active{resources,native,settings,session.load(std::memory_order_acquire)};
    auto* previous=pending;pending=&active;
    __try {fn(resources,native,settings);}
    __finally {pending=previous;}
}

struct Counter {
    UINT64 frames=0,proof=0,native=0,fallback=0,approved=0,reused=0;
};
struct State {
    Renderer renderer;
    UINT64 epoch=0,calls=0,skipped=0;
    Counter totals[3]{};
    bool Handle(ID3D11DeviceContext* dc,const Active& a,bool shadow,UINT x,UINT y,UINT z) noexcept {
        ++calls;
        const auto generation=session.load(std::memory_order_acquire)>>1;
        if(epoch!=generation) {
            renderer.Reset();
            epoch=generation;
        }
        if(!Allowed(a.sessionId)){++skipped;return false;}
        // Independent of the call-site guard, verify the actual shader,
        // target and native immediate context against their owning wrappers.
        const bool valid=a.settings && Readable(a.settings,0x141);
        const bool alternate=valid && a.settings[0x140]!=0;
        const bool shadows=!alternate && valid && a.settings[0x10] && a.settings[0x11];
        const auto kind=shadow?Program::shadow:alternate?Program::alternate:Program::base;
        const auto i=static_cast<unsigned>(kind);
        const char* label=shadow?"shadow":alternate?"alternate":"base";
        Command c{};
        c.allowed=Allowed;c.session=a.sessionId;
        c.kind=kind;c.x=x;c.y=y;c.z=z;
        c.program=image+programs[i].rva;
        c.target=Field<ID3D11UnorderedAccessView>(Field<Byte>(a.resources,0x6A8),0x18);
        c.shader=Field<ID3D11ComputeShader>(Field<Byte>(a.resources,0xAC0+0x20*i),0);
        Stats s{};
        const bool match=valid && shadows==shadow && dc && Field<ID3D11DeviceContext>(a.native,8)==dc;
        const bool consumed=match && renderer.Run(dc,c,s);
        if(s.issued) {
            const auto origin=checks[shadow?2:3].rva;
            if(s.original)coverage::Count(origin,coverage::Op::Dispatch,coverage::Path::Game11);
            coverage::Count(origin,coverage::Op::Dispatch,s.committed?coverage::Path::Native12:s.original?coverage::Path::Proof12:coverage::Path::Extra12);
        }
        auto& t=totals[i];
        ++t.frames;
        if(s.original) {
            ++t.proof;t.approved+=s.approved;
            Log("LIGHTING12 proof %s generation=%llu n=%llu extent=%ux%u fmt=10 groups=%ux%ux%u "
                "compared=%llu changedPixels=%llu different=%llu approved=%d order=%d status=%s hr=%08lX",
                label,epoch,t.proof,s.w,s.h,x,y,z,s.compared,s.changed,s.different,
                s.approved,s.materialOrder,s.failure?s.failure:"identical",s.hr);
            if(s.different) {
                const auto& d=s.diagnosis;
                Log("LIGHTING12 mismatch %s pixels=%u halves=%u rgba=%u/%u/%u/%u adjacent=%u maxUlp=%u "
                    "signedZero=%u subnormal=%u nonfinite=%u publishedDiff=%llu repeat11Diff=%llu repeat12Diff=%llu "
                    "repeatCrossDiff=%llu replay=%d reason=%s hr=%08lX",
                    label,d.pixels,d.halves,d.channels[0],d.channels[1],d.channels[2],d.channels[3],d.adjacent,d.maxUlp,
                    d.zero,d.subnormal,d.nonfinite,d.published,d.repeat11,d.repeat12,d.cross,d.complete,
                    d.failure?d.failure:d.complete?"complete":"skipped",d.hr);
                Log("LIGHTING12 transport %s inputs=%X bad=%X bytes=%llu different=%llu checked=%d floats=%d",
                    label,d.inputs,d.badInputs,d.checkedBytes,d.differentBytes,d.checkedInputs,d.checkedFloats);
                constexpr const char* names[]={"none","dot3","dot4","divide","mad","multiply","add","sqrt",
                    "rsqrt","fraction","index","sample","load","power","select"};
                for(unsigned n=0;n<d.limit && n<d.halves;++n) {
                    const auto& v=d.samples[n];
                    Log("LIGHTING12 delta %s x=%u y=%u channel=%u h11=%04X h12=%04X f11=%08X f12=%08X",
                        label,v.x,v.y,v.channel,
                        v.reference,v.candidate,v.float11,v.float12);
                    if(d.observations[2]){
                        const auto& e=v.trace[2];
                        const auto& hostTerms=v.algebra[0];const auto& nativeTerms=v.algebra[1];
                        Log("LIGHTING12 terms %s x=%u y=%u channel=%u halfUlp=%u locked=%d endpointUlp=%u/%u "
                            "worldUlp=%u relativeUlp=%u camera=%d/%d subtractMismatch=%X/%X dot=%06X/%06X "
                            "lights=%u/%u diffuse=%02X,%02X,%02X/%02X,%02X,%02X",
                            label,v.x,v.y,v.channel,v.ulp,e.Locked(),e.hostError,e.nativeError,
                            v.positionGap,v.directionGap,hostTerms.camera,nativeTerms.camera,hostTerms.relativeMask,nativeTerms.relativeMask,
                            hostTerms.squareOrders,nativeTerms.squareOrders,hostTerms.lights,nativeTerms.lights,hostTerms.diffuseOrders[0],hostTerms.diffuseOrders[1],
                            hostTerms.diffuseOrders[2],nativeTerms.diffuseOrders[0],nativeTerms.diffuseOrders[1],nativeTerms.diffuseOrders[2]);
                    }
                    for(unsigned k=0;k<2;++k)if(d.observations[k]) {
                        const auto& e=v.trace[k];
                        Log("LIGHTING12 path %s scope=%s x=%u y=%u channel=%u halfUlp=%u locked=%d endpointUlp=%u/%u "
                            "events=%u first=%u op=%s lane=%u ulp=%u control=%d",
                            label,k?"lighting":"projection",v.x,v.y,v.channel,v.ulp,e.Locked(),
                            e.hostError,e.nativeError,e.events,e.Locked()?e.index:0,
                            e.Locked() && e.op<sizeof(names)/sizeof(names[0])?names[e.op]:"unverified",
                            e.Locked()?e.component:0,e.Locked()?e.ulp:0,e.Locked() && e.control);
                    }
                }
            }
        } else if(s.committed) {
            ++t.native;t.reused+=s.reused;
        } else ++t.fallback;
        if(s.original || (s.committed && t.native==1) || (!consumed && t.fallback<=3) || t.frames%300==0)
            Log("LIGHTING12 %s generation=%llu frames=%llu native=%llu proof=%llu fallback=%llu approved=%llu "
                "reused=%llu extent=%ux%u views=%X shared=%X buffers=%X cb=%X cube=%u ao=%u shadow=%u "
                "packed=%u tiles=%u copies=%u/%u slot=%d type=%u fmt=%u stride=%u status=%s hr=%08lX "
                "calls=%llu skipped=%llu",
                label,epoch,t.frames,t.native,t.proof,t.fallback,t.approved,t.reused,s.w,s.h,s.texMask,
                s.sharedMask,s.bufMask,s.cbMask,s.cube,s.ambient,s.shadows,s.packedBytes,s.tiles,s.copies11,
                s.copies12,s.slot,s.type,s.format,s.stride,
                !match?"owner":s.failure?s.failure:s.original?"proof":"active",s.hr,calls,skipped);
        return consumed;
    }
};
thread_local State state;
template<bool Shadow>
void STDMETHODCALLTYPE Dispatch(ID3D11DeviceContext* dc,UINT x,UINT y,UINT z) {
    auto* p=pending;
    if(p && !p->used && installed.load(std::memory_order_acquire)) {
        p->used=true;
        if(state.Handle(dc,*p,Shadow,x,y,z))return;
    }
    dc->Dispatch(x,y,z);
    coverage::Count(checks[Shadow?2:3].rva,coverage::Op::Dispatch,coverage::Path::Game11);
}

template<bool Shadow>
bool InstallDispatch() noexcept {
    constexpr Byte original[]={0x41,0xFF,0x92,0x48,0x01,0x00,0x00};
    Byte thunk[]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto fn=reinterpret_cast<std::uintptr_t>(&Dispatch<Shadow>);
    std::memcpy(thunk+2,&fn,sizeof(fn));
    return edf::RedirectToCode(image+checks[Shadow?2:3].rva,original,sizeof(original),thunk,sizeof(thunk))!=nullptr;
}
bool Verified() noexcept {
    if(!image)return false;
    for(const auto& loc:checks)if(!Readable(image+loc.rva,loc.size) || !loc.Matches(image+loc.rva))return false;
    for(const auto& loc:programs)if(!Readable(image+loc.rva,loc.size) || !loc.Matches(image+loc.rva))return false;
    return true;
}
}
bool InstallNativeLighting12(bool enabled) noexcept {
    if(!enabled)return false;
    if(installed.load(std::memory_order_acquire))return true;
    constexpr Byte head[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x55,0x57,0x41,0x54};
    const bool verified=Verified();
    // A partial install falls through to stock: the call stubs are never
    // enabled until the entry trampoline and both branches are present.
    const bool shadow=verified && InstallDispatch<true>();
    const bool plain=shadow && InstallDispatch<false>();
    if(shadow)coverage::Owner(checks[2].rva);
    if(plain)coverage::Owner(checks[3].rva);
    const bool entry=plain && edf::DetourEntry(image+checks[0].rva,head,sizeof(head),reinterpret_cast<void*>(&Pass),&stock);
    installed.store(entry,std::memory_order_release);
    Log("LIGHTING12 installed=%d verified=%d shadow=%d plain=%d offlineOnly=1",entry,verified,shadow,plain);
    return entry;
}
void SetNativeLighting12Offline(bool value) noexcept {
    auto old=session.load(std::memory_order_acquire);
    while(bool(old&1)!=value && !session.compare_exchange_weak(old,((old>>1)+1)*2+UINT64(value),
          std::memory_order_acq_rel,std::memory_order_acquire)) {}
}
void ResetNativeLighting12() noexcept {
    session.fetch_add(2,std::memory_order_release);
}
}
