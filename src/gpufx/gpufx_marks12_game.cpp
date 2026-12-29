// Observe the already sorted mark draw, after material and input setup.
// Indices 4/5 in the engine list skip the draw but still advance the loop.
#include "gpufx_marks12.h"
#include "gpufx_decal12.h"
#include "gpufx_mesh12.h"
#include "gpufx_retire12.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include "../render_coverage.h"
#include <atomic>
#include <cstring>

namespace crew {
namespace marks12 {
namespace {
using Microsoft::WRL::ComPtr;
using Byte=unsigned char;
std::atomic<bool> installed{};
std::atomic<UINT64> session{};
constexpr Program checks[]{
    {0x2D3723,0x9D,0xDC3D0BFD},{0x2D37C0,0xFF1,0x90FA4A13},
    {0x2D47B1,0x12,0x89AFDB0E},{0x2D47C3,0x15,0x3F72E2EE},
    {0x2D47D8,0x13,0xD8076C44},{0x2D47EB,6,0xC947878D}
};
bool Verified() noexcept {
    if(!image)return false;
    for(const auto& p:checks) {
        if(!Readable(image+p.rva,p.size))return false;
        UINT hash=2166136261u;
        for(UINT i=0;i<p.size;++i)hash=(hash^image[p.rva+i])*16777619u;
        if(hash!=p.hash)return false;
    }
    for(const auto& m:materials)for(const auto& p:{m.vs,m.ps}) {
        if(!Readable(image+p.rva,p.size))return false;
        const auto* actual=Identify(image+p.rva,p.size);
        if(!actual || actual->hash!=p.hash)return false;
    }
    return true;
}
struct Trace {
    UINT64 generation=0,calls=0,groups=0,counts[9]{};
    UINT size=0,longest=0;
    void Record(ID3D11DeviceContext* c,UINT n) noexcept {
        ++size;++calls;
        ComPtr<ID3D11VertexShader> v;ComPtr<ID3D11PixelShader> p;
        c->VSGetShader(&v,nullptr,nullptr);c->PSGetShader(&p,nullptr,nullptr);
        const auto* profile=Match(Shader(v.Get()),Shader(p.Get()));
        const UINT id=profile?profile->id:8;
        if(++counts[id]!=1)return;
        Survey s;s.Observe(c);
        ComPtr<ID3D11InputLayout> layout;c->IAGetInputLayout(&layout);
        Log("MARKS12 survey=%u generation=%llu calls=%llu indices=%u vs=%08X ps=%08X layout=%d "
            "topo=%u vb=%u+%u/%u ib=%u+%u/%u cb=%u/%u/%u/%u gs=%d pred=%d",id,generation,calls,n,
            s.vertex,s.pixel,mesh12::FieldLayout(layout.Get(),s.stride),s.topology,s.stride,s.offset,s.vb,
            s.indexFormat,s.indexOffset,s.ib,s.constants[0],s.constants[1],s.constants[2],s.constants[3],s.geometry,s.predicate);
        for(UINT i=0;i<6;++i)if(s.usage[i]) {
            const auto& t=s.input[i];
            Log("MARKS12 input=%u slot=%u kind=%u format=%u/%u extent=%ux%u layers=%u mips=%u shared=%d",
                id,i,s.usage[i],t.format,t.resource,t.w,t.h,t.count,t.mips,t.shared);
        }
        const auto& d=s.depth;const auto& b=s.blend;const auto& o=s.out;const auto& a=s.address;
        Log("MARKS12 targets=%u formats=%u/%u/%u/%u/%u/%u/%u/%u shared=%02X blend=%X/%X/%X/%X/%X/%X/%X "
            "depth=%u/%u/%u/%ux%u z=%u/%u/%u/%u raster=%u/%u/%u mask=%08X vp=%u/%g/%g/%g/%g/%g/%g "
            "filters=%u/%u/%u/%u address=%X/%X/%X/%X",id,o[0].format,o[1].format,o[2].format,o[3].format,
            o[4].format,o[5].format,o[6].format,o[7].format,s.shared,b[0],b[1],b[2],b[3],b[4],b[5],b[6],d.format,
            d.resource,s.depthFlags,d.w,d.h,s.z,s.write,s.compare,s.stencil,s.cull,s.clip,s.scissor,s.mask,s.viewports,
            double(s.vp.TopLeftX),double(s.vp.TopLeftY),double(s.vp.Width),double(s.vp.Height),double(s.vp.MinDepth),
            double(s.vp.MaxDepth),s.filters[0],s.filters[1],s.filters[2],s.filters[3],a[0],a[1],a[2],a[3]);
    }
    void End() noexcept {
        if(!size)return;
        if(size>longest)longest=size;
        if(++groups==1 || !(groups%300))
            Log("MARKS12 observed generation=%llu groups=%llu calls=%llu last=%u longest=%u "
                "splash=%llu projected=%llu snow=%llu rain=%llu bullet=%llu explosion=%llu unknown=%llu",
                generation,groups,calls,size,longest,counts[0],counts[1],counts[2],counts[3],counts[6],counts[7],counts[8]);
        size=0;
    }
};
thread_local Trace trace;
bool Allowed(UINT64 token) noexcept {
    return (token&1u) && session.load(std::memory_order_acquire)==token;
}
struct Batch {
    Renderer renderer;
    Stats pending{};
    UINT64 generation=0,lists=0,calls=0,published=0,proofs=0,fallback=0,extra=0;
    UINT commands=0,passed=0,profiles=0;
    bool blocked=false;
    bool TryRetire(ID3D11DeviceContext* c) noexcept {return !commands && renderer.TryRetire(c);}
    bool Add(ID3D11DeviceContext* c,UINT n,UINT first,INT base) noexcept {
        const auto active=session.load(std::memory_order_acquire);
        if(!commands) {
            if(generation!=(active>>1)) {
                generation=active>>1;lists=calls=published=proofs=fallback=extra=profiles=0;
                trace={};trace.generation=generation;
            }
            if(!(active&1))return false;
        }
        ++commands;
        if(c && Allowed(active))trace.Record(c,n);
        if(blocked){++passed;return false;}
        if(!c || !Allowed(active) || (active>>1)!=generation || first || base) {
            renderer.Cancel(pending);
            pending.failure="session or arguments";
        } else if(renderer.Add({c,n,&decal12::ActiveSurfaces(),active,&Allowed,&mesh12::FieldLayout},pending))return true;
        ++passed;blocked=true;
        return false;
    }
    void End() noexcept {
        if(!commands)return;
        auto& s=pending;
        if(!blocked)renderer.Finish(s);
        if(s.original)coverage::Count(site,coverage::Op::DrawIndexed,coverage::Path::Game11,s.original);
        if(s.executed)coverage::Count(site,coverage::Op::DrawIndexedInstanced,
            s.proof?coverage::Path::Proof12:s.committed?coverage::Path::Native12:coverage::Path::Extra12,s.executed);
        if(!s.proof && s.committed)coverage::Published(site,coverage::Op::DrawIndexedInstanced,s.committed,s.executed);
        ++lists;calls+=commands;published+=s.committed;
        if(s.proof)proofs+=s.original;else fallback+=s.original;
        fallback+=passed;if(s.executed && !s.proof && !s.committed)extra+=s.executed;
        if(s.committed)profiles|=s.mask;
        const auto* status=s.failure?s.failure:s.proof?"proof":"active";
        if(s.proof)Log("MARKS12 proof generation=%llu list=%llu draws=%u recorded=%u original=%u executed=%u "
            "profiles=%02X inputs=%02X extent=%ux%u compared=%llu changed=%llu different=%llu slots=%X "
            "first=%u/%u,%u approved=%d status=%s hr=%08lX rounded=%llu unsafe=%llu visibility=%llu maxSteps=%u",
            generation,lists,commands,s.recorded,s.original,
            s.executed,s.mask,s.inputs,s.width,s.height,s.compared,s.changed,s.different,s.differing,s.plane,
            s.x,s.y,s.approved,status,s.hr,s.colour.roundingPixels,s.colour.unsafePixels,s.colour.visibilityChanges,
            s.colour.maxSteps);
        if(s.proof || lists<=3 || (s.committed && published==s.committed) || !(lists%300))
            Log("MARKS12 draw generation=%llu lists=%llu calls=%llu native=%llu proof=%llu fallback=%llu extra=%llu "
                "profiles=%02X last=%u/%u recorded=%u inputs=%02X textures=%u bytes=%u status=%s hr=%08lX",
                generation,lists,calls,published,proofs,fallback,extra,profiles,s.committed,commands,s.recorded,
                s.inputs,s.uploads,s.bytes,status,s.hr);
        blocked=false;passed=commands=0;pending={};
    }
};
thread_local retire12::SessionOwner<Batch> batch{"marks"};
void Collect(ID3D11DeviceContext* c) noexcept {
    const auto* live=batch.Get();
    if(!live || !live->commands)batch.Collect(c,session.load(std::memory_order_acquire));
}
void STDMETHODCALLTYPE Indexed(ID3D11DeviceContext* c,UINT n,UINT first,INT base) noexcept {
    if(installed.load(std::memory_order_acquire)) {
        if(auto* current=batch.Get();current && current->commands) {
            // Keep this owner until the verified loop exit, even when
            // permission changes. Add will replay the pending prefix.
            if(current->Add(c,n,first,base))return;
        } else if(batch.Use(c,session.load(std::memory_order_acquire),
                  [&](Batch& b) noexcept {return b.Add(c,n,first,base);}))return;
    }
    c->DrawIndexed(n,first,base);
    coverage::Count(site,coverage::Op::DrawIndexed,coverage::Path::Game11);
}
void End() noexcept {
    if(!installed.load(std::memory_order_acquire))return;
    if(auto* current=batch.Get())current->End();
    trace.End();decal12::ReleaseSurfaces();
}
bool Attach() noexcept {
    // Reproduce iterator advancement, including skips of dummy materials.
    // The call thunk contributes one return address. A non-final iteration
    // reaches the original JNE with registers and comparison flags intact.
    constexpr Byte next[]{0x48,0x8b,0x4c,0x24,0x70,0x48,0x83,0xc1,0x08,0x48,0x89,0x4c,0x24,0x70,0x48,0x3b,0x4c,0x24,0x50};
    Byte finish[]{
        0x48,0x8b,0x4c,0x24,0x78,0x48,0x83,0xc1,0x08,0x48,0x89,0x4c,0x24,0x78,0x48,0x3b,0x4c,0x24,0x58,
        0x75,0x1e,0x48,0x83,0xec,0x28,0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xd0,0x48,0x83,0xc4,0x28,
        0x48,0x8b,0x4c,0x24,0x78,0x48,0x3b,0x4c,0x24,0x58,0xc3};
    static_assert(sizeof(finish)==52);
    const auto end=reinterpret_cast<std::uintptr_t>(&End);std::memcpy(finish+27,&end,sizeof(end));
    if(!edf::RedirectToCode(image+0x2D47D8,next,sizeof(next),finish,sizeof(finish)))return false;
    constexpr Byte draw[]{0x8b,0xd3,0xff,0x50,0x60};
    Byte issue[]{0x8b,0xd3,0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0};
    const auto call=reinterpret_cast<std::uintptr_t>(&Indexed);std::memcpy(issue+4,&call,sizeof(call));
    if(!edf::RedirectToCode(image+site-2,draw,sizeof(draw),issue,sizeof(issue)))return false;
    coverage::Owner(site);return true;
}
}
bool Installed() noexcept {return installed.load(std::memory_order_acquire);}
void Tag(ID3D11DeviceChild* shader,const void* bytes,SIZE_T length) noexcept {
    if(installed.load(std::memory_order_acquire))Remember(shader,bytes,length);
}
}
bool InstallNativeMarks12(bool enabled) noexcept {
    if(!enabled)return false;
    const auto verified=marks12::Verified();
    const bool ready=verified && retire12::Listen(&marks12::Collect) && marks12::Attach();
    if(ready)decal12::EnableMarks();
    marks12::installed.store(ready,std::memory_order_release);
    Log("MARKS12 installed=%d verified=%d offlineOnly=1 survey=0 ordered=1",ready,verified);
    return ready;
}
void SetNativeMarks12Offline(bool value) noexcept {
    auto& state=marks12::session;auto old=state.load(std::memory_order_acquire);
    while(bool(old&1)!=value && !state.compare_exchange_weak(old,((old>>1)+1)*2+UINT64(value),
          std::memory_order_acq_rel,std::memory_order_acquire)) {}
}
void ResetNativeMarks12() noexcept {marks12::session.fetch_add(2,std::memory_order_release);}
}
