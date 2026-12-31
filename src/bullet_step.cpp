#include "bullet_step.h"
#include "bullet_step_logic.h"
#include "bullet_candidates.h"
#include "bullet_expand_cull.h"
#include "config.h"
#include "edf/memory.h"
#include "edf/patch.h"
#include "edf_layout.h"
#include "havok_mt.h"
#include "object_update_mt.h"
#include "plugin_log.h"
#include "step_ab_wait.h"
#include "streamworld_island_probe.h"
#include <array>

namespace crew {
namespace {
using namespace bulletstep;
struct Signature { unsigned begin,end; std::uint64_t hash; };
constexpr Signature signatures[]{
    {0x233BD0,0x233C92,0xEDE0A74DCB77EE42ull}, {0x2349D0,0x234BBF,0xB66380F4302CBDC6ull},
    {0x236D90,0x236E32,0xEE74D7FE4DC48DACull}, {0x1079D0,0x107B04,0x4027A42600B5EF3Cull},
    {0x11A70B0,0x11A7480,0xF308DCA280547F25ull}, {0xE4D260,0xE4D370,0xE91C1AE6B678F772ull},
    {0x1602CD0,0x16031CF,0x82CB96E0C26D2503ull}, {0x15FA390,0x15FAAD9,0xF177304B97FC3E12ull},
    {0x11AA760,0x11AA79C,0x0E30C0A12786F759ull}, {0xDA0690,0xDA06FA,0x087279E1B01FFFF2ull},
    {0xD93700,0xD9376E,0x9EFB92B61E5112F7ull}, {0xE3E770,0xE3E7E1,0x44DF076A08030DF3ull},
    {0x237CF0,0x237FF7,0x6EB7F2E9AC556393ull}, {0x2359C0,0x235AD5,0xC3D39767ABCB1D19ull}
};
bool Stock(const Signature& s) noexcept {
    if(!edf::Readable(image+s.begin,s.end-s.begin))return false;
    std::uint64_t hash=14695981039346656037ull;
    for(unsigned i=s.begin;i<s.end;++i)hash=(hash^image[i])*1099511628211ull;
    return hash==s.hash;
}

struct HavokSource { void* world; BulletSample sample; } havok{};
void Prepare(void*) { FlushObjectUpdates(); }
void Collect(void* self,const Query& q) {
    CastBulletSweep(q.core+kCollector,static_cast<HavokSource*>(self)->world,q.from,q.to,q.extent);
}
void CollectChecked(void* self,const Query& q) {
    const auto& h=*static_cast<HavokSource*>(self);
    CastBulletSweepChecked(q.core+kCollector,h.world,q.from,q.to,q.extent,h.sample);
}
void Finish(void*) noexcept { FlushBulletCullStats(); }

// The first source clears the collector. Any append-only sources must also
// participate in the game thread's sampled casts.
const std::array sources{Source{&havok,Prepare,Collect,Finish}};
auto checkedSources=sources;
Native sweep{},checked{};
Walk walk;
struct Totals {
    unsigned steps,segments,barriers,swept,parallel,rows,workers,checks,mismatches,resyncs;
    LONGLONG wall;
} stats{};
unsigned sequence=0,mismatchLogs=0,resyncLogs=0;

struct Candidates {
    static constexpr unsigned offsets[]{0x818,0x8C8,0x8D8};
    std::vector<unsigned> lists[3];
    unsigned char fields[0x8E8-0x8A0],position[16];

