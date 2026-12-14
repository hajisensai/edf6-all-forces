// The streamed world's site props at run time (streamworld_props.h; docs/streamworld-props.md §3, §4).
//
// Per block of the table (a bucket), one record through these stages:
//   kLeasing   the block is near (PrefetchBlocks) or published: its templates' names asked of the extra packs
//              (mappacks::Ensure, the packs opened on map_packs' worker);
//   kBuilding  the lease ready, every name found (mappacks::Missing, the hits held until the Preloads are built): one
//              worker (the Havok router up) lays each prop's fragment out and makes its Preload (0x111020);
//   kBuilt     waiting for the block to be published;
//   kAttach    published: a few props a frame (ini StreamWorldPropsPerFrame / StreamWorldPropsFrameUs) made and attached
//              (map_spawn.h Spawn), then `SWPROP ready` with the ms from the publish;
//   kLive      watched: a prop's destroyed flag / hp read every kWatchMs, a change posted as a block state event (the
//              host's, or offline);
//   kTearing   the block parked (or out of reach before it was ever published): the objects deleted, waited for to
//              expire, their entries erased, the Preloads and fragments let go, the lease released; then the record goes
//              (a block published again meanwhile starts a new one).
// A prop is built from its state (streamworld_props_logic.h BuildFor): destroyed with its `_gr` ground only (+0x188 /
// +0x19C written: the stock end state without the collapse), destroyed without one not at all, damaged without the
// parts broken off and its hp written. A prop destroyed while live goes through the stock destruction (its collapse,
// debris, sound); only its end state is recorded.
#include "streamworld_props.h"
#include "streamworld_props_logic.h"
#include "ai_obstacle.h"
#include "config.h"
#include "edf_layout.h"
#include "map_packs.h"
#include "map_spawn.h"
#include "nav_changes.h"
#include "memory.h"
#include "netprobe.h"
#include "plugin_log.h"
#include "plugin_net.h"
#include "scene.h"
#include "scene_object.h"
#include "streamworld.h"
#include <Windows.h>
#include <malloc.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace crew {
namespace {
namespace sp=swprops;
namespace sw=streamworld;
namespace ms=mapspawn;

constexpr std::uint32_t kSlotBase=0x100;          // past the probe's slots (streamworld_objects.cpp: < 16)
constexpr std::uint32_t kMostLive=1u<<14;          // props out at once (a block ring of the table's densest: far under)
constexpr ULONGLONG kWatchMs=500,kExpireMs=15000,kLeaseMs=60000,kWorkerMs=60000,kSummaryMs=10000;
constexpr float kHpStep=0.05f;                     // an hp event per 5 % of the def's durability lost
constexpr double kDropMargin=512.0;                // m past the prefetch reach before an unpublished block's record goes
constexpr std::size_t kMostTableBytes=std::size_t{256}<<20;

struct Prop {
    std::uint32_t index=0;            // into the table's props
    std::uint32_t slot=0;             // 0: none (kSlotBase + k)
    unsigned char* frag=nullptr;      // the fragment, then the cinfo after it
    std::size_t fragBytes=0;
    sp::Layout layout;
    sp::Build build;
    float pos[3]{};
    ms::Shared preload{};
    ms::Shared object{};
    unsigned char* node=nullptr;
    aiobstacle::Handle obstacle;      // the hull in the stock AI's worlds while the prop stands
    float box[4]{};                   // its footprint, game x0 z0 x1 z1 (navchanges): set when placed
    double buildUs=0.0;
    bool placed=false,skipped=false;
};

enum class Stage : std::uint8_t { kLeasing,kBuilding,kBuilt,kAttach,kLive,kTearing,kFailed };
const char* StageName(Stage s) noexcept {
    switch(s) {
    case Stage::kLeasing: return "leasing";
    case Stage::kBuilding: return "building";
    case Stage::kBuilt: return "built";
    case Stage::kAttach: return "attach";
    case Stage::kLive: return "live";
    case Stage::kTearing: return "tearing";
    case Stage::kFailed: return "failed";
    }
    return "?";
}

struct Block;
struct Job {
    Block* block=nullptr;
    ms::Map map;
    std::atomic<bool> done{false};
    bool router=false;
};

struct Block {
    sw::BlockKey key;
    Stage stage=Stage::kLeasing;
    int lease=-1;
    ULONGLONG since=0;                // GameMs the stage began
    bool published=false,again=false; // again: published again while tearing
    bool prefetched=false;            // the record began before the publish
    double pubMs=0.0;                 // NowMs of the publish (the pop-in clock)
    std::vector<Prop> props;
    std::vector<mappacks::Ref> held;  // the names' cache hits, held until the Preloads are built
    std::size_t next=0;               // the attach's / watch's position
    ULONGLONG watchAt=0;
    int placed=0,skipped=0,failedPlace=0;
    double attachUs=0.0;
    long bodiesBefore=-1;
    double laid[3]{};                 // the origin the fragments were laid out under
};

// --- state ---
SRWLOCK pendingLock=SRWLOCK_INIT;
std::shared_ptr<sp::Table> pendingTable;           // MapLoading's (the loader's thread), taken on the game thread
std::wstring pendingName;
std::atomic<bool> pendingFresh{false};              // the mission's reset may run before or after the preload
struct Hook { bool in; sw::BlockKey key; double origin[3]; };
SRWLOCK hookLock=SRWLOCK_INIT;
std::vector<Hook> hooks;                           // the stream's publishes / parks, taken by the tick

std::shared_ptr<sp::Table> table;                  // the open map's (null: no props)
std::wstring mapName;
std::vector<std::vector<sp::NeedName>> needs;      // per template
sp::States states;
bool registered=false;            // the objects channel taken (StreamWorldRegisterState, once)
bool originKnown=false;
double origin[3]{};
std::map<sw::BlockKey,std::unique_ptr<Block>> blocks;
std::vector<std::unique_ptr<Block>> stuck;         // torn down but an object would not expire: kept, never freed
std::vector<std::uint8_t> slotUsed(kMostLive,0);
Job job;
HANDLE worker=nullptr;
bool workerSlowSaid=false;
bool refused=false;
ULONGLONG summaryAt=0;
struct Motion { bool have=false; double x=0,z=0,vx=0,vz=0; ULONGLONG ms=0; } motion;
// The summary's counts since the last one.
int sumReady=0,sumTorn=0,sumEvents=0,sumObstacles=0,sumObstaclesGone=0;
double sumWorstReadyMs=0.0,sumWorstFrameUs=0.0;

double NowMs() noexcept {
    LARGE_INTEGER c,f;
    QueryPerformanceCounter(&c);
    QueryPerformanceFrequency(&f);
    return static_cast<double>(c.QuadPart)*1000.0/static_cast<double>(f.QuadPart);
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
void FreeSlot(std::uint32_t slot) noexcept {
    if(slot>=kSlotBase && slot-kSlotBase<kMostLive)slotUsed[slot-kSlotBase]=0;
}

// --- the table ---
std::shared_ptr<sp::Table> ReadTable(const std::wstring& file,bool* there) {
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
    auto t=std::make_shared<sp::Table>();
    const char* why=nullptr;
    if(!t->Parse(std::move(bytes),&why)) {
        Log("SWPROP table %ls refused: %s (no props: rewrite it with pylib/streamworld_props.py)",file.c_str(),why ? why : "?");
        return nullptr;
    }
    return t;
}

// --- state events ---
// The room's block state events (streamworld_net.h StateChannel::objects, docs/streamworld-re.md §11.12): the host numbers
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
// Only the host (or offline) records what it sees: the stock forwards a guest's hits to the host, whose objects fall the
// same; a guest's own reading would only repeat it (the table would take it: the states are order-free, but each is an
// event of the room's).
bool Records() noexcept { return !InSession() || plugin_net::Host(); }

void Post(const sp::Prop& p,const sp::StateEvent& e) noexcept {
    unsigned char data[sp::kEventDataBytes];
    sp::EncodeEventData(e,data);
    const std::uint32_t seq=PostState(p.x,p.z,data,sizeof data);
    ++sumEvents;
    Log("SWPROP state id=%llu kind=%d hp=%.1f parts=0x%llx seq=%u",static_cast<unsigned long long>(p.id),static_cast<int>(e.kind),
        static_cast<double>(e.hp),static_cast<unsigned long long>(e.parts),seq);
}

// --- the blocks ---
sp::TemplateView TemplateOf(const Prop& p) noexcept { return table->Template(table->PropAt(p.index).tpl); }

// The lease of the block's templates' names. False (logged): a pack could not be asked for.
bool AskLease(Block& b) noexcept {
    const sp::Bucket k=table->Find(b.key);
    std::vector<bool> seen(table->Templates(),false);
    std::vector<mappacks::Name> names;
    for(std::uint32_t i=k.first;i<k.first+k.count;++i) {
        const std::uint16_t t=table->PropAt(i).tpl;
        if(seen[t])continue;
        seen[t]=true;
        for(const sp::NeedName& n:needs[t])
            names.push_back({n.collision ? mappacks::Kind::kCollision : mappacks::Kind::kModel,reinterpret_cast<const wchar_t*>(n.name.c_str())});
    }
    b.lease=names.empty() ? -1 : mappacks::Ensure(names.data(),static_cast<int>(names.size()));
    int ids[8];
    const int packs=b.lease>=0 ? mappacks::LeasePacks(b.lease,ids,8) : 0;
    Log("SWPROP lease block=(%d,%d) props=%u names=%zu packs=%d prefetched=%d%s",b.key.x,b.key.z,k.count,names.size(),packs,
        b.prefetched ? 1 : 0,b.lease<0 ? " refused" : "");
    return b.lease>=0;
}

Block& NewBlock(const sw::BlockKey& key,bool published) {
    auto b=std::make_unique<Block>();
    b->key=key;
    b->published=published;
    b->prefetched=!published;
    if(published)b->pubMs=NowMs();
    b->since=GameMs();
    Block& r=*b;
    blocks[key]=std::move(b);
    if(!AskLease(r)){r.stage=Stage::kFailed;}
    return r;
}

// Every name the block's templates ask for found now (held until the worker is done). False (logged): one missing.
bool Gate(Block& b,const ms::Map& map) noexcept {
    const sp::Bucket k=table->Find(b.key);
    std::vector<bool> seen(table->Templates(),false);
    for(std::uint32_t i=k.first;i<k.first+k.count;++i) {
        const std::uint16_t t=table->PropAt(i).tpl;
        if(seen[t])continue;
        seen[t]=true;
        for(const sp::NeedName& n:needs[t]) {
            mappacks::Ref out{};
            const mappacks::Name asked{n.collision ? mappacks::Kind::kCollision : mappacks::Kind::kModel,reinterpret_cast<const wchar_t*>(n.name.c_str())};
            const wchar_t* const missing=mappacks::Missing(map.resource+ms::kResourceCache,map.resource,&asked,1,&out);
            if(missing || !out.ptr) {
                Log("SWPROP block=(%d,%d) not built: %ls is in no open pack nor the map (template %s; the install is broken)",b.key.x,
                    b.key.z,asked.name,table->Template(t).Name());
                for(mappacks::Ref& h:b.held)ms::DropStrong(h.ctrl);
                b.held.clear();
                return false;
            }
            b.held.push_back(out);
        }
    }
    return true;
}

// A prop's place in the physics world: its world place under the origin, on the base ground.
void LocalPos(const sp::Prop& tp,float pos[3]) noexcept {
    pos[0]=static_cast<float>(tp.x-origin[0]);
    pos[1]=static_cast<float>(sw::Ground(tp.x,tp.z)+tp.dy-origin[1]);
    pos[2]=static_cast<float>(tp.z-origin[2]);
}

// The props of the block laid out (game thread): each one's build from its state, its slot, its fragment, its place in
// the physics world.
bool LayOut(Block& b,const ms::Map& map) noexcept {
    const sp::Bucket k=table->Find(b.key);
    b.props.clear();
    b.props.reserve(k.count);
    std::memcpy(b.laid,origin,sizeof b.laid);
    for(std::uint32_t i=k.first;i<k.first+k.count;++i) {
        const sp::Prop& tp=table->PropAt(i);
        const sp::TemplateView t=table->Template(tp.tpl);
        Prop p;
        p.index=i;
        p.build=sp::BuildFor(t,states.Of(tp.id));
        if(p.build.none){p.skipped=true;b.props.push_back(p);continue;}
        p.slot=TakeSlot();
        if(!p.slot){Log("SWPROP block=(%d,%d): %u props out already: the rest not built",b.key.x,b.key.z,kMostLive);return false;}
        p.fragBytes=sp::FragmentSize(t)+ms::kCinfoSize;
        p.frag=static_cast<unsigned char*>(_aligned_malloc(p.fragBytes,16));
        if(!p.frag){FreeSlot(p.slot);return false;}
        LocalPos(tp,p.pos);
        sp::Place pl;
        pl.local=map.records+p.slot;
        std::memcpy(pl.pos,p.pos,sizeof pl.pos);
        pl.yaw=tp.yaw;
        pl.omit=p.build.omit;
        if(!sp::BuildPropFragment(p.frag,p.fragBytes-ms::kCinfoSize,t,pl,p.layout)) {
            _aligned_free(p.frag);
            FreeSlot(p.slot);
            Log("SWPROP block=(%d,%d) prop %llu: its fragment could not be laid out",b.key.x,b.key.z,static_cast<unsigned long long>(tp.id));
            return false;
        }
        b.props.push_back(p);
    }
    return true;
}

DWORD WINAPI BuildThread(void* arg) {
    Job* const j=static_cast<Job*>(arg);
    alignas(16) unsigned char router[mappacks::kRouterSize]{};
    j->router=mappacks::RouterUp(router);
    if(j->router) {
        for(Prop& p:j->block->props) {
            if(p.skipped || !p.frag)continue;
            LARGE_INTEGER t0;
            QueryPerformanceCounter(&t0);
            p.preload=ms::MakePreload(p.frag+p.layout.mapb,p.frag+p.layout.mapo,j->map.records+p.slot,j->map);
            p.buildUs=UsSince(t0);
        }
        mappacks::RouterDown(router);
    }
    j->done.store(true,std::memory_order_release);
    return 0;
}

bool StartBuild(Block& b,const ms::Map& map) noexcept {
    job.block=&b;
    job.map=map;
    job.router=false;
    job.done.store(false,std::memory_order_relaxed);
    worker=CreateThread(nullptr,0,&BuildThread,&job,0,nullptr);
    if(!worker){Log("SWPROP block=(%d,%d): CreateThread failed",b.key.x,b.key.z);return false;}
    workerSlowSaid=false;
    b.stage=Stage::kBuilding;
    b.since=GameMs();
    return true;
}

void BuildDone() noexcept {
    WaitForSingleObject(worker,INFINITE);
    CloseHandle(worker);
    worker=nullptr;
    Block& b=*job.block;
    job.block=nullptr;
    for(mappacks::Ref& h:b.held)ms::DropStrong(h.ctrl);
    b.held.clear();
    int built=0,asked=0;
    double sum=0.0,most=0.0;
    for(const Prop& p:b.props) {
        if(p.skipped)continue;
        ++asked;
        if(ms::IsStructurePreload(p.preload.ptr))++built;
        sum+=p.buildUs;
        most=(std::max)(most,p.buildUs);
    }
    Log("SWPROP built block=(%d,%d) built=%d/%d us_sum=%.0f us_max=%.0f ms=%llu router=%d",b.key.x,b.key.z,built,asked,sum,most,
        static_cast<unsigned long long>(GameMs()-b.since),job.router ? 1 : 0);
    b.stage=Stage::kBuilt;
    b.since=GameMs();
    b.next=0;
}

// The prop's hull in game coordinates (n points, xyz) and its footprint box; n 0: no hull (the box the position's).
std::uint32_t HullOf(const Prop& p,float* pts,float box[4]) noexcept {
    const sp::TemplateView t=TemplateOf(p);
    const float yaw=table->PropAt(p.index).yaw,c=std::cos(yaw),s=std::sin(yaw);
    box[0]=box[2]=p.pos[0];box[1]=box[3]=p.pos[2];
    const std::uint32_t n=(std::min)(t.hull,sp::kMostHull);
    for(std::uint32_t i=0;i<n;++i) {
        float v[3];
        t.HullPoint(i,v);
        // YawMatrix's rows: x (c, 0, -s), z (s, 0, c).
        const float x=v[0]*c+v[2]*s+p.pos[0],z=-v[0]*s+v[2]*c+p.pos[2];
        pts[i*3]=x;pts[i*3+1]=v[1]+p.pos[1];pts[i*3+2]=z;
        box[0]=(std::min)(box[0],x);box[1]=(std::min)(box[1],z);box[2]=(std::max)(box[2],x);box[3]=(std::max)(box[3],z);
    }
    return n;
}
// The obstacle let go and the walkers told the ground under the footprint changed (the building went, or fell).
void ObstacleGone(Prop& p) noexcept {
    if(aiobstacle::Held(p.obstacle)){aiobstacle::Release(p.obstacle);++sumObstaclesGone;}
    navchanges::Changed(p.box[0],p.box[1],p.box[2],p.box[3]);
}

// One prop made and attached; its state written when it is not the def's. Standing: its hull put in the AI's worlds
// (the hull in its own frame under the object's matrix) and the plugin's walkers told its footprint changed.
bool PlaceOne(Prop& p,const ms::Map& map) noexcept {
    if(!ms::IsStructurePreload(p.preload.ptr))return false;
    const unsigned char* const def=p.frag+p.layout.def;
    const unsigned char* const sgo=p.layout.sgo ? p.frag+p.layout.sgo : nullptr;
    float m[16];
    sp::YawMatrix(table->PropAt(p.index).yaw,p.pos,m);
    const bool ok=ms::Spawn(map,p.preload,p.frag+(p.fragBytes-ms::kCinfoSize),p.frag+p.layout.entry,p.frag+p.layout.record,def,sgo,
                            0x40000000u|p.slot,m,p.object,p.node);
    if(!p.object.ptr)return false;
    p.placed=true;
    auto o=static_cast<unsigned char*>(p.object.ptr);
    if(ok && Readable(o,ms::kObjSpan,true)) {
        if(p.build.destroyed){Put<unsigned char>(o,ms::kObjDestroyed,1);Put<float>(o,ms::kObjHp,0.0f);}
        else if(p.build.hp>=0.0f)Put<float>(o,ms::kObjHp,p.build.hp);
    }
    float world[sp::kMostHull*3];
    const std::uint32_t n=HullOf(p,world,p.box);
    if(ok && !p.build.destroyed && n>=3) {
        const sp::TemplateView t=TemplateOf(p);
        float local[sp::kMostHull*3];
        for(std::uint32_t i=0;i<n;++i)t.HullPoint(i,local+i*3);
        if(aiobstacle::Register(local,n,m,p.obstacle))++sumObstacles;
    }
    navchanges::Changed(p.box[0],p.box[1],p.box[2],p.box[3]);
    return ok;
}

// A prop built from a state it was given (destroyed, parts broken off, hp): what it came out as. destroyed's flag is
// the object's +0x188 (1: slot 15 refuses it, so no collapse is played on it); parts its Preload's (0 when destroyed);
// render the render objects registered (destroyed with a `_gr`: the ground model's); bodies its own in the world.
void LogReplay(const Block& b,const Prop& p,bool ok) noexcept {
    auto o=static_cast<unsigned char*>(p.object.ptr);
    const bool read=o && Readable(o,ms::kObjSpan);
    Log("SWPROP replay id=%llu block=(%d,%d) destroyed=%d none=0 flag=%d hp=%.1f omit=0x%llx parts=%llu render=%u bodies=%d ok=%d",
        static_cast<unsigned long long>(table->PropAt(p.index).id),b.key.x,b.key.z,p.build.destroyed ? 1 : 0,
        read ? At<unsigned char>(o,ms::kObjDestroyed) : -1,read ? static_cast<double>(At<float>(o,ms::kObjHp)) : -1.0,
        static_cast<unsigned long long>(p.build.omit),static_cast<unsigned long long>(ms::PartCount(p.preload.ptr)),
        ms::RenderRegistered(p.preload.ptr),ms::OwnBodies(p.preload.ptr),ok ? 1 : 0);
}

void AttachStep(Block& b,const ms::Map& map) noexcept {
    const Config& c=Cfg();
    const int most=(std::max)(1,c.streamWorldPropsPerFrame);
    const double budget=static_cast<double>((std::max)(200,c.streamWorldPropsFrameUs));
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    int n=0;
    if(b.bodiesBefore<0 && b.next==0)b.bodiesBefore=ms::LiveBodies();
    const bool shifted=std::memcmp(b.laid,origin,sizeof origin)!=0;
    while(b.next<b.props.size() && n<most && (n==0 || UsSince(t0)<budget)) {
        Prop& p=b.props[b.next++];
        if(p.skipped){++b.skipped;continue;}
        // A state that changed since the fragment was laid out (an event for a block not live here), or an origin that
        // moved (the map shifted under the player since the worker built it): made again here.
        const sp::Build now=sp::BuildFor(TemplateOf(p),states.Of(table->PropAt(p.index).id));
        if(now.none) {
            ms::DropStrong(p.preload.ctrl);p.preload=ms::Shared{};
            p.skipped=true;++b.skipped;
            Log("SWPROP replay id=%llu block=(%d,%d) destroyed=1 none=1",static_cast<unsigned long long>(table->PropAt(p.index).id),b.key.x,b.key.z);
            continue;
        }
        if(now.omit!=p.build.omit || shifted) {
            ms::DropStrong(p.preload.ctrl);p.preload=ms::Shared{};
            LocalPos(table->PropAt(p.index),p.pos);
            sp::Place pl;
            pl.local=map.records+p.slot;
            std::memcpy(pl.pos,p.pos,sizeof pl.pos);
            pl.yaw=table->PropAt(p.index).yaw;
            pl.omit=now.omit;
            if(sp::BuildPropFragment(p.frag,p.fragBytes-ms::kCinfoSize,TemplateOf(p),pl,p.layout))
                p.preload=ms::MakePreload(p.frag+p.layout.mapb,p.frag+p.layout.mapo,pl.local,map);
        }
        p.build=now;
        ++n;
        const bool ok=PlaceOne(p,map);
        if(ok)++b.placed;else ++b.failedPlace;
        if(p.build.destroyed || p.build.omit || p.build.hp>=0.0f)LogReplay(b,p,ok);
    }
    const double us=UsSince(t0);
    b.attachUs+=us;
    sumWorstFrameUs=(std::max)(sumWorstFrameUs,us);
    if(n)Log("SWPROP attach block=(%d,%d) n=%d us=%.0f",b.key.x,b.key.z,n,us);
    if(b.next<b.props.size())return;
    const double readyMs=NowMs()-b.pubMs;
    const long bodies=ms::LiveBodies();
    int own=0;
    int obstacles=0;
    for(const Prop& p:b.props)if(p.placed){own+=ms::OwnBodies(p.preload.ptr);obstacles+=aiobstacle::Held(p.obstacle) ? 1 : 0;}
    Log("SWPROP ready block=(%d,%d) props=%zu placed=%d skipped=%d failed=%d ms=%.0f attach_us=%.0f prefetched=%d own_bodies=%d obstacles=%d bodies_delta=%ld",
        b.key.x,b.key.z,b.props.size(),b.placed,b.skipped,b.failedPlace,readyMs,b.attachUs,b.prefetched ? 1 : 0,own,obstacles,
        bodies>=0 && b.bodiesBefore>=0 ? bodies-b.bodiesBefore : -1);
    ++sumReady;
    sumWorstReadyMs=(std::max)(sumWorstReadyMs,readyMs);
    b.stage=Stage::kLive;
    b.since=GameMs();
    b.next=0;
}

// The template's parts a live prop shows broken off (its Preload's hidden parts, by the template part each one is).
std::uint64_t BrokenParts(const Prop& p) noexcept {
    std::uint64_t broken=0;
    const std::uint32_t parts=TemplateOf(p).parts;
    const std::uint64_t n=ms::PartCount(p.preload.ptr);
    for(std::uint64_t j=0;j<n;++j) {
        if(ms::PartDrawn(p.preload.ptr,j)!=0)continue;
        const int k=sp::TemplatePart(parts,p.build.omit,static_cast<std::uint32_t>(j));
        if(k>=0)broken|=std::uint64_t{1}<<k;
    }
    return broken;
}

// The live block's props read (all of them every kWatchMs) and the changes posted.
// A prop fallen here (every machine: the stock plays the fall on each) lets its obstacle go.
void WatchStep(Block& b) noexcept {
    if(GameMs()<b.watchAt)return;
    b.watchAt=GameMs()+kWatchMs;
    const bool records=Records();
    for(Prop& p:b.props) {
        if(!p.placed || !ms::Alive(p.object.ctrl))continue;
        auto o=static_cast<unsigned char*>(p.object.ptr);
        if(!Readable(o,ms::kObjSpan))continue;
        const sp::Prop& tp=table->PropAt(p.index);
        const bool destroyed=At<unsigned char>(o,ms::kObjDestroyed)!=0;
        if(destroyed && aiobstacle::Held(p.obstacle)) {
            ObstacleGone(p);
            Log("SWPROP obstacle gone id=%llu block=(%d,%d) why=destroyed",static_cast<unsigned long long>(tp.id),b.key.x,b.key.z);
        }
        if(!records)continue;
        const sp::Seen seen{destroyed,At<float>(o,ms::kObjHp),destroyed ? 0 : BrokenParts(p)};
        sp::StateEvent ev[2];
        const int n=sp::NewEvents(states.Of(tp.id),seen,TemplateOf(p).durability,kHpStep,ev);
        for(int i=0;i<n;++i){ev[i].id=tp.id;Post(tp,ev[i]);}
    }
}

void BeginTeardown(Block& b) noexcept {
    int asked=0,obstacles=0;
    for(Prop& p:b.props) {
        if(p.placed){obstacles+=aiobstacle::Held(p.obstacle) ? 1 : 0;ObstacleGone(p);}
        if(!p.placed || !ms::Alive(p.object.ctrl))continue;
        auto o=static_cast<unsigned char*>(p.object.ptr);
        if(At<unsigned char>(o,scene::kObjFlags)&scene::kObjDeleted)continue;
        scene::DeleteSceneObject(o);
        ++asked;
    }
    Log("SWPROP teardown block=(%d,%d) from=%s deleted=%d obstacles_released=%d",b.key.x,b.key.z,StageName(b.stage),asked,obstacles);
    b.stage=Stage::kTearing;
    b.since=GameMs();
}

// True once the block's record can go (everything let go); false: still waiting for its objects to expire.
bool TeardownStep(Block& b,const ms::Map& map) noexcept {
    int alive=0;
    for(const Prop& p:b.props)if(p.placed && ms::Alive(p.object.ctrl))++alive;
    if(alive && GameMs()-b.since<kExpireMs)return false;
    if(alive) {
        Log("SWPROP block=(%d,%d): %d objects still alive %llu s after Delete: their Preloads and fragments kept (never freed)",
            b.key.x,b.key.z,alive,static_cast<unsigned long long>(kExpireMs/1000));
        return true;   // the caller moves the record to `stuck`
    }
    const long before=ms::LiveBodies();
    int own=0;   // the props' own bodies still in the world once their objects expired (the dtor detached them: 0)
    for(const Prop& p:b.props)if(p.placed)own+=ms::OwnBodies(p.preload.ptr);
    for(Prop& p:b.props) {
        if(p.object.ctrl){ms::DropWeak(p.object.ctrl);p.object=ms::Shared{};}
        if(!ms::Unregister(map,p.node,p.preload.ptr))Log("SWPROP block=(%d,%d) slot %u: its MapMgr entry changed (left alone)",b.key.x,b.key.z,p.slot);
        if(p.preload.ctrl){ms::DropStrong(p.preload.ctrl);p.preload=ms::Shared{};}
        if(p.frag){_aligned_free(p.frag);p.frag=nullptr;}
        FreeSlot(p.slot);
        p.slot=0;
    }
    if(b.lease>=0){mappacks::ReleaseLease(b.lease);b.lease=-1;}
    const long after=ms::LiveBodies();
    Log("SWPROP gone block=(%d,%d) props=%zu ms=%llu own_bodies=%d bodies_freed=%ld bodies_vs_before_attach=%ld",b.key.x,b.key.z,
        b.props.size(),static_cast<unsigned long long>(GameMs()-b.since),own,before>=0 && after>=0 ? before-after : -1,
        after>=0 && b.bodiesBefore>=0 ? after-b.bodiesBefore : -1);
    ++sumTorn;
    b.props.clear();
    return true;
}

// --- the tick's parts ---
void TakeHooks() noexcept {
    std::vector<Hook> got;
    AcquireSRWLockExclusive(&hookLock);
    got.swap(hooks);
    ReleaseSRWLockExclusive(&hookLock);
    for(const Hook& h:got) {
        if(h.in) {
            if(!originKnown || origin[0]!=h.origin[0] || origin[1]!=h.origin[1] || origin[2]!=h.origin[2]) {
                if(originKnown)Log("SWPROP the origin moved (%.2f %.2f %.2f -> %.2f %.2f %.2f): the props laid out before follow the map's shift",
                                   origin[0],origin[1],origin[2],h.origin[0],h.origin[1],h.origin[2]);
                std::memcpy(origin,h.origin,sizeof origin);
                originKnown=true;
            }
            if(!table->Find(h.key).count)continue;
            auto it=blocks.find(h.key);
            if(it==blocks.end()){NewBlock(h.key,true);continue;}
            Block& b=*it->second;
            if(b.stage==Stage::kTearing){b.again=true;continue;}
            if(!b.published){b.published=true;b.pubMs=NowMs();}
        } else {
            auto it=blocks.find(h.key);
            if(it==blocks.end())continue;
            Block& b=*it->second;
            b.published=false;
            b.again=false;
            if(b.stage!=Stage::kTearing && b.stage!=Stage::kBuilding)BeginTeardown(b);
        }
    }
}

void Prefetch() noexcept {
    unsigned char* const human=PlayerHuman();
    if(!human || !originKnown || !Readable(human,kPosition+12))return;
    const float* const p=reinterpret_cast<const float*>(human+kPosition);
    const double wx=static_cast<double>(p[0])+origin[0],wz=static_cast<double>(p[2])+origin[2];
    const ULONGLONG now=GameMs();
    if(motion.have && now>motion.ms) {
        const double dt=static_cast<double>(now-motion.ms)/1000.0;
        if(dt>0.05) {
            motion.vx=(wx-motion.x)/dt;motion.vz=(wz-motion.z)/dt;
            motion.x=wx;motion.z=wz;motion.ms=now;
        }
    } else if(!motion.have){motion.have=true;motion.x=wx;motion.z=wz;motion.ms=now;}
    sp::LeadParams lp;
    std::vector<sw::BlockKey> want;
    sp::PrefetchBlocks(wx,wz,motion.vx,motion.vz,lp,want);
    for(const sw::BlockKey& k:want)
        if(table->Find(k).count && !blocks.count(k))NewBlock(k,false);
    // Records of blocks never published, now well out of reach: let go.
    sp::LeadParams wide=lp;
    wide.reach+=kDropMargin;
    std::vector<sw::BlockKey> keep;
    sp::PrefetchBlocks(wx,wz,motion.vx,motion.vz,wide,keep);
    for(auto& kv:blocks) {
        Block& b=*kv.second;
        if(b.published || b.stage==Stage::kTearing || b.stage==Stage::kBuilding)continue;
        if(std::find(keep.begin(),keep.end(),kv.first)==keep.end())BeginTeardown(b);
    }
}

void Summary() noexcept {
    const ULONGLONG now=GameMs();
    if(now-summaryAt<kSummaryMs)return;
    summaryAt=now;
    int counts[7]{};
    std::size_t live=0,obstacles=0;
    for(const auto& kv:blocks) {
        ++counts[static_cast<int>(kv.second->stage)];
        for(const Prop& p:kv.second->props){if(p.placed && ms::Alive(p.object.ctrl))++live;if(aiobstacle::Held(p.obstacle))++obstacles;}
    }
    Log("SWPROP summary blocks leasing=%d building=%d built=%d attach=%d live=%d tearing=%d failed=%d stuck=%zu props_live=%zu "
        "ready=%d worst_ready_ms=%.0f worst_frame_us=%.0f torn=%d events=%d states=%zu obstacles_live=%zu obstacles_in=%d obstacles_out=%d",
        counts[0],counts[1],counts[2],counts[3],counts[4],counts[5],counts[6],stuck.size(),live,sumReady,sumWorstReadyMs,sumWorstFrameUs,
        sumTorn,sumEvents,states.Count(),obstacles,sumObstacles,sumObstaclesGone);
    sumReady=sumTorn=sumEvents=sumObstacles=sumObstaclesGone=0;
    sumWorstReadyMs=sumWorstFrameUs=0.0;
}

void LetGoAll(const char* why) noexcept {
    if(worker) {
        WaitForSingleObject(worker,INFINITE);
        CloseHandle(worker);
        worker=nullptr;
        job.block=nullptr;
    }
    // The objects are the ended map's scene's: nothing here is let go into a cache that may be gone with the map (the
    // probe's rule). The leases are map_packs' (across missions): released.
    std::size_t left=0;
    for(auto& kv:blocks) {
        Block& b=*kv.second;
        left+=b.props.size();
        if(b.lease>=0)mappacks::ReleaseLease(b.lease);
        for(mappacks::Ref& h:b.held)h=mappacks::Ref{};
    }
    if(!blocks.empty())Log("SWPROP %s: %zu blocks, %zu props left to the ended map",why,blocks.size(),left);
    for(auto& kv:blocks)stuck.push_back(std::move(kv.second));
    blocks.clear();
    std::fill(slotUsed.begin(),slotUsed.end(),std::uint8_t{0});
}
// The map's table (MapLoading's) taken on the game thread: what is out of the last one let go first.
void TakeTable() noexcept {
    pendingFresh.store(false,std::memory_order_release);
    LetGoAll("a new map");
    AcquireSRWLockExclusive(&pendingLock);
    table=pendingTable;
    mapName=pendingName;
    ReleaseSRWLockExclusive(&pendingLock);
    needs.clear();
    originKnown=false;
    refused=false;
    if(!table)return;
    try {
        needs.resize(table->Templates());
        for(std::size_t i=0;i<table->Templates();++i)sp::TemplateNeeds(table->Template(i),needs[i]);
    } catch(...) {
        table.reset();
        Log("SWPROP out of memory taking the table: no props");
        return;
    }
    Log("SWPROP table %ls templates=%zu buckets=%zu props=%zu (on=%d per_frame=%d frame_us=%d)",mapName.c_str(),table->Templates(),
        table->Buckets().size(),table->Props(),Cfg().streamWorldProps ? 1 : 0,Cfg().streamWorldPropsPerFrame,Cfg().streamWorldPropsFrameUs);
}
}  // namespace

// ------------------------------------------------------------------------------------------------------------ the hooks
void StreamWorldPropsMapLoading(const wchar_t* dir,const wchar_t* name) noexcept {
    if(!dir || !name)return;
    RegisterChannel();
    try {
        bool there=false;
        auto t=ReadTable(std::wstring(dir)+L"\\Mods\\MAP\\"+name+L".PROPS",&there);
        AcquireSRWLockExclusive(&pendingLock);
        pendingTable=std::move(t);
        pendingName=name;
        ReleaseSRWLockExclusive(&pendingLock);
        pendingFresh.store(true,std::memory_order_release);
    } catch(...) {
        Log("SWPROP table %ls: out of memory reading it (no props)",name);
    }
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
    try { states.Apply(e); } catch(...) { Log("SWPROP state seq=%u: out of memory",seq); }
}
void StreamWorldPropsStatesClear() noexcept { states.Clear(); }

// ------------------------------------------------------------------------------------------------------------ the probe
// The autopilot's `probe swprops destroy=N break=M settle=S` (tests/autopilot/streamworld_props_run.py, docs §7): from the
// request on, the frame times (SWPTEST frames, every kProbeEveryMs) and the obstacles (held / in their worlds); once
// `settle` s passed, N standing props of N different published blocks other than the player's destroyed the stock's
// forced way (slot 15 0x125A30 with the GDI flags 4, as terrain_props.cpp), and M others with a part hidden (its render
// item's draw bit cleared: what slot 3 0x143680 does to a part broken off), each logged once. The racetrack recycles
// their blocks; the analyzer then reads what came back (SWPROP replay).
namespace {
constexpr ULONGLONG kProbeEveryMs=10000;
constexpr std::size_t kForcedSlot=15,kForced=0x125A30,kObjRecord=0x1A8,kObjDurability=0x19C;
const unsigned char kForcedHead[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x80,0xB9,0x88,0x01,0x00,0x00,0x00};
struct ProbeReq { int destroy=6,breaks=4,settle=60; };
SRWLOCK probeLock=SRWLOCK_INIT;
ProbeReq probeQueued;
std::atomic<bool> probeAsked{false};
struct ProbeRun {
    bool on=false,acted=false;
    ProbeReq req;
    ULONGLONG began=0,reportAt=0;
    LARGE_INTEGER last{};
    std::vector<float> frames;   // ms
} probe;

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
        else return false;
        at+=used;
    }
    return r.destroy>=0 && r.destroy<=64 && r.breaks>=0 && r.breaks<=64 && r.settle>=0 && r.settle<=3600;
}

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
    using ForcedFn=void(__fastcall*)(unsigned char*,int,unsigned char*);
    reinterpret_cast<ForcedFn>(At<void**>(o,0)[kForcedSlot])(o,At<std::int32_t>(o,kObjRecord),gdi);
    Put<float>(o,kObjDurability,0.0f);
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

