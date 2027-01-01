// One persistent worker advances the entire outdoor domain and its pressure
// zones. The game thread only collects a budgeted set of terrain probes and
// object state. The pressure solve never holds a lock needed by drawing.
#include "streamworld_logic.h"
#include "worker_end.h"
#include "map_wind_runtime.h"
#include "scene.h"
#include "sidecar.h"
#include "heli.h"
#include "netprobe.h"
#include "wind_vents.h"
#include "wind_tiles.h"
#include "wind_completions.h"
#include "world_altitude.h"
#include "config.h"
#include "edf41classes.h"
#include "plugin_log.h"
#include "playarea.h"
#include "streamworld.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <new>
#include <utility>

namespace crew::windflow::runtime {
namespace {
constexpr unsigned kStepMs=175;
using Clock=std::chrono::steady_clock;
struct Work : Input {CompletedSteps::Ticket receipt;};
struct Engine {
    std::mutex lock;
    std::condition_variable ready;
    bool stop=false;
    HANDLE thread=nullptr;
    std::unique_ptr<Work> request;
    std::shared_ptr<const Snapshot> published;
    std::atomic<std::uint64_t> generation{0};
    std::atomic<unsigned> failures{0},retries{0};
    std::atomic<std::uint64_t> unprocessed{0};
    static DWORD WINAPI Run(void* ctx) noexcept {
        auto& self=*static_cast<Engine*>(ctx);
        std::unique_ptr<TileSolver> solver;
        for(;;) {
            std::unique_ptr<Work> job;
            {
                std::unique_lock<std::mutex> guard(self.lock);
                self.ready.wait(guard,[&]{return self.stop || self.request;});
                if(self.stop)return 0;
                job=std::move(self.request);
            }
            if(job->mission!=self.generation.load())continue;
            for(unsigned attempt=0;attempt<2;++attempt) {
                try {
                    if(!solver)solver=std::make_unique<TileSolver>();
                    auto result=solver->Step(*job);
                    if(result && result->mission==self.generation.load()) {
                        if(job->receipt)job->receipt->Finish(*result);
                        std::atomic_store(&self.published,std::move(result));
                    } else if(job->receipt)job->receipt->Failed();
                    break;
                } catch(const std::bad_alloc&) {
                    // Free all transient and sleeping state before
                    // retrying the unchanged, still unpublished batch.
                    solver.reset();
                    if(!attempt){++self.retries;continue;}
                } catch(...) {solver.reset();}
                if(job->receipt)job->receipt->Failed();
                ++self.failures;self.unprocessed+=job->forces.size();
                Log("WIND worker failed serial=%llu unprocessed=%zu",
                    static_cast<unsigned long long>(job->serial),job->forces.size());
                break;
            }
        }
    }
};
Engine* engine=nullptr;
bool stopping=false;
std::uint64_t generation=1,serial=0,lastDispatch=0,lastReport=0;
Area active{};
float activeDatum=0;
bool activeStream=false;
float moved[3]{};
std::shared_ptr<const Snapshot> current;
struct WindowVisits {
    std::uint64_t buildings[8]{};
    std::uint64_t next=0;
    unsigned count=0;
} visits;
SourceBatch batch;
struct Totals {
    std::size_t eligible=0,extra=0,peak=0,missing=0,noReceiver=0,peakBytes=0;
    std::size_t deferred=0,replayed=0,expired=0;
    double source=0,applied=0,limited=0,exchanged=0,exchangeError=0;
    double forwardJ=0,reverseJ=0;
    double debit=0,credit=0,projection=0,lowChange=0,leg=0,highReturn=0,heldPeak=0,clipped=0,recovery=0;
    std::size_t transfers=0;
    RejectedSource rejected;
    void Add(const Diagnostics& d) noexcept {
        eligible+=d.eligible;extra+=d.extraSources;
        deferred=(std::max)(deferred,d.deferred);replayed+=d.replayed;expired+=d.expired;
        missing+=d.uncovered;noReceiver+=d.noReceiver;
        if(!rejected.serial && d.rejected.serial)rejected=d.rejected;
        peak=(std::max)(peak,d.extraBlocks);peakBytes=(std::max)(peakBytes,d.extraStateBytes);
        source+=d.sourceJ;applied+=d.appliedJ;limited+=d.limitedJ;
        exchanged+=d.exchangedJ;exchangeError+=d.exchangeErrorJ;
        forwardJ+=d.forwardJ;reverseJ+=d.reverseJ;
        transfers+=d.transferCount;debit+=d.debitedJ;credit+=d.creditedJ;
        projection+=d.projectionErrorJ;lowChange+=d.lowChangeJ;leg+=d.chargeErrorJ;
        highReturn+=d.returnedJ;heldPeak=(std::max)(heldPeak,d.storedJ);clipped+=d.lowLimitJ;recovery+=d.recoveryErrorJ;
    }
};
Totals totals;
CompletedSteps completions;
unsigned submissions=0,submittedForces=0,joined=0,observed=0,restored=0,retained=0;
double foreground=0,peak=0;
unsigned calls=0;

bool Start() {
    if(stopping)return false;
    if(engine)return true;
    auto state=std::make_unique<Engine>();
    state->generation.store(generation);
    state->thread=CreateThread(nullptr,0,&Engine::Run,state.get(),0,nullptr);
    if(!state->thread)return false;
    SetThreadPriority(state->thread,THREAD_PRIORITY_BELOW_NORMAL);
    engine=state.release();
    return true;
}
void Shutdown() noexcept {
    stopping=true;
    if(!engine)return;
    {std::lock_guard<std::mutex> guard(engine->lock);engine->stop=true;}
    engine->ready.notify_one();
    workerend::WaitOver(engine->thread);
    delete engine;engine=nullptr;
}
TileSurvey tileSurvey;
void Renew() noexcept {
    ++generation;
    if(engine) {
        engine->generation.store(generation);
        std::atomic_store(&engine->published,std::shared_ptr<const Snapshot>{});
    }
    active={};activeDatum=0;activeStream=false;current.reset();lastDispatch=lastReport=0;totals={};
    completions.Clear();
    batch.data.clear();batch.skipped=0;submissions=submittedForces=joined=observed=calls=restored=retained=0;foreground=peak=0;
    windground::Reset();tileSurvey.Reset();
}
Area Bounds(bool& streamed) noexcept {
    // PlayAreaTick has already resolved the streamed terrain footprint, or
    // supplies the actual game bounds until the ray survey is complete.
    PlayArea window{};streamed=false;
    if(StreamWorldPlayArea(&window)==StreamArea::kReady) {
        // Keep the all-map solution in the original room reference. The
        // rolling tiles, not the broadphase, track a moving local origin.
        if(window.hi[0]>window.lo[0] && window.hi[1]>window.lo[1]) {
            streamed=true;
            return {window.lo[0],window.lo[1],window.hi[0]-window.lo[0],window.hi[1]-window.lo[1],0.f,kMaxX,kMaxZ};
        }
    }
    const auto box=MapPlayArea();
    const float x0=std::floor(box.lo[0]-moved[0]),z0=std::floor(box.lo[1]-moved[2]);
    const float x1=std::ceil(box.hi[0]-moved[0]),z1=std::ceil(box.hi[1]-moved[2]);
    if(!std::isfinite(x0+x1+z0+z1) || !(x1-x0>=4 && z1-z0>=4))return {};
    const float ground=box.hasFloor && std::isfinite(box.floor) ? box.floor-moved[1] : 0.f;
    const auto side=[](float span) {return static_cast<unsigned>(std::clamp(std::ceil(span/8.f),2.f,96.f));};
    return {x0,z0,x1-x0,z1-z0,ground,side(x1-x0),side(z1-z0)};
}
void Step(std::uint64_t now,const wind::Vec& wind,float rain,const float* first,const float* second) {
    bool streamed=false;
    const auto area=Bounds(streamed);
    if(!area.Valid() || !Start())return;
    const float datum=WorldDatum()+moved[1];
    // Expanding the same streaming mission does not retire its queued
    // impulses, active/sleeping tiles, verified openings or pressure job.
    // Genuine transitions and a clock reset still invalidate everything.
    if(active.Valid() && (now<lastDispatch || activeStream!=streamed || activeDatum!=datum ||
       (!area.SameDomain(active) && !(streamed && area.Expands(active)))))Renew();
    active=area;activeStream=streamed;activeDatum=datum;
    const auto structures=buildingair::Update(first,second);
    const auto floor=windground::Update(area.minX,area.minZ,area.width,area.depth,area.nx,area.nz,moved);
    if(streamed)
        tileSurvey.Update(first,second,moved,windground::StreamFloor,
                          !lastDispatch || now-lastDispatch>=kStepMs);
    else tileSurvey.Reset();
    auto fresh=std::atomic_load(&engine->published);
    if(fresh && fresh->mission==generation && (!current || current->grid->serial!=fresh->grid->serial)) {
        current=std::move(fresh);
        ++observed;
        completions.Observe(*current,[](const CompletedSteps::Record& step) {
            const auto& d=step.stats;
            restored+=d.tileRestored;retained+=d.tileRetained;
            totals.Add(d);++joined;
            if(d.grewFromWidth>0 && Cfg().debug) {
                const auto& g=step.bounds;
                Log("WIND expanded serial=%llu previous=(%.1f,%.1f) bounds=(%.1f,%.1f,%.1f,%.1f) "
                    "active=%u surveyed=%u asleep=%u restored=%u retained=%u eligible=%zu "
                    "carry_in_J=%.8f carry_out_J=%.8f carry_limited_J=%.8f carry_absolute_J=%.8f generation=%llu",
                    static_cast<unsigned long long>(step.serial),d.grewFromWidth,d.grewFromDepth,g.minX,g.minZ,g.width,g.depth,
                    d.tileActive,d.tileSurveyed,d.tileAsleep,d.tileRestored,d.tileRetained,d.eligible,
                    d.carryInJ,d.carryOutJ,d.carryLimitedJ,d.carryAbsoluteJ,static_cast<unsigned long long>(step.mission));
            }
        });
    }
#ifdef EDF6VehicleCrew_EXPORTS
    // Simulate one missed solver dispatch, never pause gameplay or the
    // machine clock. Wait until an actual connected volume is measured.
    static const bool hitchTest=[] {
        wchar_t option[2]{};
        return GetEnvironmentVariableW(L"EDF6_WIND_HITCH",option,2)==1 && option[0]==L'1' &&
               GetModuleHandleW(L"EDF6Autopilot.dll");
    }();
    static std::uint64_t heldMission=0,resumedSerial=0;
    if(hitchTest && Cfg().debug && ConfirmedOfflineSession() && current && lastDispatch &&
       current->stats.rampMass>0 && current->stats.deckZones>=2 && heldMission!=generation) {
        if(now-lastDispatch<1200)return;
        heldMission=generation;resumedSerial=serial+1;
        Log("WIND delayed serial=%llu elapsed_ms=%llu",static_cast<unsigned long long>(resumedSerial),
            static_cast<unsigned long long>(now-lastDispatch));
    }
    if(hitchTest && current && resumedSerial && current->grid->serial==resumedSerial) {
        const auto& result=current->stats;
        Log("WIND resumed serial=%llu zones=%u links=%u mass=%.9f imbalance=%.9f",
            static_cast<unsigned long long>(resumedSerial),result.deckZones,result.rampLinks,result.rampMass,result.maxImbalance);
        resumedSerial=0;
    }
#endif
    if(lastDispatch && now-lastDispatch<kStepMs)return;
    if(!first && !PlayAreaMeasured() && !structures)return;
    // Never queue a backlog. If a worker is still starting the previous
    // step, retain the accumulated forces and retry on the next game tick.
    std::unique_lock<std::mutex> guard(engine->lock,std::try_to_lock);
    if(!guard.owns_lock() || engine->request || engine->stop)return;
    auto frame=std::make_unique<Work>();
    frame->mission=generation;frame->serial=++serial;frame->bounds=area;
    frame->dt=lastDispatch ? float(now-lastDispatch)*.001f : kStepMs*.001f;
    frame->seconds=double(now)*.001;frame->rain=rain;
    frame->datum=datum;frame->streamed=streamed;
    frame->inflow={wind.x,wind.y,wind.z,0};
    frame->ground=floor;frame->buildings=structures;frame->forces=batch.data;
#ifdef EDF6VehicleCrew_EXPORTS
    // Optional offline stimulus. Use the same 3x3 streamed eye lattice as
    // TileSurvey, with room coordinates even after a floating-origin shift.
    // Only the input is controlled: ground, scheduling, admission, limits,
    // exchange and receipts remain those of the running mission.
    static const bool seamTest=[] {
        wchar_t value[2]{};
        return GetEnvironmentVariableW(L"EDF6_WIND_SEAM",value,2)==1 && value[0]==L'1' &&
               GetModuleHandleW(L"EDF6Autopilot.dll");
    }();
    if(seamTest && streamed && first && !second && Cfg().debug && ConfirmedOfflineSession() && frame->serial%4==0) {
        const auto key=streamworld::BlockOf(double(first[0])-moved[0],double(first[2])-moved[2]);
        const double x=streamworld::BlockOriginX(key)+2.*streamworld::kBlock;
        const double z=streamworld::BlockOriginZ(key)+544.;
        windground::Cell point{};
        if(windground::StreamFloor(x,z,point)==windground::Result::found && point.known) {
            const float drive=(frame->serial/40)%2 ? -24.f : 24.f;
            frame->forces.push_back({{float(x),point.y+6.f,float(z)},64.f,{drive,0,0,1.5f},0});
            Log("WIND fixture serial=%llu x=%.1f z=%.1f drive=%.1f",static_cast<unsigned long long>(frame->serial),x,z,drive);
        }
    }
#endif
    tileSurvey.Prepare(*frame);
    if(Cfg().debug)frame->receipt=completions.Begin(generation,frame->serial);
    submittedForces+=static_cast<unsigned>(frame->forces.size());
    batch.data.clear();++submissions;
    engine->request=std::move(frame);lastDispatch=now;
    guard.unlock();engine->ready.notify_one();
}
void Report(std::uint64_t now,const float* eye) noexcept {
    if(!current || !engine || (lastReport && now-lastReport<5000))return;
    lastReport=now;
    const auto& d=current->stats;
    const auto& grid=*current->grid;
    Log("WIND map serial=%llu grid=%ux%ux%u bounds=(%.0f,%.0f,%.0f,%.0f) terrain=%u/%u obstacles=%u houses=%u "
        "open=%u/%u flowing=%u jet=%.3f imbalance=%.6f speed=%.2f heated=%u dT=%.2f divergence=%.7f/%.7f "
        "steps=%u/%u impulses=%u lost=%u failures=%u work_ms=%.3f collect_us=%.2f peak_us=%.2f intake_m3=%.3f out_m3=%.3f rooms=%u internal=%u transferred_kg=%.4f datum=%.3f pressure_rows=%u coeff_kib=%.2f "
        "spatial_rooms=%zu spatial_faces=%zu irregular_rooms=%zu clear_pairs=%zu/%zu through_pairs=%zu through_kg_s=%.6f bounded_rooms=%zu "
        "sealed_halls=%zu sealed_panes=%zu sealed_m3=%.2f deck_zones=%u ramp_links=%u ramp_m2=%.6f ramp_kg=%.8f",
        static_cast<unsigned long long>(grid.serial),grid.nx,kLevels,grid.nz,grid.minX,grid.minZ,grid.dx*grid.nx,grid.dz*grid.nz,
        d.known,grid.nx*grid.nz,d.obstructed,d.buildings,d.open,d.apertures,d.flowing,d.maxWindowSpeed,d.maxImbalance,d.peakSpeed,
        d.hot,d.maxHeat,d.divergenceBefore,d.divergenceAfter,joined,submissions,submittedForces,batch.skipped,engine->failures.load(),
        d.costMs,foreground/(std::max)(calls,1u),peak,d.intake,d.outflow,d.pressureRooms,d.indoorLinks,d.interRoomMass,grid.datum,
        d.varyingRows,double(d.coefficientBytes)/1024.,d.spatialRooms,d.spatialFaces,d.irregularRooms,d.clearPairs,d.alignedPairs,
        d.throughPairs,d.throughMassRate,current->roomAir.size(),d.sealedHalls,d.sealedPanes,d.sealedVolume,
        d.deckZones,d.rampLinks,d.rampArea,d.rampMass);
    for(const auto& r:current->ramps) {
        // This is a field query on the published centreline, not a
        // player reading or a second simulated airflow volume.
        const auto v=current->At(r.x,.5f*(r.lowRoof+r.highRoof-r.height),r.z).flow;
        Log("WIND ramp serial=%llu building=%llu part=%u x=%.5f z=%.5f low=%.5f low_roof=%.5f "
            "high=%.5f high_roof=%.5f low_open=%zu high_open=%zu area=%.8f up_kg=%.10f down_kg=%.10f "
            "width=%.7f height=%.7f run=%.7f ux=%.8f uz=%.8f rising=%.0f "
            "v0=%.9f v1=%.9f t0=%.7f t1=%.7f vx=%.9f vy=%.9f vz=%.9f excess=%.7f",
            static_cast<unsigned long long>(grid.serial),static_cast<unsigned long long>(r.building),r.part,
            r.x,r.z,r.low,r.lowRoof,r.high,r.highRoof,r.lowOpen,r.highOpen,r.area,r.up,r.down,
            r.width,r.height,r.run,r.ux,r.uz,r.ascending,r.speed[0],r.speed[1],r.heat[0],r.heat[1],
            v.x,v.y,v.z,v.heat);
    }
    if(d.sealedHalls && current->chambers && d.sealedHalls<=current->chambers->size()) {
        const auto& room=(*current->chambers)[current->chambers->size()-d.sealedHalls];
        const float u=.5f*(room.x0+room.x1),v=.5f*(room.z0+room.z1),y=.5f*(room.bottom+room.top);
        const float x=room.ax*u-room.az*v,z=room.az*u+room.ax*v;
        const auto inside=current->At(x,y,z);const auto outside=current->At(x,y,z,false);
        Log("WIND sealed center=(%.3f,%.3f,%.3f) isolated=%u room=(%.4f,%.4f,%.4f) ambient=(%.4f,%.4f,%.4f) dT=%.4f",
            x,y,z,inside.isolated ? 1u : 0u,inside.flow.x,inside.flow.y,inside.flow.z,
            outside.flow.x,outside.flow.y,outside.flow.z,inside.flow.heat);
    }
    if(d.tileRegions)Log("WIND tiles regions=%u active=%u surveyed=%u asleep=%u restored=%u retained=%u work_ms=%.3f",
        d.tileRegions,d.tileActive,d.tileSurveyed,d.tileAsleep,restored,retained,d.tileMs);
    if(d.tileRegions || totals.eligible)Log("WIND sources serial=%llu steps=%u eligible=%zu overflow=%zu peak_blocks=%zu "
        "uncovered=%zu no_receiver=%zu source_J=%.6f applied_J=%.6f limited_J=%.6f roundoff_J=%.6f "
        "peak_state_bytes=%zu retries=%u unprocessed=%llu seam_J=%.9f seam_error_J=%.9f "
        "deferred_peak=%zu replayed=%zu expired=%zu continuity=1 streamed=%u generation=%llu "
        "seam_precision=2 seam_pairs=%zu seam_debit_J=%.9f seam_credit_J=%.9f seam_leg_J=%.9f "
        "seam_float_error_J=%.9f seam_low_change_J=%.9f seam_return_J=%.9f seam_peak_J=%.9f seam_clipped_J=%.9f seam_recovery_error_J=%.9f "
        "seam_forward_J=%.9f seam_reverse_J=%.9f observed=%u receipt_fallback=%zu",
        static_cast<unsigned long long>(grid.serial),joined,totals.eligible,totals.extra,totals.peak,totals.missing,
        totals.noReceiver,totals.source,totals.applied,totals.limited,totals.source-totals.applied-totals.limited,
        totals.peakBytes,engine->retries.load(),static_cast<unsigned long long>(engine->unprocessed.load()),
        totals.exchanged,totals.exchangeError,totals.deferred,totals.replayed,totals.expired,activeStream ? 1u : 0u,
        static_cast<unsigned long long>(current->mission),totals.transfers,totals.debit,totals.credit,totals.leg,
        totals.projection,totals.lowChange,totals.highReturn,totals.heldPeak,totals.clipped,totals.recovery,totals.forwardJ,totals.reverseJ,observed,completions.MissingStorage());
    if(const auto& r=totals.rejected;r.serial) {
        const auto& pulse=r.pulse;
        Log("WIND receiver serial=%llu rejected=%zu overflow=%u point=(%.5f,%.5f,%.5f) radius=%.5f "
            "delta_K=%.6f expansion=%.6f known=%u/%u floor=(%.5f,%.5f) below=%u above=%u vacuum=%u no_open_volume=%u",
            static_cast<unsigned long long>(r.serial),totals.noReceiver,r.overflow ? 1u:0u,
            pulse.point[0],pulse.point[1],pulse.point[2],pulse.radius,pulse.impulse.heat,pulse.expansion,
            r.known,r.columns,r.minimum,r.maximum,r.below,r.above,r.vacuum,r.noOpenVolume);
    }
    totals={};
    if(!current->vents.empty()) {
        const auto& release=*std::max_element(current->vents.begin(),current->vents.end(),[](const Released& a,const Released& b) {
            return std::fabs(a.jet.speed)<std::fabs(b.jet.speed);
        });
        const auto& j=release.jet;
        const float dist=eye ? std::sqrt(std::pow(j.center[0]+moved[0]-eye[0],2.f)+std::pow(j.center[1]+moved[1]-eye[1],2.f)+
                                        std::pow(j.center[2]+moved[2]-eye[2],2.f)) : -1.f;
        Log("WIND opening building=%llu part=%u center=(%.2f,%.2f,%.2f) normal=(%.3f,%.3f) span=%.2fx%.2f speed=%.3f reach=%.2f eye_m=%.0f",
            static_cast<unsigned long long>(release.building),release.part,j.center[0],j.center[1],j.center[2],j.normal[0],j.normal[2],
            2.f*j.halfWidth,2.f*j.halfHeight,j.speed,j.reach,dist);
    }
    calls=joined=observed=submissions=submittedForces=batch.skipped=restored=retained=0;foreground=peak=0.;
}
} // namespace

void Install() noexcept {edf41c::AtGameShutdown(&Shutdown);}
void Reset() noexcept {visits={};Renew();for(auto& v:moved)v=0.f;}
void MoveOrigin(const float* delta) noexcept {
    for(unsigned k=0;k<3;++k)moved[k]+=delta[k];
}
void Tick(std::uint64_t now,const wind::Vec& inflow,float rain,const float* eye0,const float* eye1) noexcept {
    if(stopping)return;
    const auto begin=Clock::now();
    try {
        if(!Cfg().enabled) {if(active.Valid())Renew();return;}
        Step(now,inflow,rain,eye0,eye1);
        if(Cfg().debug) {
            const auto us=std::chrono::duration<double,std::micro>(Clock::now()-begin).count();
            foreground+=us;peak=(std::max)(peak,us);++calls;Report(now,eye0);
        }
    } catch(...) {if(engine)++engine->failures;}
}
void Inject(const float* at,float radius,const float* dir,float push,float kelvin,float pulse) noexcept {
    if(!stopping)batch.Add(at,moved,radius,dir,push,kelvin,pulse);
}
Sample At(const float* pos,wind::Vec fallback,bool windows) noexcept {
    if(!current || !pos)return {{fallback.x,fallback.y,fallback.z,0},0};
    return current->At(pos[0]-moved[0],pos[1]-moved[1],pos[2]-moved[2],windows);
}
bool HasSealedHalls() noexcept {
    return current && current->stats.sealedHalls!=0;
}
bool BlockedByHall(const float* listener,const float* source) noexcept {
    if(!listener || !source)return true;
    if(!HasSealedHalls())return false;
    float a[3],b[3];
    for(unsigned k=0;k<3;++k){a[k]=listener[k]-moved[k];b[k]=source[k]-moved[k];}
    return current->BlockedByHall(a,b);
}
bool SharesAir(const float* listener,const float* cell) noexcept {
    if(!listener || !cell)return false;
    if(!current || (!current->chambers && !current->through && !current->rampIndex))return true;
    float a[3],b[3];
    for(unsigned k=0;k<3;++k){a[k]=listener[k]-moved[k];b[k]=cell[k]-moved[k];}
    return current->SharesAir(a,b);
}
WindowMode WindowProbeMode() noexcept {
    static const auto requested=[]() {
        wchar_t value[2]{};
        if(GetEnvironmentVariableW(L"EDF6_WIND_WINDOW_PROBE",value,2)!=1)return WindowMode::off;
        return value[0]==L'1' ? WindowMode::secondary : (value[0]==L'2' || value[0]==L'3' || value[0]==L'4') ? WindowMode::player : WindowMode::off;
    }();
    if(requested==WindowMode::off || !Cfg().debug || !Cfg().gpuFxProbe ||
       !GetModuleHandleW(L"EDF6Autopilot.dll") || !ConfirmedOfflineSession())return WindowMode::off;
    return requested;
}
// Explicit offline autopilot fixture only. One visit or a bounded multi-building tour.
// The next frame must rebuild the ordinary listener field at that position.
// Never use the target jet as input to the measured field or the readback.
bool VisitWindow() noexcept {
    wchar_t option[2]{};
    if(GetEnvironmentVariableW(L"EDF6_WIND_WINDOW_PROBE",option,2)!=1 || (option[0]!=L'3' && option[0]!=L'4') ||
       WindowProbeMode()!=WindowMode::player || !current || !current->through || !MapRayReady())return false;
    auto* human=PlayerHuman();
    if(!human || !HumanOnFoot(human))return false;
    const auto& vents=current->vents;
    const auto visitSerial=current->grid->serial;
    if(vents.empty() || visits.count>=(option[0]==L'4' ? 8u : 1u) || visitSerial<visits.next)return false;
    unsigned tested=0,floors=0;
    for(std::size_t i=0;i<vents.size();++i) {
        const auto& v=vents[(visitSerial*47+i)%vents.size()];
        const auto& j=v.jet;
        if(v.internal || !v.building || !(std::abs(j.speed)>.005f))continue;
        if(std::find(visits.buildings,visits.buildings+visits.count,v.building)!=visits.buildings+visits.count)continue;
        Value flow{};
        if(!ThroughVelocity(*current,j.center[0]-.1f*j.normal[0],j.center[1],j.center[2]-.1f*j.normal[2],flow))continue;
        if(tested==16)break;
        ++tested;
        const float offset=(visitSerial%2 ? 1.f : -1.f)*(1.5f+float(visitSerial%3));
        const float x=j.center[0]+moved[0]+offset*j.normal[0],y=j.center[1]+moved[1],z=j.center[2]+moved[2]+offset*j.normal[2];
        const float from[3]={x,y+1.f,z},to[3]={x,y-7.f,z};
        float foot[3]{},normal[3]{};
        if(MapFixedRayNormal(from,to,foot,normal)<0 || normal[1]<.85f || foot[1]>y-.55f)continue;
        ++floors;foot[1]+=.12f;
        const float head[3]={x,foot[1]+2.2f,z};
        float hit[3]{};
        if(MapFixedRay(foot,head,hit)>=0)continue;
        if(!WarpHuman(human,foot)){Log("WIND offline visit refused warp");return false;}
        visits.buildings[visits.count++]=v.building;
        visits.next=visitSerial+45;
        Log("WIND offline visit serial=%llu player=(%.3f,%.3f,%.3f) window=(%.3f,%.3f,%.3f)",
            static_cast<unsigned long long>(current->grid->serial),x,foot[1],z,
            j.center[0]+moved[0],y,j.center[2]+moved[2]);
        return true;
    }
    if(visitSerial%20==0)Log("WIND offline visit search tested=%u floors=%u",tested,floors);
    return false;
}
std::shared_ptr<WindowProbe> ObserveWindow(const WindowProbe* prior,const Jet* playerJet) {
    if(!current || !current->grid || current->vents.empty())return {};
    const Released* best=nullptr;
    float score=0;
    bool paired=false;
    for(const auto& v:current->vents) {
        const auto& j=v.jet;
        if(v.internal || !(std::abs(j.speed)>(playerJet ? .0001f : .005f)))continue;
        const auto* p=j.center;
        // Recover identity from the exact published jet. Never substitute
        // a remote or merely similar window for the player's selection.
        if(playerJet && (p[0]+moved[0]!=playerJet->center[0] || p[1]+moved[1]!=playerJet->center[1] ||
           p[2]+moved[2]!=playerJet->center[2] || j.normal[0]!=playerJet->normal[0] ||
           j.normal[2]!=playerJet->normal[2] || j.halfWidth!=playerJet->halfWidth ||
           j.halfHeight!=playerJet->halfHeight || j.speed!=playerJet->speed ||
           j.reach!=playerJet->reach || j.heat!=playerJet->heat))continue;
        Value flow{};
        const bool route=current->through && ThroughVelocity(*current,p[0]-.1f*j.normal[0],
                                                            p[1],p[2]-.1f*j.normal[2],flow);
        const bool same=prior && v.building==prior->building && v.part==prior->part &&
             std::abs(p[0]+moved[0]-prior->target.center[0])<.01f &&
             std::abs(p[1]+moved[1]-prior->target.center[1])<.01f &&
             std::abs(p[2]+moved[2]-prior->target.center[2])<.01f;
        const float area=(std::min)(1.f,2.f*j.halfWidth)*(std::min)(1.f,2.f*j.halfHeight);
        const float quality=(route ? 128.f : 0.f)+(same ? 64.f : 0.f)+area*std::abs(j.speed);
        if(quality>score){best=&v;score=quality;paired=route;}
    }
    if(!best)return {};
    auto out=std::make_shared<WindowProbe>();
    out->serial=current->grid->serial;out->building=best->building;out->part=best->part;
    out->target=best->jet;out->paired=paired;
    for(int k=0;k<3;++k)out->target.center[k]+=moved[k];
    if(playerJet){out->player=true;return out;}
    current->Nearby(out->target.center,moved,out->local);
    return out->local.jets.empty() ? nullptr : out;
}
void View(const float* eye,unsigned slot,Environment& env) noexcept {
    if(slot>=2)return;
    if(slot==0) {
        env.grid=current ? current->grid : nullptr;
        if(current)env.detail=current->detail;else env.detail={};
        std::copy_n(moved,3,env.moved);
    }
    auto& openings=env.windows[slot];openings.jets.clear();
    if(current && eye)current->Nearby(eye,moved,openings);
}
} // namespace crew::windflow::runtime
