// The streamed world's site props at run time (streamworld_props.h; docs/notes/streamworld-props.md §3, §4, §8).
//
// Per block of the table (a bucket), one record:
//   kLeasing   the block is near (PrefetchBlocks) or published: its templates' names asked of the extra packs
//              (mappacks::Ensure, the packs opened on map_packs' worker);
//   kActive    the lease ready: its items (a single per prop, a far model per far group) shown by tier (§8:
//              streamworld_props_logic.h UnitShow), each on its own: laid out and its Preload built on the worker
//              (the nearest first, a batch at a time), attached once the block is published (the nearest first, within
//              what the frame has left of ini StreamWorldPropsTickUs), taken down when its unit no longer shows it (Delete, its object
//              waited for to expire, its entry, Preload and fragment let go); the placed singles watched (destroyed / hp
//              / parts read every kWatchTicks, a change posted as a block state event, the host's or offline);
//   kTearing   the block parked (or out of reach before it was ever published): every item taken down; then the record
//              goes. Published (or near) again meanwhile it is live again at once (BringBack): what still stands stays,
//              what went is built again within the tick's budget.
// A single is built from its state (streamworld_props_logic.h BuildFor): destroyed with its `_gr` ground only (+0x188 /
// +0x19C written: the stock end state without the collapse), destroyed without one not at all, damaged without the
// parts broken off and its hp written. A prop destroyed while placed goes through the stock destruction (its collapse,
// debris, sound); only its end state is recorded.
#include "streamworld_props.h"
#include "streamworld_packs.h"   // before Windows.h: std::min in its headers
#include "streamworld_surface.h"
#include "streamworld_props_logic.h"
#include "streamworld_earth_travel.h"
#include "streamworld_fringe_props.h"
#include "thread_cpu.h"
#include "thread_watch.h"
#include "worker_end.h"
#include "ai_obstacle.h"
#include "boarding.h"
#include "gpufx/gpufx_world_geometry.h"
#include "building_structure_runtime.h"
#include "gpufx/gpufx_world_mesh.h"
#include "camcorder.h"
#include "config.h"
#include "debug_spawn.h"
#include "debug_spawn_api.h"
#include "cull_queue.h"
#include "edf41classes.h"
#include "edf_layout.h"
#include "firstperson.h"
#include "frame_pacing.h"
#include "gravity.h"
#include "gravity_net.h"
#include "heli.h"
#include "layer_sweep.h"
#include "map_packs.h"
#include "map_spawn.h"
#include "nav_changes.h"
#include "memory.h"
#include "online_authority.h"
#include "origin_shift.h"
#include "mission_point.h"
#include "netprobe.h"
#include "plugin_log.h"
#include "plugin_net.h"
#include "scene.h"
#include "scene_object.h"
#include "sidecar.h"
#include "streamworld.h"
#include "streamworld_outer.h"
#include "streamworld_walk.h"
#include "voxel_render_logic.h"
#include "voxel_runtime.h"
#include "streamworld_props_voxel.h"
#include <Windows.h>
#include <Psapi.h>
#include <malloc.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

