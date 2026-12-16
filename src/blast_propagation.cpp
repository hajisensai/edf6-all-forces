// The blast wave over the real ground, at run time (blast_propagation.h; the model blast_propagation_logic.h).
//
// A trace goes through four stages, the first three on the game thread within Step's time each frame, the last on the
// worker:
//  1. sight: each point's straight line from the burst (heli.h MapFixedRay: the fixed world, past the moving bodies, as
//     phase 1's cover test); a bullet's charge also probes the ground under each point (its normal, its material).
//  2. rays: the burst's K rays, one cast per straight piece (MapFixedRayNormal: the hit's point and normal), each hit's
//     material from terrain_destruct (TerrainSurfaceAt: the DESTRUCT hardness records as plume_material.h surfaces; a
//     steep face is a wall or a cliff and needs no lookup). Shared by the bursts at the same place in the next 2 s.
//  3. grid: when a point's straight line is blocked, the voxel columns of the box round the burst and the blocked
//     points: one cast down for the floor (MapGroundRay: a cave's roof seen from above is no floor), and, when the burst
//     itself is under something (a roof, a cave), one cast up for the ceiling. Shared like the rays when it covers.
//  4. solve (worker): the diffraction field, then the waves at every point.
#include "blast_propagation.h"
#include "heli.h"
#include "plugin_log.h"
#include "scene.h"
#include "terrain_destruct.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <new>
#include <unordered_map>
#include <vector>

