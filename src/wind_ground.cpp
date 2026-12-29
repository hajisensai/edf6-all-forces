// Sample on the game thread. No game pointers or native collision callbacks
// are published to the wind solver.
#include "wind_ground_logic.h"
#include "heli.h"
#include "streamworld.h"
#include "plugin_log.h"
#include "config.h"
#include <chrono>

namespace crew::windground {
namespace {
Survey survey;
using Clock=std::chrono::steady_clock;
constexpr auto kTime=std::chrono::microseconds{50};
struct Coverage {
    unsigned steps=0,resident=0,streamed=0,collision=0,missing=0;
    double totalUs=0,peakUs=0;
    bool ready=false;
};
Coverage coverage;

// Keep the collision fallback independent of dynamic targets. A hit on
// jagged rock creates a rougher boundary than an unclassified flat patch.
struct Probe {
    bool ready;
    unsigned remaining;
    Result operator()(float x,float z,float& y,int& material) noexcept {
        if(!ready)return Result::missing;
        if(!remaining)return Result::busy;
        --remaining;
        const float from[]={x,3000.f,z},to[]={x,-3000.f,z};
        float at[3]{},normal[3]{};
        const float depth=MapFixedRayNormal(from,to,at,normal);
        if(!(depth>=0.f) || !std::isfinite(at[1]))return Result::missing;
        y=at[1];
        material=std::fabs(normal[1])<.8f ? plume::kRock : plume::kSoil;
        return Result::found;
    }
};
} // namespace

void Reset() noexcept {survey.Clear();coverage={};}
std::shared_ptr<const Map> Update(float minX,float minZ,float sizeX,float sizeZ,
                                  unsigned nx,unsigned nz,const float* moved) noexcept {
    if(!moved || !std::isfinite(moved[0]+moved[1]+moved[2]))return {};
    const auto phase=StreamWorldPlayArea(nullptr);
    if(phase==StreamArea::kPending){Reset();return {};}
    const bool streamed=phase==StreamArea::kReady;
    const Domain d{minX,minZ,sizeX,sizeZ,nx,nz,streamed};
    const auto begin=Clock::now();
    const auto deadline=begin+kTime;
    const bool mixed=streamed && StreamWorldKeepsPlacedTerrain();
    Probe ray{(!streamed || mixed) && MapRayReady(),6};
    // Even on a client without the ray profile, use all available DSTR
    // cells. A late physics world must re-survey the earlier misses.
    if(!survey.Covers(d) || (!coverage.ready && ray.ready))Reset();
    coverage.ready=ray.ready;
    const bool collecting=!survey.Complete();
    auto sample=[&](double x,double z,Cell& out) noexcept {
        const unsigned before=ray.remaining;
        // Use a single ray budget across all tiles in this simulation step.
        const bool fromStream=streamed && (!mixed || !StreamWorldPlacedAt(x,z));
        const auto status=fromStream ? StreamFloor(x,z,out) : LocalSample(x,z,moved,out,PlacedFloor,[&](float lx,float lz,float& y,int& kind) noexcept {
            return ray(lx,lz,y,kind);
        });
        // Count independent fine measurements only, never their coarser
        // representatives, retries or revisions after the first full sweep.
        if(collecting && survey.Fine() && status!=Result::busy) {
            if(status==Result::missing)++coverage.missing;
            else if(fromStream)++coverage.streamed;
            else if(ray.remaining!=before)++coverage.collision;
            else ++coverage.resident;
        }
        return status;
    };
    try {
        auto result=survey.Advance(d,sample,[&]() noexcept {return Clock::now()>=deadline;});
        if(collecting && d.Valid()) {
            const auto us=std::chrono::duration<double,std::micro>(Clock::now()-begin).count();
            coverage.totalUs+=us;coverage.peakUs=(std::max)(coverage.peakUs,us);
            ++coverage.steps;
            if(survey.Complete() && Cfg().debug)
                Log("WIND ground %ux%u grid=%u stream=%u collision=%u missing=%u steps=%u mean_us=%.2f peak_us=%.2f",
                    nx,nz,coverage.resident,coverage.streamed,coverage.collision,coverage.missing,
                    coverage.steps,coverage.totalUs/coverage.steps,coverage.peakUs);
        }
        return result;
    } catch(...) {Reset();return {};}
}
} // namespace crew::windground