namespace crew {
namespace {
namespace sp=swprops;
namespace sw=streamworld;
namespace ms=mapspawn;

constexpr std::uint32_t kSlotBase=0x100;          // past the probe's slots (streamworld_objects.cpp: < 16)
constexpr std::uint32_t kMostLive=1u<<14;          // items laid out at once (slots: map records past the stock's)
constexpr std::size_t kWatchTicks=30;               // each standing single read once in this many ticks (WatchStep)
constexpr ULONGLONG kExpireMs=15000,kLeaseMs=60000,kWorkerMs=60000,kSummaryMs=10000;
constexpr float kHpStep=0.05f;                     // an hp event per 5 % of the def's durability lost
constexpr double kDropMargin=512.0;                // m past the prefetch reach before an unpublished block's record goes
constexpr std::size_t kMostTableBytes=std::size_t{256}<<20;
constexpr std::size_t kJobMost=sp::kBatchMost;     // items a worker batch builds at most (the nearest first)
constexpr std::size_t kJobs=sp::kBatches;          // batches out at once
constexpr std::size_t kTakeDownLeast=16;           // items let go a tick at least, whatever the time, all blocks together (about 10 us each)
constexpr double kFarAway=1.0e30;
constexpr std::size_t kObjRecord=0x1A8;              // MapObject +0x1A8: cinfo +0x58, the record (ours 0x40000000 | slot)
constexpr std::uint32_t kOurRecord=0x40000000u,kRecordTag=0xC0000000u;

enum class Stage : std::uint8_t { kLeasing,kActive,kTearing,kFailed };
const char* StageName(Stage s) noexcept {
    switch(s) {
    case Stage::kLeasing: return "leasing";
    case Stage::kActive: return "live";
    case Stage::kTearing: return "tearing";
    case Stage::kFailed: return "failed";
    }
    return "?";
}
using St=sp::ItemSt;

struct Item {
    std::uint32_t index=0;            // the table's prop (a single) or far group (a far model)
    std::uint32_t unit=0;             // its unit in the block
    bool isFar=false;
    St st=St::kIdle;
    bool none=false;                  // a single whose state builds nothing (destroyed, no `_gr`): never placed so
    bool want=false;                  // this frame's
    bool prep=false;                  // this frame's: built ahead though not wanted (its unit's prep), kept ready
    bool fell=false;                  // the stock destroyed it here (CollapseHook): built destroyed again on this machine
                                      // even before the room's event comes (a guest's), while the block's record lives
    double dist=kFarAway;            // its unit's to the lead segment
    double foot[4]{};                 // a single's own footprint, world x0 z0 x1 z1 (the build / attach order)
    std::uint32_t slot=0;             // 0: none (kSlotBase + k)
    unsigned char* frag=nullptr;      // the fragment, then the cinfo after it
    std::size_t fragBytes=0;
    sp::Layout layout;
    sp::Build build;
    float pos[3]{};
    double laid[3]{};                 // the origin the fragment was laid out under
    ms::Shared preload{};
    ms::Shared object{};
    unsigned char* node=nullptr;
    aiobstacle::Handle obstacle;      // a single's hull in the stock AI's worlds while it stands
    bool owed=false;                  // ...not told yet: the AI's ring had no room (ObstacleStep)
    double ward=-1.0;                 // a warded unit's gap (sp::WardAsk), not near the player; <0: not one
    float box[4]{};                   // a single's footprint, game x0 z0 x1 z1 (navchanges): set when placed
    double buildUs=0.0;
    bool here=false;                  // its unit within the near radius of the player now (Wants)
    ULONGLONG goneAt=0;               // GameMs it was last taken down
    std::uint64_t placedTick=0;       // tickNo it was attached at
    bool stood=false;                 // it stood here till now (another origin's, a teardown turned back): who is in its place may be
    bool over=false;                  // the voxels keep what is left of it while its object is made again (voxel::BuildingOut)
    bool unseen=false;                // felled while nobody was there: out of the draw, to be taken down (UnseenStep)
    ULONGLONG waits=0;                // GameMs it was first kept back for one in its place (RoomFor); 0: not
    std::uint64_t looked=0;           // ...and the tick its place was last looked at
    double tried[2]{};                // where the player stood when no way out was found for it
    ULONGLONG putAt=0;                // GameMs the units in its place were last put out of it, or could not be
    ULONGLONG alone=0;                // GameMs since when only units are in its place (sp::RoomNext); 0: not
};
// A far group with its members, or a prop with none (§8).
struct Unit {
    double box[4]{kFarAway,kFarAway,-kFarAway,-kFarAway};   // the members' footprints, world x0 z0 x1 z1
    std::int32_t farItem=-1;              // the item of its far model; -1: none
    std::uint32_t first=0,count=0;    // its singles: Block::members[first, first + count)
    bool isNear=false,marked=false;
    std::uint64_t impactUntil=0;     // wait out the detonation and subsequent watch
    bool visibleFar=false;          // outer district distance hysteresis
    bool prep=false;                  // its singles built ahead (sp::PrepNow): ready, placed once near
    bool held=false;                  // near when the player jumped away: kept until Block::heldUntil
    bool walls=false;                 // some of it Hollow: warded (WardStep) while a living unit is by it
    bool warded=false;
    double gap=kFarAway;              // that unit's to it, when warded
    double dist=kFarAway,distNow=kFarAway;   // to the lead segment, to the player
};

struct Block {
    sw::BlockKey key;
    Stage stage=Stage::kLeasing;
    int lease=-1;
    ULONGLONG since=0;                // GameMs the stage began
    bool published=false;
    bool leased=false;                // its packs were open once (it was live)
    ULONGLONG heldUntil=0;            // GameMs until which its held units stay (sp::kHoldMs)
    bool prefetched=false;            // the record began before the publish
    bool readySaid=false;             // `SWPROP ready` logged since the publish
    bool out=false;                   // unpublished, out of the prefetch's keep since outAt
    ULONGLONG outAt=0;
    double pubMs=0.0;                 // NowMs of the publish (the pop-in clock)
    std::uint64_t pubTick=0;          // tickNo at the publish (how many ticks it had to get ready in)
    bool pubJump=false;               // published within kJumpWindowMs of the player's jump (or the mission's start)
    std::vector<Item> items;          // the singles (bucket order), then the far models (FarsOf order); never resized
    std::vector<Unit> units;          // the far groups (FarsOf order), then a unit per prop with none
    std::vector<std::uint32_t> members;
    int inJob=0;                      // items in the worker's batch (the record stays until 0)
    sp::MarksOf marksOf;              // statesGen and voxelMarks they were worked out at
    std::uint32_t followed=0;         // statesGen its standing singles were last held against (FollowStep)
    sp::TearWalk tear;                // tearing: how far its items are let go
    std::uint64_t tornTick=0;         // tearing: tickNo it began at
    bool tornPlaced=false;            // tearing: some of its props stood
    std::size_t watchNext=0;          // the item its watch reads next (WatchStep)
    double attachUs=0.0;              // since the publish, until ready
};

// The tick's own time by phase (this frame's; the probe reads it to tell its slow frames from the rest of the game's).
enum Phase { kPhSetup, kPhPrefetch, kPhBatch, kPhLeases, kPhAttach, kPhBlocks, kPhRetire, kPhSummary, kPhases };
const char* const kPhaseName[kPhases]={"setup","prefetch","batch","leases","attach","blocks","retire","summary"};
struct TickClock {
    LARGE_INTEGER start{},at{};
    double us[kPhases]{};
    // While the probe runs (`rate`, cycles a us; 0: not measured): this thread's own processor time in each (thread_cpu.h).
    double rate=0.0;
    std::uint64_t cycles=0;
    double cpu[kPhases]{};
    bool worker=false;   // the build worker was running when the frame's tick began (it ran in the frame before)
} tickClock;
void ClockStart(bool workerOn) noexcept {
    QueryPerformanceCounter(&tickClock.start);
    tickClock.at=tickClock.start;
    for(double& u:tickClock.us)u=0.0;
    for(double& u:tickClock.cpu)u=0.0;
    if(tickClock.rate>0.0)tickClock.cycles=crew::threadcpu::Cycles();
    tickClock.worker=workerOn;
}
void Lap(Phase p) noexcept {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    tickClock.us[p]+=static_cast<double>(now.QuadPart-tickClock.at.QuadPart)*1.0e6/static_cast<double>(f.QuadPart);
    tickClock.at=now;
    if(tickClock.rate>0.0) {
        const std::uint64_t c=crew::threadcpu::Cycles();
        tickClock.cpu[p]+=static_cast<double>(c-tickClock.cycles)/tickClock.rate;
        tickClock.cycles=c;
    }
}
double SumOf(const double (&us)[kPhases]) noexcept {
    double t=0.0;
    for(const double u:us)t+=u;
    return t;
}
// The dearest single attach since the probe's last report.
struct WorstAttach { double us=0.0,cpu=0.0; std::uint16_t tpl=0; bool isFar=false; } worstAttach;

using threadwatch::watch;   // what the game thread and the plugin's workers were at, asked while the probe runs
// The worker's own over the turns it took since the start: processor time (thread_cpu.h Cycles) and wall clock.
struct WorkerSum { std::atomic<std::uint64_t> cycles{0},ticks{0},turns{0}; } workerSum;
class WorkerTurn {
public:
    WorkerTurn() noexcept:cycles_(crew::threadcpu::Cycles()) { QueryPerformanceCounter(&from_); }
    ~WorkerTurn() {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        workerSum.cycles.fetch_add(crew::threadcpu::Cycles()-cycles_,std::memory_order_relaxed);
        workerSum.ticks.fetch_add(static_cast<std::uint64_t>(now.QuadPart-from_.QuadPart),std::memory_order_relaxed);
        workerSum.turns.fetch_add(1,std::memory_order_relaxed);
    }
    WorkerTurn(const WorkerTurn&)=delete;
    WorkerTurn& operator=(const WorkerTurn&)=delete;
private:
    std::uint64_t cycles_;
    LARGE_INTEGER from_{};
};

struct Job {
    std::vector<Item*> items;
    std::vector<Block*> owners;       // each item's block (inJob)
    // Laid out by StartBatch, so the worker allocates nothing of ours: an exception there ends the process.
    struct Need { const sp::NeedName* name; std::uint16_t tpl; };
    std::vector<Need> needs;          // every name its templates ask for
    std::vector<mappacks::Ref> held;  // their cache hits (Gate, the worker's; room for them all), held until the Preloads are built
    cullqueue::Queue culling;         // what its Preloads register with umbra: the worker's until its thread is over, then run (BatchDone)
    ms::Map map;
    bool router=false;
    ULONGLONG since=0;                // GameMs it was the front one from (nothing before it to wait for)
    HANDLE thread=nullptr;            // the batch is built once it is over: nothing before that says so (worker_end.h)
    HANDLE after=nullptr;             // the batch before it: its own handle of that thread, waited for first
};

// --- state ---
SRWLOCK pendingLock=SRWLOCK_INIT;
std::vector<std::string> pendingPacks;              // its place's own map packs (PlaceWhole)
std::shared_ptr<const sp::OpenGround> openGround;   // of the same map, for the scripts' threads
std::shared_ptr<sp::LiveTable> pendingTable;           // MapLoading's (the loader's thread), taken on the game thread
sp::Origins pendingOrigins;                        // what its buildings are made of
std::wstring pendingName;
std::atomic<bool> pendingFresh{false};              // the mission's reset may run before or after the preload
struct Hook { bool in; sw::BlockKey key; double origin[3]; };
SRWLOCK hookLock=SRWLOCK_INIT;
std::vector<Hook> hooks;                           // the stream's publishes / parks, taken by the tick

std::shared_ptr<sp::LiveTable> table;                  // the open map's (null: no props)
sp::Origins origins;                               // per template: what its buildings are made of (null: they are the stock's)
std::wstring mapName;
std::vector<std::vector<sp::NeedName>> needs;      // per template
std::vector<std::vector<int>> packsOf;              // per template: the packs its names are in (mappacks::PackNumber)
std::vector<int> meshPack;
std::vector<std::shared_ptr<const buildingdata::Model>> singleViews;
int districtLease=-1;     // the same three packs for every generated block
SRWLOCK impactLock=SRWLOCK_INIT;
sp::ImpactAreas impacts,forecast;
bool impactReplay=false;
std::atomic<bool> acceptingImpacts{false};
int startLease=-1;                                 // the start's packs' (LeaseStart)
sp::States states;
std::uint64_t voxelMarks=0;                        // this tick's voxel::VoxelMarks: which buildings are broken by voxels
std::uint32_t statesGen=1;                         // bumped with every state applied or cleared (the marks redone)
aiground::Ledger ground;                           // the props whose ground the AI's graphs have opened
aiground::Told<aiobstacle::kWorlds> groundTold;    // ...and which graphs those are
std::uint32_t groundRun=0;                         // the map or mission they were told in: a map's table taken, a mission's reset
bool groundWhole=false;                            // the graphs are to be told of the whole table (a map's start, the states cleared)
std::vector<std::uint64_t> groundAsk;              // the ids whose state changed since the graphs were last told (GroundStep)
bool registered=false;                             // the objects channel taken (StreamWorldRegisterState, once)
bool originKnown=false;
double origin[3]{};
std::map<sw::BlockKey,std::unique_ptr<Block>> blocks;
// The room's origin moved (origin_shift.h): what stands was moved with the world, and is felled and told to the navigation
// where it is now until it is taken down and laid out again (`laid` keeps the old origin: that says so). Game thread.
OriginShiftHook originShift([](const float* off) noexcept {
    for(auto& kv:blocks)for(Item& it:kv.second->items)if(it.st==St::kPlaced || it.st==St::kGoing) {
        AddOffset(it.pos,off);
        // Its record (the object's +0x1C0), which a hit reads the building's place from.
        if(it.frag)AddOffset(reinterpret_cast<float*>(it.frag+it.layout.record+sp::kRecPos),off);
        it.box[0]+=off[0];it.box[1]+=off[2];it.box[2]+=off[0];it.box[3]+=off[2];
    }
});
std::map<sw::BlockKey,int> recycles;               // per key: the times its record went whole, props and all, for being left behind by a player that
                                                   // did not jump (the probe: TeardownStep)
std::vector<std::uint8_t> slotUsed(kMostLive,0);
bool slotsOutSaid=false;
Job jobs[kJobs];                                   // a ring in the order started: jobsOn from jobFront, built one after the other
std::size_t jobFront=0,jobsOn=0;
bool workerSlowSaid=false;
bool refused=false;
ULONGLONG summaryAt=0;
struct Landed { double x=0.0,z=0.0; ULONGLONG at=0; } landed;   // where the player last jumped to (or first stood), world
sp::Motion motion;                                 // the player's (TrackMotion: eased, jumps cut out)
ULONGLONG jumpAt=0;                                // GameMs of the player's last jump (or the first sample); 0: none yet
double jumpD=0.0;
std::uint64_t tickNo=0;                            // the props' ticks so far
constexpr ULONGLONG kJumpWindowMs=10000;           // after a jump: its pop-in judged apart (SWPTEST jump, ready jump=1)
constexpr double kOverEdge=128.0;                  // m a block's buildings may stand over its edge
constexpr ULONGLONG kDropMs=2000;                  // an unpublished block out of `keep` this long let go (not at once:
                                                   // a turn's lead swing would drop and lease it again)
struct Lead { bool have=false; double x=0,z=0,ax=0,az=0; } lead;   // world; the lead segment's end
Lead secondLead;
sp::Motion secondMotion;
double secondAltitude=0;
double LeadDistance(const double* box) noexcept {
    const auto d=sp::SegmentBoxDistance(lead.x,lead.z,lead.ax,lead.az,box);
    if(!secondLead.have)return d;
    return (std::min)(d,sp::SegmentBoxDistance(secondLead.x,secondLead.z,secondLead.ax,secondLead.az,box));
}
// The summary's counts since the last one; the obstacles' in / out since the map (in - out = the ones held).
int sumReady=0,sumTorn=0,sumEvents=0,sumAttached=0,sumFarIn=0,sumNearMissFrames=0,sumNearMissMost=0;
double sumWorstReadyMs=0.0,sumWorstFrameUs=0.0;
int obstaclesOwed=0;                               // standing, their hull not in the AI's worlds yet (ObstacleStep)
std::size_t wardsOn=0,wardSingles=0,wardsRefused=0;   // the last WardStep's
bool wardDue=true;                                 // a block came live since
int sumPutOut=0,sumCameUp=0,sumOwedMost=0;         // units put out of a building's place, buildings up with one still in it (RoomFor)
double sumAiBehindMs=0.0;
long long obstaclesIn=0,obstaclesOut=0,groundOpened=0,leakedBodies=0;
bool onPlace=false;                                 // the open map is a real place: its navigation graph has its props (GroundUnder)
struct Missed { int idle=0,queued=0,ready=0,going=0; double dist=1.0e30; std::uint64_t id=0; } missed;   // those, by what they wait for; the nearest
int nearMissing=0;                                 // this frame: buildable singles within `near` of the player not placed

double NowMs() noexcept {
    LARGE_INTEGER c,f;
    QueryPerformanceCounter(&c);
    QueryPerformanceFrequency(&f);
    return static_cast<double>(c.QuadPart)*1000.0/static_cast<double>(f.QuadPart);
}
void Published(Block& b) noexcept {
    wardDue=true;
    b.pubMs=NowMs();
    b.pubTick=tickNo;
    b.pubJump=jumpAt && GameMs()-jumpAt<kJumpWindowMs;
}
double UsSince(LARGE_INTEGER from) noexcept {
    LARGE_INTEGER now,freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    return static_cast<double>(now.QuadPart-from.QuadPart)*1.0e6/static_cast<double>(freq.QuadPart);
}

std::uint32_t TakeSlot() noexcept {
    for(std::uint32_t k=0;k<kMostLive;++k)if(!slotUsed[k]){slotUsed[k]=1;return kSlotBase+k;}
    return 0;
}
bool SlotFree() noexcept { return std::memchr(slotUsed.data(),0,slotUsed.size())!=nullptr; }
void FreeSlot(std::uint32_t slot) noexcept {
    if(slot>=kSlotBase && slot-kSlotBase<kMostLive)slotUsed[slot-kSlotBase]=0;
}

// The let-go Preloads the render thread may still be drawing (streamworld_props_logic.h RetireQueue, the 4344 m jump's
// purecall): each with the fragment it (and its object) was read from and the record slot it names, taken out of the
// culling (one never attached is in it since its build: the place run's purecall), freed together once the frame end's
// fence has passed kRetireFences times since. Bound: one a live slot (FreeItem) plus one a re-laid
// ready item (Relay, its slot kept by the item), so 2 * kMostLive.
struct Retired { ms::Shared preload; unsigned char* frag; std::uint32_t slot; };
sp::RetireQueue<Retired> retired;
std::size_t retiredFreed=0,retiredCulled=0;        // since the map (the summary): freed; still culled in when let go
bool retireFullSaid=false;
void FreeRetired(Retired& r) noexcept {
    if(r.preload.ctrl)ms::DropStrong(r.preload.ctrl);
    if(r.frag)_aligned_free(r.frag);
    FreeSlot(r.slot);
}
void Retire(const ms::Shared& preload,unsigned char* frag,std::uint32_t slot) noexcept {
    if(!preload.ctrl && !frag && !slot)return;
    if(retired.Push(Retired{preload,frag,slot}))return;
    // The bound broken: kept for good (freeing it now is the draw's purecall), its slot with it.
    if(!retireFullSaid){retireFullSaid=true;Log("SWPROP the retire queue is full (%zu): a Preload kept, never freed",retired.Size());}
}
// Out of the culling (one never attached is still in it from its build), then the fences count. Nothing of a Preload's waits
// in the stock's registration queue: ours are run as soon as they are built (BuildHere, BatchDone).
bool LeaveNow(Retired& r) noexcept {
    if(!r.preload.ptr)return true;
    if(ms::RenderRegistered(r.preload.ptr))++retiredCulled;
    ms::LeaveCulling(r.preload.ptr);
    return true;
}
// A share a tick: at least kTakeDownLeast, then what the frame's budget has left.
double TickBudget() noexcept;
double TickUs() noexcept;
void ReleaseRetired() noexcept {
    if(!retired.Size())return;
    std::uint64_t fences=0;
    RenderFencesPassed(fences);
    const double budget=TickBudget();
    retiredFreed+=retired.Release(fences,LeaveNow,FreeRetired,[budget](std::size_t did){return sp::StepMore(did,kTakeDownLeast,TickUs(),budget);});
}
// The items no block has any more (sp::Leftovers), each until its object has expired.
struct Left { ms::Shared preload,object; unsigned char* frag; unsigned char* node; std::uint32_t slot; };
sp::Leftovers<Left> left;
// The map the items are laid out in: only while it is the open one are its MapMgr entries and its resources there to let go of.
ms::Map laidIn;
bool LaidInOpen(const ms::Map& now) noexcept { return now.mgr && now.mgr==laidIn.mgr && now.mapb==laidIn.mapb && now.resource==laidIn.resource; }
// Their map went before them (an object outlived its scene's end): its MapMgr entries and models with it, so nothing of
// theirs can be touched any more. Kept for good, said: a map pack among them stays open.
void LoseLeft(const char* why) noexcept {
    if(!left.Size() && !retired.Size())return;
    Log("SWPROP %s: %zu Preloads of a map already gone are lost",why,left.Size()+retired.Size());
    left.Step([](const Left&){return false;},[](Left&){});
    retired.Drain([](Retired&) noexcept {});
    std::fill(slotUsed.begin(),slotUsed.end(),std::uint8_t{0});
}
void LeftStep(const ms::Map& map) noexcept {
    left.Step([](const Left& l){return ms::Alive(l.object.ctrl);},[&map](Left& l) {
        ms::DropWeak(l.object.ctrl);
        if(!ms::Unregister(map,l.node,l.preload.ptr))Log("SWPROP slot %u: its MapMgr entry changed (left alone)",l.slot);
        Retire(l.preload,l.frag,l.slot);
    });
}

// --- the table ---
std::shared_ptr<sp::LiveTable> ReadTable(const std::wstring& file,bool* there) {
    *there=false;
    FILE* f=nullptr;
    if(_wfopen_s(&f,file.c_str(),L"rb") || !f)return nullptr;
    *there=true;
    std::vector<unsigned char> bytes;
    bool ok=false;
    if(fseek(f,0,SEEK_END)==0) {
        const long long size=_ftelli64(f);
        if(size>0 && static_cast<unsigned long long>(size)<=kMostTableBytes && fseek(f,0,SEEK_SET)==0) {
            bytes.resize(static_cast<std::size_t>(size));
            ok=fread(bytes.data(),1,bytes.size(),f)==bytes.size();
        }
    }
    fclose(f);
    if(!ok){Log("SWPROP table %ls: not read (empty, over 256 MB, or a read error): no props",file.c_str());return nullptr;}
    auto t=std::make_shared<sp::LiveTable>();
    const char* why=nullptr;
    if(!t->Parse(std::move(bytes),&why)) {
        Log("SWPROP table %ls refused: %s (no props: rewrite it with pylib/streamworld_props.py)",file.c_str(),why ? why : "?");
        return nullptr;
    }
    return t;
}

// A place's objects as they were installed (streamworld_packs.h): its list there and every file on it, its table among them,
// byte for byte; `packs` the map packs they are in. False (logged): none of them is placed.
bool PlaceWhole(const std::wstring& folder,const wchar_t* name,std::vector<std::string>& packs,
                const std::atomic<bool>* cancel=nullptr) {
    const ULONGLONG began=GetTickCount64();
    std::vector<sw::packs::File> files;
    if(!sw::packs::ReadList(folder+name+L".PACKS",files)) {
        Log("SWPROP place %ls: its list %ls.PACKS is missing or not whole: no props (install All Forces again)",name,name);
        return false;
    }
    std::uint64_t bytes=0;
    const sw::packs::File* const bad=sw::packs::Bad(files,[&](const std::string& n,std::uint64_t* size,std::uint32_t* crc) {
        if(cancel && cancel->load(std::memory_order_acquire))return false;
        const bool ok=sw::packs::FileCrc(folder+std::wstring(n.begin(),n.end()),size,crc);
        bytes+=ok ? *size : 0;
        return ok;
    });
    if(cancel && cancel->load(std::memory_order_acquire))return false;
    if(bad) {
        Log("SWPROP place %ls: %s is not the file that was installed: no props (install All Forces again)",name,bad->name.c_str());
        return false;
    }
    packs=sw::packs::Packs(files);
    Log("SWPROP place %ls: %zu files, %.1f MB checked in %llu ms",name,files.size(),static_cast<double>(bytes)/1e6,GetTickCount64()-began);
    return true;
}

#include "streamworld_earth_props.inc"

// --- state events ---
// The room's block state events (streamworld_net.h StateChannel::objects, docs/re/streamworld-re.md §11.12): the host numbers
// a post in the digs' sequence, applies it (StreamWorldPropsState) and broadcasts it; a late guest gets them all with the
// table, a new run clears them (StreamWorldPropsStatesClear). 0: not numbered here (the map not streamed).
constexpr std::uint16_t kObjectsChannel=1;
void RegisterChannel() noexcept {
    if(registered)return;
    registered=true;
    if(!StreamWorldRegisterState(kObjectsChannel,StreamWorldPropsState,StreamWorldPropsStatesClear))
        Log("SWPROP the objects state channel is taken: the props' destruction is not recorded");
}
std::uint32_t PostState(double x,double z,const unsigned char* data,std::size_t size) noexcept {
    return StreamWorldPostState(kObjectsChannel,x,z,data,size);
}
// Only the host (or offline) records what its watch reads (parts broken off, the hp): the per-part path 0x142E70 runs on
// every machine alike. A fall is recorded by the machine that sees it (TakeFalls) and followed by the others (FollowStep).
bool Records() noexcept { return !InSession() || plugin_net::Host(); }

void Post(const sp::Prop& p,const sp::StateEvent& e) noexcept {
    unsigned char data[sp::kEventDataBytes];
    sp::EncodeEventData(e,data);
    const std::uint32_t seq=PostState(p.x,p.z,data,sizeof data);
    ++sumEvents;
    Log("SWPROP state id=%llu kind=%d hp=%.1f parts=0x%llx seq=%u",static_cast<unsigned long long>(p.id),static_cast<int>(e.kind),
        static_cast<double>(e.hp),static_cast<unsigned long long>(e.parts),seq);
}

// --- the items ---
std::uint16_t TemplateOf(const Item& it) noexcept { return it.isFar ? table->FarAt(it.index).tpl : table->PropAt(it.index).tpl; }
const sp::TemplateView& ItemTemplate(const Item& it) noexcept { return table->Template(TemplateOf(it)); }
void ItemPlace(const Item& it,double& x,double& dy,double& z,float& yaw) noexcept {
    if(it.isFar){const sp::Far& f=table->FarAt(it.index);x=f.x;dy=f.dy;z=f.z;yaw=f.yaw;return;}
    const sp::Prop& p=table->PropAt(it.index);
    x=p.x;dy=p.dy;z=p.z;yaw=p.yaw;
}
std::uint64_t ItemId(const Item& it) noexcept { return it.isFar ? 0 : table->PropAt(it.index).id; }
std::uint64_t VoxelKey(const Item& it) noexcept { return std::uint64_t{1}<<63|ItemId(it); }   // a map's own building is its record's number: never this high

// Its place in the physics world: its world place under the origin, on the base ground.
void LocalPos(double x,double dy,double z,float pos[3]) noexcept {
    pos[0]=static_cast<float>(x-origin[0]);
    pos[1]=static_cast<float>(StreamWorldBaseGround(x,z)+dy-origin[1]);
    pos[2]=static_cast<float>(z-origin[2]);
}
struct Reg {
    std::shared_ptr<sp::Table> table;        // keeps the model alive
    const buildingdata::Model* model=nullptr;
    std::shared_ptr<const gpufx::worldgeo::Shapes> shapes;
    bool geometryOnly=false;
    std::uint64_t id=0;
    std::uint32_t record=0,built=0;
    ms::Shared object{};                     // weak (the item's own weak reference: cleared before the item drops it)
};
SRWLOCK regLock=SRWLOCK_INIT;
std::vector<Reg> regs(kMostLive);
std::unordered_map<std::uint64_t,std::uint32_t> regById;   // prop id -> slot - kSlotBase
std::uint32_t regBase=0;                                    // the map's records (a record is regBase + its slot)
Reg probeRegs[16];                         // the stream objects probe's (StreamPropProbeAdd)
// Under regLock: the probe's registration under `record` / of `id` (null none).
Reg* ProbeAt(std::uint32_t record) noexcept {
    for(Reg& r:probeRegs)if(r.model && r.record==record)return &r;
    return nullptr;
}
// Under regLock: the registration under `record` (null none).
const Reg* RegAt(std::uint32_t record) noexcept {
    const std::uint32_t k=record-regBase-kSlotBase;
    if(record>=regBase+kSlotBase && k<kMostLive && regs[k].model && regs[k].record==record)return &regs[k];
    return ProbeAt(record);
}
std::uint32_t RegBuilt(const sp::TemplateView& t,std::uint64_t omit) noexcept {
    std::uint32_t n=0;
    for(std::uint32_t k=0;k<t.parts && k<64;++k)if(!(omit>>k&1u))++n;
    return n;
}
// Game thread. A record's state at the collapse goes with its object: the runtime forgets it (BuildingRecordGone).
void RegDrop(std::uint32_t slot) noexcept {
    if(slot<kSlotBase || slot-kSlotBase>=kMostLive)return;
    std::uint32_t gone=0;
    AcquireSRWLockExclusive(&regLock);
    Reg& r=regs[slot-kSlotBase];
    if(r.model){gone=r.record;regById.erase(r.id);r=Reg{};}
    ReleaseSRWLockExclusive(&regLock);
    if(gone)BuildingViewGone(gone);
}
// LayOut / Relay (game thread, before the Preload is made): the prop's record, its storeys built.
void RegLay(const Item& it,const ms::Map& map,std::uint64_t omit) noexcept {
    if(it.isFar || !it.slot)return;
    const std::uint32_t tpl=table->PropAt(it.index).tpl;

    const auto* model=singleViews[tpl].get();
    const std::uint32_t built=model ? RegBuilt(table->Template(tpl),omit) : 0;
    if(!built){RegDrop(it.slot);return;}
    const std::uint32_t record=map.records+it.slot;
    const auto shapes=mappacks::Geometry(meshPack[tpl]);
    bool fresh=false;
    try {
        AcquireSRWLockExclusive(&regLock);
        Reg& r=regs[it.slot-kSlotBase];
        fresh=r.record!=record || r.id!=ItemId(it);
        if(fresh && r.model)regById.erase(r.id);
        regBase=map.records;
        r.table=table;r.model=model;r.id=ItemId(it);r.record=record;r.built=built;
        r.shapes=shapes;r.geometryOnly=true;
        if(fresh)r.object=ms::Shared{};
        regById[r.id]=it.slot-kSlotBase;
        ReleaseSRWLockExclusive(&regLock);
    } catch(...) {
        ReleaseSRWLockExclusive(&regLock);
        RegDrop(it.slot);
        Log("SWPROP id=%llu: out of memory registering its structure (it breaks the stock way)",static_cast<unsigned long long>(ItemId(it)));
        return;
    }
    if(fresh)BuildingViewGone(record);
}
// PlaceOne: the object made under the record. Another object than the last: the collapse's state of the last goes.
void RegObject(const Item& it) noexcept {
    if(it.isFar || it.slot<kSlotBase || it.slot-kSlotBase>=kMostLive)return;
    std::uint32_t gone=0;
    AcquireSRWLockExclusive(&regLock);
    Reg& r=regs[it.slot-kSlotBase];
    if(r.model) {
        if(r.object.ctrl && r.object.ctrl!=it.object.ctrl)gone=r.record;
        r.object=it.object;
    }
    ReleaseSRWLockExclusive(&regLock);
    if(gone)BuildingViewGone(gone);
}
// The summary's registration counts (game thread, the only writer): the live ones, the id index's, those whose slot no
void RegClearAll() noexcept {
    std::vector<std::uint32_t> gone;
    AcquireSRWLockExclusive(&regLock);
    for(Reg& r:regs)if(r.model){gone.push_back(r.record);r=Reg{};}
    for(Reg& r:probeRegs)if(r.model){gone.push_back(r.record);r=Reg{};}
    regById.clear();
    ReleaseSRWLockExclusive(&regLock);
    for(std::uint32_t rec:gone)BuildingViewGone(rec);
}

void LocalPos(const Item& it,float pos[3]) noexcept {
    double x,dy,z;
    float yaw;
    ItemPlace(it,x,dy,z,yaw);
    LocalPos(x,dy,z,pos);
}
// A single's state: the room's, destroyed too when it fell here (a guest's table takes the host's event a
// little later).
sp::State StateOf(const Item& it) noexcept {
    sp::State s=states.Of(table->PropAt(it.index).id);
    if(it.fell){s.destroyed=true;s.hp=0.0f;}
    return s;
}
// What it is built as now: a single from its state, a far model always whole.
sp::Build BuildNow(const Item& it) {
    if(it.isFar)return sp::Build{};
    return sp::BuildFor(ItemTemplate(it),StateOf(it));
}

// The fragment laid out (game thread): its build, its slot, its place.
enum class Laid : std::uint8_t { kOk,kNoSlot,kBroken };
Laid LayOut(Item& it,const ms::Map& map) {
    it.build=BuildNow(it);
    const sp::TemplateView& t=ItemTemplate(it);
    it.slot=TakeSlot();
    if(!it.slot) {
        if(!slotsOutSaid){slotsOutSaid=true;Log("SWPROP %u items laid out already: no more until some go",kMostLive);}
        return Laid::kNoSlot;
    }
    it.fragBytes=sp::FragmentSize(t)+ms::kCinfoSize;
    it.frag=static_cast<unsigned char*>(_aligned_malloc(it.fragBytes,16));
    if(!it.frag){FreeSlot(it.slot);it.slot=0;return Laid::kBroken;}
    LocalPos(it,it.pos);
    std::memcpy(it.laid,origin,sizeof it.laid);
    double x,dy,z;
    float yaw;
    ItemPlace(it,x,dy,z,yaw);
    sp::Place pl;
    pl.local=map.records+it.slot;
    std::memcpy(pl.pos,it.pos,sizeof pl.pos);
    pl.yaw=yaw;
    pl.omit=it.build.omit;
    if(!sp::BuildPropFragment(it.frag,it.fragBytes-ms::kCinfoSize,t,pl,it.layout)) {
        _aligned_free(it.frag);it.frag=nullptr;
        FreeSlot(it.slot);it.slot=0;
        Log("SWPROP %s %llu: its fragment could not be laid out",it.isFar ? "far group" : "prop",
            it.isFar ? static_cast<unsigned long long>(it.index) : static_cast<unsigned long long>(ItemId(it)));
        return Laid::kBroken;
    }
    RegLay(it,map,it.build.omit);
    return Laid::kOk;
}

// Everything of it let go (its object expired or never made). Back to idle. Its Preload, fragment and slot retired, not
// freed: the draw running under these steps may still walk its render units, and one never attached is still in the
// culling (an attached one's object's dtor took it out).
void FreeItem(Item& it,const ms::Map& map) noexcept {
    RegDrop(it.slot);
    if(it.object.ctrl){ms::DropWeak(it.object.ctrl);it.object=ms::Shared{};}
    if(!ms::Unregister(map,it.node,it.preload.ptr))Log("SWPROP slot %u: its MapMgr entry changed (left alone)",it.slot);
    Retire(it.preload,it.frag,it.slot);
    it.preload=ms::Shared{};
    it.frag=nullptr;
    it.slot=0;
    it.st=St::kIdle;
}

// What the item holds handed on to the leftovers, to go once its object has.
void LeaveBehind(Item& it) noexcept {
    RegDrop(it.slot);
    if(!it.preload.ctrl && !it.object.ctrl && !it.frag && !it.slot)return;
    if(!left.Push(Left{it.preload,it.object,it.frag,it.node,it.slot}))Log("SWPROP slot %u: no room among the leftovers: kept, never freed",it.slot);
    it.preload=it.object=ms::Shared{};
    it.frag=it.node=nullptr;
    it.slot=0;
}

// A Preload built on the game thread: registered with the culling at once, not left to the next step's start in the stock's
// queue, so nothing of ours is ever in there when it is let go.
ms::Shared BuildHere(const Item& it,const ms::Map& map) noexcept {
    static cullqueue::Queue culling;
    ms::Shared out{};
    {
        const cullqueue::Take own(culling);
        out=ms::MakePreload(it.frag+it.layout.mapb,it.frag+it.layout.mapo,map.records+it.slot,map);
    }
    cullqueue::Run(culling);
    return out;
}

// A ready item laid out again (the origin moved, or other parts omitted): a fresh fragment and Preload in the item's
// slot, the old pair retired (the object made from the new one reads the fragment as long as it lives). No fragment
// or no Preload: it.preload empty (PlaceOne fails, the caller frees the item).
void Relay(Item& it,const ms::Map& map,float yaw,std::uint64_t omit) noexcept {
    Retire(it.preload,it.frag,0);
    it.preload=ms::Shared{};
    it.frag=static_cast<unsigned char*>(_aligned_malloc(it.fragBytes,16));
    if(!it.frag)return;
    LocalPos(it,it.pos);
    std::memcpy(it.laid,origin,sizeof it.laid);
    sp::Place pl;
    pl.local=map.records+it.slot;
    std::memcpy(pl.pos,it.pos,sizeof pl.pos);
    pl.yaw=yaw;
    pl.omit=omit;
    RegLay(it,map,omit);
    if(sp::BuildPropFragment(it.frag,it.fragBytes-ms::kCinfoSize,ItemTemplate(it),pl,it.layout))it.preload=BuildHere(it,map);
}

// The single's hull in game coordinates (n points, xyz) and its footprint box; n 0: no hull (the box the position's).
std::uint32_t HullOf(const Item& it,float* pts,float box[4]) noexcept {
    const sp::TemplateView& t=ItemTemplate(it);
    const float yaw=table->PropAt(it.index).yaw,c=std::cos(yaw),s=std::sin(yaw);
    box[0]=box[2]=it.pos[0];box[1]=box[3]=it.pos[2];
    const std::uint32_t n=(std::min)(t.hull,sp::kMostHull);
    for(std::uint32_t i=0;i<n;++i) {
        float v[3];
        t.HullPoint(i,v);
        // YawMatrix's rows: x (c, 0, -s), z (s, 0, c).
        const float x=v[0]*c+v[2]*s+it.pos[0],z=-v[0]*s+v[2]*c+it.pos[2];
        pts[i*3]=x;pts[i*3+1]=v[1]+it.pos[1];pts[i*3+2]=z;
        box[0]=(std::min)(box[0],x);box[1]=(std::min)(box[1],z);box[2]=(std::max)(box[2],x);box[3]=(std::max)(box[3],z);
    }
    return n;
}
// The ground under the single as the AI's paths take it: a place's graph has every prop's outline in it, its record the prop's
// place in the table (pylib/placenav.py buildings), so one standing needs nothing said and one destroyed has its ground opened;
// on a map whose graph does not know it the walkers are told to look for themselves.
const aiobstacle::Graphs& GraphsOf() noexcept {   // this tick's
    static aiobstacle::Graphs graphs;
    static std::uint64_t at=~0ull;
    // A retry or a new map can reuse a frame number. The metadata
    // pointers still belong to the previous AI world in that case.
    static std::uint32_t run=0;
    const auto now=GameFrame();
    if(at!=now || run!=groundRun){at=now;run=groundRun;graphs=aiobstacle::GraphsNow();}
    return graphs;
}
// One record's ground as the graphs that have it are to take it; `again` said even when it was said before (graphs new since).
void TellGround(std::uint32_t record,bool open,bool again) noexcept {
    if(!GraphsOf().Have(record).any || !aiobstacle::OpenOk())return;   // no such call in this EDF.dll: off, not owed
    const auto said=ground.Set(record,open,again,aiobstacle::Open);
    if(said==aiground::Ledger::Said::failed)groundWhole=true;   // still owed: the whole table gone through again next tick
    else if(said==aiground::Ledger::Said::told && open)++groundOpened;
}
void GroundUnder(const Item& it,bool standing) noexcept {
    const aiground::Change c=aiground::ChangeOf(onPlace ? GraphsOf().Have(it.index) : aiground::Baked{},standing,!onPlace || GraphsOf().n>0);
    if(c.open)TellGround(it.index,true,false);
    if(c.recheck)navchanges::Changed(it.box[0],it.box[1],it.box[2],it.box[3]);
}
// The room's destroyed props to the graphs, by their records, whatever block is loaded here: the soldiers' AI is the host's, and
// the building may have fallen beside a guest far from it. The whole table once a map's graphs are up and after the states
// were cleared (a retry's buildings stand again), then what changed. Other graphs than those last told, or a new run's, are
// told all of it too, and what stands is asked of them (GroundUnder says nothing before they are up).
void GroundStep() {
    if(!onPlace)return;
    // `ground` is kept: the same graph may still be up in a new run, and what the last one opened in it is closed below; on a graph
    // that is new, closing what is shut writes what is there.
    const bool fresh=groundTold.Fresh(GraphsOf().meta,GraphsOf().n,groundRun);
    if(fresh){groundWhole=true;navchanges::GraphChanged();}
    if((!groundWhole && groundAsk.empty()) || !GraphsOf().n)return;
    const auto felled=[](std::int64_t i,const sp::State& s){return sp::BuildFor(table->Template(table->PropAt(static_cast<std::size_t>(i)).tpl),s).destroyed;};
    if(groundWhole) {
        std::vector<std::uint8_t> open(table->Props(),0);
        states.Each([&](std::uint64_t id,const sp::State& s) {
            const std::int64_t i=table->PropNamed(id);
            if(i>=0 && felled(i,s))open[static_cast<std::size_t>(i)]=1;
        });
        for(const auto& kv:blocks)for(const Item& it:kv.second->items)if(!it.isFar && it.fell)open[it.index]=1;   // a guest's own, the room's event on its way
        groundWhole=false;
        int felledNow=0;
        for(std::uint32_t i=0;i<open.size();++i){felledNow+=open[i];TellGround(i,open[i]!=0,true);}
        int standing=0,unknown=0;
        if(fresh)for(const auto& kv:blocks)for(const Item& it:kv.second->items) {
            if(it.isFar || it.st!=St::kPlaced || it.fell || it.build.destroyed)continue;
            ++standing;unknown+=GraphsOf().Have(it.index).all ? 0 : 1;
            GroundUnder(it,true);
        }
        if(fresh)Log("SWPROP ground graphs=%d opened=%d standing=%d not_in_every_graph=%d",GraphsOf().n,felledNow,standing,unknown);
    } else for(const std::uint64_t id:groundAsk) {
        const std::int64_t i=table->PropNamed(id);
        if(i>=0 && felled(i,states.Of(id)))TellGround(static_cast<std::uint32_t>(i),true,false);
    }
    groundAsk.clear();
}
// The obstacle let go: the building was taken down with its block, or fell.
void ObstacleGone(Item& it,bool standing) noexcept {
    if(it.owed){it.owed=false;--obstaclesOwed;}
    if(aiobstacle::Held(it.obstacle)){aiobstacle::Release(it.obstacle);++obstaclesOut;}
    GroundUnder(it,standing);
}
// It is not made anew after all.
void VoxelsGo(Item& it) noexcept {
    if(!it.over)return;
    it.over=false;
    voxel::BuildingOut(VoxelKey(it));
}
// A single whose state builds nothing: destroyed before it was ever here.
void NothingStands(const Block& b,Item& it) noexcept {
    VoxelsGo(it);
    float world[sp::kMostHull*3];
    it.none=true;
    LocalPos(it,it.pos);
    HullOf(it,world,it.box);
    GroundUnder(it,false);
    Log("SWPROP replay id=%llu block=(%d,%d) destroyed=1 none=1",static_cast<unsigned long long>(ItemId(it)),b.key.x,b.key.z);
}

// The object made and attached; a single's state written when it is not the def's, and standing its hull put in the
// AI's worlds (the hull in its own frame under the object's matrix) and the ground under it as the paths take it (GroundUnder).
// False: nothing attached cleanly (an object made all the same is still placed, to be taken down).
bool PlaceOne(Item& it,const ms::Map& map) noexcept {
    if(!ms::IsStructurePreload(it.preload.ptr))return false;
    const unsigned char* const def=it.frag+it.layout.def;
    const unsigned char* const sgo=it.layout.sgo ? it.frag+it.layout.sgo : nullptr;
    double x,dy,z;
    float yaw;
    ItemPlace(it,x,dy,z,yaw);
    float m[16];
    sp::YawMatrix(yaw,it.pos,m);
    const bool ok=ms::Spawn(map,it.preload,it.frag+(it.fragBytes-ms::kCinfoSize),it.frag+it.layout.entry,it.frag+it.layout.record,def,
                            sgo,kOurRecord|it.slot,m,it.object,it.node);
    if(!it.object.ptr)return false;
    it.st=St::kPlaced;
    it.placedTick=tickNo;
    if(it.isFar)return ok;
    auto o=static_cast<unsigned char*>(it.object.ptr);
    if(ok && Readable(o,ms::kObjSpan,true)) {
        if(it.build.destroyed){Put<unsigned char>(o,ms::kObjDestroyed,1);Put<float>(o,ms::kObjHp,0.0f);}
        else if(it.build.hp>=0.0f)Put<float>(o,ms::kObjHp,it.build.hp);
    }
    float world[sp::kMostHull*3];
    const std::uint32_t n=HullOf(it,world,it.box);
    if(ok && !it.build.destroyed && n>=3) {
        it.owed=true;
        ++obstaclesOwed;
    }
    RegObject(it);
    GroundUnder(it,!it.build.destroyed);
    voxel::render::Place turned;
    const bool breaks=ok && !it.build.destroyed && !it.build.omit && origins[TemplateOf(it)]!=nullptr;
    if(breaks && !voxel::render::FromMatrix(m,&turned))
        Log("VOXEL BUILDING refused: slot %u is put down scaled or sheared: [%g %g %g %g | %g %g %g %g | %g %g %g %g | %g %g %g %g]: it stays the stock's",it.slot,
            static_cast<double>(m[0]),static_cast<double>(m[1]),static_cast<double>(m[2]),static_cast<double>(m[3]),static_cast<double>(m[4]),
            static_cast<double>(m[5]),static_cast<double>(m[6]),static_cast<double>(m[7]),static_cast<double>(m[8]),static_cast<double>(m[9]),
            static_cast<double>(m[10]),static_cast<double>(m[11]),static_cast<double>(m[12]),static_cast<double>(m[13]),static_cast<double>(m[14]),static_cast<double>(m[15]));
    else if(breaks) {
        voxel::Placement at;
        at.building=VoxelKey(it);at.record=kOurRecord|it.slot;at.object=o;
        at.renderObject=static_cast<const unsigned char*>(it.preload.ptr)+0xC0;
        std::memcpy(at.pose.position,turned.t,sizeof at.pose.position);std::memcpy(at.pose.rotation,turned.q,sizeof at.pose.rotation);
        at.origin=origins[TemplateOf(it)];
        it.over=false;
        voxel::BuildingIn(at);
    }
    VoxelsGo(it);
    return ok;
}

// A single built from a state it was given (destroyed, parts broken off, hp): what it came out as. destroyed's flag is
// the object's +0x188 (1: slot 15 refuses it, so no collapse is played on it); parts its Preload's (0 when destroyed);
// render the render objects registered (destroyed with a `_gr`: the ground model's); bodies its own in the world.
void LogReplay(const Block& b,const Item& it,bool ok) noexcept {
    auto o=static_cast<unsigned char*>(it.object.ptr);
    const bool read=o && Readable(o,ms::kObjSpan);
    Log("SWPROP replay id=%llu block=(%d,%d) destroyed=%d none=0 flag=%d hp=%.1f omit=0x%llx parts=%llu render=%u bodies=%d ok=%d",
        static_cast<unsigned long long>(ItemId(it)),b.key.x,b.key.z,it.build.destroyed ? 1 : 0,
        read ? At<unsigned char>(o,ms::kObjDestroyed) : -1,read ? static_cast<double>(At<float>(o,ms::kObjHp)) : -1.0,
        static_cast<unsigned long long>(it.build.omit),static_cast<unsigned long long>(ms::PartCount(it.preload.ptr)),
        ms::RenderRegistered(it.preload.ptr),ms::OwnBodies(it.preload.ptr),ok ? 1 : 0);
}

// Attached now (game thread): made again first when its state changed since it was laid out (an event for a prop not
// placed here) or the origin moved (the map shifted under the player since the worker built it).
void Attach(Block& b,Item& it,const ms::Map& map) noexcept {
    it.stood=false;it.waits=0;
    if(!it.isFar) {
        const sp::Build now=BuildNow(it);
        if(now.none) {
            NothingStands(b,it);
            FreeItem(it,map);
            return;
        }
        if(now.omit!=it.build.omit || std::memcmp(it.laid,origin,sizeof origin)!=0)Relay(it,map,table->PropAt(it.index).yaw,now.omit);
        it.build=now;
    } else if(std::memcmp(it.laid,origin,sizeof origin)!=0) {
        Relay(it,map,table->FarAt(it.index).yaw,0);
    }
    const bool ok=PlaceOne(it,map);
    ++sumAttached;
    if(it.st!=St::kPlaced) {
        FreeItem(it,map);
        VoxelsGo(it);
        it.st=St::kFailed;
        Log("SWPROP %s %llu block=(%d,%d): not attached (no object made)",it.isFar ? "far group" : "prop",
            it.isFar ? static_cast<unsigned long long>(it.index) : static_cast<unsigned long long>(ItemId(it)),b.key.x,b.key.z);
        return;
    }
    if(it.isFar){++sumFarIn;Log("SWPROP far in group=%u block=(%d,%d) ok=%d",it.index,b.key.x,b.key.z,ok ? 1 : 0);}
    else if(it.build.destroyed || it.build.omit || it.build.hp>=0.0f)LogReplay(b,it,ok);
}

// Leave no unsampled damage between two periodic watches when crossing a
// tier or block boundary. Read before Delete can hide parts or change HP.
std::uint64_t BrokenParts(const Item& it) noexcept;
void FinalWatch(Item& it) noexcept {
    if(it.fell || it.unseen || it.build.destroyed || !it.preload.ptr || !Records() || !ms::Alive(it.object.ctrl))return;
    const auto* o=static_cast<const unsigned char*>(it.object.ptr);
    if(!Readable(o,ms::kObjSpan) || (At<unsigned char>(o,scene::kObjFlags)&scene::kObjDeleted))return;
    const auto& p=table->PropAt(it.index);
    const bool destroyed=At<unsigned char>(o,ms::kObjDestroyed)!=0;
    const sp::Seen last{destroyed,At<float>(o,ms::kObjHp),destroyed ? 0 : BrokenParts(it)};
    sp::StateEvent ev[2];
    const int n=sp::NewEvents(states.Of(p.id),last,ItemTemplate(it).durability,0.f,ev);
    for(int i=0;i<n;++i){ev[i].id=p.id;Post(p,ev[i]);}
}
// Delete asked (its obstacle let go first); freed once its object expired.
void TakeDown(Item& it,bool anew=false) noexcept {
    if(!it.isFar){it.over=anew;voxel::BuildingOut(VoxelKey(it),anew);}   // out of the draws before its Preload goes
    if(!it.isFar)ObstacleGone(it,!it.fell && !it.build.destroyed);
    it.st=St::kGoing;
    it.unseen=false;
    it.goneAt=GameMs();
    if(!ms::Alive(it.object.ctrl))return;
    auto o=static_cast<unsigned char*>(it.object.ptr);
    if(At<unsigned char>(o,scene::kObjFlags)&scene::kObjDeleted)return;
    scene::DeleteSceneObject(o);
}

// A going item's object expired: let go (true); past kExpireMs still alive: stuck (true, left behind); else false.
bool Expire(Block& b,Item& it,const ms::Map& map) noexcept {
    if(!ms::Alive(it.object.ctrl)) {
        leakedBodies+=ms::OwnBodies(it.preload.ptr);   // its own bodies still in the world (the dtor detached them: 0)
        FreeItem(it,map);
        return true;
    }
    if(GameMs()-it.goneAt<kExpireMs)return false;
    it.st=St::kStuck;
    Log("SWPROP block=(%d,%d) slot %u: its object still alive %llu s after Delete: kept until it goes",b.key.x,b.key.z,it.slot,
        static_cast<unsigned long long>(kExpireMs/1000));
    LeaveBehind(it);
    return true;
}

// --- the blocks ---
// The packs of the block's templates' names (its props' and its far groups'), added to `out`.
void PacksOf(const sw::BlockKey& key,std::vector<int>& out) {
    const sp::Bucket k=table->Find(key),f=table->FarsOf(key);
    std::vector<bool> seen(table->Templates(),false);
    auto add=[&](std::uint16_t t) {
        if(seen[t])return;
        seen[t]=true;
        for(int p:packsOf[t])if(std::find(out.begin(),out.end(),p)==out.end())out.push_back(p);
    };
    for(std::uint32_t i=k.first;i<k.first+k.count;++i)add(table->PropAt(i).tpl);
    for(std::uint32_t i=f.first;i<f.first+f.count;++i)add(table->FarAt(i).tpl);
}
// The block's lease of them. False (logged): a pack could not be asked.
bool AskLease(Block& b) {
    // The stream can publish 100 different keys, but the map pack registry
    // admits 64 simultaneous leases. These keys all use the same catalog.
    if(table->Generated()) {
        if(districtLease<0) {
            std::vector<int> all;
            for(const auto& ids:packsOf)for(const int p:ids)
                if(std::find(all.begin(),all.end(),p)==all.end())all.push_back(p);
            if(!all.empty())districtLease=mappacks::EnsurePacks(all.data(),static_cast<int>(all.size()));
            Log("SWPROP district shared packs=%zu lease=%d",all.size(),districtLease);
        }
        return districtLease>=0;
    }
    std::vector<int> packs;
    PacksOf(b.key,packs);
    b.lease=mappacks::EnsurePacks(packs.data(),static_cast<int>(packs.size()));
    Log("SWPROP lease block=(%d,%d) props=%u fars=%u packs=%zu prefetched=%d%s",b.key.x,b.key.z,table->Find(b.key).count,
        table->FarsOf(b.key).count,packs.size(),b.prefetched ? 1 : 0,b.lease<0 ? " refused" : "");
    return b.lease>=0;
}
// The packs of the blocks round the start (the mission's own player point) opened while the mission still loads:
// no motion foretells the start, so its blocks waited out the packs' opens with the player already looking at them (5.8 s
// of the live run's (0,0), of it 5.2 s the open). Held until the blocks themselves have asked (the first tick with a player: Prefetch).
void LeaseStart() {
    if(table->Generated())return; // a shared lease starts on first approach
    float at[3];
    if(!missionpoint::Player(at)) {
        Log("SWPROP start: the mission names no player point, no packs asked while it loads");
        return;
    }
    std::vector<sw::BlockKey> keys;
    sp::PrefetchBlocks(at[0],at[2],0.0,0.0,sp::LeadParams{},keys);
    std::vector<int> packs;
    for(const sw::BlockKey& k:keys)if(table->Find(k).count)PacksOf(k,packs);
    if(packs.empty())return;
    startLease=mappacks::EnsurePacks(packs.data(),static_cast<int>(packs.size()));
    Log("SWPROP start packs=%zu asked while the mission loads, round (%.0f, %.0f)%s",packs.size(),at[0],at[2],startLease<0 ? " refused" : "");
}
void DropStart() noexcept {
    if(startLease>=0)mappacks::ReleaseLease(startLease);
    startLease=-1;
}

// The block's items and units from the table: a single per prop, a far model per far group, a unit per group (its
// members) and per prop with none.
void Populate(Block& b) {
    const sp::Bucket k=table->Find(b.key),f=table->FarsOf(b.key);
    b.items.resize(std::size_t{k.count}+f.count);
    b.units.resize(f.count);
    std::vector<std::uint32_t> per(f.count,0);
    for(std::uint32_t i=0;i<k.count;++i) {
        Item& it=b.items[i];
        it.index=k.first+i;
        const std::uint32_t g=table->PropAt(it.index).group;
        if(g)++per[g-1-f.first];
    }
    std::uint32_t at=0;
    for(std::uint32_t g=0;g<f.count;++g) {
        Unit& u=b.units[g];
        u.first=at;
        at+=per[g];
        u.farItem=static_cast<std::int32_t>(k.count+g);
        Item& it=b.items[k.count+g];
        it.index=f.first+g;
        it.isFar=true;
        it.unit=g;
    }
    b.members.resize(at);
    for(std::uint32_t i=0;i<k.count;++i) {
        Item& it=b.items[i];
        const sp::Prop& p=table->PropAt(it.index);
        double (&box)[4]=it.foot;
        const bool walls=sp::Hollow(table->Template(p.tpl));
        sp::PropBox(table->Template(p.tpl),p,box);
        if(p.group) {
            const std::uint32_t g=p.group-1-f.first;
            Unit& u=b.units[g];
            b.members[u.first+u.count++]=i;
            it.unit=g;
            u.walls=u.walls || walls;
            sp::Grow(u.box,box);
        } else {
            Unit u;
            u.first=static_cast<std::uint32_t>(b.members.size());
            u.count=1;
            u.walls=walls;
            std::memcpy(u.box,box,sizeof box);
            it.unit=static_cast<std::uint32_t>(b.units.size());
            b.members.push_back(i);
            b.units.push_back(u);
        }
    }
}

Block& NewBlock(const sw::BlockKey& key,bool published) {
    auto b=std::make_unique<Block>();
    b->key=key;
    b->published=published;
    b->prefetched=!published;
    if(published)Published(*b);
    b->since=GameMs();
    Block& r=*b;
    blocks[key]=std::move(b);
    Populate(r);
    impactReplay=true;
    if(!AskLease(r)){r.stage=Stage::kFailed;}
    return r;
}

// A single let go while its block lives: one its state now builds nothing of is marked so (Marks passed it over while it
// was here).
void BackToIdle(const Block& b,Item& it) noexcept {
    if(!it.isFar && !it.none && it.st==St::kIdle && BuildNow(it).none)NothingStands(b,it);
}

// The marks (a far group's member destroyed or broken: §8.3) and the singles that build nothing, from the states.
void Marks(Block& b) {
    if(!b.marksOf.Old(statesGen,voxelMarks))return;
    for(Unit& u:b.units) {
        u.marked=false;
        for(std::uint32_t m=u.first;m<u.first+u.count;++m) {
            Item& it=b.items[b.members[m]];
            const sp::State s=StateOf(it);
            u.marked=u.marked || sp::Marked(s,voxel::VoxelMarked(VoxelKey(it)));
            const bool none=sp::NothingOf(sp::BuildFor(ItemTemplate(it),s).none,it.st==St::kIdle,it.none);
            if(none && !it.none)NothingStands(b,it);
            it.none=none;   // one still here: the room's fall is played on it first (FollowStep), then BackToIdle
        }
    }
}

// The units of props with walls a living body is by (sp::WardNow), in every live block: what stands there whatever the player does.
void WardStep() {
    if(!wardDue && tickNo%sp::kWardTicks)return;
    wardDue=false;
    const std::vector<StreamBody>& bodies=StreamWorldBodies();
    std::vector<sp::WardAsk> asks;
    std::vector<const StreamBody*> by;
    for(auto& kv:blocks) {
        Block& b=*kv.second;
        if(b.stage!=Stage::kActive || !b.published)continue;
        by.clear();
        const double reach=sp::kWardNear+sp::kWardLeave,x0=kv.first.x*sw::kBlock,z0=kv.first.z*sw::kBlock;
        // a building may stand over its block's edge by its own breadth
        const double over=kOverEdge+table->Spill();
        const double in[4]={x0-over,z0-over,x0+sw::kBlock+over,z0+sw::kBlock+over};
        for(const StreamBody& u:bodies)if(sp::PointBoxDistance(u.x,u.z,in)<=reach)by.push_back(&u);
        for(Unit& u:b.units) {
            if(!u.walls)continue;
            double gap=kFarAway;
            for(const StreamBody* const who:by) {
                if(sp::PointBoxDistance(who->x,who->z,u.box)>reach)continue;
                for(std::uint32_t m=u.first;m<u.first+u.count;++m) {
                    const Item& it=b.items[b.members[m]];
                    const double flat=sp::PointBoxDistance(who->x,who->z,it.foot);
                    if(flat>reach || flat>=gap || it.none || !sp::Hollow(ItemTemplate(it)))continue;
                    const sp::Prop& p=table->PropAt(it.index);
                    gap=(std::min)(gap,sp::WardGap(flat,who->y,StreamWorldBaseGround(p.x,p.z)+p.dy+sp::FootprintOf(ItemTemplate(it),p).top));
                }
            }
            if(sp::WardNow(u.warded,gap))asks.push_back({gap,u.isNear ? 0u : u.count,u.warded,&u,false});
            u.warded=false;
        }
    }
    const std::size_t refusedNow=sp::GrantWards(asks);
    if(refusedNow && !wardsRefused)
        Log("SWPROP wards over: %zu groups of buildings by living units are not kept standing, %zu singles are at most (docs/notes/streamworld-props.md 8.4)",refusedNow,sp::kWardMost);
    wardsRefused=refusedNow;
    wardsOn=wardSingles=0;
    for(const sp::WardAsk& a:asks) {
        if(!a.on)continue;
        Unit& u=*static_cast<Unit*>(a.of);
        u.warded=true;u.gap=a.gap;
        ++wardsOn;wardSingles+=a.cost;
    }
}

// Promote actual colliders in predicted impact zones, including locations
// with neither a camera nor a living unit nearby. The stream pins the ground.
// The hold lasts through the strike, even when a block first appears later.
void ImpactStep() noexcept {
    static sp::ImpactAreas batch; // single simulation-thread handoff
    AcquireSRWLockExclusive(&impactLock);
    batch.used=impacts.used;
    std::copy_n(impacts.regions.data(),batch.used,batch.regions.data());
    impacts.used=0;
    ReleaseSRWLockExclusive(&impactLock);
    forecast.Advance(batch,GameMs(),impactReplay);
    impactReplay=false;
    for(unsigned i=0;i<forecast.used;++i) {
        const auto& a=forecast.regions[i];
        if(!a.changed)continue;
        const auto reach=a.radius+kOverEdge+table->Spill();
        const auto lo=sw::BlockOf(a.X()-reach,a.Z()-reach),hi=sw::BlockOf(a.X()+reach,a.Z()+reach);
        for(auto bx=lo.x;bx<=hi.x;++bx)for(auto bz=lo.z;bz<=hi.z;++bz) {
            const auto b=blocks.find({bx,bz});
            if(b==blocks.end())continue;
            for(auto& u:b->second->units)if(u.impactUntil<a.until && a.Touches(u.box))u.impactUntil=a.until;
        }
    }
}

// Each unit's distances and near, each item's want (UnitShow).
// The probe's building (RoomTick): not wanted (taken down), then built but not attached until who is to be in its place is.
struct RoomHold { std::uint64_t off=0,back=0,out=0; } roomHold;   // ids; `out`: the last somebody was put out for
void RoomOver(const char* why) noexcept;
void Wants(Block& b,const sp::NearParams& np) {
    Marks(b);
    const auto now=GameMs();
    const bool holding=now<b.heldUntil;
    for(Unit& u:b.units) {
        if(lead.have) {
            u.dist=LeadDistance(u.box);
            u.distNow=sp::PointBoxDistance(lead.x,lead.z,u.box);
            if(secondLead.have)u.distNow=(std::min)(u.distNow,sp::PointBoxDistance(secondLead.x,secondLead.z,u.box));
        } else u.dist=u.distNow=kFarAway;
        const bool wasNear=u.isNear;
        u.isNear=sp::NearNow(u.isNear,u.dist,np);
        u.prep=lead.have && sp::PrepNow(u.prep,wasNear && !u.isNear,u.distNow,np);
        bool singlesIn=true;
        for(std::uint32_t m=u.first;m<u.first+u.count;++m) {
            const Item& it=b.items[b.members[m]];
            if(it.none || it.st==St::kFailed || it.st==St::kStuck)continue;
            if(it.st!=St::kPlaced)singlesIn=false;
        }
        const bool hasFar=u.farItem>=0;
        const bool farIn=hasFar && b.items[static_cast<std::size_t>(u.farItem)].st==St::kPlaced;
        const bool strike=u.impactUntil>now;
        // One low model per outer lot. Limit these visuals to the surrounding
        // neighbourhood. Simulation and impact pins always take precedence.
        u.visibleFar=!table->Generated() || u.dist<=np.radius+(u.visibleFar ? 1250. : 1024.);
        const sp::Show s=sp::UnitShow(hasFar && u.visibleFar,u.isNear || u.warded || strike,
                                      u.marked,singlesIn,farIn,holding && u.held);
        for(std::uint32_t m=u.first;m<u.first+u.count;++m) {
            Item& it=b.items[b.members[m]];
            const sp::ItemUse use=sp::UseOf(s,it.st==St::kPlaced,u.prep,roomHold.off && ItemId(it)==roomHold.off);
            it.want=use.want;it.prep=use.prep;
            if(!it.want){it.stood=false;it.waits=it.alone=it.putAt=0;}
            it.dist=u.dist;
            it.here=u.distNow<=np.radius;
            it.ward=strike ? 0.0 : u.warded && !u.isNear ? u.gap : -1.0;
        }
        if(hasFar){Item& it=b.items[static_cast<std::size_t>(u.farItem)];it.want=s.farModel;it.dist=u.dist;}
    }
}

// The published block's singles within `near` of the player not placed, counted after the frame's attaches (what the
// frame's draw shows: a prefetched block published this tick is attached in it, a ruin replaces its fallen building in it).
void CountNearMissing(const Block& b,const sp::NearParams& np) noexcept {
    for(const Unit& u:b.units) {
        if(u.distNow>np.radius)continue;
        for(std::uint32_t m=u.first;m<u.first+u.count;++m) {
            const Item& it=b.items[b.members[m]];
            if(it.waits || !sp::NearMissing(it.none,it.st==St::kPlaced,it.st==St::kFailed || it.st==St::kStuck))continue;
            if(!nearMissing)missed=Missed{};
            ++nearMissing;
            ++(it.st==St::kIdle ? missed.idle : it.st==St::kQueued ? missed.queued : it.st==St::kReady ? missed.ready : missed.going);
            if(u.distNow<missed.dist){missed.dist=u.distNow;missed.id=ItemId(it);}
        }
    }
}

// Whether the tick lets go of one more item (freed, or its object's Delete asked), all its steps and blocks counted together.
std::size_t letGo=0;
bool LetGoMore() noexcept { return sp::StepMore(letGo,kTakeDownLeast,TickUs(),TickBudget()); }
// The items not wanted taken down or let go; the going ones waited for. One taken down leaves with the frame the far model or the
// singles in its place came in, however many: only what nobody sees waits for the next tick's share. One placed under another
// origin (the room's moved: its block was let go and is back, BringBack) goes by the share too, and is built again under this one.
bool OtherOrigin(const Item& it) noexcept { return std::memcmp(it.laid,origin,sizeof origin)!=0; }
void Settle(Block& b,const ms::Map& map) noexcept {
    for(Item& it:b.items) {
        switch(it.st) {
        case St::kReady: if(!it.want && !it.prep && LetGoMore()){FreeItem(it,map);++letGo;BackToIdle(b,it);}break;
        case St::kPlaced:
            if(!it.want)TakeDown(it);
            else if(OtherOrigin(it) && LetGoMore()){TakeDown(it,true);it.stood=true;++letGo;}
            break;
        case St::kGoing: if(LetGoMore() && Expire(b,it,map)){++letGo;BackToIdle(b,it);}break;
        default: break;
        }
        if(!it.want)VoxelsGo(it);
    }
}

// One to build or attach, by its own distance to the lead segment (a group's members stand up to its whole breadth apart).
struct Want { double dist; Block* block; Item* item; };
double OwnDist(const Item& it) noexcept {
    return sp::TurnDist(it.isFar || !lead.have ? it.dist : LeadDistance(it.foot),it.ward,
                        static_cast<double>(Cfg().streamWorldPropsNear));
}
// What fell while nobody was there (BringBack), out of the draw already, taken down by the tick's share before anything else is, the
// nearest first: its ruin is built as soon as its object is gone.
void UnseenStep() {
    std::vector<Want> all;
    for(auto& kv:blocks) {
        if(kv.second->stage!=Stage::kActive)continue;
        for(Item& it:kv.second->items)if(it.unseen && it.st==St::kPlaced)all.push_back({OwnDist(it),kv.second.get(),&it});
    }
    if(!all.empty())sp::TakeNearest(all,LetGoMore,[](const Want& w){TakeDown(*w.item);++letGo;});
}

// Every name the batch's templates ask for found now (held until the batch is done). False (logged): one missing. On the
// worker, under its router: a name's first hit loads the model or the collision, the very work the Preloads are built off
// the game thread for. The batch's blocks hold their packs' leases while it runs (Block::inJob).
bool Gate(Job& j) noexcept {
    for(const Job::Need& n:j.needs) {
        mappacks::Ref out{};
        const mappacks::Name asked{n.name->collision ? mappacks::Kind::kCollision : mappacks::Kind::kModel,reinterpret_cast<const wchar_t*>(n.name->name.c_str())};
        const wchar_t* const missing=mappacks::Missing(j.map.resource+ms::kResourceCache,j.map.resource,&asked,1,&out);
        if(missing || !out.ptr) {
            Log("SWPROP %ls is in no open pack nor the map (template %s; the install is broken): its items not built",asked.name,
                table->Template(n.tpl).Name());
            for(mappacks::Ref& h:j.held)ms::DropStrong(h.ctrl);
            j.held.clear();
            return false;
        }
        j.held.push_back(out);   // within the room StartBatch made
    }
    return true;
}

DWORD WINAPI BuildThread(void* arg) {
    Job* const j=static_cast<Job*>(arg);
    if(j->after) {   // one build at a time, in the order asked
        WaitForSingleObject(j->after,INFINITE);
        CloseHandle(j->after);
    }
    const WorkerTurn turn;
    const cullqueue::Take own(j->culling);
    alignas(16) unsigned char router[mappacks::kRouterSize]{};
    j->router=mappacks::RouterUp(router);
    if(j->router) {
        if(Gate(*j))for(Item* it:j->items) {
            LARGE_INTEGER t0;
            QueryPerformanceCounter(&t0);
            it->preload=ms::MakePreload(it->frag+it->layout.mapb,it->frag+it->layout.mapo,j->map.records+it->slot,j->map);
            it->buildUs=UsSince(t0);
        }
        mappacks::RouterDown(router);
    }
    return 0;
}

// The next batch, the `n` first of `want`, laid out (2 us each: whatever the tick has taken) and built on the worker once the batch before
// it is over. False: none out (no slot, no thread, its templates broken).
bool BeginBatch(const ms::Map& map,const Want* want,std::size_t n) {
    Job& job=jobs[(jobFront+jobsOn)%kJobs];
    job.items.clear();job.owners.clear();job.held.clear();job.needs.clear();
    job.items.reserve(n);job.owners.reserve(n);
    std::vector<std::uint16_t> asked;
    asked.reserve(n);
    for(std::size_t i=0;i<n;++i)asked.push_back(TemplateOf(*want[i].item));
    std::sort(asked.begin(),asked.end());
    asked.erase(std::unique(asked.begin(),asked.end()),asked.end());
    for(const std::uint16_t t:asked)for(const sp::NeedName& need:needs[t])job.needs.push_back({&need,t});
    job.held.reserve(job.needs.size());
    for(std::size_t i=0;i<n;++i) {
        Item& it=*want[i].item;
        const Laid laid=LayOut(it,map);
        if(laid==Laid::kNoSlot)break;   // none for the rest either
        if(laid==Laid::kBroken){it.st=St::kFailed;VoxelsGo(it);continue;}
        job.items.push_back(&it);
        job.owners.push_back(want[i].block);
    }
    if(job.items.empty())return false;
    job.map=map;
    job.router=false;
    job.since=GameMs();
    job.after=nullptr;
    const HANDLE self=GetCurrentProcess();
    const bool behind=!jobsOn || DuplicateHandle(self,jobs[(jobFront+jobsOn-1)%kJobs].thread,self,&job.after,0,FALSE,DUPLICATE_SAME_ACCESS);
    job.thread=behind ? threadwatch::MakeWorker(watch,threadwatch::kProps,&BuildThread,&job) : nullptr;
    if(!job.thread) {
        Log("SWPROP CreateThread failed");
        if(job.after)CloseHandle(job.after);
        for(Item* it:job.items)FreeItem(*it,map);
        job.items.clear();job.owners.clear();
        return false;
    }
    if(!jobsOn++)workerSlowSaid=false;
    for(std::size_t i=0;i<job.items.size();++i){job.items[i]->st=St::kQueued;++job.owners[i]->inJob;}
    return true;
}
// The wanted idle items of the leased blocks, then those to be ready ahead, the nearest first: every batch that may be out sent.
void StartBatch(const ms::Map& map) {
    if(jobsOn==kJobs)return;
    std::vector<Want> want;
    for(auto& kv:blocks) {
        Block& b=*kv.second;
        if(b.stage!=Stage::kActive)continue;
        for(Item& it:b.items)
            if(it.st==St::kIdle && (it.want || it.prep) && !it.none)want.push_back({OwnDist(it),&b,&it});
    }
    if(want.empty())return;
    const std::size_t n=(std::min)(want.size(),kJobMost*(kJobs-jobsOn));
    std::partial_sort(want.begin(),want.begin()+static_cast<std::ptrdiff_t>(n),want.end(),
                      [](const Want& a,const Want& c){return sp::BuildFirst(a.item->want,a.dist,c.item->want,c.dist);});
    for(std::size_t i=0;i<n;i+=kJobMost)if(!BeginBatch(map,want.data()+i,(std::min)(kJobMost,n-i)))break;
}

// The front batch off the ring, its thread over.
Job& PopFront() noexcept {
    Job& job=jobs[jobFront];
    jobFront=(jobFront+1)%kJobs;
    if(--jobsOn){jobs[jobFront].since=GameMs();workerSlowSaid=false;}
    return job;
}
bool FrontWithin(double ms) noexcept { return workerend::Within(jobs[jobFront].thread,ms); }
std::size_t builtN=0;      // the worker's since the map was taken, and its time over them (`SWPROP return built=`)
double builtUs=0.0;
// The front batch taken in, once its worker's thread is over; false: not yet (asked again the next tick, never waited for).
bool BatchDone(const ms::Map& map) noexcept {
    if(!workerend::Take(jobs[jobFront].thread))return false;
    Job& job=PopFront();
    cullqueue::Run(job.culling);   // before any of them is attached or let go: a Preload retired is one registered
    for(mappacks::Ref& h:job.held)ms::DropStrong(h.ctrl);
    job.held.clear();
    for(std::size_t i=0;i<job.items.size();++i) {
        Item& it=*job.items[i];
        --job.owners[i]->inJob;
        ++builtN;
        builtUs+=it.buildUs;
        if(ms::IsStructurePreload(it.preload.ptr)){it.st=St::kReady;continue;}
        FreeItem(it,map);
        VoxelsGo(it);
        it.st=St::kFailed;
    }
    job.items.clear();
    job.owners.clear();
    return true;
}

// The tick's budget (all its steps together) and the time it has taken so far.
double TickBudget() noexcept { return static_cast<double>(Cfg().streamWorldPropsTickUs); }
double TickUs() noexcept { return UsSince(tickClock.start); }

// --- who is in the place of a building about to come up ---
// Its collision is its faces: one inside when they come up is shut in for good, and the stock, whose buildings are all there from the
// mission's start, does nothing about it (docs/notes/streamworld-props.md §3.6).
struct OnFoot { std::uint64_t tick=0; unsigned char* human=nullptr; double x=0,y=0,z=0; } onFoot;   // this machine's player (world), alive and on foot
void LookAtPlayer() noexcept {
    if(onFoot.tick==tickNo)return;
    onFoot=OnFoot{tickNo};
    unsigned char* const human=PlayerHuman();
    if(!human || human[kDead] || StreamWorldAboard(human))return;
    const float* const p=reinterpret_cast<const float*>(human+kPosition);
    if(std::isfinite(p[0]+p[1]+p[2]))onFoot=OnFoot{tickNo,human,p[0]+origin[0],p[1]+origin[1],p[2]+origin[2]};
}
double BaseOf(const Item& it) noexcept {
    const sp::Prop& p=table->PropAt(it.index);
    return StreamWorldBaseGround(p.x,p.z)+p.dy;
}
// The buildings and trunks within `reach` of a point that stand, or come up.
std::vector<sp::Solid> SolidsRound(double x,double z,double reach) {
    std::vector<sp::Solid> solid;
    for(const auto& kv:blocks)for(const Unit& u:kv.second->units) {
        if(sp::PointBoxDistance(x,z,u.box)>reach)continue;
        for(std::uint32_t m=u.first;m<u.first+u.count;++m) {
            const Item& o=kv.second->items[kv.second->members[m]];
            const bool stands=o.st==St::kPlaced && !o.build.destroyed && !o.fell;
            if(!stands && (!o.want || o.none || BuildNow(o).destroyed))continue;
            sp::EachSolid(ItemTemplate(o),table->PropAt(o.index),[&](const sp::Footprint& f){solid.push_back({f,stands});});
        }
    }
    return solid;
}
bool FloorAt(double wx,double y,double wz,double& h) noexcept {
    const float x=static_cast<float>(wx-origin[0]),z=static_cast<float>(wz-origin[2]);
    float at=0.f;
    if(earthVisit || onPlace) {
        // A 4 km downward ray can pass the intended surface while a
        // building is attaching and hit an unused pool slab at y=-1200.
        // Only the live block's quantised, edited surface is a candidate.
        float base=0.f;
        int material=0;
        if(!StreamWorldSurfaceAt(x,z,at,base,material) || !std::isfinite(at))return false;
        const float lo[3]={x,at+.3f,z},hi[3]={x,at+2.5f,z};
        float hit[3]{};
        if(MapFixedRay(lo,hi,hit)>=0.f)return false;
    } else if(!MapGroundNear(x,z,static_cast<float>(y-origin[1]),&at,true))return false;
    h=static_cast<double>(at)+origin[1];
    return true;
}
sp::Spot OutRound(double x,double y,double z,const sp::Shape& of=sp::Shape()) {
    return sp::WayOutRound(x,y,z,[&](double reach){return SolidsRound(x,z,reach);},FloorAt,of);
}
// A vehicle moved out of a building's place whole, whoever is aboard: to where its box is clear of what stands, of what comes up and of the
// other vehicles, on ground all of it stands on; one in the air (sp::Aloft) as high as it is. `to`: where its middle went. False: nowhere
// within sp::kVehicleWayMost, or not one that can be (gravity::ShiftVehicle): `why`.
bool PutVehicleOut(const unsigned char* vehicle,double y,sp::Spot& to,const char*& why) {
    float mid[3],half[3];
    if(!gravity::VehicleBox(vehicle,mid,half,&why))return false;
    const sp::Shape of{half[0],half[2],sp::kVehicleAir};
    const double x=mid[0]+origin[0],z=mid[2]+origin[2],bottom=(std::min)(y,static_cast<double>(mid[1])-half[1]+origin[1]);
    double under=0.0;
    const bool found=FloorAt(x,bottom,z,under),aloft=sp::Aloft(bottom,found,under);
    to=sp::WayOutRound(x,y,z,[&](double reach) {
        std::vector<sp::Solid> solid=SolidsRound(x,z,reach);
        for(const StreamBody& o:StreamWorldBodies()) {
            float at[3],size[3];
            if(!o.object || o.object==vehicle || std::hypot(o.x-x,o.z-z)>reach+sp::kWayFirst || !gravity::VehicleBox(o.object,at,size))continue;
            sp::Footprint f;
            f.x=at[0]+origin[0];f.z=at[2]+origin[2];
            f.lo[0]=-size[0];f.hi[0]=size[0];f.lo[1]=-size[2];f.hi[1]=size[2];
            solid.push_back({f,false});
        }
        return solid;
    },[&](double wx,double at,double wz,double& h) {
        if(!aloft)return FloorAt(wx,at,wz,h);
        h=at;
        return true;
    },of,sp::kVehicleWayMost);
    if(!to.ok){why="no way out within 128 m";return false;}
    const float by[3]={static_cast<float>(to.x-x),aloft ? 0.0f : static_cast<float>(to.y+0.1-bottom),static_cast<float>(to.z-z)};
    return gravity::ShiftVehicle(vehicle,by,&why);
}
// A living unit in a building's place put out of it (sp::WayOutRound) by the machine that runs it; false: not one that can be (one aboard a
// vehicle, another machine's, one the gravity gun has, nowhere to go): SWPROP stay says why, once for each and reason. The buildings round the units stand (WardStep), so it was made there, or thrown or flown in.
struct Stay { const void* who=nullptr; const char* why=nullptr; std::uint64_t id=0; } staySaid[16];
std::size_t stayAt=0;
bool Stays(const StreamBody& u,const Item& it,bool vehicle,const char* why) noexcept {
    const Stay s{u.object,why,ItemId(it)};
    for(const Stay& o:staySaid)if(o.who==s.who && o.why==s.why && o.id==s.id)return false;
    staySaid[stayAt++%std::size(staySaid)]=s;
    Log("SWPROP stay id=%llu for=%s at=(%.1f,%.1f,%.1f) why=%s",static_cast<unsigned long long>(s.id),vehicle ? "vehicle" : "unit",u.x,u.y,u.z,why);
    return false;
}
// What gap it takes to let it out; null: somebody on foot. One that cannot be read is as one on foot: it is not moved for that.
voxel::Girth GirthOf(const void* who) noexcept {
    constexpr std::uint32_t kNoBody=0xFFFFFF;
    float half=0.0f,tall=0.0f,mid[3];
    if(!who || gravity::VehicleGirth(who,&half,&tall))return voxel::GirthOf(half,tall);
    gravity::Target t;
    if(!gravity::TargetOf(who,kNoBody,&t) || t.family==::gravmath::Family::human || !gravity::Round(t,mid,&half,&tall))return {};
    return voxel::GirthOf(half,2*tall);
}
bool PutOut(const StreamBody& u,const Item& it) {
    constexpr std::uint32_t kNoBody=0xFFFFFF,kHumanBase=0x2016A98,kVehicleBase=0x2006480;
    if(!u.object || u.player)return Stays(u,it,false,u.player ? "somebody plays it" : "it was not seen this tick");
    const bool vehicle=gravity::IsA(u.object,kVehicleBase);
    if(!OnlineRunsHere(u.object))return Stays(u,it,vehicle,"another machine runs it");
    if(gravity::Holding(u.object))return Stays(u,it,vehicle,"the gravity gun has it, or threw it");
    if(gravity::net::Held(u.object))return Stays(u,it,vehicle,"another player's gravity gun has it, or threw it");
    if(gravity::IsA(u.object,kHumanBase) && StreamWorldAboard(u.object))return Stays(u,it,vehicle,"aboard a vehicle");
    sp::Spot to;
    if(vehicle) {
        const char* why="";
        if(!PutVehicleOut(u.object,u.y,to,why))return Stays(u,it,vehicle,why);
    } else {
        gravity::Target t;
        if(!gravity::TargetOf(u.object,kNoBody,&t))return Stays(u,it,vehicle,"nothing of it that can be moved");
        if(gravity::IsPlayerOrRidden(t))return Stays(u,it,vehicle,"somebody plays or rides it");
        float mid[3],radius=0.0f,tall=0.0f;
        if(!gravity::Round(t,mid,&radius,&tall) && t.family!=::gravmath::Family::human)return Stays(u,it,vehicle,"its size could not be read");
        to=OutRound(u.x,u.y,u.z,sp::RoundOf(radius));
        if(!to.ok)return Stays(u,it,vehicle,"no way out within 512 m");
        const float at[3]={static_cast<float>(to.x-origin[0]),static_cast<float>(to.y-origin[1]+0.1),static_cast<float>(to.z-origin[2])};
        if(!gravity::PutAt(t,at))return Stays(u,it,vehicle,"its controller could not be put there");
    }
    ++sumPutOut;
    roomHold.out=ItemId(it);
    Log("SWPROP out id=%llu for=%s from=(%.1f,%.1f,%.1f) to=(%.1f,%.1f,%.1f)",static_cast<unsigned long long>(ItemId(it)),vehicle ? "vehicle" : "unit",
        u.x,u.y,u.z,to.x,to.y,to.z);
    return true;
}
// Whether the ready item may be attached now. The player on foot in its place is put out of it first, back the way it came (sp::WayOut), else
// by the nearest side; with nowhere to put it, it waits until that is gone, as it does for a vehicle a player is aboard and for another
// machine's player (their own put them out). What is done about the units there: sp::RoomNext.
bool RoomFor(Block& b,Item& it) {
    if(it.isFar || it.stood)return true;
    if(roomHold.back && ItemId(it)==roomHold.back)return false;
    const sp::TemplateView& t=ItemTemplate(it);
    const sp::Build made=BuildNow(it);
    if(!sp::Hollow(t) || made.none || made.destroyed)return true;
    const sp::Prop& p=table->PropAt(it.index);
    const double base=BaseOf(it);
    bool asking=false;     // whether they are shut in is not known yet
    const auto shuts=[&](double x,double y,double z,const void* who) {
        return sp::Shuts(t,p,base,origin,x,y,z,[&](const float at[3]) { const voxel::Room is=voxel::VoxelRoom(VoxelKey(it),at,GirthOf(who));asking=asking || is==voxel::Room::asked;return is; });
    };
    const auto within=[&](const StreamBody& u){return shuts(u.x,u.y,u.z,u.object);};
    const sp::Inside in=sp::WhoIsIn(StreamWorldBodies(),within);
    double x=in.x,z=in.z;
    bool mine=false;   // this machine's player, on foot
    LookAtPlayer();
    const bool me=onFoot.human && shuts(onFoot.x,onFoot.y,onFoot.z,nullptr);
    if(asking){it.looked=tickNo;return false;}     // it stays down and nobody is moved: the answer is a few ticks away
    if(me) {
        mine=true;x=onFoot.x;z=onFoot.z;
        if(!it.waits || std::hypot(x-it.tried[0],z-it.tried[1])>=2.0*sp::kWayStep) {
            it.tried[0]=x;it.tried[1]=z;
            sp::Spot to=sp::WayOut(landed.x,landed.z,x,onFoot.y,z,SolidsRound(x,z,sp::kWayMost+sp::kBodyRadius),FloorAt);
            if(!to.ok)to=OutRound(x,onFoot.y,z);
            const float at[3]={static_cast<float>(to.x-origin[0]),static_cast<float>(to.y-origin[1]+0.1),static_cast<float>(to.z-origin[2])};
            if(to.ok && WarpHuman(onFoot.human,at)) {
                roomHold.out=ItemId(it);
                Log("SWPROP out id=%llu from=(%.1f,%.1f,%.1f) to=(%.1f,%.1f,%.1f) after_ms=%llu",static_cast<unsigned long long>(ItemId(it)),x,onFoot.y,z,
                    to.x,to.y,to.z,static_cast<unsigned long long>(GameMs()-landed.at));
                onFoot.x=to.x;onFoot.y=to.y;onFoot.z=to.z;
                mine=false;
            }
        }
    }
    const ULONGLONG now=GameMs(),waited=it.waits ? now-it.waits : 0;
    const bool person=mine || in.person;
    if(person || !in.unit)it.alone=0;
    else if(!it.alone)it.alone=now;
    const sp::RoomDo next=sp::RoomNext(in.unit,person,it.alone ? static_cast<std::int64_t>(now-it.alone) : -1,it.putAt ? static_cast<std::int64_t>(now-it.putAt) : -1);
    if(next==sp::RoomDo::clear) {
        it.putAt=now;
        for(const StreamBody& u:StreamWorldBodies())if(within(u))PutOut(u,it);
    }
    if(next!=sp::RoomDo::up) {
        it.looked=tickNo;
        if(!it.waits) {
            it.waits=now;
            Log("SWPROP waits id=%llu block=(%d,%d) for=%s at=(%.1f,%.1f)",static_cast<unsigned long long>(ItemId(it)),b.key.x,b.key.z,
                person ? "player" : "unit",x,z);
        }
        return false;
    }
    if(in.unit)++sumCameUp;
    it.alone=it.putAt=0;
    if(it.waits)Log("SWPROP waited id=%llu ms=%llu over=%d",static_cast<unsigned long long>(ItemId(it)),waited,in.unit ? 1 : 0);
    return true;
}
// The wanted ready items of the published blocks attached: those within the near radius of the player now first (sp::AttachLeast of them
// whatever the tick took), then the rest in what the frame has left, the nearest first.
void AttachStep(const ms::Map& map) noexcept {
    std::vector<Want> want;
    for(auto& kv:blocks) {
        Block& b=*kv.second;
        if(b.stage!=Stage::kActive || !b.published)continue;
        for(Item& it:b.items)if(it.st==St::kReady && it.want)want.push_back({OwnDist(it),&b,&it});
    }
    if(want.empty())return;
    std::sort(want.begin(),want.end(),[](const Want& a,const Want& c){
        const auto of=[](const Want& w){return sp::AttachTurn{w.item->here,w.item->waits!=0,w.item->looked,w.dist};};
        return sp::AttachFirst(of(a),of(c));});
    const std::size_t least=sp::AttachLeast(static_cast<std::size_t>(std::count_if(want.begin(),want.end(),[](const Want& w){return w.item->here;})));
    const double budget=TickBudget();
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    for(std::size_t i=0,done=0;i<want.size() && sp::StepMore(done,least,TickUs(),budget);++i) {
        ++done;   // one kept back too: looking for room is the dearer part (WayOut), and its turn comes after the others' (AttachTurn)
        if(!RoomFor(*want[i].block,*want[i].item))continue;
        LARGE_INTEGER t1;
        QueryPerformanceCounter(&t1);
        const std::uint64_t c1=tickClock.rate>0.0 ? crew::threadcpu::Cycles() : 0;
        const Item& it=*want[i].item;
        Attach(*want[i].block,*want[i].item,map);
        const double us=UsSince(t1);
        if(!want[i].block->readySaid)want[i].block->attachUs+=us;
        if(tickClock.rate>0.0 && us>worstAttach.us)
            worstAttach={us,static_cast<double>(crew::threadcpu::Cycles()-c1)/tickClock.rate,TemplateOf(it),it.isFar};
    }
    sumWorstFrameUs=(std::max)(sumWorstFrameUs,UsSince(t0));
}

// The hulls of what stands told to the AI's worlds, as many as its ring takes at once (sp::RingTakes).
void ObstacleStep() noexcept {
    sumAiBehindMs=(std::max)(sumAiBehindMs,aiobstacle::StepBehindMs());
    sumOwedMost=(std::max)(sumOwedMost,obstaclesOwed);
    if(!obstaclesOwed || !sp::RingTakes(aiobstacle::RingRoom()))return;
    for(auto& kv:blocks)
        for(Item& it:kv.second->items) {
            if(!it.owed || OtherOrigin(it))continue;   // the second: about to be taken down
            // The native queue can be full for many frames. A pending
            // owner may already have fallen or expired since attachment,
            // even if its periodic WatchStep has not reached it yet.
            if(it.st!=St::kPlaced || it.fell || it.build.destroyed || !ms::Alive(it.object.ctrl)) {
                ObstacleGone(it,!it.fell && !it.build.destroyed);
                continue;
            }
            auto* const owner=static_cast<const unsigned char*>(it.object.ptr);
            if(!Readable(owner,ms::kObjSpan))continue;
            const bool destroyed=At<unsigned char>(owner,ms::kObjDestroyed)!=0;
            if(destroyed || (owner[scene::kObjFlags]&scene::kObjDeleted)) {
                ObstacleGone(it,!destroyed);
                continue;
            }
            if(!sp::RingTakes(aiobstacle::RingRoom()))return;
            it.owed=false;
            --obstaclesOwed;
            const sp::TemplateView& t=ItemTemplate(it);
            float local[sp::kMostHull*3],m[16];
            const std::uint32_t n=(std::min)(t.hull,sp::kMostHull);
            for(std::uint32_t i=0;i<n;++i)t.HullPoint(i,local+i*3);
            sp::YawMatrix(table->PropAt(it.index).yaw,it.pos,m);
            if(aiobstacle::Register(local,n,m,it.obstacle))++obstaclesIn;
        }
}

// What the player landed beside (sp::kFootReach) built and attached in this tick: the batches out waited for with its own behind them,
// within what is left of the landing's kFeetWaitMs.
double feetMs=0.0;   // this tick's part of it (the probe tells it from a wait nobody meant)
struct Feet { ULONGLONG jump=0; double left=0.0; bool said=false; } feetWait;   // said: that some were left to later
void FeetStep(const ms::Map& map) {
    const unsigned char* const human=PlayerHuman();
    if(!lead.have || !human)return;
    const double y=reinterpret_cast<const float*>(human+kPosition)[1]+origin[1];
    std::vector<Want> feet;
    bool building=false;
    for(auto& kv:blocks) {
        Block& b=*kv.second;
        if(b.stage!=Stage::kActive || !b.published)continue;
        for(const Unit& u:b.units) {
            if(u.distNow>sp::kFootReach)continue;
            for(std::uint32_t m=u.first;m<u.first+u.count;++m) {
                Item& it=b.items[b.members[m]];
                if(!it.want || it.none || (it.st!=St::kIdle && it.st!=St::kQueued && it.st!=St::kReady))continue;
                const double d=sp::PointBoxDistance(lead.x,lead.z,it.foot);
                const double d2=secondLead.have ? sp::PointBoxDistance(secondLead.x,secondLead.z,it.foot) : kFarAway;
                if((std::min)(d,d2)>sp::kFootReach)continue;
                const sp::Prop& p=table->PropAt(it.index);
                const double top=StreamWorldBaseGround(p.x,p.z)+p.dy+sp::FootprintOf(ItemTemplate(it),p).top+sp::kFootReach;
                const double close=(std::min)(y<=top ? d : kFarAway,secondAltitude<=top ? d2 : kFarAway);
                if(close>sp::kFootReach)continue; // each camera can independently fly above it
                feet.push_back({close,&b,&it});
                building=building || it.st!=St::kReady;
            }
        }
    }
    if(feet.empty())return;
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    if(feetWait.jump!=jumpAt)feetWait=Feet{jumpAt,sp::kFeetWaitMs,false};
    const double most=feetWait.left;
    const auto rest=[&]{return most-UsSince(t0)*0.001;};
    std::sort(feet.begin(),feet.end(),[](const Want& a,const Want& c){return a.dist<c.dist;});
    std::vector<Want> idle;
    bool begin=SlotFree();
    for(;building;) {
        std::size_t queued=0;
        idle.clear();
        for(const Want& w:feet){if(w.item->st==St::kIdle)idle.push_back(w);else queued+=w.item->st==St::kQueued ? 1 : 0;}
        const sp::FeetDo next=sp::FeetNext(queued,idle.size(),jobsOn,kJobs,begin,rest());
        if(next==sp::FeetDo::kDone)break;
        if(next==sp::FeetDo::kBegin){begin=BeginBatch(map,idle.data(),(std::min)(kJobMost,idle.size()));continue;}
        if(!FrontWithin(rest()) || !BatchDone(map))break;   // within the landing's own time, no longer
    }
    const double waited=building ? UsSince(t0)*0.001 : 0.0;
    feetMs+=waited;
    if(building)feetWait.left=(std::max)(0.0,rest());
    std::size_t in=0,later=0;
    for(const Want& w:feet) {
        if(w.item->st==St::kReady && RoomFor(*w.block,*w.item)){Attach(*w.block,*w.item,map);++in;}
        else if(w.item->st==St::kIdle || w.item->st==St::kQueued)++later;
    }
    if(in || (later && !feetWait.said))
        Log("SWPROP feet n=%zu later=%zu us=%.0f waited_ms=%.1f of=%.0f limit=%.0f slots=%d after_ms=%llu",in,later,UsSince(t0),waited,most,sp::kFeetWaitMs,
            begin ? 1 : 0,static_cast<unsigned long long>(GameMs()-landed.at));
    feetWait.said=feetWait.said || later;
}

// `SWPROP ready` once every item the published block wants is placed (or cannot be): the ms from the publish.
void ReadyCheck(Block& b) noexcept {
    if(b.readySaid || !b.published || b.stage!=Stage::kActive)return;
    int singles=0,fars=0,skipped=0,failed=0,own=0,obstacles=0,waits=0;
    for(const Item& it:b.items) {
        if(it.st==St::kFailed || it.st==St::kStuck){++failed;continue;}
        if(!it.isFar && it.none){++skipped;continue;}
        if(it.waits){++waits;continue;}   // kept back for one in its place (RoomFor)
        if(it.want && it.st!=St::kPlaced)return;
        if(it.st!=St::kPlaced)continue;
        if(it.isFar)++fars;else ++singles;
        own+=ms::OwnBodies(it.preload.ptr);
        obstacles+=aiobstacle::Held(it.obstacle) ? 1 : 0;
    }
    b.readySaid=true;
    const double readyMs=NowMs()-b.pubMs;
    // own_bodies: the placed items' own bodies (a world-wide body count would take in the terrain's and other blocks'
    // at the same time).
    // ticks: the props' ticks from the publish (a run of stalled frames gives few: the ms then is the game's);
    // jump=1: published within kJumpWindowMs of a jump (no prefetch saw it coming).
    Log("SWPROP ready block=(%d,%d) props=%u singles=%d fars=%d skipped=%d failed=%d ms=%.0f attach_us=%.0f prefetched=%d own_bodies=%d obstacles=%d "
        "ticks=%llu jump=%d waits=%d",b.key.x,b.key.z,table->Find(b.key).count,singles,fars,skipped,failed,readyMs,b.attachUs,b.prefetched ? 1 : 0,own,
        obstacles,static_cast<unsigned long long>(tickNo-b.pubTick),b.pubJump ? 1 : 0,waits);
    ++sumReady;
    sumWorstReadyMs=(std::max)(sumWorstReadyMs,readyMs);
}

// The template's parts a placed single shows broken off (its Preload's hidden parts, by the template part each one is).
std::uint64_t BrokenParts(const Item& it) noexcept {
    const void* const p=it.preload.ptr;
    return sp::BrokenMask(ItemTemplate(it).parts,it.build.omit,ms::PartCount(p),[&](std::uint64_t j){return ms::PartDrawn(p,j);},
                          [&](std::uint64_t j){return ms::PartEntry(p,j);});
}

// --- the stock's destruction, as it happens ---
// Both stock ways to "destroyed" set MapObject +0x188 and at once call the object's slot 14 (+0x70): slot 15 0x125A30 at
// 0x125A4F (the forced / linked destruction) and the hp path 0x1267A0 at 0x126951 (+0x19C reached 0); slot 14 is the
// collapse itself (Structure 0x143530: each part to a CrashModel). Every streamed prop is a MapObject_Structure (the
// factory 0x111C50 casts to it), so its vtable's slot 14 is wrapped: a call that finds +0x188 set on an object whose
// record is ours (kOurRecord | slot) is the fall, noted there (any thread: a small ring under a lock) and taken by the
// tick. The snapshot restore 0x127960 also calls slot 14 but without +0x188 (docs §4.1): not a fall.
// The stock lets such an object go soon after (run 2, 2026-12-14: all six within one 500 ms watch); the event no longer
// waits on a watch that may come after it.
constexpr std::size_t kStructureVtbl=0x176B818,kCollapseSlot=14,kCollapse=0x143530,kFellMost=256;
using CollapseFn=void(__fastcall*)(unsigned char*,void*);
void* nextCollapse=nullptr;
bool collapseHooked=false;
struct Fell { const void* object; std::uint32_t slot; };
SRWLOCK fellLock=SRWLOCK_INIT;
Fell fellRing[kFellMost];
std::size_t fellCount=0;
unsigned fellLost=0;
void __fastcall CollapseHook(unsigned char* o,void* gdi) {
    if(o && At<unsigned char>(o,ms::kObjDestroyed)) {
        const std::uint32_t rec=At<std::uint32_t>(o,kObjRecord);
        if((rec&kRecordTag)==kOurRecord) {
            AcquireSRWLockExclusive(&fellLock);
            if(fellCount<kFellMost)fellRing[fellCount++]=Fell{o,rec&~kRecordTag};
            else ++fellLost;
            ReleaseSRWLockExclusive(&fellLock);
        }
    }
    reinterpret_cast<CollapseFn>(nextCollapse)(o,gdi);
}
// The forced destruction, whoever asks for it (slot 15, from its vtable): of a building that is broken by voxels already it is the
// voxels' to play, all of it falling, and the stock's own collapse does not start beside it (voxel_runtime.h OnDemolished).
constexpr std::size_t kForcedSlot=15,kForced=0x125A30;
using ForcedFn=void(__fastcall*)(unsigned char*,int,unsigned char*);
void* nextForced=nullptr;
void __fastcall ForcedHook(unsigned char* o,int record,unsigned char* gdi) {
    if(!voxel::OnDemolished(o))reinterpret_cast<ForcedFn>(nextForced)(o,record,gdi);
}
bool ForcedKnown(const unsigned char* o) noexcept { return nextForced==image+kForced && At<void*>(At<const unsigned char*>(o,0),kForcedSlot*8)==reinterpret_cast<void*>(&ForcedHook); }
// The hook in (once a map with props is up): false (logged) when the slot is not the stock's nor a chain ending in it.
bool HookCollapse() noexcept {
    if(collapseHooked)return true;
    void** const slot=reinterpret_cast<void**>(image+kStructureVtbl)+kCollapseSlot;
    if(*slot!=image+kCollapse) {
        Log("SWPROP refused: MapObject_Structure slot 14 is %p, not 0x%zx (the destruction could not be recorded)",*slot,kCollapse);
        return false;
    }
    void** const forced=reinterpret_cast<void**>(image+kStructureVtbl)+kForcedSlot;
    if(*forced!=image+kForced) {
        Log("SWPROP refused: MapObject_Structure slot 15 is %p, not 0x%zx (its forced destruction)",*forced,kForced);
        return false;
    }
    const edf::VtableHook both[]={{slot,reinterpret_cast<void*>(&CollapseHook),&nextCollapse},{forced,reinterpret_cast<void*>(&ForcedHook),&nextForced}};
    collapseHooked=edf::ChainVtableSlots(both,std::size(both));
    if(!collapseHooked)Log("SWPROP refused: MapObject_Structure slots 14 and 15 could not be hooked (the destruction could not be recorded)");
    return collapseHooked;
}
// The stock's forced destruction (slot 15 0x125A30 with the GDI flags 4, as terrain_props.cpp).
constexpr std::size_t kObjDurability=0x19C;
const unsigned char kForcedHead[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x80,0xB9,0x88,0x01,0x00,0x00,0x00};
// The destroyed's GDI (terrain_props.cpp Impact: centre +0x30, direction +0x40, damage +0x50, radius +0x58, flags +0x60,
// contacts +0x78, count +0x80 / +0x88; a contact: position, +0xC 1, +0x20 its id).
void ForceDestroy(unsigned char* o,const float* at) noexcept {
    alignas(16) unsigned char gdi[0x90]{};
    alignas(16) unsigned char contact[0x30]{};
    std::memcpy(gdi+0x30,at,12);
    Put<float>(gdi,0x3C,1.0f);
    const float down[3]={0.0f,-1.0f,0.0f};
    std::memcpy(gdi+0x40,down,12);
    Put<float>(gdi,0x50,1.0f);
    Put<float>(gdi,0x58,1.0f);
    Put<std::uint16_t>(gdi,0x60,4);
    std::memcpy(contact,at,12);
    Put<float>(contact,0xC,1.0f);
    Put<std::uint32_t>(contact,0x20,0xFFFFFFFFu);
    Put<unsigned char*>(gdi,0x78,contact);
    Put<std::size_t>(gdi,0x80,1);
    Put<std::size_t>(gdi,0x88,1);
    reinterpret_cast<ForcedFn>(At<void**>(o,0)[kForcedSlot])(o,At<std::int32_t>(o,kObjRecord),gdi);
    Put<float>(o,kObjDurability,0.0f);
}

// The falls noted since the last tick: each item (its slot, its object) marked fell, its obstacle let go and its destroyed
// event posted: the host's numbered, a guest's reported to the host. A streamed prop is not in the stock's net group, so
// its kill message is never sent (0x7746C0 wants the net descriptor +0x18) and every other machine drops the damage of an
// attacker it does not own (0x1267E6..0x126803): the machine whose shot felled it is the only one that saw it fall.
void TakeFalls() noexcept {
    Fell got[kFellMost];
    std::size_t n=0;
    unsigned lost=0;
    AcquireSRWLockExclusive(&fellLock);
    n=fellCount;
    std::memcpy(got,fellRing,n*sizeof(Fell));
    fellCount=0;
    lost=fellLost;
    fellLost=0;
    ReleaseSRWLockExclusive(&fellLock);
    if(lost)Log("SWPROP %u falls not noted (more than %zu in a frame): read by the watch instead",lost,kFellMost);
    for(std::size_t i=0;i<n;++i) {
        Item* hit=nullptr;
        Block* in=nullptr;
        for(auto& kv:blocks) {
            for(Item& it:kv.second->items)
                if(!it.isFar && it.slot==got[i].slot && it.object.ptr==got[i].object){hit=&it;break;}
            if(hit){in=kv.second.get();break;}
        }
        if(!hit || hit->fell)continue;
        hit->fell=true;
        const sp::Prop& tp=table->PropAt(hit->index);
        const bool held=aiobstacle::Held(hit->obstacle);
        ObstacleGone(*hit,false);
        Log("SWPROP fell id=%llu block=(%d,%d) obstacle=%d",static_cast<unsigned long long>(tp.id),in->key.x,in->key.z,held ? 1 : 0);
        sp::StateEvent ev[2];
        const int k=sp::NewEvents(states.Of(tp.id),sp::Seen{true,0.0f,0},ItemTemplate(*hit).durability,kHpStep,ev);
        for(int j=0;j<k;++j){ev[j].id=tp.id;Post(tp,ev[j]);}
    }
}

// A fallen single the stock let go (its object gone, its Preload detached with it: the `_gr` ground gone too): its old
// pair retired and, wanted, built again in its end state (the ruin) and attached in this same tick, so the frame's draw
// has the ruin where the building stood (§3.6: no frames of nothing between the stock's object and ours). Built here on
// the game thread like Relay (MakePreload runs on any thread; the block's lease keeps its packs open).
void Succeed(Block& b,Item& it,const ms::Map& map) {
    Log("SWPROP let go id=%llu block=(%d,%d) fell=1 (its object went without our Delete)",
        static_cast<unsigned long long>(table->PropAt(it.index).id),b.key.x,b.key.z);
    ObstacleGone(it,false);
    leakedBodies+=ms::OwnBodies(it.preload.ptr);   // as Expire: its own bodies still in the world (the dtor detached them: 0)
    FreeItem(it,map);
    BackToIdle(b,it);
    if(!it.want || it.none)return;
    const Laid laid=LayOut(it,map);
    if(laid==Laid::kNoSlot)return;   // idle: the batch takes it once a slot is free
    if(laid==Laid::kBroken){it.st=St::kFailed;VoxelsGo(it);return;}
    it.preload=BuildHere(it,map);
    it.st=St::kReady;
    Attach(b,it,map);   // no Preload: not attached, failed (logged)
}
// Every tick: the published block's fallen singles the stock let go since the last, replaced (Succeed).
void FallStep(Block& b,const ms::Map& map) {
    for(Item& it:b.items)
        if(!it.isFar && it.fell && it.st==St::kPlaced && !ms::Alive(it.object.ctrl))Succeed(b,it,map);
}

sp::Fall RoomFall(const Item& it) noexcept {
    const sp::Standing here{it.none,it.fell,it.build.destroyed,it.st==St::kReady || it.st==St::kQueued,it.st==St::kPlaced};
    return sp::FallOf(states.Of(table->PropAt(it.index).id),here);
}
// The room holds a standing single destroyed (another machine's shot felled it): it falls here too, the stock way, once.
// Each block looked at when the states changed, and again until its singles still being built are placed.
void FollowStep(Block& b) noexcept {
    if(b.followed==statesGen)return;
    static const bool code=Matches(kForced,kForcedHead,sizeof kForcedHead);
    bool wait=false;
    for(Item& it:b.items) {
        if(it.isFar || it.unseen)continue;   // (UnseenStep's)
        const sp::Prop& tp=table->PropAt(it.index);
        const sp::Fall fall=RoomFall(it);
        if(fall==sp::Fall::kWait)wait=true;
        if(fall!=sp::Fall::kNow)continue;
        if(!ms::Alive(it.object.ctrl))continue;
        auto o=static_cast<unsigned char*>(it.object.ptr);
        if(!Readable(o,ms::kObjSpan) || At<unsigned char>(o,ms::kObjDestroyed))continue;
        // Broken by voxels here too, the host's events bring it down as they did there; till they have, it is not the stock's to fell.
        // The host has nobody to wait for: its own say it, and are asked to (OnDemolished).
        if(voxel::VoxelMarked(VoxelKey(it)) && !OnlineHostOnly()){wait=true;continue;}
        if(!code || !ForcedKnown(o)) {
            Log("SWPROP id=%llu stands though the room has it destroyed: slot 15 is not 0x125A30",static_cast<unsigned long long>(tp.id));
            continue;
        }
        Log("SWPROP follows the room's fall id=%llu block=(%d,%d)",static_cast<unsigned long long>(tp.id),b.key.x,b.key.z);
        ForceDestroy(o,it.pos);
    }
    if(!wait)b.followed=statesGen;
}

// The published block's placed singles read (a share a tick, all of them every kWatchTicks) and the changes posted. A prop fallen here
// (every machine: the stock plays the fall on each) lets its obstacle go.
void WatchStep(Block& b,const ms::Map& map) {
    const bool records=Records();
    for(std::size_t share=sp::WatchShare(b.items.size(),kWatchTicks);share;--share) {
        if(b.watchNext>=b.items.size())b.watchNext=0;
        Item& it=b.items[b.watchNext++];
        if(it.isFar || it.unseen || it.st!=St::kPlaced)continue;
        if(!ms::Alive(it.object.ctrl)) {
            // Gone without our Delete. A fallen one is FallStep's (every tick, this one's before here); one that did not
            // fall going is not explained: said (the analyzer fails it).
            if(it.fell){Succeed(b,it,map);continue;}
            Log("SWPROP let go id=%llu block=(%d,%d) fell=0 (its object went without our Delete)",
                static_cast<unsigned long long>(table->PropAt(it.index).id),b.key.x,b.key.z);
            TakeDown(it);
            continue;
        }
        auto o=static_cast<unsigned char*>(it.object.ptr);
        if(!Readable(o,ms::kObjSpan))continue;
        if(voxel::VoxelStands(VoxelKey(it)))continue;   // what is left of it is the voxels' to tell, till nothing is
        const sp::Prop& tp=table->PropAt(it.index);
        const bool destroyed=At<unsigned char>(o,ms::kObjDestroyed)!=0;
        if(destroyed && (it.owed || aiobstacle::Held(it.obstacle))) {
            ObstacleGone(it,false);
            Log("SWPROP obstacle gone id=%llu block=(%d,%d) why=destroyed",static_cast<unsigned long long>(tp.id),b.key.x,b.key.z);
        }
        if(!records)continue;
        const sp::Seen seen{destroyed,At<float>(o,ms::kObjHp),destroyed ? 0 : BrokenParts(it)};
        sp::StateEvent ev[2];
        const int n=sp::NewEvents(states.Of(tp.id),seen,ItemTemplate(it).durability,kHpStep,ev);
        for(int i=0;i<n;++i){ev[i].id=tp.id;Post(tp,ev[i]);}
    }
}

// The block's items are let go from the next step on, a share a tick (TeardownStep): a block of 1448 singles in one took 15 ms.
void BeginTeardown(Block& b) noexcept {
    int placed=0,obstacles=0;
    for(Item& it:b.items) {
        VoxelsGo(it);
        if(it.st!=St::kPlaced)continue;
        ++placed;
        obstacles+=aiobstacle::Held(it.obstacle) ? 1 : 0;
    }
    Log("SWPROP teardown block=(%d,%d) from=%s deleted=%d obstacles_released=%d",b.key.x,b.key.z,StageName(b.stage),placed,obstacles);
    b.stage=Stage::kTearing;
    b.since=GameMs();
    b.tornTick=tickNo;
    b.tornPlaced=placed>0;
    b.tear=sp::TearWalk{};
}

// A block being let go wanted again (published, or in the prefetch's reach): live at once with what it still has. Its lease is held to
// the teardown's very end, so its packs are open; one that never had them asks anew. The states are gone through again: what the room
// had fall meanwhile is what is left of it at once (RuinAtOnce), and what that is nothing of is not built (Marks).
void BringBack(Block& b) {
    int stands=0,built=0,going=0,other=0,felled=0;
    for(Item& it:b.items) {
        it.st=sp::BackSt(it.st);
        if(!it.isFar && sp::RuinAtOnce(it.st,RoomFall(it))){ms::LeaveCulling(it.preload.ptr);it.unseen=true;++felled;}
        stands+=it.st==St::kPlaced ? 1 : 0;
        built+=it.st==St::kReady || it.st==St::kQueued ? 1 : 0;
        if(it.st==St::kGoing){++going;it.stood=true;}
        other+=it.st==St::kPlaced && OtherOrigin(it) ? 1 : 0;
    }
    Log("SWPROP back block=(%d,%d) after_ms=%llu stand=%d built=%d going=%d other_origin=%d felled=%d leased=%d",b.key.x,b.key.z,
        static_cast<unsigned long long>(GameMs()-b.since),stands,built,going,other,felled,b.leased ? 1 : 0);
    b.stage=Stage::kActive;
    wardDue=true;
    b.since=GameMs();
    b.marksOf.Forget();
    b.followed=0;
    b.out=false;
    if(b.leased)return;
    const int old=b.lease;
    b.stage=AskLease(b) ? Stage::kLeasing : Stage::kFailed;
    if(old>=0)mappacks::ReleaseLease(old);
}

// True once the block's record can go (every item let go or stuck); false: still waiting (the worker, an object).
bool TeardownStep(Block& b,const ms::Map& map) noexcept {
    const bool taken=b.tear.Step(b.items.size(),GameMs()<b.heldUntil,[&b](std::size_t i){return b.items[i].st;},
                                 [&b](std::size_t i){return b.units[b.items[i].unit].held;},LetGoMore,[&b,&map](std::size_t i) {
        Item& it=b.items[i];
        if(it.st==St::kPlaced)TakeDown(it);else FreeItem(it,map);
        ++letGo;
    });
    if(b.inJob)return false;
    bool waiting=!taken;
    const long long leakedBefore=leakedBodies;
    for(Item& it:b.items) {
        if(it.st!=St::kGoing)continue;
        if(LetGoMore() && Expire(b,it,map))++letGo;
        else waiting=true;
    }
    if(waiting)return false;
    for(Item& it:b.items)if(it.st!=St::kStuck && it.st!=St::kIdle)FreeItem(it,map);
    if(b.lease>=0){mappacks::ReleaseLease(b.lease);b.lease=-1;}
    int stuckItems=0;
    for(const Item& it:b.items)stuckItems+=it.st==St::kStuck ? 1 : 0;
    Log("SWPROP gone block=(%d,%d) items=%zu ms=%llu own_bodies=%lld stuck=%d",b.key.x,b.key.z,b.items.size(),
        static_cast<unsigned long long>(GameMs()-b.since),leakedBodies-leakedBefore,stuckItems);
    ++sumTorn;
    // Flown away from, so the same way round goes again (the probe picks what it destroys by it). Not the block's leaving the stream alone:
    // one that stays within the prefetch's reach is brought back with all that stood in it (`SWPROP back`), lap after lap. Nor one left by
    // a jump, the tour round the far corners before the flight.
    if(sp::FlownFrom(b.tornPlaced,jumpAt,b.since,kJumpWindowMs))++recycles[b.key];
    return true;
}

// --- the tick's parts ---
void TakeHooks() noexcept {
    std::vector<Hook> got;
    AcquireSRWLockExclusive(&hookLock);
    got.swap(hooks);
    ReleaseSRWLockExclusive(&hookLock);
    for(const Hook& h:got) {
        if(earthVisit) {
            earthVisit->live.Observe(h.key,h.in);
            earthVisit->replay.Observe(h.key,false);
        }
        if(h.in) {
            if(!originKnown || origin[0]!=h.origin[0] || origin[1]!=h.origin[1] || origin[2]!=h.origin[2]) {
                if(originKnown)Log("SWPROP the origin moved (%.2f %.2f %.2f -> %.2f %.2f %.2f): what was laid out before is taken down and built again here",
                                   origin[0],origin[1],origin[2],h.origin[0],h.origin[1],h.origin[2]);
                std::memcpy(origin,h.origin,sizeof origin);
                originKnown=true;
                // Held, one being let go would stand on where the old origin had it, seen where the player now is.
                for(auto& kv:blocks)kv.second->heldUntil=0;
            }
            if(!table || (earthVisit && earthVisit->draining) || !table->Prepare(h.key))continue;
            auto it=blocks.find(h.key);
            if(it==blocks.end()){NewBlock(h.key,true);continue;}
            Block& b=*it->second;
            if(b.stage==Stage::kTearing)BringBack(b);
            if(!b.published){b.published=true;Published(b);b.readySaid=false;b.attachUs=0.0;}
        } else {
            auto it=blocks.find(h.key);
            if(it==blocks.end())continue;
            Block& b=*it->second;
            b.published=false;
            if(b.stage!=Stage::kTearing)BeginTeardown(b);
        }
    }
}

// What stood near the player when it jumped away stays for kHoldMs (isNear: the last tick's, where it was), a block let go in this very
// tick, before the jump was seen, too (sp::HoldAnew). Not one that stands under another origin (TakeHooks): seen where the player goes.
void HoldNear(ULONGLONG now) noexcept {
    for(auto& kv:blocks) {
        Block& b=*kv.second;
        if(!sp::HoldAnew(b.stage==Stage::kActive,b.stage==Stage::kTearing,b.tornTick==tickNo))continue;
        if(std::none_of(b.units.begin(),b.units.end(),[](const Unit& u){return u.isNear;}))continue;
        for(Unit& u:b.units) {
            u.held=u.isNear;
            for(std::uint32_t m=u.first;u.held && m<u.first+u.count;++m) {
                const Item& it=b.items[b.members[m]];
                u.held=it.st!=St::kPlaced || !OtherOrigin(it);
            }
        }
        b.heldUntil=now+sp::kHoldMs;
    }
}
// The player back where it last jumped away from: how long what is within `near` of it, and within kCloseReach, stands without its
// building or its collision (BackStep, `SWPROP return`). Only measured in debug runs or with the probe on.
bool Measured() noexcept;
struct Leaving { double x=0.0,z=0.0; ULONGLONG at=0; } leaving;
struct Return { bool on=false; ULONGLONG at=0,away=0,buildingAt=0,bodyAt=0,closeAt=0; double d=0.0; int first=-1,nearby=0,close=0,held=0; ULONGLONG heldAt=0; int ticks=0,closeTicks=0; double us=0.0,cpu=0.0,cpuMost=0.0,builtUs=0.0; std::size_t built=0; } returned;
void BackSay(bool whole) noexcept {
    const auto ms=[](ULONGLONG t){return static_cast<unsigned long long>(t ? t-returned.at : 0);};
    // held: of the missing those only kept back for somebody in their place (RoomFor), and until when the last of them was; missing_ms the
    // others' (bodies_ms and close_ms everybody's)
    Log("SWPROP return away_ms=%llu d=%.0f near=%d missing=%d missing_ms=%llu bodies_ms=%llu close=%d close_ms=%llu whole=%d held=%d held_ms=%llu "
        "ticks=%d close_ticks=%d tick_us=%.0f tick_cpu_us=%.0f tick_cpu_max_us=%.0f built=%zu build_us=%.0f",
        static_cast<unsigned long long>(returned.away),returned.d,returned.nearby,returned.first,ms(returned.buildingAt),ms(returned.bodyAt),
        returned.close,ms(returned.closeAt),whole ? 1 : 0,returned.held,ms(returned.heldAt),
        returned.ticks,returned.closeTicks,returned.us,tickClock.rate>0.0 ? returned.cpu : -1.0,tickClock.rate>0.0 ? returned.cpuMost : -1.0,
        builtN-returned.built,builtUs-returned.builtUs);
    returned.on=false;
}
void BackBegin(double fromX,double fromZ,double x,double z,ULONGLONG now) noexcept {
    if(!Measured())return;
    if(returned.on)BackSay(false);
    const double radius=static_cast<double>(Cfg().streamWorldPropsNear);
    if(leaving.at && std::hypot(x-leaving.x,z-leaving.z)<=radius) {
        returned=Return{};
        returned.on=true;returned.at=now;returned.away=now-leaving.at;returned.d=std::hypot(x-fromX,z-fromZ);
    }
    leaving=Leaving{fromX,fromZ,now};
}

// The player (world) and the lead segment; the blocks ahead made ready; the records of blocks never published, now out
// of reach, let go.
void Prefetch() noexcept {
    lead.have=secondLead.have=false;
    unsigned char* const human=PlayerHuman();
    if(!human || !originKnown || !Readable(human,kPosition+12))return;
    const float* const p=reinterpret_cast<const float*>(human+kPosition);
    const double wx=static_cast<double>(p[0])+origin[0],wz=static_cast<double>(p[2])+origin[2];
    const ULONGLONG now=GameMs();
    double jumped=0.0;
    const sp::Motion was=motion;
    const sp::Moved moved=sp::TrackMotion(motion,wx,wz,now,sp::MotionParams{},&jumped);
    if(moved==sp::Moved::kJump || moved==sp::Moved::kStart) {
        jumpAt=now;
        jumpD=jumped;
        landed=Landed{wx,wz,now};
        Log("SWPROP jump d=%.0f to=(%.0f,%.0f) why=%s",jumped,wx,wz,moved==sp::Moved::kStart ? "start" : "moved");
        if(moved==sp::Moved::kJump){HoldNear(now);BackBegin(was.x,was.z,wx,wz,now);}
    }
    sp::NearParams np;
    np.radius=static_cast<double>(Cfg().streamWorldPropsNear);
    lead.have=true;
    lead.x=wx;lead.z=wz;
    sp::LeadPoint(wx,wz,motion.vx,motion.vz,np,lead.ax,lead.az);
    // In split screen, the second local player has a full surrounding
    // neighbourhood and an independent velocity, not just an AI ward.
    unsigned char* players[2]{};
    const int n=LocalPlayers(players,2);
    for(int i=0;i<n;++i) {
        const auto* other=players[i];
        if(other==human || !other || !Readable(other,kPosition+12))continue;
        const auto* q=reinterpret_cast<const float*>(other+kPosition);
        const double x=double(q[0])+origin[0],z=double(q[2])+origin[2];
        if(!std::isfinite(x+z+q[1]) || std::fabs(x)>=sp::kMostCoord || std::fabs(z)>=sp::kMostCoord)continue;
        secondLead.have=true;secondLead.x=x;secondLead.z=z;secondAltitude=double(q[1])+origin[1];
        sp::TrackMotion(secondMotion,x,z,now,sp::MotionParams{});
        sp::LeadPoint(x,z,secondMotion.vx,secondMotion.vz,np,secondLead.ax,secondLead.az);
        break;
    }
    if(!secondLead.have)secondMotion={};
    const auto extend=[&](const sp::LeadParams& lp,std::vector<sw::BlockKey>& keys) {
        if(!secondLead.have)return;
        std::vector<sw::BlockKey> extra;
        sp::PrefetchBlocks(secondLead.x,secondLead.z,secondMotion.vx,secondMotion.vz,lp,extra);
        for(const auto& k:extra)
            if(std::find(keys.begin(),keys.end(),k)==keys.end())keys.push_back(k);
    };
    sp::LeadParams lp;
    std::vector<sw::BlockKey> want;
    sp::PrefetchBlocks(wx,wz,motion.vx,motion.vz,lp,want);
    extend(lp,want);
    unsigned cooked=0;
    for(const sw::BlockKey& k:want) {
        const auto had=blocks.find(k);
        if(had!=blocks.end()) {
            if(had->second->stage==Stage::kTearing)BringBack(*had->second);
            continue;
        }
        if(table->Generated()) {
            // Cold look-ahead must not consume an entire frame on a jump.
            // Ground already published is handled first in TakeHooks.
            if(table->Vacant(k) || (cooked && TickUs()>=TickBudget()*.45))continue;
            ++cooked;
        }
        if(table->Prepare(k))NewBlock(k,false);
    }
    DropStart();   // the blocks hold what they want of it now
    sp::LeadParams wide=lp;
    wide.reach+=kDropMargin;
    std::vector<sw::BlockKey> keep;
    sp::PrefetchBlocks(wx,wz,motion.vx,motion.vz,wide,keep);
    extend(wide,keep);
    for(auto& kv:blocks) {
        Block& b=*kv.second;
        if(b.published || b.stage==Stage::kTearing)continue;
        if(std::find(keep.begin(),keep.end(),kv.first)!=keep.end()){b.out=false;continue;}
        if(!b.out){b.out=true;b.outAt=now;}
        if(moved==sp::Moved::kJump || now-b.outAt>=kDropMs)BeginTeardown(b);   // a jump left it behind for good
    }
}

void Summary() noexcept {
    const ULONGLONG now=GameMs();
    if(now-summaryAt<kSummaryMs)return;
    summaryAt=now;
    int counts[4]{};
    std::size_t singles=0,fars=0,going=0,obstacles=0;
    std::size_t houses=0,trees=0,atImpact=0;
    for(const auto& kv:blocks) {
        ++counts[static_cast<int>(kv.second->stage)];
        for(const Item& it:kv.second->items) {
            if(it.st==St::kPlaced)++(it.isFar ? fars : singles);
            if(!it.isFar && it.st==St::kPlaced && !it.fell && !it.unseen && !it.build.destroyed) {
                ++(ItemTemplate(it).stems ? trees : houses);
                if(kv.second->units[it.unit].impactUntil>now)++atImpact;
            }
            if(it.st==St::kGoing)++going;
            if(aiobstacle::Held(it.obstacle))++obstacles;
        }
    }
    if(table->Generated() && Cfg().debug)
        Log("SWPROP district houses=%zu trees=%zu lod=%zu support=%u nearby=%zu split=%d",
            houses,trees,fars,forecast.used,atImpact,secondLead.have ? 1 : 0);
    Log("SWPROP summary blocks leasing=%d live=%d tearing=%d failed=%d stuck=%zu singles=%zu fars=%zu going=%zu attached=%d awayin=%d "
        "ready=%d worst_ready_ms=%.0f worst_frame_us=%.0f torn=%d events=%d states=%zu obstacles_live=%zu obstacles_in=%lld "
        "obstacles_out=%lld ground_opened=%lld leaked_bodies=%lld near_miss_frames=%d near_miss_most=%d retired=%zu retired_freed=%zu retired_culled=%zu "
        "wards=%zu ward_singles=%zu wards_refused=%zu put_out=%d came_up=%d obstacles_owed=%d owed_most=%d "
        "ai_behind_ms=%.0f",
        counts[0],counts[1],counts[2],counts[3],left.Size(),singles,fars,going,sumAttached,sumFarIn,sumReady,sumWorstReadyMs,
        sumWorstFrameUs,sumTorn,sumEvents,states.Count(),obstacles,obstaclesIn,obstaclesOut,groundOpened,leakedBodies,sumNearMissFrames,sumNearMissMost,retired.Size(),retiredFreed,retiredCulled,
        wardsOn,wardSingles,wardsRefused,sumPutOut,sumCameUp,obstaclesOwed,sumOwedMost,sumAiBehindMs);
    sumPutOut=sumCameUp=sumOwedMost=0;
    sumAiBehindMs=0.0;
    sumReady=sumTorn=sumEvents=sumAttached=sumFarIn=sumNearMissFrames=sumNearMissMost=0;
    sumWorstReadyMs=sumWorstFrameUs=0.0;
}

// Everything let go (game thread, no step on): a scene's end before the map is freed, a retry on the same map. What has no
// object any more is freed here and now, the draws that may hold it waited out; the rest once its object went (LeftStep).
void LetGoAll(const char* why) noexcept {
    const ms::Map map=ms::MapNow();
    const bool open=LaidInOpen(map);
    // Waited out, however long (a scene's end or a new map's start, not play): the workers read the map that goes next.
    while(jobsOn) {
        workerend::WaitOver(jobs[jobFront].thread);
        Job& job=PopFront();
        cullqueue::Drop(job.culling);
        job.items.clear();job.owners.clear();
        if(open)for(mappacks::Ref& h:job.held)ms::DropStrong(h.ctrl);
        job.held.clear();
    }
    DropStart();
    std::size_t held=0;
    for(auto& kv:blocks) {
        Block& b=*kv.second;
        for(Item& it:b.items) {
            held+=it.preload.ctrl ? 1 : 0;
            if(aiobstacle::Held(it.obstacle))aiobstacle::Release(it.obstacle);   // it owns its own hull alone: the AI's world may be gone
            if(!it.isFar)voxel::BuildingOut(VoxelKey(it));
            LeaveBehind(it);
        }
        if(b.lease>=0)mappacks::ReleaseLease(b.lease);
    }
    const std::size_t had=blocks.size();
    blocks.clear();
    RegClearAll();
    if(table)table->LeaveAll();
    forecast.used=0;impactReplay=false;
    if(districtLease>=0){mappacks::ReleaseLease(districtLease);districtLease=-1;}
    AcquireSRWLockExclusive(&impactLock);
    impacts.used=0;
    ReleaseSRWLockExclusive(&impactLock);
    if(open) {
        LeftStep(map);
        std::uint64_t fences=0;
        RenderFencesPassed(fences);
        retiredFreed+=retired.Settle(fences,LeaveNow,WaitRenderFence,FreeRetired);
    } else LoseLeft(why);
    if(had)Log("SWPROP %s: %zu blocks, %zu Preloads let go, waiting for their objects=%zu for the draw=%zu",why,had,held,left.Size(),retired.Size());
    retiredFreed=retiredCulled=0;
    retireFullSaid=false;
    slotsOutSaid=false;
    obstaclesIn=obstaclesOut=groundOpened=leakedBodies=0;
    obstaclesOwed=0;
    wardsOn=wardSingles=wardsRefused=0;
    wardDue=true;
    recycles.clear();
    for(Stay& s:staySaid)s=Stay{};
    RoomOver("the scene is over");   // the probe's building went with its table: its id may be another's in the next
}
// Native pack indexes are registered on the game thread only. A geographic
// handover retains the current physics origin and does not reuse the
// mission's starting position for speculative resource leases.
void InstallTable(const std::vector<std::string>& packs,EarthRead* prepared=nullptr) noexcept {
    acceptingImpacts.store(bool(table),std::memory_order_release);
    if(prepared) {
        mappacks::ActivatePlacePacks(*prepared->index);
        prepared->models.Exchange();
    } else {
        mappacks::PlacePacks(packs);
        needs.clear();packsOf.clear();meshPack.clear();singleViews.clear();
        originKnown=false;
    }
    groundAsk.clear();
    groundWhole=true;
    ++groundRun;
    refused=false;
    if(!table)return;
    try {
        ground.Reset(table->Props());
        if(!prepared) {
            SurveyModels loaded;
            loaded.Build(*table,nullptr,Cfg().enabled,Cfg().gpuFx && Cfg().gpuFxRayTracing,nullptr);
            loaded.Exchange();
            if(Cfg().streamWorldProps && mappacks::Installed())LeaseStart();
        }
    } catch(...) {
        RegClearAll();
        table.reset();
        Log("SWPROP out of memory taking the table: no props");
        return;
    }
    Log("SWPROP table %ls templates=%zu buckets=%zu props=%zu fars=%zu (on=%d near=%d tick_us=%d)",mapName.c_str(),table->Templates(),
        table->Buckets().size(),table->Props(),table->Fars(),Cfg().streamWorldProps ? 1 : 0,Cfg().streamWorldPropsNear,
        Cfg().streamWorldPropsTickUs);
}
// The map's table (MapLoading's) taken on the game thread: what is out of the last one let go first.
void TakeTable() noexcept {
    pendingFresh.store(false,std::memory_order_release);
    LetGoAll("a new map");
    AcquireSRWLockExclusive(&pendingLock);
    table=pendingTable;
    origins=std::move(pendingOrigins);
    earthVisit=pendingEarth;
    mapName=pendingName;
    onPlace=StreamWorldIsPlace(mapName.c_str());
    const std::vector<std::string> packs=std::move(pendingPacks);
    pendingPacks.clear();
    ReleaseSRWLockExclusive(&pendingLock);
    InstallTable(packs);
}
#include "streamworld_earth_handover.inc"
}  // namespace

// ------------------------------------------------------------------------------------------------------------ the hooks
void StreamWorldPropsMapLoading(const wchar_t* dir,const wchar_t* name) noexcept {
    if(!dir || !name)return;
    RegisterChannel();
    try {
        bool there=false;
        const std::wstring folder=std::wstring(dir)+L"\\Mods\\MAP\\";
        std::vector<std::string> packs;
        std::shared_ptr<sp::LiveTable> t;
        std::shared_ptr<EarthVisit> surveys;
        const auto land=StreamWorldFringeLoading();
        std::shared_ptr<const sp::OpenGround> open;
        if(land) {
            t=ReadTable(folder+L"AF_FRINGE.PROPS",&there);
            if(!t || !t->Bind(land)) {
                Log("SWPROP district %ls: missing or incompatible AF_FRINGE.PROPS",name);
                t.reset();StreamWorldObjectsBad();
            } else {
                open=std::make_shared<const sp::OpenGround>(t,[t](const sw::BlockKey& key,std::vector<sp::Prop>& out) {
                    t->Copies(key,out);
                });
            }
        } else if(const auto earth=StreamWorldEarthLoading()) {
            // An Earth run must never inherit a synthetic range or city
            // table. Only an installed, georeferenced survey is eligible.
            if(Cfg().streamWorldProps && !InSession() && !std::wcscmp(name,L"AF_STREAM_RANGE")) {
                surveys=std::make_shared<EarthVisit>();
                surveys->world=earth;surveys->folder=folder;
                t=ReadEarthProps(folder,*earth,0.,0.,packs);
                if(t) {
                    surveys->active=EarthSurvey(*earth,0.,0.);
                    open=std::make_shared<const sp::OpenGround>(t);
                }
            }
        } else {
            if(StreamWorldIsPlace(name) && !PlaceWhole(folder,name,packs))StreamWorldObjectsBad();
            else t=ReadTable(folder+name+L".PROPS",&there);
            if(t && StreamWorldIsPlace(name))open=std::make_shared<const sp::OpenGround>(t);
        }
        sp::Origins recipes;
        std::string bad;
        if(t && !sp::OriginsOf(*t,StreamWorldIsPlace(name) || bool(surveys),&recipes,&bad)) {
            Log("SWPROP place %ls: invalid building recipe %s",name,bad.c_str());
            StreamWorldObjectsBad();t.reset();open.reset();surveys.reset();recipes.clear();
        }
        AcquireSRWLockExclusive(&pendingLock);
        pendingOrigins=std::move(recipes);
        openGround=std::move(open);
        pendingTable=std::move(t);
        pendingEarth=std::move(surveys);
        pendingPacks=std::move(packs);
        pendingName=name;
        ReleaseSRWLockExclusive(&pendingLock);
        pendingFresh.store(true,std::memory_order_release);
    } catch(...) {
        Log("SWPROP table %ls: out of memory reading it (no props)",name);
    }
}

bool StreamWorldPropsOpenGround(double x,double z,double& ox,double& oz) noexcept {
    try {
        AcquireSRWLockShared(&pendingLock);
        const auto open=pendingTable && pendingTable->Authored(x,z) ? nullptr : openGround;
        ReleaseSRWLockShared(&pendingLock);
        return open && open->Of(x,z,ox,oz);
    } catch(...) { return false; }
}

void StreamWorldPropsPrime(const streamworld::fringe::Landscape* land,std::int32_t bx,std::int32_t bz) noexcept {
    if(!land || !TryAcquireSRWLockShared(&pendingLock))return;
    const auto source=pendingTable;
    ReleaseSRWLockShared(&pendingLock);
    try {if(source)source->Prime(land,{bx,bz});} catch(...) {} // optional, Prepare fills misses
}
// Game thread, outside the terrain lock. Use the same immutable catalogue
// as spawn clearance, without creating a body, loading a model or claiming
// a terrain slot. Post goes through host sequencing and late-join replay.
void StreamWorldPropsFarBlast(const sw::FarShell& shot,bool native) noexcept {
    if(!table || refused || !Cfg().streamWorldProps || !Records() || !(shot.damage>0) ||
       !(shot.radius>0 && shot.radius<=sw::kMaxEditRadius) || std::abs(shot.x)>=sp::kMostCoord ||
       std::abs(shot.z)>=sp::kMostCoord || !terraindig::DemolitionStrength(shot.flags))return;
    AcquireSRWLockShared(&pendingLock);
    const auto open=pendingTable==table ? openGround : nullptr;
    ReleaseSRWLockShared(&pendingLock);
    if(!open)return;
    try {
        open->Nearby(shot.x,shot.z,shot.radius,[&](const sp::Prop& p,const sp::TemplateView& t) {
            // Native area damage already processed every attached single
            // in its collision query. Unloaded neighbours and decorative
            // far groups still need their persistent per-prop state.
            if(native) {
                const auto block=blocks.find(table->Owner(p));
                if(block!=blocks.end())for(const auto& item:block->second->items)
                    if(!item.isFar && item.st==St::kPlaced && ItemId(item)==p.id)return;
            }
            sp::StateEvent e{};
            e.id=p.id;
            if(!sp::BlastState(shot,states.Of(p.id),t.durability,e))return;
            const double base=StreamWorldBaseGround(p.x,p.z)+p.dy;
            bool hit=false;
            sp::EachSolid(t,p,[&](const sp::Footprint& f){
                if(!hit)hit=sp::BlastTouches(f,shot,base,!sp::Hollow(t));
            });
            if(hit)Post(p,e);
        });
    } catch(...) {Log("SWPROP far blast interrupted at %.1f %.1f",shot.x,shot.z);}
}
void StreamWorldPropsImpact(double x,double z,double radius,unsigned holdMs) noexcept {
    if(!acceptingImpacts.load(std::memory_order_acquire))return;
    AcquireSRWLockExclusive(&impactLock);
    impacts.Add(x,z,radius,holdMs);
    ReleaseSRWLockExclusive(&impactLock);
}
void StreamWorldPropsBlockIn(std::int32_t bx,std::int32_t bz,double originX,double originY,double originZ) noexcept {
    try {
        AcquireSRWLockExclusive(&hookLock);
        hooks.push_back(Hook{true,{bx,bz},{originX,originY,originZ}});
        ReleaseSRWLockExclusive(&hookLock);
    } catch(...) { ReleaseSRWLockExclusive(&hookLock); }
}
void StreamWorldPropsBlockOut(std::int32_t bx,std::int32_t bz) noexcept {
    try {
        AcquireSRWLockExclusive(&hookLock);
        hooks.push_back(Hook{false,{bx,bz},{0,0,0}});
        ReleaseSRWLockExclusive(&hookLock);
    } catch(...) { ReleaseSRWLockExclusive(&hookLock); }
}

void StreamWorldPropsState(std::uint32_t seq,double x,double z,const unsigned char* data,std::size_t size) noexcept {
    sp::StateEvent e;
    if(!sp::DecodeEventData(seq,data,size,e)) {
        Log("SWPROP state seq=%u at (%.0f, %.0f) refused: not a version 1 prop event",seq,x,z);
        return;
    }
    try {
        if(states.Apply(e) && onPlace && e.kind!=sp::EventKind::kHp)groundAsk.push_back(e.id);
    } catch(...) { Log("SWPROP state seq=%u: out of memory",seq); }
    ++statesGen;
}
void StreamWorldPropsStatesClear() noexcept { states.Clear();++statesGen;groundAsk.clear();groundWhole=true; }

// ------------------------------------------------------------------------------------------------------------ the probe
// The autopilot's `probe swprops destroy=N break=M settle=S` (tests/autopilot/streamworld_props_run.py, docs §7): from the
// request on, the frame times (SWPTEST frames, every kProbeEveryMs), the obstacles (held / in their worlds) and the near
// ring (SWPTEST near: the frames with a buildable single within `near` of the player not placed); once `settle` s
// passed, N placed singles of N different units (the farthest from the player first) destroyed the stock's forced way
// (slot 15 0x125A30 with the GDI flags 4, as terrain_props.cpp), and M others with a part hidden (its render item's draw
// bit cleared: what slot 3 0x143680 does to a part broken off), each logged once. The racetrack recycles their blocks;
// the analyzer then reads what came back (SWPROP replay) and that a marked group's far model stayed away.
// room=1, alone: RoomTick below.
// walk=N: before all of that, soldiers sent across N standing props (streamworld_walk.h, SWPTEST path); layers=1: then the
// collision layers' rays at a building near the player (SWPTEST layers, LayerStep). The settle time and a racetrack asked
// with them start once they are done.
namespace {
constexpr ULONGLONG kProbeEveryMs=10000;
constexpr double kSlowFrameMs=50.0,kStallMs=200.0,kOwnTickUs=4000.0;
constexpr double kDearTickUs=2000.0;             // a tick or an attach said by itself: the analyzer's MOST_TICK_P99_US
constexpr ULONGLONG kMachineMemMs=250,kMachineCpuMs=1000;
constexpr int kStallsMost=400;
constexpr ULONGLONG kProbeWaitMs=180000;   // past `settle`: how long the probe waits for enough props in recycled blocks
struct ProbeReq { int destroy=6,breaks=4,settle=60,walk=0,layers=0,room=0,survey=0; };
SRWLOCK probeLock=SRWLOCK_INIT;
ProbeReq probeQueued;
std::atomic<bool> probeAsked{false};
std::atomic<bool> walking{false};   // a walk or the layers asked for, not over
constexpr ULONGLONG kWalkCalmMs=3000,kWalkWaitMs=60000;   // the near props all standing this long; at most waited for
struct ProbeRun {
    bool on=false,acted=false;
    bool walks=false;          // the walk's soldiers are out
    ULONGLONG calmAt=0;        // since when no near prop is missing
    bool walked=false;         // the walk is over (or none was asked)
    std::uint64_t layersId=0;  // the building whose walls the layers are asked at, chosen at layersAt (0: none yet)
    ULONGLONG layersAt=0;
    ProbeReq req;
    ULONGLONG began=0,reportAt=0,tryAt=0;
    LARGE_INTEGER last{};
    std::vector<float> frames;   // ms
    std::vector<float> ticks;    // µs: the props' own tick in each of those frames
    int slow=0,slowTick=0,slowWorker=0,workerFrames=0,stalls=0;
    // Where the slow frames' time went (thread_watch.h), and what of every frame is left without what it can owe the worker.
    threadwatch::Frame slowSeen;
    double slowMs=0.0;
    int slowHeld=0;              // slow, and not without that
    double tickHeld=0.0,feet=0.0;   // ms of the window's ticks: in a wait a worker of ours can have been behind; meant (a landing's, FeetStep)
    double walk=0.0;             // ms this frame was held by the probe's own reading of the heap (StreamWorldPropsWalked)
    std::vector<float> freeMs;   // ms: each frame without it
    std::uint64_t worked0=0,workedTicks0=0,turns0=0;   // workerSum at the window's start
    std::vector<float> cpus;     // µs: the processor time this thread had in each of those ticks (thread_cpu.h)
    double worstTick=0.0,worstUs[kPhases]{},worstCpu[kPhases]{};       // the longest tick, by phase
    double dearTick=0.0,dearUs[kPhases]{},dearCpu[kPhases]{};          // the one with the most processor time
    // What else the machine did in the window: whether a long tick with little processor time was pushed aside is read, not guessed.
    ULONGLONG cpuAt=0,memAt=0,idle0=0,busy0=0,idle1=0,busy1=0;         // GetSystemTimes at the window's start, at the last second's
    ULONGLONG own0=0,own1=0;                                           // GetProcessTimes there
    double cpuPeak=0.0,othersPeak=0.0,commitFree=0.0,commitLimit=0.0,commitGrew=0.0;  // %, MB
    double ownCommit0=0.0,ownCommit=0.0;                               // MB: this process's at the window's start, its most in it
    DWORD faults=0;
    int nearFrames=0,nearMissFrames=0,nearMissMost=0;
    // the window after a jump (kJumpWindowMs): its frames with near singles missing counted apart (no prefetch can see
    // a warp coming), and how long after the jump the last of them was
    bool jumpOpen=false;
    ULONGLONG jumpSeen=0,jumpFrom=0,lastMissAt=0;
    double jumpD=0.0;
    int jumpMiss=0,jumpFrames=0;
    bool missNow=false;
    double speedMost=0.0;
    struct Watched { std::uint64_t id; std::uint32_t index; };   // the table's prop
    std::vector<Watched> watched;   // the props the probe destroyed or broke (SWPTEST watch every report)
} probe;

// ProbeTick normally stops with an empty catalogue. Sample the watched
// identity on the actual handover, never an item in the released table.
void ReportEmptySurvey() noexcept {
    if(!probe.on || !probe.acted || probe.req.survey!=1 || !Cfg().debug || InSession() ||
       !earthVisit || earthVisit->active || table || probe.watched.size()!=1)return;
    const auto id=probe.watched.front().id;
    Log("SWPTEST empty id=%llu survey=%u blocks=%zu jobs=%zu retired=%zu left=%zu state_destroyed=%d",
        static_cast<unsigned long long>(id),earthVisit->active.key,blocks.size(),jobsOn,
        static_cast<std::size_t>(retired.Size()),static_cast<std::size_t>(left.Size()),states.Of(id).destroyed ? 1 : 0);
}

bool ParseProbe(const char* args,ProbeReq& r) noexcept {
    if(!args)return true;
    const char* at=args;
    while(*at) {
        while(*at==' ')++at;
        if(!*at)break;
        char key[16]{};int value=0,used=0;
        if(sscanf_s(at,"%15[a-z]=%d%n",key,static_cast<unsigned>(sizeof key),&value,&used)!=2 || used<=0)return false;
        if(!std::strcmp(key,"destroy"))r.destroy=value;
        else if(!std::strcmp(key,"break"))r.breaks=value;
        else if(!std::strcmp(key,"settle"))r.settle=value;
        else if(!std::strcmp(key,"walk"))r.walk=value;
        else if(!std::strcmp(key,"layers"))r.layers=value;
        else if(!std::strcmp(key,"survey"))r.survey=value;
        else if(!std::strcmp(key,"room"))r.room=value;   // 1: the five cases, 2: the empty tank's alone, 3: the ant's
        else return false;
        at+=used;
    }
    if(r.survey && (r.survey!=1 || r.destroy!=1 || r.breaks || r.walk || r.room || r.layers))return false;
    return r.destroy>=0 && r.destroy<=64 && r.breaks>=0 && r.breaks<=64 && r.settle>=0 && r.settle<=3600 && r.walk>=0 && r.walk<=8 && r.layers>=0 && r.layers<=1 && r.room>=0 && r.room<=4;
}

// Part j's draw bit cleared (true: it was drawn).
bool HidePart(void* preload,std::uint64_t j) noexcept {
    if(ms::PartDrawn(preload,j)!=1)return false;
    const auto p=static_cast<unsigned char*>(preload);
    unsigned char* const part=At<unsigned char*>(p,ms::kPreloadParts)+j*ms::kPartStride;
    const auto items=At<unsigned char*>(ms::PartRender(p,part),ms::kRenderItems);
    unsigned char* const flags=items+static_cast<std::size_t>(At<std::int32_t>(part,ms::kPartRenderItem))*ms::kItemStride+ms::kItemFlags;
    Put<std::uint16_t>(flags,0,static_cast<std::uint16_t>(At<std::uint16_t>(flags,0)&~1u));
    return true;
}

sw::BlockKey PlayerBlock(bool& have) noexcept {
    have=false;
    unsigned char* const human=PlayerHuman();
    if(!human || !originKnown || !Readable(human,kPosition+12))return {};
    const float* const p=reinterpret_cast<const float*>(human+kPosition);
    have=true;
    return sw::BlockOf(static_cast<double>(p[0])+origin[0],static_cast<double>(p[2])+origin[2]);
}

// Acts once enough placed singles stand in blocks the racetrack has recycled before (so theirs is recycled again
// later: their replay is what the analyzer reads; the ones that stay live all run long never come back); past
// kProbeWaitMs it acts on what there is. False: still waiting.
bool ProbeAct() noexcept {
    // Explicit offline, single-building acceptance only. The regular
    // racetrack still requires its prior block-recycling evidence.
    const bool survey=probe.req.survey==1;
    if(survey && (!Cfg().debug || InSession() || !earthVisit || earthVisit->draining || !earthVisit->active)) {
        Log("SWPTEST survey refused: no stable offline geographic catalogue");
        return true;
    }
    bool have=false;
    const sw::BlockKey mine=PlayerBlock(have);
    const bool code=Matches(kForced,kForcedHead,sizeof kForcedHead);
    struct Pick { double d; Block* b; Item* it; };
    std::vector<Pick> picks;
    for(auto& kv:blocks) {
        Block& b=*kv.second;
        if(b.stage!=Stage::kActive || !b.published)continue;
        const auto r=recycles.find(b.key);
        if(!survey && (r==recycles.end() || r->second<1))continue;
        for(Item& it:b.items) {
            if(it.isFar || it.st!=St::kPlaced || !ms::Alive(it.object.ctrl) || it.build.destroyed || it.build.omit || it.fell)continue;
            auto o=static_cast<unsigned char*>(it.object.ptr);
            if(!Readable(o,ms::kObjSpan) || At<unsigned char>(o,ms::kObjDestroyed))continue;
            const double distance=b.units[it.unit].distNow;
            if(survey && (!have || !lead.have || distance<80. || distance>320. ||
                          !table->PropAt(it.index).group || std::strncmp(ItemTemplate(it).Name(),"bd_",3)))continue;
            picks.push_back({distance,&b,&it});
        }
    }
    std::sort(picks.begin(),picks.end(),[](const Pick& a,const Pick& c){return a.d>c.d;});
    std::vector<std::pair<const Block*,std::uint32_t>> units;
    for(const Pick& pk:picks) {
        const auto u=std::make_pair(static_cast<const Block*>(pk.b),pk.it->unit);
        if(std::find(units.begin(),units.end(),u)==units.end())units.push_back(u);
    }
    const ULONGLONG waited=GameMs()-probe.began-static_cast<ULONGLONG>(probe.req.settle)*1000;
    if(units.size()<static_cast<std::size_t>(probe.req.destroy+probe.req.breaks) && waited<kProbeWaitMs)return false;
    std::vector<std::pair<const Block*,std::uint32_t>> used;   // a unit each
    int destroyed=0,broke=0;
    for(const Pick& pk:picks) {
        if(destroyed>=probe.req.destroy && broke>=probe.req.breaks)break;
        Block& b=*pk.b;
        Item& it=*pk.it;
        if(std::find(used.begin(),used.end(),std::make_pair(static_cast<const Block*>(&b),it.unit))!=used.end())continue;
        auto o=static_cast<unsigned char*>(it.object.ptr);
        const sp::Prop& tp=table->PropAt(it.index);
        const sp::TemplateView& t=ItemTemplate(it);
        if(destroyed<probe.req.destroy) {
            if(!code || !ForcedKnown(o)) {
                Log("SWPTEST destroy refused id=%llu: slot 15 is not 0x125A30",static_cast<unsigned long long>(tp.id));
                continue;
            }
            if(survey)Log("SWPTEST survey target=%llu model=%s survey=%u distance=%.1f",
                          static_cast<unsigned long long>(tp.id),t.Name(),earthVisit->active.key,pk.d);
            ForceDestroy(o,it.pos);
            ++destroyed;
            probe.watched.push_back({tp.id,it.index});
            used.push_back({&b,it.unit});
            Log("SWPTEST destroyed id=%llu block=(%d,%d) group=%d flag=%d gr=%d hull=%u",static_cast<unsigned long long>(tp.id),b.key.x,
                b.key.z,tp.group ? static_cast<int>(tp.group-1) : -1,At<unsigned char>(o,ms::kObjDestroyed),t.EntryName(0)[0] ? 1 : 0,t.hull);
            continue;
        }
        // The last part that can break off and is drawn (record 0 is the root: a prop with no other has nothing to break).
        std::uint64_t j=ms::PartCount(it.preload.ptr);
        while(j>1 && ms::PartDrawn(it.preload.ptr,j-1)!=1)--j;
        if(j<=1)continue;
        --j;
        if(!HidePart(it.preload.ptr,j))continue;
        ++broke;
        used.push_back({&b,it.unit});
        probe.watched.push_back({tp.id,it.index});
        const int at=ms::PartEntry(it.preload.ptr,j),k=at<0 ? -1 : sp::TemplatePart(t.parts,it.build.omit,static_cast<std::uint32_t>(at));
        Log("SWPTEST broke id=%llu block=(%d,%d) group=%d part=%llu tpart=%d",static_cast<unsigned long long>(tp.id),b.key.x,b.key.z,
            tp.group ? static_cast<int>(tp.group-1) : -1,static_cast<unsigned long long>(j),k);
    }
    Log("SWPTEST armed destroyed=%d broke=%d asked_destroy=%d asked_break=%d player_block=(%d,%d) waited_ms=%llu candidates=%zu",destroyed,
        broke,probe.req.destroy,probe.req.breaks,have ? mine.x : 0,have ? mine.z : 0,static_cast<unsigned long long>(waited),units.size());
    return true;
}

// The machine's processors since it started: idle, and not (100 ns; the kernel's count has the idle in it).
void SystemTimes(ULONGLONG& idle,ULONGLONG& busy) noexcept {
    FILETIME i{},k{},u{};
    GetSystemTimes(&i,&k,&u);
    const auto of=[](const FILETIME& t){return static_cast<ULONGLONG>(t.dwHighDateTime)<<32 | t.dwLowDateTime;};
    idle=of(i);busy=of(k)+of(u)-of(i);
}
// This process's own processor time, the same units.
ULONGLONG OwnTime() noexcept {
    FILETIME c{},e{},k{},u{};
    if(!GetProcessTimes(GetCurrentProcess(),&c,&e,&k,&u))return 0;
    const auto of=[](const FILETIME& t){return static_cast<ULONGLONG>(t.dwHighDateTime)<<32 | t.dwLowDateTime;};
    return of(k)+of(u);
}
double OwnCommit() noexcept {
    PROCESS_MEMORY_COUNTERS_EX m{};
    return K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof m) ?
        static_cast<double>(m.PrivateUsage)/1048576.0 : 0.0;
}
double BusyShare(ULONGLONG idle,ULONGLONG busy) noexcept {
    return idle+busy ? static_cast<double>(busy)*100.0/static_cast<double>(idle+busy) : 0.0;
}
DWORD PageFaults() noexcept {
    PROCESS_MEMORY_COUNTERS m{};
    return K32GetProcessMemoryInfo(GetCurrentProcess(),&m,sizeof m) ? m.PageFaultCount : 0;
}
// The commit left (its least in the window) and its limit's growth: the page file made longer holds up whoever asked for memory.
void MachineMemory(bool first) noexcept {
    MEMORYSTATUSEX m{};
    m.dwLength=sizeof m;
    if(!GlobalMemoryStatusEx(&m))return;
    const double avail=static_cast<double>(m.ullAvailPageFile)/1048576.0,limit=static_cast<double>(m.ullTotalPageFile)/1048576.0;
    const double own=OwnCommit();
    if(first)probe.ownCommit0=probe.ownCommit=own;
    probe.ownCommit=(std::max)(probe.ownCommit,own);
    probe.commitFree=first ? avail : (std::min)(probe.commitFree,avail);
    probe.commitGrew=first ? 0.0 : probe.commitGrew+(std::max)(0.0,limit-probe.commitLimit);
    probe.commitLimit=limit;
}
void MachineStep() noexcept {
    const ULONGLONG now=GameMs();
    if(now-probe.memAt>=kMachineMemMs){probe.memAt=now;MachineMemory(false);}
    if(now-probe.cpuAt<kMachineCpuMs)return;
    ULONGLONG idle=0,busy=0;
    SystemTimes(idle,busy);
    const ULONGLONG own=OwnTime();
    probe.cpuPeak=(std::max)(probe.cpuPeak,BusyShare(idle-probe.idle1,busy-probe.busy1));
    probe.othersPeak=(std::max)(probe.othersPeak,sp::OthersShare(idle-probe.idle1,busy-probe.busy1,own-probe.own1));
    probe.cpuAt=now;probe.idle1=idle;probe.busy1=busy;probe.own1=own;
}
void LogTick(const char* what,double total,const double (&us)[kPhases],const double (&cpu)[kPhases]) noexcept {
    char text[512];
    std::size_t at=0;
    for(int part=0;part<2;++part)
        for(int i=0;i<kPhases && at<sizeof text;++i)
            at+=static_cast<std::size_t>((std::max)(0,std::snprintf(text+at,sizeof text-at," %s%s=%.0f",part ? "cpu_" : "",kPhaseName[i],part ? cpu[i] : us[i])));
    Log("SWPTEST tick %s us=%.0f cpu_us=%.0f%s",what,total,SumOf(cpu),text);
}
// At a window's start; a machine too busy for a whole spin is asked again at the next.
void Calibrate() noexcept {
    if(tickClock.rate>0.0)return;
    tickClock.rate=crew::threadcpu::Rate();
    tickClock.cycles=crew::threadcpu::Cycles();
    Log("SWPTEST clock cycles_per_us=%.1f",tickClock.rate);
}
void ProbeWindowClear() noexcept {
    Calibrate();
    probe.cpus.clear();
    probe.dearTick=0.0;
    worstAttach={};
    probe.cpuPeak=probe.othersPeak=0.0;
    probe.cpuAt=probe.memAt=GameMs();
    SystemTimes(probe.idle0,probe.busy0);
    probe.idle1=probe.idle0;probe.busy1=probe.busy0;
    probe.own0=probe.own1=OwnTime();
    probe.faults=PageFaults();
    MachineMemory(true);
    probe.ticks.clear();
    probe.slow=probe.slowTick=probe.slowWorker=probe.workerFrames=probe.slowHeld=0;
    probe.slowSeen=threadwatch::Frame{};
    probe.slowMs=probe.tickHeld=probe.feet=0.0;
    probe.freeMs.clear();
    probe.worked0=workerSum.cycles.load(std::memory_order_relaxed);
    probe.workedTicks0=workerSum.ticks.load(std::memory_order_relaxed);
    probe.turns0=workerSum.turns.load(std::memory_order_relaxed);
    probe.worstTick=0.0;
    for(double& u:probe.worstUs)u=0.0;
    for(double& u:probe.dearCpu)u=0.0;
}
void ProbeReport() noexcept {
    std::vector<float> f,t,own,without;
    f.swap(probe.frames);
    without.swap(probe.freeMs);
    t.swap(probe.ticks);
    own.swap(probe.cpus);
    if(!f.empty()) {
        std::sort(f.begin(),f.end());
        std::sort(t.begin(),t.end());
        std::sort(own.begin(),own.end());
        std::sort(without.begin(),without.end());
        ULONGLONG idle=0,busy=0;
        SystemTimes(idle,busy);
        const double others=sp::OthersShare(idle-probe.idle0,busy-probe.busy0,OwnTime()-probe.own0);
        probe.cpuPeak=(std::max)(probe.cpuPeak,BusyShare(idle-probe.idle0,busy-probe.busy0));
        probe.othersPeak=(std::max)(probe.othersPeak,others);
        MachineMemory(false);
        const auto at=[](const std::vector<float>& v,double q){
            return static_cast<double>(v[(std::min)(v.size()-1,static_cast<std::size_t>(q*static_cast<double>(v.size())))]);};
        // slow: frames > kSlowFrameMs; slow_tick: those whose own tick took > kOwnTickUs; slow_worker: those the build
        // worker ran in; worker_frames: all frames it ran in. tick_cpu_*: the ticks' own processor time (-1: not measured); the rest is
        // the machine over the window: its processors busy (all of it, the busiest second), the least commit left, the page file's
        // growth, this process's page faults. others_*: the machine's without this process; game_grew_mb: what this process's own
        // commit grew by in it (what is short or made longer for that is the game's doing). slow_ms: the slow frames' time; slow_held:
        // those not slow without what they can owe the worker, p99_free: the p99 of every frame without it (thread_watch.h), slow_unseen_ms:
        // what of slow_ms nobody saw. tick_held_ms: what all the window's ticks stood in a wait a worker can have been behind; feet_ms: what
        // they meant to (a landing's, at most sp::kFeetWaitMs each).
        Log("SWPTEST frames n=%zu p50=%.2f p99=%.2f max=%.2f tick_p99_us=%.0f tick_max_us=%.0f slow=%d slow_tick=%d slow_worker=%d worker_frames=%d "
            "tick_cpu_p99_us=%.0f tick_cpu_max_us=%.0f machine_cpu=%.0f machine_cpu_peak=%.0f commit_free_mb=%.0f commit_grew_mb=%.0f faults=%lu "
            "others_cpu=%.0f others_cpu_peak=%.0f game_grew_mb=%.0f slow_ms=%.0f slow_held=%d p99_free=%.2f slow_unseen_ms=%.0f tick_held_ms=%.1f feet_ms=%.1f",
            f.size(),at(f,0.5),at(f,0.99),static_cast<double>(f.back()),at(t,0.99),static_cast<double>(t.back()),probe.slow,probe.slowTick,
            probe.slowWorker,probe.workerFrames,tickClock.rate>0.0 ? at(own,0.99) : -1.0,tickClock.rate>0.0 ? static_cast<double>(own.back()) : -1.0,
            BusyShare(idle-probe.idle0,busy-probe.busy0),probe.cpuPeak,probe.commitFree,probe.commitGrew,PageFaults()-probe.faults,
            others,probe.othersPeak,probe.ownCommit-probe.ownCommit0,probe.slowMs,probe.slowHeld,at(without,0.99),probe.slowSeen.unseen,probe.tickHeld,probe.feet);
        // The same slow frames by what the game thread was at (on a processor, ready without one, in a wait for a page, a lock, anything
        // else; SWPTEST waits: the render thread's the same, both threads' waits by the kernel's reason number, the three longest as
        // reason:ms, and beside=: the game thread's with a worker at work and neither thread at a lock), the workers of ours over them (as one: worker_unknown is the time their state could not be told,
        // not time off; at_*: each, which may overlap), and all the build worker's turns of the window.
        if(probe.slow) {
            const threadwatch::Frame& s=probe.slowSeen;
            LARGE_INTEGER hz;
            QueryPerformanceFrequency(&hz);
            const double rate=tickClock.rate;
            char why[64],drawnWhy[64];
            threadwatch::Reasons(s.why,why,sizeof why);
            threadwatch::Reasons(s.renderWhy,drawnWhy,sizeof drawnWhy);
            Log("SWPTEST slow frames=%d ms=%.0f game_run=%.0f game_ready=%.0f game_page=%.0f game_lock=%.0f game_wait=%.0f unseen=%.0f worker_at=%.0f "
                "worker_run=%.0f worker_ready=%.0f worker_page=%.0f worker_lock=%.0f worker_wait=%.0f worker_unknown=%.0f at_props=%.0f at_ground=%.0f at_place=%.0f at_pack=%.0f at_objects=%.0f held=%.0f window_worker_turns=%llu "
                "window_worker_ms=%.1f window_worker_cpu_ms=%.1f game_priority=%ld worker_priority=%ld",
                probe.slow,probe.slowMs,s.game.run,s.game.ready,s.game.page,s.game.lock,s.game.wait,s.unseen,s.at,s.worker.run,s.worker.ready,
                s.worker.page,s.worker.lock,s.worker.wait,s.worker.unknown,s.by[threadwatch::kProps],s.by[threadwatch::kGround],s.by[threadwatch::kPlace],
                s.by[threadwatch::kPack],s.by[threadwatch::kObjects],s.held,
                static_cast<unsigned long long>(workerSum.turns.load(std::memory_order_relaxed)-probe.turns0),
                static_cast<double>(workerSum.ticks.load(std::memory_order_relaxed)-probe.workedTicks0)*1000.0/static_cast<double>(hz.QuadPart),
                rate>0.0 ? static_cast<double>(workerSum.cycles.load(std::memory_order_relaxed)-probe.worked0)/rate/1000.0 : -1.0,
                watch.game.now.load(),watch.worker.now.load());
            Log("SWPTEST waits frames=%d ms=%.0f game_why=%s render_run=%.0f render_ready=%.0f render_page=%.0f render_lock=%.0f render_wait=%.0f "
                "render_unknown=%.0f render_why=%s beside=%.0f render_priority=%ld game_base=%ld render_base=%ld worker_base=%ld",
                probe.slow,probe.slowMs,why,s.render.run,s.render.ready,s.render.page,s.render.lock,s.render.wait,s.render.unknown,drawnWhy,s.beside,
                watch.render.now.load(),watch.game.base.load(),watch.render.base.load(),watch.worker.base.load());
        }
        if(probe.worstTick>kOwnTickUs)LogTick("worst",probe.worstTick,probe.worstUs,probe.worstCpu);
        if(SumOf(probe.dearCpu)>kDearTickUs && probe.dearTick!=probe.worstTick)LogTick("dearest",probe.dearTick,probe.dearUs,probe.dearCpu);
        if(worstAttach.us>kDearTickUs)
            Log("SWPTEST attach worst us=%.0f cpu_us=%.0f far=%d template=%s",worstAttach.us,worstAttach.cpu,worstAttach.isFar ? 1 : 0,
                table->Template(worstAttach.tpl).Name());
    }
    ProbeWindowClear();
    int held=0,inWorld=0;
    for(const auto& kv:blocks)
        for(const Item& it:kv.second->items)
            for(int w=0;w<aiobstacle::kWorlds;++w) {
                unsigned char* const c=it.obstacle.ctrl[w];
                if(!c)continue;
                ++held;
                if(At<long>(c,8)>=2)++inWorld;   // the world's reference beside ours
            }
    Log("SWPTEST obstacles held=%d in_world=%d",held,inWorld);
    // What became of each prop the probe hit: its item (none: its block's record gone), its object, its recorded state.
    // dist: the prop's own footprint (the table's, so measured whether its block's record lives or not) to the lead
    // segment, as Wants measures a unit (a prop without a far group is its own unit); -1 only with no lead (no player).
    for(const auto& w:probe.watched) {
        const std::uint64_t id=w.id;
        double dist=-1.0;
        // A survey can be unloaded while the probe watches its ID.
        // Never apply its old row number to another town's allocation.
        const auto current=earthVisit ? table->PropNamed(id) : std::int64_t(w.index);
        if(lead.have && current>=0) {
            const sp::Prop& p=table->PropAt(static_cast<std::size_t>(current));
            double box[4];
            sp::PropBox(table->Template(p.tpl),p,box);
            dist=sp::SegmentBoxDistance(lead.x,lead.z,lead.ax,lead.az,box);
        }
        const Item* hit=nullptr;
        for(const auto& kv:blocks) {
            for(const Item& it:kv.second->items)
                if(!it.isFar && table->PropAt(it.index).id==id){hit=&it;break;}
            if(hit)break;
        }
        const sp::State s=states.Of(id);
        auto o=hit ? static_cast<unsigned char*>(hit->object.ptr) : nullptr;
        const bool alive=hit && ms::Alive(hit->object.ctrl);
        const bool read=alive && Readable(o,ms::kObjSpan);
        Log("SWPTEST watch id=%llu st=%d alive=%d flag=%d hp=%.1f held=%d state_destroyed=%d state_parts=0x%llx records=%d fell=%d want=%d dist=%.0f",
            static_cast<unsigned long long>(id),hit ? static_cast<int>(hit->st) : -1,alive ? 1 : 0,read ? At<unsigned char>(o,ms::kObjDestroyed) : -1,
            read ? static_cast<double>(At<float>(o,ms::kObjHp)) : -1.0,hit && aiobstacle::Held(hit->obstacle) ? 1 : 0,s.destroyed ? 1 : 0,
            static_cast<unsigned long long>(s.broken),Records() ? 1 : 0,hit && hit->fell ? 1 : 0,
            hit && hit->want ? 1 : 0,dist);
    }
    Log("SWPTEST near r=%d speed_max=%.1f frames=%d missing_frames=%d missing_max=%d jump_frames=%d",Cfg().streamWorldPropsNear,
        probe.speedMost,probe.nearFrames,probe.nearMissFrames,probe.nearMissMost,probe.jumpFrames);
    probe.nearFrames=probe.nearMissFrames=probe.nearMissMost=probe.jumpFrames=0;
    probe.speedMost=0.0;
}

// `SWPTEST jump`: missing_ms is from the jump to its window's last frame with near singles missing (to now when they
// still are); cut=1 when the next jump closed it while they still were.
void JumpClose(bool cut) noexcept {
    const ULONGLONG now=GameMs();
    const ULONGLONG lastAt=probe.missNow ? now : probe.lastMissAt;
    Log("SWPTEST jump d=%.0f missing_frames=%d missing_ms=%llu cut=%d",probe.jumpD,probe.jumpMiss,
        static_cast<unsigned long long>(lastAt ? lastAt-probe.jumpFrom : 0),cut && probe.missNow ? 1 : 0);
    probe.jumpOpen=false;
}
// The single whose own body that is, 0: none here (the terrain, a unit).
std::uint64_t BodyOwner(std::uint32_t body) {
    std::uint64_t id=0;
    for(const auto& kv:blocks)
        for(const Item& it:kv.second->items)
            if(!id && it.st==St::kPlaced)
                ms::EachBody(it.preload.ptr,[&](std::uint64_t,const void* handle){if(ms::BodyId(handle)==body)id=ItemId(it);});
    return id;
}
// A standing building's bodies against its place in the table: its parts' meshes are in the building's own frame, so each body
// stands at the object's position itself. `each` a row a body.
struct Stand { int bodies=0,added=0,fixed=0; double off=0.0; std::uint64_t parts=0; };   // off: m of the furthest; parts: those with a body
Stand StandOf(const Item& it,bool each) {
    Stand s;
    ms::EachBody(it.preload.ptr,[&](std::uint64_t part,const void* handle) {
        HavokBody b;
        const std::uint32_t id=ms::BodyId(handle);
        const bool added=ms::BodyAdded(handle),live=HavokBodyAt(id,&b);
        const double dx=b.at[0]-it.pos[0],dy=b.at[1]-it.pos[1],dz=b.at[2]-it.pos[2],off=live ? std::sqrt(dx*dx+dy*dy+dz*dz) : 0.0;
        if(part<64)s.parts|=1ull<<part;
        ++s.bodies;s.added+=added ? 1 : 0;s.fixed+=live && std::strcmp(b.kind,"fixed")==0 ? 1 : 0;s.off=(std::max)(s.off,off);
        if(each)Log("SWPTEST body id=%llu part=%llu body=%06X added=%d kind=%s layer=%u filter=%08X at=(%.2f,%.2f,%.2f) off=%.2f",
            static_cast<unsigned long long>(ItemId(it)),static_cast<unsigned long long>(part),id,added ? 1 : 0,b.kind,b.filter&0x1Fu,b.filter,
            b.at[0],b.at[1],b.at[2],off);
    });
    return s;
}
bool Measured() noexcept { return Cfg().debug || probe.on; }
// After a return (BackBegin): the singles within `near` of the player without an object, or with a body of theirs not in the
// world yet, whatever their block is at (no record: none of its props stands). Said at the first tick with none.
void BackStep() {
    if(!returned.on || !Measured() || !lead.have)return;
    const double radius=static_cast<double>(Cfg().streamWorldPropsNear);
    const ULONGLONG now=GameMs();
    int buildings=0,bodies=0,nearby=0,close=0,closeMissing=0,held=0;
    ++returned.ticks;                // the props' own ticks since, up to here (what follows is the counting's)
    returned.us+=TickUs();
    if(tickClock.rate>0.0) {
        double cpu=static_cast<double>(crew::threadcpu::Cycles()-tickClock.cycles)/tickClock.rate;
        for(const double c:tickClock.cpu)cpu+=c;
        returned.cpu+=cpu;
        returned.cpuMost=(std::max)(returned.cpuMost,cpu);
    }
    sp::LeadParams reach;
    reach.reach=radius;
    std::vector<sw::BlockKey> keys;
    sp::PrefetchBlocks(lead.x,lead.z,0.0,0.0,reach,keys);
    const auto away=[](const sp::Prop& p) {
        double box[4];
        sp::PropBox(table->Template(p.tpl),p,box);
        return sp::PointBoxDistance(lead.x,lead.z,box);
    };
    for(const sw::BlockKey& k:keys) {
        const sp::Bucket in=table->Find(k);
        const auto had=blocks.find(k);
        for(std::uint32_t i=0;i<in.count;++i) {
            const sp::Prop& p=table->PropAt(in.first+i);
            const double d=away(p);
            if(d>radius)continue;
            const Item* const it=had==blocks.end() ? nullptr : &had->second->items[i];   // the singles in the bucket's order (Populate)
            if(it ? it->none || it->st==St::kFailed || it->st==St::kStuck : sp::BuildFor(table->Template(p.tpl),states.Of(p.id)).none)continue;
            const bool isClose=d<=sp::kCloseReach;
            ++nearby;close+=isClose ? 1 : 0;
            if(!it || it->st!=St::kPlaced){++(it && it->waits ? held : buildings);closeMissing+=isClose ? 1 : 0;continue;}
            if(it->build.destroyed || it->fell)continue;
            const Stand s=StandOf(*it,false);
            if(s.added<s.bodies){++bodies;closeMissing+=isClose ? 1 : 0;}
        }
    }
    returned.held=(std::max)(returned.held,held);
    if(held)returned.heldAt=returned.bodyAt=now;
    if(returned.first<0){returned.first=buildings+held;returned.nearby=nearby;returned.close=close;}
    if(buildings)returned.buildingAt=now;
    if(buildings || bodies)returned.bodyAt=now;
    if(closeMissing){returned.closeAt=now;returned.closeTicks=returned.ticks;}
    if(!buildings && !bodies && !held)BackSay(true);
    else if(now-returned.at>=kJumpWindowMs)BackSay(false);
}
// `SWPTEST stand`: every building standing here, judged by the analyzer: none away from its place, each body in.
void SayStand() {
    constexpr double kOff=0.05;   // m
    int buildings=0,bodies=0,out=0,moving=0,away=0,parts=0,lacking=0;
    double most=0.0;
    std::uint64_t worst=0;
    for(const auto& kv:blocks)
        for(const Item& it:kv.second->items) {
            if(it.isFar || it.st!=St::kPlaced || it.build.destroyed || it.fell || !ms::Alive(it.object.ctrl) || !ItemTemplate(it).recipeBytes)continue;
            const Stand s=StandOf(it,false);
            const int want=static_cast<int>(sp::PartsLeft(ItemTemplate(it).parts,BrokenParts(it)|it.build.omit));
            const int bodied=static_cast<int>(sp::PartsLeft(64,~s.parts));   // a part with two is not another's
            if(bodied<want) {
                ++lacking;
                Log("SWPTEST stand lacks id=%llu template=%s parts=%d with_body=%d bodies=%d",static_cast<unsigned long long>(ItemId(it)),
                    ItemTemplate(it).Name(),want,bodied,s.bodies);
            }
            parts+=want;
            ++buildings;bodies+=s.bodies;out+=s.bodies-s.added;moving+=s.bodies-s.fixed;away+=s.off>kOff ? 1 : 0;
            if(s.off>most){most=s.off;worst=ItemId(it);}
        }
    Log("SWPTEST stand buildings=%d parts=%d bodies=%d lacking=%d not_added=%d not_fixed=%d away=%d most_off=%.2f worst=%llu",buildings,parts,bodies,lacking,out,moving,away,most,
        static_cast<unsigned long long>(worst));
}
// The standing props with an obstacle in the AI's worlds, their outlines where they stand.
std::vector<swwalk::Prop> WalkProps() {
    std::vector<swwalk::Prop> out;
    for(const auto& kv:blocks)
        for(const Item& it:kv.second->items) {
            if(it.isFar || it.st!=St::kPlaced || it.build.destroyed || it.fell || !ms::Alive(it.object.ctrl) || !aiobstacle::Held(it.obstacle))continue;
            float pts[sp::kMostHull*3],box[4];
            const std::uint32_t n=HullOf(it,pts,box);
            swwalk::Prop p;
            p.id=table->PropAt(it.index).id;
            p.top=p.foot=it.pos[1];
            p.cut=GraphsOf().Have(it.index).all;
            std::vector<swwalk::Point> flat;
            for(std::uint32_t i=0;i<n;++i) {
                flat.push_back({pts[i*3],pts[i*3+2]});
                p.top=(std::max)(p.top,static_cast<double>(pts[i*3+1]));p.foot=(std::min)(p.foot,static_cast<double>(pts[i*3+1]));
            }
            p.outline=swwalk::OutlineOf(std::move(flat));
            out.push_back(std::move(p));
        }
    return out;
}
constexpr float kWallRayY=1.0f;   // m over the foot the walls are looked for: over the ground, in the lowest storey
constexpr double kWallFrom=3.0;   // m outside the side the rays start
// Each side of the building as every ray sees it, from kFrom outside it to its far side: the metres to the first hit of the map's
// ray past moving bodies (what the burst is placed by) and the layer of the wall there, the map's, the buildings', and every layer
// whose plain ray meets anything (layer:metres:the layer of what it met) against EDF.dll's layer table: `wrong` the layers not as it says.
void SaySides(std::uint64_t id,const swwalk::Outline& o,float foot) {
    const std::size_t n=o.hull.size();
    double cx=0.0,cz=0.0;
    for(const auto& p:o.hull){cx+=p.x/static_cast<double>(n);cz+=p.z/static_cast<double>(n);}
    for(std::size_t k=0;k<n;++k) {
        const auto a=o.hull[k],b=o.hull[(k+1)%n];
        const double mx=(a.x+b.x)*0.5,mz=(a.z+b.z)*0.5,len=(std::max)(1.0e-3,std::hypot(cx-mx,cz-mz)),ux=(cx-mx)/len,uz=(cz-mz)/len;
        const float from[3]={static_cast<float>(mx-ux*kWallFrom),foot+kWallRayY,static_cast<float>(mz-uz*kWallFrom)};
        const float to[3]={static_cast<float>(mx+ux*2.0*len),foot+kWallRayY,static_cast<float>(mz+uz*2.0*len)};
        float hit[3];
        const layercheck::Sweep s=layercheck::SweepLayers(from,to);
        Log("SWPTEST side id=%llu side=%zu sides=%zu from=(%.1f,%.1f,%.1f) fixed=%.2f wall=%d map=%.2f building=%.2f wrong=%s layers=%s",
            static_cast<unsigned long long>(id),k,n,from[0],from[1],from[2],s.fixed,s.wall,MapRay(from,to,hit),BuildingRay(from,to,hit),s.wrong,s.layers);
    }
}
// `SWPTEST groups`: a body of a system group (a soldier's own bodies: 0x6E69A0 takes them a group) and three rays at it
// (layer_check_logic.h RaysAt): out of its group on a layer that meets it (`other`, to meet it), in its group kept apart (`own`, to
// pass it) and in its group touching on a layer that does not meet it (`forced`, to meet it). The first one the `other` ray gets
// to is judged, a box of our own when none can be (streamworld_outer.h); a ray's hit counts as the body's by its filter info: the parts of one soldier have the same.
void SayGroups() {
    constexpr float kReach=2.0f;   // m each side of the body's place
    constexpr int kSaid=24;
    int tried=0,out=0;
    const std::uint32_t count=HavokBodyCount();
    for(std::uint32_t slot=1;slot<count;++slot) {
        HavokBody b;
        layercheck::Rays rays;
        if(!HavokBodyAtSlot(slot,&b) || !layercheck::RaysAt(edf41layer::kEdf6Table.row,b.filter,rays))continue;
        const auto id=b.id;
        if(!HavokBodyAdded(id)){++out;continue;}   // made, not in the world: no ray meets it
        ++tried;
        for(int axis=0;axis<3;++axis) {
            float from[3]={b.at[0],b.at[1],b.at[2]},to[3]={b.at[0],b.at[1],b.at[2]};
            from[axis]+=kReach;to[axis]-=kReach;
            const auto meets=[&](std::uint32_t filter){return layercheck::RayMeets(from,to,filter,b.filter);};
            if(!meets(rays.other))continue;
            Log("SWPTEST groups body=%06X layer=%u filter=%08X other=1 own=%d forced=%d tried=%d out=%d box=0",id,b.filter&0x1Fu,b.filter,
                meets(rays.own) ? 1 : 0,meets(rays.forced) ? 1 : 0,tried,out);
            return;
        }
        if(tried<=kSaid) {   // what the ray down met in its place
            const float from[3]={b.at[0],b.at[1]+kReach,b.at[2]},to[3]={b.at[0],b.at[1]-kReach,b.at[2]};
            float hit[3];
            std::uint32_t body=0xFFFFFFu;
            HavokBody met;
            const float d=LayerRay(from,to,rays.other,hit,&body);
            const bool known=d>=0.0f && HavokBodyAt(body,&met);
            Log("SWPTEST group passed body=%06X layer=%u filter=%08X kind=%s at=(%.2f,%.2f,%.2f) met=%06X d=%.2f met_filter=%08X",id,b.filter&0x1Fu,b.filter,b.kind,
                b.at[0],b.at[1],b.at[2],known ? body : 0u,d,known ? met.filter : 0u);
        }
    }
    // None of the game's own can be met here: the box put in for it when the building was chosen (LayerStep), where nothing else is.
    bool met[3]{};
    std::uint32_t info=0;
    const bool there=StreamWorldGroupBoxMeets(met,info);
    Log("SWPTEST groups body=0 layer=%u filter=%08X other=%d own=%d forced=%d tried=%d out=%d box=%d",info&0x1Fu,info,met[0] ? 1 : 0,met[1] ? 1 : 0,
        met[2] ? 1 : 0,tried,out,there ? 1 : 0);
}
// The nearest standing building kLayersNear..kLayersFar m from the player: the layers' rays at its walls and at a body of a group.
// The box for the groups is put in a while ahead: its body has to be in the world. True once they are said, or no such building stands.
constexpr double kLayersNear=30.0,kLayersFar=450.0;
constexpr ULONGLONG kLayersMs=1000;
bool LayerStep() {
    const ULONGLONG now=GameMs();
    if(probe.layersId && now-probe.layersAt<kLayersMs)return false;
    unsigned char* const human=PlayerHuman();
    if(!human || !Readable(human,kPosition+12))return false;
    const float* const p=reinterpret_cast<const float*>(human+kPosition);
    const Item* best=nullptr;
    double bestD=kLayersFar;
    swwalk::Outline outline;
    for(const auto& kv:blocks)
        for(const Item& it:kv.second->items) {
            if(it.isFar || it.st!=St::kPlaced || it.build.destroyed || it.build.omit || it.fell || !ms::Alive(it.object.ctrl) || !ItemTemplate(it).recipeBytes)continue;
            if(probe.layersId ? ItemId(it)!=probe.layersId : voxel::VoxelMarked(VoxelKey(it)))continue;
            float pts[sp::kMostHull*3],box[4];
            const std::uint32_t n=HullOf(it,pts,box);
            double nearest=kLayersFar;
            std::vector<swwalk::Point> flat;
            for(std::uint32_t i=0;i<n;++i) {
                const float* const a=pts+i*3;
                const float* const b=pts+(i+1)%n*3;
                nearest=(std::min)(nearest,std::hypot(static_cast<double>((a[0]+b[0])*0.5f-p[0]),static_cast<double>((a[2]+b[2])*0.5f-p[2])));
                flat.push_back({a[0],a[2]});
            }
            if(!probe.layersId && (nearest<kLayersNear || nearest>=bestD))continue;
            best=&it;bestD=nearest;
            outline=swwalk::OutlineOf(std::move(flat));
        }
    const bool chosen=probe.layersId!=0;
    if(best && !chosen) {
        probe.layersId=ItemId(*best);probe.layersAt=now;
        if(!StreamWorldGroupBoxPut(p[0],p[2]))Log("SWPTEST groups: no box could be put in");
        return false;
    }
    if(best) {
        StandOf(*best,true);
        SaySides(probe.layersId,outline,best->pos[1]);
        SayGroups();
        Log("SWPTEST layers id=%llu d=%.0f sides=%zu",static_cast<unsigned long long>(probe.layersId),bestD,outline.hull.size());
    } else if(chosen)Log("SWPTEST layers id=0 why: the building chosen went before it was asked");
    else Log("SWPTEST layers id=0 why: no building stands %.0f-%.0f m from the player",kLayersNear,kLayersFar);
    if(chosen)StreamWorldOuterOver();
    probe.layersId=0;
    return true;
}
// The walk, then the layers, before anything else of the probe. True while they go on.
bool WalkStep() {
    if(!walking.load(std::memory_order_acquire))return false;
    const ULONGLONG now=GameMs();
    bool over=false;
    if(probe.walked)over=true;
    else if(probe.walks)over=swwalk::Tick();
    else {
        if(nearMissing || !lead.have)probe.calmAt=0;
        else if(!probe.calmAt)probe.calmAt=now;
        if(!(probe.calmAt && now-probe.calmAt>=kWalkCalmMs) && now-probe.began<kWalkWaitMs)return true;
        SayStand();
        probe.walks=probe.req.walk>0 && swwalk::Start(WalkProps(),probe.req.walk,&BodyOwner);
        over=!probe.walks;
    }
    if(!over)return true;
    probe.walks=false;probe.walked=true;
    if(probe.req.layers && !LayerStep())return true;
    probe.began=now;probe.reportAt=now+kProbeEveryMs;   // the settle time from here
    walking.store(false,std::memory_order_release);
    return false;
}
// A frame into the window.
void ProbeFrame(double frameMs,double tickUs,double cpuUs,const threadwatch::Frame& seen) {
    if(probe.frames.size()<100000) {
        probe.frames.push_back(static_cast<float>(frameMs));
        probe.ticks.push_back(static_cast<float>(tickUs));
        probe.cpus.push_back(static_cast<float>(cpuUs));
        probe.freeMs.push_back(static_cast<float>(frameMs-seen.held));
    }
    // A frame's interval runs from the last tick's end to this one's: this tick's work is in it. Slow (> kSlowFrameMs):
    // ours when the tick itself took > kOwnTickUs; the worker's share read from whether it ran then.
    if(tickClock.worker)++probe.workerFrames;
    probe.tickHeld+=seen.tickHeld;
    probe.feet+=feetMs;
    if(frameMs>kSlowFrameMs) {
        ++probe.slow;
        if(tickUs>kOwnTickUs)++probe.slowTick;
        if(tickClock.worker)++probe.slowWorker;
        probe.slowMs+=frameMs;
        probe.slowSeen.Add(seen);
        if(frameMs-seen.held<=kSlowFrameMs)++probe.slowHeld;
    }
    if(tickUs>probe.worstTick) {
        probe.worstTick=tickUs;
        std::memcpy(probe.worstUs,tickClock.us,sizeof tickClock.us);
        std::memcpy(probe.worstCpu,tickClock.cpu,sizeof tickClock.cpu);
    }
    if(cpuUs>SumOf(probe.dearCpu)) {
        probe.dearTick=tickUs;
        std::memcpy(probe.dearUs,tickClock.us,sizeof tickClock.us);
        std::memcpy(probe.dearCpu,tickClock.cpu,sizeof tickClock.cpu);
    }
    if(frameMs>kStallMs && probe.stalls<kStallsMost) {
        ++probe.stalls;
        int top=0;
        for(int i=1;i<kPhases;++i)if(tickClock.us[i]>tickClock.us[top])top=i;
        char why[64],drawnWhy[64];
        threadwatch::Reasons(seen.why,why,sizeof why);
        threadwatch::Reasons(seen.renderWhy,drawnWhy,sizeof drawnWhy);
        Log("SWPTEST stall ms=%.0f tick_us=%.0f worker=%d top=%s:%.0f game_run=%.0f game_ready=%.0f game_page=%.0f game_lock=%.0f game_wait=%.0f "
            "unseen=%.0f tick_run=%.0f tick_ready=%.0f tick_page=%.0f tick_lock=%.0f tick_wait=%.0f worker_at=%.0f worker_run=%.0f worker_ready=%.0f "
            "worker_page=%.0f worker_lock=%.0f worker_wait=%.0f worker_unknown=%.0f held=%.0f tick_held=%.0f feet_ms=%.1f render_run=%.0f render_ready=%.0f render_lock=%.0f render_wait=%.0f beside=%.0f game_why=%s render_why=%s",
            frameMs,tickUs,tickClock.worker ? 1 : 0,kPhaseName[top],tickClock.us[top],seen.game.run,seen.game.ready,seen.game.page,seen.game.lock,
            seen.game.wait,seen.unseen,seen.tick.run,seen.tick.ready,seen.tick.page,seen.tick.lock,seen.tick.wait,seen.at,seen.worker.run,
            seen.worker.ready,seen.worker.page,seen.worker.lock,seen.worker.wait,seen.worker.unknown,seen.held,seen.tickHeld,feetMs,
            seen.render.run,seen.render.ready,seen.render.lock,seen.render.wait,seen.beside,why,drawnWhy);
    }
}
// `probe swprops room=1` (docs/notes/streamworld-props.md section 7): five buildings near the player, one after the other, taken down, somebody put
// in their place and the building let come up again the usual way (RoomFor): a soldier, an empty tank, the player on foot, the player in a
// tank (kept down over them, then their tank put beside it: up at once), an ant. A row each (SWROOM case=), read once what was put out has
// moved and what came up stands (kRoomReadTicks), and a unit's place as it was put too (SWROOM put), judged by sp::RoomOf and again by tests/autopilot/bigworld_analyze.py room(). One that
// cannot be gone through is a row too (RoomFail: ok=0 and why) and the next one begins; `room=2`: the empty tank's alone, `room=3`: the ant's.
// `room=4`: buildings broken by voxels first (RoomBreak): with a way out of them for a man, so that a soldier in their place stays where he is, a tank
// and an ant too if it is one for them (SWROOM who, by GirthOf), else they are put out; and by the roof alone, out of which nobody walks: put out as of a whole one.
struct RoomCase { const char* name; const char* row; sp::RoomKind kind; bool boards; voxel::Room broken=voxel::Room::none; };
constexpr RoomCase kRoomCases[]={
    {"soldier","ranger_rifle",sp::RoomKind::goes,false},{"tank","VEHICLE403_TANK_MISSION",sp::RoomKind::goes,false},{"foot",nullptr,sp::RoomKind::goes,false},
    {"aboard","VEHICLE403_TANK_MISSION",sp::RoomKind::person,true},{"bug","E650_GIANTANT01",sp::RoomKind::goes,false},
    {"soldier_way","ranger_rifle",sp::RoomKind::stays,false,voxel::Room::open},{"tank_way","VEHICLE403_TANK_MISSION",sp::RoomKind::stays,false,voxel::Room::open},
    {"bug_way","E650_GIANTANT01",sp::RoomKind::stays,false,voxel::Room::open},{"soldier_roof","ranger_rifle",sp::RoomKind::goes,false,voxel::Room::shut}};
constexpr ULONGLONG kRoomLostMs=5000;                                           // not seen where it was put for so long: said, and as often again
constexpr ULONGLONG kRoomStepMs=60000,kRoomSettleMs=2000,kRoomBoardMs=2000;
constexpr double kRoomNear=40.0,kRoomFar=250.0,kRoomLeast=12.0,kRoomBroad=60.0;   // m
constexpr std::uint64_t kRoomReadTicks=10;
struct RoomSpan { std::size_t first,end; };
constexpr RoomSpan kRoomSpans[]={{0,5},{1,2},{4,5},{5,std::size(kRoomCases)}};   // room=1..4
constexpr int kRoomBreaks=5,kRoomShots=12;                                      // the step before the first; blasts at most
constexpr ULONGLONG kRoomShotMs=3500;                                           // from one to the next: what it brought down lies by then
constexpr float kRoomShotM=4.0f,kRoomShotDamage=2000.0f;
std::atomic<int> roomAsked{0};
struct RoomRun {
    bool on=false;
    std::size_t at=0,cases=0,end=0;   // the case it is at, of how many, one past the last
    int step=0,good=0;           // step 0: a building chosen, 1: down, 2: built again, 3: who is in its place, 4: let come up
    ULONGLONG since=0,calmAt=0,seenAt=0,askedAt=0;
    std::uint64_t id=0;
    double x=0,y=0,z=0;          // the middle of its footprint on the ground (world)
    const void* who=nullptr;     // what stands there; null: the player
    double wx=0,wz=0;            // where it stood when the building was let come up
    std::uint64_t leftTick=0,overTick=0;   // tickNo the player's tank was put beside it, and it was over: 0, not yet
    std::uint64_t ms=0; std::int64_t left=-1; bool out=false;   // as it was over
    bool put=false;              // what was put out has been looked at where it was put (RoomPut)
    int shots=0;                 // RoomBreak's
    sp::RoomKind kind=sp::RoomKind::goes;   // the case's, or what the way out of the broken building makes it
    std::vector<std::uint64_t> used;
} room;
const Item* RoomItem(std::uint64_t id) noexcept {
    for(const auto& kv:blocks)
        if(kv.second->stage==Stage::kActive && kv.second->published)for(const Item& it:kv.second->items)if(!it.isFar && ItemId(it)==id)return &it;
    return nullptr;
}
void RoomOver(const char* why) noexcept {
    if(!room.on){roomHold=RoomHold{};return;}
    if(why)Log("SWROOM stop: %s",why);
    else Log("SWROOM done cases=%zu ok=%d",room.cases,room.good);
    room=RoomRun{};
    roomHold=RoomHold{};
}
void RoomStepTo(int step) noexcept { room.step=step;room.since=GameMs();room.seenAt=room.askedAt=0; }
// The case over, the next begun with nothing kept of it; its building comes up as any other, or waits for who is still in its place.
void RoomNextCase() noexcept {
    room.leftTick=room.overTick=0;room.put=false;
    room.who=nullptr;room.calmAt=0;room.id=0;room.shots=0;
    roomHold=RoomHold{};
    if(++room.at>=room.end)RoomOver(nullptr);
    else RoomStepTo(0);
}
void RoomFail(const char* why) noexcept {
    Log("SWROOM case=%s ok=0 id=%llu step=%d why=%s",kRoomCases[room.at].name,static_cast<unsigned long long>(room.id),room.step,why);
    RoomNextCase();
}
// A standing building with room for a tank under it, on its own ground, a way out of it; the nearest one not used yet.
bool RoomPick(double px,double pz) {
    double best=kRoomFar;
    for(const auto& kv:blocks) {
        const Block& b=*kv.second;
        if(b.stage!=Stage::kActive || !b.published)continue;
        for(const Item& it:b.items) {
            if(it.isFar || it.st!=St::kPlaced || it.fell || it.build.destroyed || it.build.omit || it.none || !ms::Alive(it.object.ctrl))continue;
            const sp::TemplateView& t=ItemTemplate(it);
            if(!sp::Hollow(t))continue;
            const sp::Prop& p=table->PropAt(it.index);
            const sp::Footprint f=sp::FootprintOf(t,p);
            const double w=f.hi[0]-f.lo[0],d=f.hi[1]-f.lo[1],u=(f.lo[0]+f.hi[0])*0.5,v=(f.lo[1]+f.hi[1])*0.5;
            const double x=f.x+u*std::cos(f.yaw)+v*std::sin(f.yaw),z=f.z-u*std::sin(f.yaw)+v*std::cos(f.yaw),away=std::hypot(x-px,z-pz);
            if((std::min)(w,d)<kRoomLeast || (std::max)(w,d)>kRoomBroad || away<kRoomNear || away>=best ||
               std::find(room.used.begin(),room.used.end(),ItemId(it))!=room.used.end())continue;
            const double base=BaseOf(it),y=StreamWorldBaseGround(x,z);
            if(!sp::ShutsIn(t,p,base,x,y,z) || std::fabs(y-base)>2.0 || !OutRound(x,y,z).ok)continue;
            best=away;room.id=ItemId(it);room.x=x;room.y=y;room.z=z;
        }
    }
    return best<kRoomFar;
}
// Who stands in the item's place: the case's (`who` null: the player on foot; its place in x, y, z), none: false.
bool RoomSubject(const Item& it,const RoomCase& c,const void*& who,double& x,double& y,double& z) {
    const sp::TemplateView& t=ItemTemplate(it);
    const sp::Prop& p=table->PropAt(it.index);
    const double base=BaseOf(it);
    if(!c.row) {
        LookAtPlayer();
        who=nullptr;x=onFoot.x;y=onFoot.y;z=onFoot.z;
        return onFoot.human && sp::ShutsIn(t,p,base,onFoot.x,onFoot.y,onFoot.z);
    }
    for(const StreamBody& u:StreamWorldBodies())
        if(u.object && (c.boards || !u.player) && sp::ShutsIn(t,p,base,u.x,u.y,u.z)) {
            if(c.boards && u.player && u.object==PlayerHuman())continue;   // the vehicle, not who is in it
            who=u.object;x=u.x;y=u.y;z=u.z;
            return true;
        }
    return false;
}
// A unit's own ball or capsule: its middle on the plane (world), its lowest point. False: a vehicle, a person played, or gone.
bool RoomBody(const void* who,double& x,double& y,double& z,double& radius) {
    gravity::Target t;
    float mid[3],r=0.0f,tall=0.0f;
    if(!who || !gravity::TargetOf(who,0xFFFFFF,&t) || !gravity::Round(t,mid,&r,&tall))return false;
    x=mid[0]+origin[0];y=mid[1]-tall+origin[1];z=mid[2]+origin[2];radius=r;
    return true;
}
// The unit just put out, in the tick it was (AttachStep comes first), before a step of its own: whether its body is clear of all that stands or
// comes up. A few ticks on it may be up the next wall by itself: an ant goes 0.4 m a tick and climbs what it meets.
void RoomPut(const char* name) {
    double x=0,y=0,z=0,r=0,h=NAN;
    if(!RoomBody(room.who,x,y,z,r))return;
    const sp::Shape of{0,0,r};
    bool clear=true;
    for(const sp::Solid& s:SolidsRound(x,z,r))clear=clear && !of.Touches(s.at,x,z);
    FloorAt(x,y,z,h);
    Log("SWROOM put case=%s id=%llu clear=%d over_ground=%.2f radius=%.2f at=(%.1f,%.1f,%.1f)",name,static_cast<unsigned long long>(room.id),clear ? 1 : 0,
        y-h,r,x,y,z);
}
// Who was put in the building's place is not seen there: all that are near, and what the place is.
void RoomLost(const Item& it,const char* name) {
    const sp::Footprint f=sp::FootprintOf(ItemTemplate(it),table->PropAt(it.index));
    double h=NAN;
    FloorAt(room.x,room.y,room.z,h);
    const StreamBody* least=nullptr;
    double best=1e30;
    int near30=0;
    for(const StreamBody& u:StreamWorldBodies()) {
        const double d=std::hypot(u.x-room.x,u.z-room.z);
        near30+=d<=30.0 ? 1 : 0;
        if(d<best){best=d;least=&u;}
    }
    Log("SWROOM lost case=%s id=%llu units=%zu within30=%d floor=%.2f foot=%.2f top=%.2f nearest=%.1f at=(%.1f,%.1f,%.1f) object=%p player=%d",name,
        static_cast<unsigned long long>(room.id),StreamWorldBodies().size(),near30,h,BaseOf(it)+f.foot,BaseOf(it)+f.top,least ? best : -1.0,least ? least->x : 0.0,
        least ? least->y : 0.0,least ? least->z : 0.0,least ? static_cast<const void*>(least->object) : nullptr,least && least->player ? 1 : 0);
}
// The next blast at the building that is to be broken, or it is as it should be (true): at the first wall on the way out that has the fewest of
// them, as its voxels stand now, till they say that who stands in the middle can walk out; or the roof's middle, once, and they say he cannot.
bool RoomBreak(const Item& it,const RoomCase& c,void* human) {
    const bool way=c.broken==voxel::Room::open;
    const float feet[3]={static_cast<float>(room.x-origin[0]),static_cast<float>(room.y-origin[1]),static_cast<float>(room.z-origin[2])};
    if(room.shots && voxel::VoxelMarked(VoxelKey(it))) {
        const voxel::Room is=voxel::VoxelRoom(VoxelKey(it),feet,{});
        if(is==c.broken)return true;
        if(is==voxel::Room::asked)return false;
    }
    if(room.shots>=(way ? kRoomShots : 1)){RoomFail("the building could not be broken as the case wants it");return false;}
    float at[3]={feet[0],static_cast<float>(BaseOf(it)+sp::FootprintOf(ItemTemplate(it),table->PropAt(it.index)).top-origin[1]),feet[2]};
    if(way && !voxel::VoxelWayOut(VoxelKey(it),feet,{},kRoomShotM,at)){RoomFail("its voxels have no way out that a blast could open");return false;}
    ++room.shots;
    const bool hit=edf41c::Blast(human,at,kRoomShotM,kRoomShotDamage);
    Log("SWROOM shot case=%s id=%llu n=%d hit=%d at=(%.1f,%.1f,%.1f)",c.name,static_cast<unsigned long long>(room.id),room.shots,hit ? 1 : 0,at[0],at[1],at[2]);
    room.calmAt=GameMs();
    return false;
}
void RoomTick() {
    if(const int asked=roomAsked.exchange(0,std::memory_order_acq_rel)) {
        room=RoomRun{};roomHold=RoomHold{};
        room.on=true;room.since=GameMs();
        room.at=kRoomSpans[asked-1].first;
        room.end=kRoomSpans[asked-1].end;
        room.cases=room.end-room.at;
        Log("SWROOM start cases=%zu",room.cases);
        if(InSession() || !RangePlaceOn() || !BoardingReady()) {
            RoomOver(InSession() ? "a session is on (the probe runs alone)" : RangePlaceOn() ? "the boarding is not in" : "the range's placing is off (ini RangePlace=1)");
            return;
        }
    }
    if(!room.on)return;
    unsigned char* const human=PlayerHuman();
    if(!human || human[kDead]){RoomOver("the player is gone");return;}
    const RoomCase& c=kRoomCases[room.at];
    const ULONGLONG now=GameMs();
    const float* const p=reinterpret_cast<const float*>(human+kPosition);
    const Item* const it=room.step ? RoomItem(room.id) : nullptr;
    if(room.step && !it){RoomFail("the building went with its block");return;}
    if(now-room.since>kRoomStepMs) {
        RoomFail("the step was not over in 60 s");
        return;
    }
    if(room.step==0) {
        if(nearMissing || !lead.have){room.calmAt=0;return;}
        if(!room.calmAt)room.calmAt=now;
        if(now-room.calmAt<kWalkCalmMs)return;
        if(!RoomPick(p[0]+origin[0],p[2]+origin[2])){RoomFail("no building near that one can stand in the place of");return;}
        room.used.push_back(room.id);
        Log("SWROOM begin case=%s id=%llu at=(%.1f,%.1f,%.1f)",c.name,static_cast<unsigned long long>(room.id),room.x,room.y,room.z);
        if(c.broken!=voxel::Room::none){room.calmAt=0;RoomStepTo(kRoomBreaks);return;}
        roomHold=RoomHold{room.id,0,0};
        RoomStepTo(1);
        return;
    }
    if(room.step==kRoomBreaks) {
        if(now-room.calmAt<kRoomShotMs || !RoomBreak(*it,c,human))return;
        Log("SWROOM broken case=%s id=%llu shots=%d open=%d",c.name,static_cast<unsigned long long>(room.id),room.shots,c.broken==voxel::Room::open ? 1 : 0);
        roomHold=RoomHold{room.id,0,0};
        RoomStepTo(1);
        return;
    }
    if(room.step==1) {
        if(it->st!=St::kIdle)return;
        roomHold=RoomHold{0,room.id,0};
        RoomStepTo(2);
        return;
    }
    if(room.step==2) {
        if(it->st!=St::kReady)return;
        double h=0.0;
        if(!FloorAt(room.x,room.y,room.z,h)){RoomFail("no ground in the building's place");return;}
        const float at[3]={static_cast<float>(room.x-origin[0]),static_cast<float>(h-origin[1]),static_cast<float>(room.z-origin[2])};
        bool made=false;
        if(!c.row){const float feet[3]={at[0],at[1]+0.1f,at[2]};made=WarpHuman(human,feet);}
        else for(int i=0;i<debugspawn::kEntryCount;++i)if(std::strcmp(debugspawn::kEntries[i].id,c.row)==0) {
            wchar_t note[96]{};
            const int st=PlaceRow(i,at,note,96);
            made=st==kDebugSpawnDone || st==kDebugSpawnLoading;
            break;
        }
        if(!made){RoomFail("nobody could be put in the building's place (see DEBUGSPAWN)");return;}
        RoomStepTo(3);
        return;
    }
    const void* who=nullptr;
    double x=0,y=0,z=0;
    const bool inside=RoomSubject(*it,c,who,x,y,z);
    if(room.step==3) {
        if(!inside) {
            if(now-room.since>=kRoomLostMs && now-room.askedAt>=kRoomLostMs){room.askedAt=now;RoomLost(*it,c.name);}
            return;
        }
        if(!room.seenAt)room.seenAt=now;
        if(c.boards && !StreamWorldAboard(human)) {
            room.seenAt=0;
            if(!BoardingUnderway() && now-room.askedAt>=kRoomBoardMs){room.askedAt=now;BoardingRequest(static_cast<unsigned char*>(const_cast<void*>(who)));}
            return;
        }
        if(c.row && std::strncmp(c.row,"VEHICLE",7)==0 && now-room.seenAt<kRoomSettleMs)return;   // a tank settles on its springs
        room.kind=c.kind;
        if(c.broken==voxel::Room::open) {
            const voxel::Girth size=GirthOf(who);
            const float at[3]={static_cast<float>(x-origin[0]),static_cast<float>(y-origin[1]),static_cast<float>(z-origin[2])};
            const voxel::Room is=voxel::VoxelRoom(VoxelKey(*it),at,size);
            if(is==voxel::Room::asked)return;
            room.kind=is==voxel::Room::open ? sp::RoomKind::stays : sp::RoomKind::goes;
            Log("SWROOM who case=%s id=%llu half=%.2f tall=%.2f open=%d at=(%.1f,%.1f,%.1f)",c.name,static_cast<unsigned long long>(room.id),size.half,size.tall,
                is==voxel::Room::open ? 1 : 0,x,y,z);
        }
        room.who=who;room.wx=x;room.wz=z;
        roomHold=RoomHold{};
        RoomStepTo(4);
        return;
    }
    if(!room.put && roomHold.out==room.id && c.row && !c.boards) {
        room.put=true;
        RoomPut(c.name);
    }
    if(!room.overTick) {
        const std::uint64_t ms=now-room.since;
        const std::int64_t after=room.leftTick ? static_cast<std::int64_t>(tickNo-room.leftTick) : -1;
        // one put out once the player has left is how it is meant to come up
        const sp::RoomSeen seen{it->st==St::kPlaced,roomHold.out==room.id && !room.leftTick,inside,ms,after};
        if(sp::RoomOf(room.kind,seen)==sp::RoomEnd::going) {
            if(room.kind!=sp::RoomKind::person || room.leftTick || ms<sp::kRoomPersonMs || !inside)return;
            sp::Spot to;
            const char* why="";
            if(!PutVehicleOut(static_cast<const unsigned char*>(who),room.y,to,why)){RoomFail(why);return;}
            room.leftTick=tickNo;
            Log("SWROOM left case=%s id=%llu ms=%llu to=(%.1f,%.1f,%.1f)",c.name,static_cast<unsigned long long>(room.id),static_cast<unsigned long long>(ms),to.x,to.y,to.z);
            return;
        }
        room.overTick=tickNo;room.ms=ms;room.left=after;room.out=seen.out;
        return;
    }
    if(tickNo-room.overTick<kRoomReadTicks)return;   // what was put somewhere is read there from the next step of its own on
    // A unit is in it by the middle of its body: the point under an ant (its place) is on the wall when it has climbed that from outside.
    bool in=inside;
    double bx=0,by=0,bz=0,br=0;
    if(RoomBody(room.who,bx,by,bz,br))in=sp::ShutsIn(ItemTemplate(*it),table->PropAt(it->index),BaseOf(*it),bx,by,bz);
    const sp::RoomSeen seen{it->st==St::kPlaced,room.out,in,room.ms,room.left};
    const bool good=sp::RoomOf(room.kind,seen)==sp::RoomEnd::good;
    double tx=NAN,ty=NAN,tz=NAN;   // where who was in its place is now
    if(!room.who){tx=p[0]+origin[0];ty=p[1]+origin[1];tz=p[2]+origin[2];}
    for(const StreamBody& u:StreamWorldBodies())if(room.who && u.object==room.who){tx=u.x;ty=u.y;tz=u.z;}
    double h=NAN;
    if(std::isfinite(tx))FloorAt(tx,ty,tz,h);
    Log("SWROOM case=%s ok=%d id=%llu placed=%d ms=%llu out=%d inside=%d left_ticks=%lld moved=%.1f over_ground=%.2f",c.name,good ? 1 : 0,
        static_cast<unsigned long long>(room.id),seen.placed ? 1 : 0,static_cast<unsigned long long>(seen.ms),seen.out ? 1 : 0,in ? 1 : 0,
        static_cast<long long>(seen.left),std::hypot(tx-room.wx,tz-room.wz),ty-h);
    room.good+=good ? 1 : 0;
    RoomNextCase();
}
void ProbeTick() {
    RoomTick();
    if(probeAsked.exchange(false,std::memory_order_acq_rel)) {
        AcquireSRWLockShared(&probeLock);
        probe.req=probeQueued;
        ReleaseSRWLockShared(&probeLock);
        probe.on=true;probe.acted=false;probe.began=GameMs();probe.reportAt=probe.began+kProbeEveryMs;probe.tryAt=0;
        probe.walks=probe.walked=false;probe.calmAt=0;
        probe.frames.clear();
        ProbeWindowClear();
        probe.stalls=0;
        probe.nearFrames=probe.nearMissFrames=probe.nearMissMost=0;
        probe.speedMost=0.0;
        probe.watched.clear();
        probe.jumpOpen=false;probe.jumpSeen=jumpAt;probe.jumpFrames=0;
        probe.walk=0.0;
        if(!watch.Start())Log("SWPTEST the threads' states cannot be asked: no slow frame is told from the worker's");
        watch.Close();
        QueryPerformanceCounter(&probe.last);
        Log("SWPTEST start destroy=%d break=%d settle=%d walk=%d layers=%d",probe.req.destroy,probe.req.breaks,probe.req.settle,probe.req.walk,
            probe.req.layers);
        return;
    }
    if(!probe.on)return;
    LARGE_INTEGER now,f;
    QueryPerformanceCounter(&now);
    const threadwatch::Frame seen=watch.Close();
    if(WalkStep()){probe.last=now;return;}
    QueryPerformanceFrequency(&f);
    const double frameMs=static_cast<double>(now.QuadPart-probe.last.QuadPart)*1000.0/static_cast<double>(f.QuadPart);
    const double tickUs=SumOf(tickClock.us),cpuUs=SumOf(tickClock.cpu);
    MachineStep();
    probe.last=now;
    // The frame the probe itself held to read the heap is none of the game's: out of the window, told apart.
    const double walk=probe.walk;
    probe.walk=0.0;
    if(walk>0.0)Log("SWPTEST walked ms=%.0f walk_ms=%.0f tick_us=%.0f: a frame the probe read the heap in, not counted",frameMs,walk,tickUs);
    if(walk<=0.0)ProbeFrame(frameMs,tickUs,cpuUs,seen);
    if(jumpAt!=probe.jumpSeen) {
        if(probe.jumpOpen)JumpClose(true);
        probe.jumpOpen=true;probe.jumpSeen=probe.jumpFrom=jumpAt;probe.jumpD=jumpD;
        probe.jumpMiss=0;probe.lastMissAt=0;probe.missNow=false;
    }
    if(lead.have) {
        ++probe.nearFrames;
        probe.speedMost=(std::max)(probe.speedMost,std::sqrt(motion.vx*motion.vx+motion.vz*motion.vz));
        if(probe.jumpOpen) {
            ++probe.jumpFrames;
            probe.missNow=nearMissing>0;
            if(nearMissing){++probe.jumpMiss;probe.lastMissAt=GameMs();}
        } else if(nearMissing) {
            ++probe.nearMissFrames;
            probe.nearMissMost=(std::max)(probe.nearMissMost,nearMissing);
            Log("SWPTEST near miss n=%d idle=%d queued=%d ready=%d going=%d id=%llu dist=%.1f frame_ms=%.0f tick_us=%.0f tick_cpu_us=%.0f jobs=%zu",nearMissing,
                missed.idle,missed.queued,missed.ready,missed.going,static_cast<unsigned long long>(missed.id),missed.dist,frameMs,tickUs,
                tickClock.rate>0.0 ? cpuUs : -1.0,jobsOn);
        }
    }
    if(probe.jumpOpen && GameMs()-probe.jumpFrom>=kJumpWindowMs)JumpClose(false);
    if(!probe.acted && GameMs()-probe.began>=static_cast<ULONGLONG>(probe.req.settle)*1000 && GameMs()>=probe.tryAt) {
        probe.tryAt=GameMs()+1000;
        probe.acted=ProbeAct();
    }
    if(GameMs()>=probe.reportAt){probe.reportAt=GameMs()+kProbeEveryMs;ProbeReport();}
}
}  // namespace

