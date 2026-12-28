#include "gpufx_plant12.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include "../render_coverage.h"

namespace crew {
namespace plant12 {
namespace {
std::atomic<bool> installed{};
std::atomic<UINT64> session{};
bool Verified() noexcept {
    if(!image)return false;
    for(const auto& p:programs) {
        if(!Readable(image+p.rva,p.size))return false;
        const auto* match=Identify(image+p.rva,p.size);
        if(!match || match->hash!=p.hash)return false;
    }
    return true;
}
struct Counter {
    UINT64 calls=0,withGrid=0,sampled=0;
    bool seen[3]{};
};
struct Report {
    UINT64 generation=0;
    Counter paths[3][3]{};
    void Observe(Kind kind,const Request& r) noexcept {
        auto& t=paths[unsigned(kind)][r.pass];
        const auto which=!r.binding?0u:!r.binding->volume?1u:2u;
        ++t.calls;t.withGrid+=which==2;
        if(t.seen[which] && t.calls%1800)return;
        t.seen[which]=true;++t.sampled;
        Survey s{};
        const auto* result=s.Observe(kind,r);
        const auto site=sites[unsigned(kind)];
        Log("PLANT12 survey=%X pass=%u generation=%llu calls=%llu native=0 withGrid=%llu samples=%llu "
            "indices=%u vs=%08X ps=%08X gs=%d sys=%d wind=%d volume=%llu/%llu bound=%d/%d dims=%ux%u "
            "topo=%u ib=%u+%u/%u/%u pred=%d status=%s",site,r.pass,generation,t.calls,t.withGrid,t.sampled,
            r.indices,s.vs,s.ps,s.geometry,s.system,s.windBuffer,s.wind.serial,s.wind.epoch,s.wind.published,
            s.wind.matching,s.wind.nx,s.wind.nz,s.topology,s.indexFormat,s.offset,s.indexSize,s.indexUsage,s.predicate,result);
        Log("PLANT12 bindings=%X pass=%u cb=%u/%u/%u ps=%u/%u/%u/%u gs=%u/%u "
            "vs0=%u/%u/%u vs1=%u/%u/%u vs2=%u/%u/%u vs3=%u/%u/%u vs4=%u/%u/%u "
            "tex=%u/%u/%ux%u/%u/%u",site,r.pass,s.vsCB[0],s.vsCB[1],s.vsCB[2],
            s.psCB[0],s.psCB[1],s.psCB[2],s.psCB[3],s.gsCB[0],s.gsCB[1],
            s.vb[0],s.elements[0],s.strides[0],s.vb[1],s.elements[1],s.strides[1],
            s.vb[2],s.elements[2],s.strides[2],s.vb[3],s.elements[3],s.strides[3],
            s.vb[4],s.elements[4],s.strides[4],s.textureFormat,s.textureResource,
            s.textureWidth,s.textureHeight,s.mips,s.slices);
        const auto& v=s.viewport;
        Log("PLANT12 targets=%X pass=%u mrt=%u/%u/%u/%u/%u/%u/%u/%u depth=%u/%u/%u/%ux%u/%u z=%u/%u/%u/%u "
            "rs=%u/%u/%u/%u/%u bias=%d/%.9g/%.9g blend=%u/%08X vp=%u/%g/%g/%gx%g/%g/%g",site,r.pass,
            s.rtv[0],s.rtv[1],s.rtv[2],s.rtv[3],s.rtv[4],s.rtv[5],s.rtv[6],s.rtv[7],s.depth,s.depthStorage,
            s.slice,s.w,s.h,s.samples,s.depthEnable,s.write,s.comparison,s.stencil,s.cull,s.ccw,s.clip,s.scissor,
            s.msaa,s.bias,double(s.slope),double(s.clamp),s.alphaCoverage,s.mask,s.viewports,double(v.TopLeftX),
            double(v.TopLeftY),double(v.Width),double(v.Height),double(v.MinDepth),double(v.MaxDepth));
    }
};
thread_local Report report;
}
void Tag(ID3D11DeviceChild* shader,const void* bytes,SIZE_T size) noexcept {
    if(installed.load(std::memory_order_acquire))Remember(shader,bytes,size);
}
bool Take(Kind kind,const Request& r) noexcept {
    if(!installed.load(std::memory_order_acquire) || unsigned(kind)>2 || r.pass>2)return false;
    const auto active=session.load(std::memory_order_acquire);
    if(!(active&1))return false;
    if(report.generation!=(active>>1)){report=Report{};report.generation=active>>1;}
    report.Observe(kind,r);
    return false; // Observation only. The decorated D3D11 draw remains authoritative.
}
}
bool InstallNativePlant12(bool enabled) noexcept {
    if(!enabled)return false;
    const bool verified=plant12::Verified();
    plant12::installed.store(verified,std::memory_order_release);
    Log("PLANT12 installed=%d offlineOnly=1 survey=1",verified);
    return verified;
}
void SetNativePlant12Offline(bool value) noexcept {
    auto& state=plant12::session;
    auto old=state.load(std::memory_order_acquire);
    while(bool(old&1)!=value && !state.compare_exchange_weak(old,((old>>1)+1)*2+UINT64(value),
          std::memory_order_acq_rel,std::memory_order_acquire)) {}
}
void ResetNativePlant12() noexcept {plant12::session.fetch_add(2,std::memory_order_release);}
}