    explicit Candidates(const unsigned char* core) {
        std::memcpy(fields,core+0x8A0,sizeof fields);
        std::memcpy(position,core+0xB80,sizeof position);
        for(unsigned i=0;i<3;++i) {
            const unsigned n=detail::Read<unsigned>(core,offsets[i]+8);
            const auto* ids=detail::Read<const unsigned*>(core,offsets[i]);
            if(n)lists[i].assign(ids,ids+n);
            // A different backing allocation is immaterial to the next step.
            if(i)std::memset(fields+(offsets[i]-0x8A0),0,sizeof ids);
        }
    }
    bool Same(const Candidates& other) const {
        return !std::memcmp(fields,other.fields,sizeof fields) &&
               !std::memcmp(position,other.position,sizeof position) &&
               std::equal(std::begin(lists),std::end(lists),std::begin(other.lists));
    }
};

void Compare(const Job& job,const unsigned char* before) {
    auto* core=job.core;
    const Candidates parallel(core);
    detail::Write(core,0x820,0u);
    core[0x8C1]=0;
    std::memcpy(core+0xB80,before,16);
    Sweep(sweep,job);
    FinishSources(sweep);
    ++stats.checks;
    if(!parallel.Same(Candidates(core))) {
        ++stats.mismatches;
        if(mismatchLogs<32) {
            ++mismatchLogs;
            Log("BULLETSTEP MISMATCH core=%p",static_cast<void*>(core));
        }
    }
}

void Row(void* context,unsigned) noexcept { Work(*static_cast<Batch*>(context)); }
void Run(Batch& b) {
    const bool measure=Cfg().perfProbe!=0;
    LARGE_INTEGER start{},stop{};
    if(measure)QueryPerformanceCounter(&start);
    {
        bulletcandidates::Scope scope;
        const bool observe=islandprobe::observer.load(std::memory_order_acquire)!=nullptr;
        unsigned remaining=0;
        for(unsigned i=0;i<b.count;++i) {
            const Job& job=b.jobs[i];
            havok.sample=TakeBulletSample(job.core);
            if(havok.sample!=BulletSample::none || observe)Sweep(checked,job);
            else {
                if(remaining!=i)b.jobs[remaining]=job;
                ++remaining;
            }
        }
        b.count=remaining;
        const bool mt=Cfg().bulletStepMT;
        const unsigned rows=mt && b.count>=kMinParallel ?
            (std::min)({HavokRowWorkers()+1,(b.count+kChunk-1)/kChunk,16u}) : 0;
        if(rows<2)Work(b);
        else {
            const bool compare=Cfg().debug && (sequence&63)==0;
            unsigned char before[16]{};
            const auto& first=b.jobs[0];
            if(compare)std::memcpy(before,first.core+0xB80,sizeof before);
            unsigned workers=0;
            const bool complete=RunHavokRows(Row,&b,rows,&workers);
            if(!complete)Work(b);
            else if(workers==rows)FinishSources(sweep); // Sampled casts may be the caller's only work.
            stats.rows+=rows;
            stats.workers+=workers;
            if(workers) {
                ++stats.parallel;
                ++sequence;
                if(compare)Compare(first,before);
            }
        }
    }
    if(measure) {
        QueryPerformanceCounter(&stop);
        stats.wall+=stop.QuadPart-start.QuadPart;
    }
}

void BeginStep(void* container) {
    stepab::Mark(stepab::Window::slot4);
    havok.world=detail::Read<unsigned char*>(image,0x20B2958)+0x10;
    walk.Start(static_cast<unsigned char*>(container));
    ++stats.steps;
}
void EndStep() noexcept {
    stats.segments+=walk.segments;
    stats.barriers+=walk.barriers;
    stats.swept+=walk.swept;
    stats.resyncs+=walk.resyncs;
    if(walk.resyncs && resyncLogs<8) {
        ++resyncLogs;
        Log("BULLETSTEP RESYNC %u",walk.resyncs);
    }
    walk.segments=walk.barriers=walk.swept=walk.resyncs=0;
    walk.Finish();
    stepab::Mark(stepab::Window::bullet);
}
constexpr BulletStepHooks hooks{BeginStep,EndStep};
void __fastcall AdvanceHook(unsigned char* core,const unsigned char* dt) {
    walk.Advance(sweep,core,dt,Run);
}
} // namespace

bool InstallBulletStep() noexcept {
    if(!image)return false;
    for(const auto& s:signatures) {
        if(!Stock(s)) {
            Log("BULLETSTEP REFUSED: %X..%X not the stock code, type 0 stays stock without culling",s.begin,s.end);
            return false;
        }
    }
    if(!BulletBatchInstalled()) {
        Log("BULLETSTEP REFUSED: ExpandCull batch entry 704ED4 not installed");
        return false;
    }
    auto* const site=image+0x237FF7;
    unsigned char stock[5];
    MEMORY_BASIC_INFORMATION page{};
    if(!edf::Readable(site,sizeof stock) || !VirtualQuery(site,&page,sizeof page)) {
        Log("BULLETSTEP REFUSED: cannot read advance call or page protection");
        return false;
    }
    std::memcpy(stock,site,sizeof stock);
    // Even a failed redirect can expose AdvanceHook. With no begin/end published, Walk
    // has no container and calls the stock step through this binding.
    checkedSources[0].collect=CollectChecked;
    sweep={sources.data(),static_cast<unsigned>(sources.size()),reinterpret_cast<ClearFn>(image+0x236D90),
           reinterpret_cast<SplitFn>(image+0x2359C0),reinterpret_cast<StepFn>(image+0x233BD0)};
    checked=sweep;
    checked.sources=checkedSources.data();
    bool changed=false;
    const bool ok=edf::RedirectCall(site,image+0x233BD0,reinterpret_cast<void*>(&AdvanceHook),changed);
    if(!ok || !changed) {
        if(changed) {
            unsigned char now[sizeof stock];
            std::memcpy(now,site,sizeof now);
            const bool restored=edf::PatchCode(site,now,stock,sizeof stock);
            // Still before app init. Only release RedirectCall's private thunk once unlinked.
            if(restored) {
                auto* thunk=site+sizeof now+detail::Read<std::int32_t>(now,1);
                VirtualFree(thunk,0,MEM_RELEASE);
            }
            // PatchCode restores the protection it found, which may already be RWX.
            edf::RestoreProtection(site,sizeof stock,page.Protect);
            MEMORY_BASIC_INFORMATION after{};
            const bool protectedAgain=VirtualQuery(site,&after,sizeof after) && after.Protect==page.Protect;
            Log("BULLETSTEP REFUSED: redirect failed after write, advance %s, page protection %s",
                restored ? "restored" : "hook left calling stock",protectedAgain ? "restored" : "NOT restored");
        } else Log("BULLETSTEP REFUSED: cannot redirect advance, type 0 stays stock without culling");
        return false;
    }
    SetBulletStepHooks(&hooks);
    Log("BULLETSTEP installed");
    return true;
}

void ReportBulletStep(unsigned frames) noexcept {
    const auto s=stats;
    stats={};
    if(!s.steps || !Cfg().perfProbe)return;
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    const double wall=1000.0*static_cast<double>(s.wall)/static_cast<double>(frequency.QuadPart)/(frames ? frames : 1u);
    Log("PERF BULLETSTEP %u frames: %u steps, %u segments, %u barriers, %u swept, %u parallel segments, "
        "%u rows, %u worker rows, %.4f wall ms a frame, %u checked, %u mismatched, %u resyncs",
        frames,s.steps,s.segments,s.barriers,s.swept,s.parallel,s.rows,s.workers,wall,s.checks,s.mismatches,s.resyncs);
}
} // namespace crew