bool StreamWorldPropsProbe(const char* args) noexcept {
    ProbeReq r;
    if(!ParseProbe(args,r)) {
        Log("SWPTEST request refused: \"%s\" (destroy=0..64 break=0..64 settle=0..3600 walk=0..8 layers=0..1 room=0..4)",args ? args : "");
        return false;
    }
    if(r.survey && (!Cfg().debug || InSession() || !StreamWorldEarthLoading())) {
        Log("SWPTEST survey refused: only an offline Earth range is eligible");
        return false;
    }
    if(r.room) {   // a run of its own: nothing else of the request is done
        Log("SWROOM request queued");
        roomAsked.store(r.room,std::memory_order_release);
        return true;
    }
    AcquireSRWLockExclusive(&probeLock);
    probeQueued=r;
    ReleaseSRWLockExclusive(&probeLock);
    walking.store(r.walk>0 || r.layers>0,std::memory_order_release);
    probeAsked.store(true,std::memory_order_release);
    return true;
}

bool StreamWorldPropSite(std::uint64_t key,float position[3],float rotation[4],std::shared_ptr<const voxel::Origin>* of) noexcept {
    sp::Prop p{};
    if(!table || !(key>>63) || !table->FindProp(key&~(std::uint64_t{1}<<63),p))return false;
    const sp::TemplateView& shape=table->Template(p.tpl);
    const sp::Build build=sp::BuildFor(shape,states.Of(p.id));
    if(build.destroyed || build.omit || origins[p.tpl]==nullptr)return false;      // as PlaceOne
    float at[3],m[16];
    LocalPos(p.x,p.dy,p.z,at);
    sp::YawMatrix(p.yaw,at,m);
    voxel::render::Place turned;
    if(!voxel::render::FromMatrix(m,&turned))return false;
    std::memcpy(position,turned.t,3*sizeof(float));std::memcpy(rotation,turned.q,4*sizeof(float));
    *of=origins[p.tpl];
    return true;
}