namespace crew {
namespace blastprop {
using namespace blast;
using namespace blast::prop;

namespace {
// The game thread's time for casts per frame (s), and the casts made whatever the clock says.
constexpr double kStepSeconds=0.002;
constexpr int kLeastCastsPerStep=24;
// The straight-line test as phase 1's (m): both ends lifted off the ground, stopping short of the target's own body.
// The rays and the grid's source leave from the lifted centre too (a burst on the ground sits on the face it hit).
constexpr float kLift=0.5f,kShort=1.0f;
// A bullet's foot probe: from over the point down to under it (m).
constexpr float kFootOver=1.0f,kFootUnder=4.0f;
// The grid's ceiling probe starts this far over a column's floor (m).
constexpr float kOverFloor=0.3f;
// Sharing: a burst within this distance (m), of a stock radius within this part, this soon after (ms).
constexpr double kShareDistance=1.0,kShareRadius=0.1;
constexpr ULONGLONG kShareMs=2000;
// The traces kept for the sound's questions.
constexpr ULONGLONG kRecentMs=10000;
constexpr std::size_t kMostRecent=32;
constexpr ULONGLONG kListenerMs=1000;
constexpr double kListenerGridReach=120.0;
// The materials of the ground, cached per 2 m.
constexpr float kMaterialCell=2.0f;

struct Receiver {
    float p[3]{};
    bool clear=true,listener=false,foot=false;
    float ground[3]{},normal[3]{};
    int surface=plume::kSoil;
};
struct RaySet {
    TraceSpec spec;
    float centre[3]{};
    std::vector<RayState> rays;
    std::vector<Segment> segs;
    int cursor=0;
    bool done=false;
    ULONGLONG made=0;
    std::unordered_map<std::uint64_t,int> materials;
};
struct GridSet {
    Grid grid;
    float centre[3]{};
    int column=-1;   // -1: the burst's own ceiling probe first
    bool covered=false,probed=false;
    ULONGLONG made=0;
};
enum class Stage : std::uint8_t { sight,rays,grid,solving };
}  // namespace

struct Trace {
    float centre[3]{},lifted[3]{};
    double radius=0.0;
    int rays=0;
    ULONGLONG made=0;
    std::vector<Receiver> rx;
    std::size_t next=0;
    std::shared_ptr<RaySet> raySet;
    std::shared_ptr<GridSet> gridSet;
    Stage stage=Stage::sight;
    std::vector<Arrivals> out;   // the worker's, before `ready`
    std::atomic<bool> ready{false};
};

namespace {
SRWLOCK stateLock=SRWLOCK_INIT;
std::vector<TraceRef> pending;    // under stateLock: the traces in stages 1-3, in order
std::deque<TraceRef> recent;      // under stateLock: the sound's
float listener[3]{};              // under stateLock
ULONGLONG listenerAt=0;           // under stateLock
// The game thread's alone (Step, Reset).
std::vector<std::shared_ptr<RaySet>> raySets;
std::vector<std::shared_ptr<GridSet>> gridSets;

SRWLOCK jobLock=SRWLOCK_INIT;
std::deque<TraceRef> jobs;        // under jobLock
HANDLE wake=nullptr;
std::atomic<int> worker{0};       // 0 not started, 1 running, -1 failed to start (the solve then runs on the game thread)

double Dist(const float* a,const float* b) noexcept {
    const double x=a[0]-b[0],y=a[1]-b[1],z=a[2]-b[2];
    return std::sqrt(x*x+y*y+z*z);
}

// The frame's casting time.
struct Budget {
    LARGE_INTEGER start{},freq{};
    int casts=0;
    Budget() noexcept { QueryPerformanceFrequency(&freq);QueryPerformanceCounter(&start); }
    bool Spent() const noexcept {
        if(casts<kLeastCastsPerStep)return false;
        LARGE_INTEGER now;QueryPerformanceCounter(&now);
        return static_cast<double>(now.QuadPart-start.QuadPart)/static_cast<double>(freq.QuadPart)>=kStepSeconds;
    }
};

// The material of a gentle face at p (a steep one is a wall or a cliff: ReflectedShare takes it as rigid).
int Material(std::unordered_map<std::uint64_t,int>* cache,const float* p,const float* n,Budget* b) {
    if(std::fabs(n[1])<kSteepUp)return plume::kConcrete;
    const auto q=[](float v) noexcept { return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(v/kMaterialCell))&0x1FFFFF); };
    const std::uint64_t key=q(p[0])|(q(p[1])<<21)|(q(p[2])<<42);
    if(cache) {
        const auto it=cache->find(key);
        if(it!=cache->end())return it->second;
    }
    const int s=TerrainSurfaceAt(p[0],p[2],p[1]);
    if(b)++b->casts;
    if(cache)(*cache)[key]=s;
    return s;
}

// The straight line from the lifted burst to the point (lifted, stopping short of it): clear or not.
bool Clear(const Trace& t,const float* p,bool rays) noexcept {
    if(!rays)return true;
    const double len=Dist(t.centre,p);
    if(!(len>kShort+0.5f))return true;
    const float d[3]={static_cast<float>((p[0]-t.centre[0])/len),static_cast<float>((p[1]-t.centre[1])/len),
                      static_cast<float>((p[2]-t.centre[2])/len)};
    const float b[3]={p[0]-d[0]*kShort,p[1]+kLift-d[1]*kShort,p[2]-d[2]*kShort};
    float hit[3];
    return MapFixedRay(t.lifted,b,hit)<0.0f;
}
// A bullet's charge: the ground under the point.
void Foot(Receiver& r,bool rays,Budget* b) {
    r.foot=false;
    if(!rays)return;
    const float a[3]={r.p[0],r.p[1]+kFootOver,r.p[2]},z[3]={r.p[0],r.p[1]-kFootUnder,r.p[2]};
    if(b)++b->casts;
    if(MapFixedRayNormal(a,z,r.ground,r.normal)<0.0f)return;
    r.surface=Material(nullptr,r.ground,r.normal,b);
    r.foot=true;
}

// What reaches a receiver (any thread: data only).
Arrivals Compute(const Trace& t,const Receiver& r) {
    std::vector<Contribution> c;
    if(r.clear)c.push_back(Direct(t.centre,r.p));
    if(t.raySet) {
        Reflections(t.raySet->segs.data(),t.raySet->segs.size(),t.raySet->spec.rays,r.p,c);
    } else if(r.foot) {
        Contribution f;
        if(FootReflection(t.centre,r.p,r.ground,r.normal,r.surface,&f))c.push_back(f);
    }
    if(!r.clear && t.gridSet && t.gridSet->grid.reached) {
        Bent b;
        if(Diffracted(t.gridSet->grid,r.p,t.radius,&b))c.push_back(FromBent(b,t.radius));
    }
    return Combine(std::move(c),t.radius,Dist(t.centre,r.p));
}

// The worker's part of a trace.
void Solve(Trace& t) noexcept {
    try {
        if(t.gridSet && !t.gridSet->grid.solved)prop::Solve(t.gridSet->grid,t.lifted);
        std::vector<Arrivals> out;
        out.reserve(t.rx.size());
        for(const Receiver& r:t.rx)out.push_back(Compute(t,r));
        t.out=std::move(out);
    } catch(...) {
        t.out.clear();   // no memory: SampleAt works each point out on the game thread instead
    }
    t.ready.store(true,std::memory_order_release);
}

DWORD WINAPI Worker(void*) {
    for(;;) {
        WaitForSingleObject(wake,INFINITE);
        for(;;) {
            TraceRef t;
            AcquireSRWLockExclusive(&jobLock);
            if(!jobs.empty()){t=std::move(jobs.front());jobs.pop_front();}
            ReleaseSRWLockExclusive(&jobLock);
            if(!t)break;
            Solve(*t);
        }
    }
}

void Submit(const TraceRef& t) noexcept {
    t->stage=Stage::solving;
    if(worker.load(std::memory_order_acquire)==0) {
        wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        const HANDLE h=wake ? CreateThread(nullptr,0,&Worker,nullptr,0,nullptr) : nullptr;
        if(h) {
            SetThreadPriority(h,THREAD_PRIORITY_BELOW_NORMAL);
            CloseHandle(h);
            worker.store(1,std::memory_order_release);
        } else {
            Log("BLASTPROP the worker thread could not start (%lu): the waves are worked out on the game thread",GetLastError());
            worker.store(-1,std::memory_order_release);
        }
    }
    if(worker.load(std::memory_order_acquire)<0){Solve(*t);return;}
    try {
        AcquireSRWLockExclusive(&jobLock);
        jobs.push_back(t);
        ReleaseSRWLockExclusive(&jobLock);
    } catch(...) {
        ReleaseSRWLockExclusive(&jobLock);
        Solve(*t);
        return;
    }
    SetEvent(wake);
}

std::shared_ptr<RaySet> RaysFor(const Trace& t,ULONGLONG now) {
    for(const auto& s:raySets)
        if(s->spec.rays==t.rays && now-s->made<=kShareMs && Dist(s->centre,t.centre)<=kShareDistance &&
           std::fabs(s->spec.radius/t.radius-1.0)<=kShareRadius)return s;
    raySets.erase(std::remove_if(raySets.begin(),raySets.end(),[now](const std::shared_ptr<RaySet>& s){ return now-s->made>kShareMs; }),
                  raySets.end());
    auto s=std::make_shared<RaySet>();
    s->spec=SpecFor(t.lifted,t.radius);
    std::memcpy(s->centre,t.centre,12);
    s->made=now;
    s->rays.reserve(static_cast<std::size_t>(s->spec.rays));
    for(int i=0;i<s->spec.rays;++i)s->rays.push_back(StartRay(s->spec,i));
    s->segs.reserve(static_cast<std::size_t>(s->spec.rays)*2);
    raySets.push_back(s);
    return s;
}

// The points that need the diffraction grid: the blocked ones (the listener only near enough).
std::vector<const float*> Blocked(const Trace& t) {
    std::vector<const float*> pts;
    for(const Receiver& r:t.rx)
        if(!r.clear && (!r.listener || Dist(t.centre,r.p)<=kListenerGridReach))pts.push_back(r.p);
    return pts;
}
std::shared_ptr<GridSet> GridFor(const Trace& t,const std::vector<const float*>& pts,ULONGLONG now) {
    for(const auto& s:gridSets) {
        if(now-s->made>kShareMs || Dist(s->centre,t.centre)>kShareDistance)continue;
        bool all=true;
        for(const float* p:pts)if(!s->grid.Covers(p)){all=false;break;}
        if(all)return s;
    }
    gridSets.erase(std::remove_if(gridSets.begin(),gridSets.end(),[now](const std::shared_ptr<GridSet>& s){ return now-s->made>kShareMs; }),
                   gridSets.end());
    auto s=std::make_shared<GridSet>();
    s->grid=prop::GridFor(t.lifted,pts.data(),pts.size());
    std::memcpy(s->centre,t.centre,12);
    s->made=now;
    gridSets.push_back(s);
    return s;
}

// One trace's game-thread stages, as far as the frame's time goes. True: handed to the worker.
bool Advance(const TraceRef& tp,Budget& b,bool rays,ULONGLONG now) {
    Trace& t=*tp;
    if(t.stage==Stage::sight) {
        while(t.next<t.rx.size()) {
            if(b.Spent())return false;
            Receiver& r=t.rx[t.next++];
            r.clear=Clear(t,r.p,rays);
            ++b.casts;
            if(!t.rays)Foot(r,rays,&b);
        }
        if(!t.rays){Submit(tp);return true;}
        t.raySet=RaysFor(t,now);
        t.stage=Stage::rays;
    }
    if(t.stage==Stage::rays) {
        RaySet& s=*t.raySet;
        const auto cast=[&](const float* a,const float* z,SurfaceHit* hit) {
            ++b.casts;
            if(!rays)return false;
            if(MapFixedRayNormal(a,z,hit->point,hit->normal)<0.0f)return false;
            hit->surface=Material(&s.materials,hit->point,hit->normal,&b);
            return true;
        };
        while(!s.done) {
            if(b.Spent())return false;
            if(s.cursor>=static_cast<int>(s.rays.size())){s.done=true;break;}
            if(!StepRay(s.rays[static_cast<std::size_t>(s.cursor)],s.spec,cast,s.segs))++s.cursor;
        }
        const std::vector<const float*> pts=Blocked(t);
        if(pts.empty()){Submit(tp);return true;}
        t.gridSet=GridFor(t,pts,now);
        t.stage=Stage::grid;
    }
    if(t.stage==Stage::grid) {
        GridSet& s=*t.gridSet;
        Grid& g=s.grid;
        const float top=static_cast<float>(GridTop(g)),bottom=static_cast<float>(GridBottom(g));
        while(!s.probed) {
            if(b.Spent())return false;
            float hit[3];
            if(s.column<0) {   // the burst under a roof or in a cave: the columns' ceilings are probed too
                const float up[3]={t.lifted[0],top,t.lifted[2]};
                ++b.casts;
                s.covered=rays && top>t.lifted[1] && MapFixedRay(t.lifted,up,hit)>=0.0f;
                s.column=0;
                continue;
            }
            if(s.column>=g.Columns()){s.probed=true;break;}
            const int c=s.column++;
            double x,z;ColumnAt(g,c,&x,&z);
            const float a[3]={static_cast<float>(x),top,static_cast<float>(z)},d[3]={static_cast<float>(x),bottom,static_cast<float>(z)};
            ++b.casts;
            if(rays && MapGroundRay(a,d,hit)>=0.0f)g.floor[static_cast<std::size_t>(c)]=hit[1];
            if(s.covered && rays) {
                const float from=(std::max)(bottom,g.floor[static_cast<std::size_t>(c)]+kOverFloor);
                const float f[3]={static_cast<float>(x),from,static_cast<float>(z)};
                ++b.casts;
                if(from<top && MapFixedRay(f,a,hit)>=0.0f)g.ceiling[static_cast<std::size_t>(c)]=hit[1];
            }
        }
        Submit(tp);
        return true;
    }
    return t.stage==Stage::solving;
}

TraceRef Latest(const float* centre,ULONGLONG now) {
    TraceRef best;
    AcquireSRWLockShared(&stateLock);
    for(auto it=recent.rbegin();it!=recent.rend();++it) {
        const Trace& t=**it;
        if(now-t.made>kRecentMs)break;
        if(Dist(t.centre,centre)<=1.0 && t.ready.load(std::memory_order_acquire)){best=*it;break;}
    }
    ReleaseSRWLockShared(&stateLock);
    return best;
}

// A point the trace was not begun with (or its worker result lost): its sight and its waves, here.
Arrivals OnDemand(const Trace& t,const float* p,bool* clear) {
    Receiver r;
    std::memcpy(r.p,p,12);
    const bool rays=MapRayReady();
    r.clear=Clear(t,r.p,rays);
    if(!t.rays)Foot(r,rays,nullptr);
    if(clear)*clear=r.clear;
    return Compute(t,r);
}
}  // namespace