void ProbeAct() noexcept {
    bool have=false;
    const sw::BlockKey mine=PlayerBlock(have);
    const bool code=Matches(kForced,kForcedHead,sizeof kForcedHead);
    int destroyed=0,broke=0;
    for(auto& kv:blocks) {
        Block& b=*kv.second;
        if(b.stage!=Stage::kLive || !b.published || (have && b.key==mine))continue;
        bool usedBlock=false;
        for(Prop& p:b.props) {
            if(!p.placed || !ms::Alive(p.object.ctrl) || p.build.destroyed || p.build.omit)continue;
            auto o=static_cast<unsigned char*>(p.object.ptr);
            if(!Readable(o,ms::kObjSpan) || At<unsigned char>(o,ms::kObjDestroyed))continue;
            const sp::Prop& tp=table->PropAt(p.index);
            if(!usedBlock && destroyed<probe.req.destroy) {
                if(!code || At<void**>(o,0)[kForcedSlot]!=image+kForced) {
                    Log("SWPTEST destroy refused id=%llu: slot 15 is not 0x125A30",static_cast<unsigned long long>(tp.id));
                    continue;
                }
                ForceDestroy(o,p.pos);
                ++destroyed;usedBlock=true;
                Log("SWPTEST destroyed id=%llu block=(%d,%d) flag=%d gr=%d hull=%u",static_cast<unsigned long long>(tp.id),b.key.x,b.key.z,
                    At<unsigned char>(o,ms::kObjDestroyed),TemplateOf(p).EntryName(0)[0] ? 1 : 0,TemplateOf(p).hull);
                continue;
            }
            if(broke<probe.req.breaks && ms::PartCount(p.preload.ptr)>=2) {
                const std::uint64_t j=ms::PartCount(p.preload.ptr)-1;
                if(!HidePart(p.preload.ptr,j))continue;
                ++broke;
                const int k=sp::TemplatePart(TemplateOf(p).parts,p.build.omit,static_cast<std::uint32_t>(j));
                Log("SWPTEST broke id=%llu block=(%d,%d) part=%llu tpart=%d",static_cast<unsigned long long>(tp.id),b.key.x,b.key.z,
                    static_cast<unsigned long long>(j),k);
                break;   // one a block
            }
        }
        if(destroyed>=probe.req.destroy && broke>=probe.req.breaks)break;
    }
    Log("SWPTEST armed destroyed=%d broke=%d asked_destroy=%d asked_break=%d player_block=(%d,%d)",destroyed,broke,probe.req.destroy,
        probe.req.breaks,have ? mine.x : 0,have ? mine.z : 0);
}