void StreamWorldPropGone(std::uint64_t key) noexcept {
    sp::Prop p{};
    if(!table || !(key>>63) || !Records() || !table->FindProp(key&~(std::uint64_t{1}<<63),p))return;
    sp::StateEvent ev[2];
    const int n=sp::NewEvents(states.Of(p.id),sp::Seen{true,0.0f,0},table->Template(p.tpl).durability,kHpStep,ev);
    for(int k=0;k<n;++k){ev[k].id=p.id;Post(p,ev[k]);}
}

bool StreamWorldHookCollapse() noexcept { return HookCollapse(); }

bool StreamWorldPropsProbed() noexcept { return probe.on; }
void StreamWorldPropsWalked(double ms) noexcept { probe.walk+=ms; }
void StreamWorldPropsHolds(int lap) noexcept {
    std::size_t by[7]{},fars=0,obstacles=0,slots=0;
    for(const auto& kv:blocks)
        for(const Item& it:kv.second->items) {
            if(it.isFar && it.st==St::kPlaced)++fars;else ++by[static_cast<std::size_t>(it.st)];
            obstacles+=aiobstacle::Held(it.obstacle) ? 1 : 0;
        }
    for(const std::uint8_t used:slotUsed)slots+=used;
    const auto of=[&](St st){return by[static_cast<std::size_t>(st)];};
    Log("SWMEM props n=%d blocks=%zu singles=%zu fars=%zu ready=%zu queued=%zu going=%zu stuck=%zu obstacles=%zu slots=%zu retired=%zu left=%zu states=%zu ground=%lld body_slots=%u",
        lap,blocks.size(),of(St::kPlaced),fars,of(St::kReady),of(St::kQueued),of(St::kGoing),of(St::kStuck),obstacles,slots,retired.Size(),
        left.Size(),states.Count(),groundOpened,HavokBodyCount());
}
bool StreamWorldPropsReturning() noexcept { return returned.on; }
bool StreamWorldPropsWalking() noexcept { return walking.load(std::memory_order_acquire); }