TraceRef Begin(const float centre[3],float stockRadius,const float* const* points,std::size_t count) {
    auto t=std::make_shared<Trace>();
    std::memcpy(t->centre,centre,12);
    std::memcpy(t->lifted,centre,12);
    t->lifted[1]+=kLift;
    t->radius=stockRadius;
    t->rays=RayCount(YieldKg(stockRadius));
    const ULONGLONG now=GameMs();
    t->made=now;
    t->rx.reserve(count+1);
    for(std::size_t i=0;i<count;++i){Receiver r;std::memcpy(r.p,points[i],12);t->rx.push_back(r);}
    AcquireSRWLockExclusive(&stateLock);
    if(listenerAt && now-listenerAt<=kListenerMs){Receiver r;std::memcpy(r.p,listener,12);r.listener=true;t->rx.push_back(r);}
    pending.push_back(t);
    while(!recent.empty() && (recent.size()>=kMostRecent || now-recent.front()->made>kRecentMs))recent.pop_front();
    recent.push_back(t);
    ReleaseSRWLockExclusive(&stateLock);
    return t;
}

bool SampleAt(const TraceRef& trace,const float point[3],Arrivals* out) {
    if(!trace || !trace->ready.load(std::memory_order_acquire))return false;
    const Trace& t=*trace;
    if(t.out.size()==t.rx.size()) {
        for(std::size_t i=0;i<t.rx.size();++i)
            if(!t.rx[i].listener && std::memcmp(t.rx[i].p,point,12)==0){*out=t.out[i];return true;}
    }
    *out=OnDemand(t,point,nullptr);
    return true;
}