void ProbeReport() noexcept {
    std::vector<float> f;
    f.swap(probe.frames);
    if(!f.empty()) {
        std::sort(f.begin(),f.end());
        const auto at=[&](double q){return static_cast<double>(f[(std::min)(f.size()-1,static_cast<std::size_t>(q*static_cast<double>(f.size())))]);};
        Log("SWPTEST frames n=%zu p50=%.2f p99=%.2f max=%.2f",f.size(),at(0.5),at(0.99),static_cast<double>(f.back()));
    }
    int held=0,inWorld=0;
    for(const auto& kv:blocks)
        for(const Prop& p:kv.second->props)
            for(int w=0;w<aiobstacle::kWorlds;++w) {
                unsigned char* const c=p.obstacle.ctrl[w];
                if(!c)continue;
                ++held;
                if(At<long>(c,8)>=2)++inWorld;   // the world's reference beside ours
            }
    Log("SWPTEST obstacles held=%d in_world=%d",held,inWorld);
}

void ProbeTick() noexcept {
    if(probeAsked.exchange(false,std::memory_order_acq_rel)) {
        AcquireSRWLockShared(&probeLock);
        probe.req=probeQueued;
        ReleaseSRWLockShared(&probeLock);
        probe.on=true;probe.acted=false;probe.began=GameMs();probe.reportAt=probe.began+kProbeEveryMs;
        probe.frames.clear();
        QueryPerformanceCounter(&probe.last);
        Log("SWPTEST start destroy=%d break=%d settle=%d",probe.req.destroy,probe.req.breaks,probe.req.settle);
        return;
    }
    if(!probe.on)return;
    LARGE_INTEGER now,f;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&f);
    if(probe.frames.size()<100000)
        probe.frames.push_back(static_cast<float>(static_cast<double>(now.QuadPart-probe.last.QuadPart)*1000.0/static_cast<double>(f.QuadPart)));
    probe.last=now;
    if(!probe.acted && GameMs()-probe.began>=static_cast<ULONGLONG>(probe.req.settle)*1000){probe.acted=true;ProbeAct();}
    if(GameMs()>=probe.reportAt){probe.reportAt=GameMs()+kProbeEveryMs;ProbeReport();}
}
}  // namespace