void StreamWorldPropFell(unsigned char* o,const float at[3]) noexcept {
    if(!Readable(o,ms::kObjSpan,true) || !Matches(kForced,kForcedHead,sizeof kForcedHead) || !ForcedKnown(o)) {
        Log("SWPROP a voxel building stays up: its object or slot 15 is not the stock's");
        return;
    }
    o[ms::kObjDestroyed]=0;                     // slot 15 does nothing for one that says so
    ForceDestroy(o,at);
}
void StreamWorldPropsTick() noexcept {
    struct InTick {
        InTick() noexcept { watch.InTick(true); }
        ~InTick(){ watch.InTick(false); }
    } const inTick;
    ClockStart(jobsOn!=0);
    ++tickNo;
    feetMs=0.0;
    if(pendingFresh.load(std::memory_order_acquire))TakeTable();
    letGo=0;
    bool open=false;
    if(left.Size() || retired.Size()) {
        const ms::Map map=ms::MapNow();
        open=LaidInOpen(map);
        if(open)LeftStep(map);
        else if(map.mgr)LoseLeft("a new map");
    }
    if(earthVisit && !refused && Cfg().streamWorldProps) {
        try {
            TakeHooks();
            EarthStep();
        } catch(...) {
            Log("SWPROP Earth: survey transition not completed");
            earthVisit->nextCheck=GameMs()+5000;
        }
    }
    if(!table || refused || !Cfg().streamWorldProps) {
        if(open)ReleaseRetired();   // what was let go is freed even with the props refused or turned off since
        // No props here: a walk asked for has nothing to cross (the racetrack must not wait for it for ever).
        if(PlayerHuman() && walking.exchange(false,std::memory_order_acq_rel))
            Log("SWPTEST path asked=%d walkers=0 arrived=0 lost=0 points=0 inside=0 why: no props on this map",probeQueued.walk);
        return;
    }
    try {
        const ms::Map map=ms::MapNow();
        if(!earthVisit)TakeHooks();
        if(!originKnown || !map.mgr)return;
        if(!ms::PrintsOk("SWPROP") || !mappacks::Installed()) {
            refused=true;
            Log("SWPROP refused: %s",mappacks::Installed() ? "the map placement code differs" : "the extra packs' hooks are not in");
            return;
        }
        if(!cullqueue::Installed()) {
            refused=true;
            Log("SWPROP refused: the culling queue is not taken (cull_queue.h), a Preload built on the worker would race the steps' run of it");
            return;
        }
        if(!HookCollapse()){refused=true;return;}
        // A let-go Preload waits out the render thread's draw (Retire): without the fence's count it never could.
        std::uint64_t fences=0;
        if(!RenderFencesPassed(fences)) {
            refused=true;
            Log("SWPROP refused: the render fence wait is not in (frame_pacing.cpp), a let-go Preload could not wait out the draw");
            return;
        }
        if(retired.Capacity()<2*static_cast<std::size_t>(kMostLive))retired.Reserve(2*static_cast<std::size_t>(kMostLive));
        if(left.Capacity()<kMostLive)left.Reserve(kMostLive);
        laidIn=map;
        TakeFalls();
        GroundStep();
        Lap(kPhSetup);
        if(!earthVisit || !earthVisit->draining)Prefetch();
        Lap(kPhPrefetch);
        for(std::size_t i=0;jobsOn && sp::StepMore(i,kJobs,TickUs(),TickBudget()) && BatchDone(map);++i) {}
        if(jobsOn && !workerSlowSaid && GameMs()-jobs[jobFront].since>kWorkerMs) {
            workerSlowSaid=true;
            Log("SWPROP the worker has run past %llu s (still waited for)",kWorkerMs/1000);
        }
        Lap(kPhBatch);
        // The leases polled; the active blocks' wants (the tiers) worked out and what is no longer wanted taken down.
        sp::NearParams np;
        np.radius=static_cast<double>(Cfg().streamWorldPropsNear);
        nearMissing=0;
        voxelMarks=voxel::VoxelMarks();
        UnseenStep();
        WardStep();
        ImpactStep();
        for(auto& kv:blocks) {
            Block& b=*kv.second;
            if(b.stage==Stage::kLeasing) {
                const int lease=table->Generated() ? districtLease : b.lease;
                const mappacks::LeaseState ls=lease>=0 ? mappacks::PollLease(lease) : mappacks::LeaseState::kFailed;
                if(ls==mappacks::LeaseState::kWaiting) {
                    if(GameMs()-b.since>kLeaseMs){Log("SWPROP block=(%d,%d): its packs not open in %llu s",b.key.x,b.key.z,kLeaseMs/1000);b.stage=Stage::kFailed;}
                    continue;
                }
                if(ls!=mappacks::LeaseState::kReady){b.stage=Stage::kFailed;continue;}
                b.stage=Stage::kActive;
                wardDue=true;
                b.leased=true;
                b.since=GameMs();
            }
            if(b.stage!=Stage::kActive)continue;
            if(b.published)FallStep(b,map);
            Wants(b,np);
            Settle(b,map);
        }
        Lap(kPhLeases);
        FeetStep(map);
        StartBatch(map);
        Lap(kPhBatch);
        AttachStep(map);
        ObstacleStep();
        for(auto& kv:blocks)if(kv.second->stage==Stage::kActive && kv.second->published)CountNearMissing(*kv.second,np);
        BackStep();
        if(nearMissing){++sumNearMissFrames;sumNearMissMost=(std::max)(sumNearMissMost,nearMissing);}
        Lap(kPhAttach);
        for(auto it=blocks.begin();it!=blocks.end();) {
            Block& b=*it->second;
            if(b.stage==Stage::kActive && b.published){ReadyCheck(b);FollowStep(b);WatchStep(b,map);}
            else if(b.stage==Stage::kFailed && !b.published)BeginTeardown(b);
            if(b.stage==Stage::kTearing && TeardownStep(b,map)) {
                table->Release(b.key);
                it=blocks.erase(it);
                continue;
            }
            ++it;
        }
        Lap(kPhBlocks);
        ReleaseRetired();   // last: what can wait a tick takes only what the frame has left
        Lap(kPhRetire);
        Summary();
        Lap(kPhSummary);
        ProbeTick();
    } catch(...) {
        refused=true;
        Log("SWPROP refused: out of memory (the props left as they are)");
    }
}