void Step() noexcept {
    std::vector<TraceRef> work;
    AcquireSRWLockShared(&stateLock);
    try { work=pending; } catch(...) {}
    ReleaseSRWLockShared(&stateLock);
    if(work.empty())return;
    const bool rays=MapRayReady();
    const ULONGLONG now=GameMs();
    Budget b;
    std::size_t handed=0;
    try {
        for(const TraceRef& t:work) {
            if(!Advance(t,b,rays,now))break;   // FIFO: the first unfinished one takes the rest of the frame
            ++handed;
        }
    } catch(...) {}   // no memory: the trace stays where it was, tried again next frame
    if(!handed)return;
    AcquireSRWLockExclusive(&stateLock);
    pending.erase(std::remove_if(pending.begin(),pending.end(),[](const TraceRef& t){ return t->stage==Stage::solving; }),pending.end());
    ReleaseSRWLockExclusive(&stateLock);
}

void Reset() noexcept {
    AcquireSRWLockExclusive(&stateLock);
    pending.clear();
    recent.clear();
    ReleaseSRWLockExclusive(&stateLock);
    raySets.clear();
    gridSets.clear();
}
}  // namespace blastprop

void SetBlastListener(const float pos[3]) noexcept {
    if(!pos || !std::isfinite(pos[0]+pos[1]+pos[2]))return;
    const ULONGLONG now=GameMs();
    AcquireSRWLockExclusive(&blastprop::stateLock);
    std::memcpy(blastprop::listener,pos,12);
    blastprop::listenerAt=now ? now : 1;
    ReleaseSRWLockExclusive(&blastprop::stateLock);
}