bool StreamWorldPropsProbe(const char* args) noexcept {
    ProbeReq r;
    if(!ParseProbe(args,r)) {
        Log("SWPTEST request refused: \"%s\" (destroy=0..64 break=0..64 settle=0..3600)",args ? args : "");
        return false;
    }
    AcquireSRWLockExclusive(&probeLock);
    probeQueued=r;
    ReleaseSRWLockExclusive(&probeLock);
    probeAsked.store(true,std::memory_order_release);
    return true;
}

void StreamWorldPropsTick() noexcept {
    if(pendingFresh.load(std::memory_order_acquire))TakeTable();
    if(!table || refused)return;
    try {
        if(!Cfg().streamWorldProps)return;
        TakeHooks();
        if(!originKnown)return;
        const ms::Map map=ms::MapNow();
        if(!map.mgr)return;
        if(!ms::PrintsOk("SWPROP") || !mappacks::Installed()) {
            refused=true;
            Log("SWPROP refused: %s",mappacks::Installed() ? "the map placement code differs" : "the extra packs' hooks are not in");
            return;
        }
        Prefetch();
        if(worker && job.done.load(std::memory_order_acquire))BuildDone();
        if(worker && !workerSlowSaid && GameMs()-job.block->since>kWorkerMs) {
            workerSlowSaid=true;
            Log("SWPROP the worker has run past %llu s (still waited for)",kWorkerMs/1000);
        }
        // One block a frame advanced past leasing (the nearest first: the map's order is by key; published ones first).
        for(int pass=0;pass<2;++pass)
            for(auto& kv:blocks) {
                Block& b=*kv.second;
                if((pass==0)!=b.published || b.stage!=Stage::kLeasing || worker)continue;
                const mappacks::LeaseState ls=b.lease>=0 ? mappacks::PollLease(b.lease) : mappacks::LeaseState::kFailed;
                if(ls==mappacks::LeaseState::kWaiting) {
                    if(GameMs()-b.since>kLeaseMs){Log("SWPROP block=(%d,%d): its packs not open in %llu s",b.key.x,b.key.z,kLeaseMs/1000);b.stage=Stage::kFailed;}
                    continue;
                }
                if(ls!=mappacks::LeaseState::kReady || !Gate(b,map) || !LayOut(b,map) || !StartBuild(b,map)) {
                    b.stage=Stage::kFailed;
                    continue;
                }
            }
        for(auto it=blocks.begin();it!=blocks.end();) {
            Block& b=*it->second;
            if(b.stage==Stage::kBuilt && b.published){b.stage=Stage::kAttach;b.since=GameMs();}
            if(b.stage==Stage::kAttach)AttachStep(b,map);
            else if(b.stage==Stage::kLive)WatchStep(b);
            else if(b.stage==Stage::kFailed && !b.published){BeginTeardown(b);}
            if(b.stage==Stage::kTearing && TeardownStep(b,map)) {
                const bool again=b.again,stuckOnes=!b.props.empty();
                const sw::BlockKey key=b.key;
                if(stuckOnes)stuck.push_back(std::move(it->second));
                it=blocks.erase(it);
                if(again)NewBlock(key,true);
                continue;
            }
            ++it;
        }
        Summary();
        ProbeTick();
    } catch(...) {
        refused=true;
        Log("SWPROP refused: out of memory (the props left as they are)");
    }
}

void ResetStreamWorldProps() noexcept {
    LetGoAll("mission start");
    AcquireSRWLockExclusive(&hookLock);
    hooks.clear();
    ReleaseSRWLockExclusive(&hookLock);
    // The states are the room's: a new run clears them through the channel (StreamWorldPropsStatesClear), not the reset.
    originKnown=false;
    refused=false;
    motion=Motion{};
    summaryAt=0;
    if(pendingFresh.load(std::memory_order_acquire))TakeTable();
}
}  // namespace crew

// The autopilot's `probe swprops <args>` (tests/autopilot/autopilot.cpp): any thread; false when they do not parse.
extern "C" __declspec(dllexport) bool __cdecl EDF6VehicleCrew_StreamWorldPropsV1(const char* args) {
    return crew::StreamWorldPropsProbe(args);
}