void StreamWorldPropsSceneOver() noexcept {
    if(probe.on) {   // what it watched goes with the scene: asked for again on the next one
        probe.on=false;
        watch.Stop();
        if(!probeAsked.load(std::memory_order_acquire))walking.store(false,std::memory_order_release);
        Log("SWPTEST over: the scene ended");
    }
    if(earthVisit)earthVisit->Reset();
    LetGoAll("scene over");
    LoseLeft("scene over");   // the map is freed next: the next one's may lie at the same addresses
    laidIn=ms::Map{};
    AcquireSRWLockExclusive(&hookLock);
    hooks.clear();
    ReleaseSRWLockExclusive(&hookLock);
    originKnown=false;   // nothing built again until the next map's blocks are in
}

void ResetStreamWorldProps() noexcept {
    if(earthVisit)earthVisit->Reset();
    LetGoAll("mission start");
    swwalk::Reset();probe.walks=probe.walked=false;probe.calmAt=0;   // a walk asked for starts over on the new map
    AcquireSRWLockExclusive(&hookLock);
    hooks.clear();
    ReleaseSRWLockExclusive(&hookLock);
    // The states are the room's: a new run clears them through the channel (StreamWorldPropsStatesClear), not the reset.
    groundWhole=true;   // a retry on the same map: what the last run opened is told again or closed
    ++groundRun;
    originKnown=false;
    refused=false;
    motion=sp::Motion{};secondMotion={};
    lead=Lead{};secondLead={};secondAltitude=0;
    jumpAt=0;jumpD=0.0;landed=Landed{};
    leaving=Leaving{};returned=Return{};
    nearMissing=0;
    summaryAt=0;
    if(pendingFresh.load(std::memory_order_acquire))TakeTable();
}
}  // namespace crew