void RequestBlastTrace(const float centre[3],float stockRadius) noexcept {
    if(!centre || !std::isfinite(centre[0]+centre[1]+centre[2]) || !(stockRadius>0.0f))return;
    const ULONGLONG now=GameMs();
    bool have=false;
    AcquireSRWLockShared(&blastprop::stateLock);
    for(const auto& t:blastprop::recent)
        if(now-t->made<=200 && blastprop::Dist(t->centre,centre)<=1.0){have=true;break;}   // as BlastArrivalAt finds it: by the centre
    ReleaseSRWLockShared(&blastprop::stateLock);
    if(have)return;
    try { blastprop::Begin(centre,stockRadius,nullptr,0); } catch(...) {}
}

bool BlastArrivalAt(const float centre[3],const float pos[3],BlastArrival* out) noexcept {
    if(!centre || !pos || !out)return false;
    try {
        const blastprop::TraceRef t=blastprop::Latest(centre,GameMs());
        if(!t)return false;
        blast::Arrivals a;
        bool clear=false,found=false;
        if(t->out.size()==t->rx.size()) {
            for(std::size_t i=0;i<t->rx.size();++i)
                if(t->rx[i].listener && blastprop::Dist(t->rx[i].p,pos)<=1.0){a=t->out[i];clear=t->rx[i].clear;found=true;break;}
        }
        if(!found)a=blastprop::OnDemand(*t,pos,&clear);
        out->direct=clear;
        if(a.n>0) {
            out->seconds=a.s[0].arrival_s;
            out->pressure_scale=a.s[0].pressure_scale;
        } else {   // in the shadow beyond the field: the straight line's time, no wave to speak of
            out->seconds=static_cast<float>(blast::FreeField(blastprop::Dist(t->centre,pos),t->radius).ta);
            out->pressure_scale=0.0f;
        }
        return true;
    } catch(...) {
        return false;
    }
}

float ArrivalTimeAt(const float centre[3],const float pos[3]) noexcept {
    BlastArrival a;
    return BlastArrivalAt(centre,pos,&a) ? a.seconds : -1.0f;
}
}  // namespace crew