// The autopilot's `probe swprops <args>` (tests/autopilot/autopilot.cpp): any thread; false when they do not parse.
extern "C" __declspec(dllexport) bool __cdecl EDF6VehicleCrew_StreamWorldPropsV1(const char* args) {
    return crew::StreamWorldPropsProbe(args);
}

namespace crew {
void gpufx::worldgeo::OfferStreamed(buildingmotion::Vec3 eye,gpufx::worldgeo::Candidates& nearby) noexcept {
    if(!table || blocks.empty())return;
    for(const auto& pair:blocks) {
        const auto& block=*pair.second;
        if(block.stage!=Stage::kActive || !block.published)continue;
        // Generated lots never leave the owning 1024 m tile. Reject whole
        // distant tiles before a per-object walk for the reflection camera.
        if(table->Generated() && originKnown &&
           (std::fabs(sw::BlockCentreX(block.key)-origin[0]-eye.x)>sw::kBlock*.5+kReach+1. ||
            std::fabs(sw::BlockCentreZ(block.key)-origin[2]-eye.z)>sw::kBlock*.5+kReach+1.))continue;
        for(const auto& it:block.items) {
            if(it.st!=St::kPlaced || it.isFar || it.fell || it.unseen || !it.object.ctrl ||
               it.slot<kSlotBase || it.slot-kSlotBase>=kMostLive)continue;
            const auto d2=Distance2(eye,Point(it.pos));
            if(!(d2<=kReach*kReach))continue;
            // The registry is shared with the preload worker. Never keep
            // its object beyond this lock; LockBuilding takes its own ref.
            AcquireSRWLockShared(&regLock);
            const auto& r=regs[it.slot-kSlotBase];
            if(r.model && r.built && r.object.ctrl==it.object.ctrl && r.object.ptr==it.object.ptr)
                nearby.Offer(r.record,d2);
            ReleaseSRWLockShared(&regLock);
        }
    }
}

bool StreamPropBuildingOf(std::uint32_t record,StreamPropBuilding& out) noexcept {
    bool found=false;
    AcquireSRWLockShared(&regLock);
    if(const Reg* r=RegAt(record);r && !r->geometryOnly){out={r->model,r->built,r->id};found=true;}
    ReleaseSRWLockShared(&regLock);
    return found;
}
bool StreamPropViewOf(std::uint32_t record,StreamPropView& out) noexcept {
    StreamPropView view{};
    AcquireSRWLockShared(&regLock);
    if(const Reg* r=RegAt(record)) {
        view.model=r->model;view.built=r->built;view.id=r->id;view.shapes=r->shapes;
    }
    ReleaseSRWLockShared(&regLock);
    out=std::move(view);return out.model!=nullptr;
}
bool StreamPropObject(std::uint32_t record,unsigned char*& object,unsigned char*& control) noexcept {
    ms::Shared o{};
    AcquireSRWLockShared(&regLock);
    if(const Reg* r=RegAt(record))o=r->object;
    ReleaseSRWLockShared(&regLock);
    if(!o.ctrl || !o.ptr)return false;
    // A strong reference only while one is still held (the weak_ptr lock): never from 0.
    for(LONG n=*ms::Uses(o.ctrl);n>0;n=*ms::Uses(o.ctrl))
        if(InterlockedCompareExchange(ms::Uses(o.ctrl),n+1,n)==n){object=static_cast<unsigned char*>(o.ptr);control=o.ctrl;return true;}
    return false;
}

}
