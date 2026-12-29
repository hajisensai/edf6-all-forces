// Voxel buildings in the game (voxel_runtime.h above its line): the hooks' side, the worker, the mission's life. What a damaged
// building does is voxel_yard.cpp's, what the game gives it voxel_world.cpp's.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "voxel_runtime.h"
#include "blast_effects.h"
#include "config.h"
#include "edf41classes.h"
#include "edf_layout.h"
#include "frame_pacing.h"
#include "map_spawn.h"
#include "memory.h"
#include "netprobe.h"
#include "online_authority.h"
#include "origin_shift.h"
#include "plugin_log.h"
#include "plugin_net.h"
#include "objref.h"
#include "scene.h"
#include "step_objects_hook.h"
#include "streamworld.h"
#include "streamworld_props.h"
#include "terrain_destruct.h"
#include "thermal.h"
#include "voxel_city.h"
#include "voxel_hits.h"
#include "voxel_mark.h"
#include "voxel_selfcheck.h"
#include "voxel_worker.h"
#include "voxel_world.h"
#include <Windows.h>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace crew::voxel {
namespace {
using Byte=unsigned char;
double Seconds() noexcept { return static_cast<double>(GetTickCount64())/1000.0; }

// ---------------------------------------------------------------------------------------------------- the worker
std::atomic<int> gameLevel{THREAD_PRIORITY_NORMAL};
Worker& TheWorker() noexcept {                  // never torn down: no thread is joined at the process's end
    static Worker& w=*new Worker({
        // Never below the game thread: it takes the heap's and Havok's locks, and on a busy machine one that is kept off the processor
        // with such a lock in hand holds the game for as long (docs/voxel-havok-re.md "The worker").
        [] { SetThreadPriority(GetCurrentThread(),gameLevel.load()); },
        [](const std::function<void()>& all) {
            const HavokThread havok;
            if(!havok.Up())return false;
            all();
            return true;
        },
        [] { return static_cast<unsigned long>(GetCurrentThreadId()); },
        [](const std::string& what) { Log("VOXEL worker: %s",what.c_str()); }});
    return w;
}
// Both the game thread's: either may be what begins the threads.
void Level() noexcept {
    const int level=GetThreadPriority(GetCurrentThread());
    gameLevel.store(level==THREAD_PRIORITY_ERROR_RETURN ? THREAD_PRIORITY_NORMAL : level);
}
Able Working() { Level();return TheWorker().Ready(); }
void Give(std::function<After()> job,std::function<void()> first) { Level();TheWorker().Give(std::move(job),std::move(first)); }

Yard& TheYard() {
    static Yard& yard=*new Yard(GamePort(),GameScreen(),GameWorld(),GameWire(),&Give);
    return yard;
}

// The game calls these in and none of them may throw. What it was doing is half done, so nothing goes on with it: every building is
// given back from the next Tick on, for this mission (Yard::Abandon), as when the draws fail.
template<class F> bool Guarded(const char* where,F&& f) noexcept {
    try { f();return true; }
    catch(const std::exception& e) { Log("VOXEL %s: %s: every building is given back",where,e.what()); }
    catch(...) { Log("VOXEL %s: an unknown fault: every building is given back",where); }
    TheWorker().Break();
    return false;
}

// ---------------------------------------------------------------------------------------------------- the mission's
bool installed=false;
bool began=false;                               // the yard has a mission
ULONGLONG ticked=0;                             // GameMs of the last tick
std::map<BuildingKey,Placement> known;              // every placement that is there, whether the feature is on or not
std::unordered_map<const void*,BuildingKey> byObject;

Hearing& TheHearing() noexcept { static Hearing& h=*new Hearing;return h; }      // the blasts come on any thread
struct Rect { float low[2]{},high[2]{}; };
std::mutex groundLock;                          // as the ground's word does
std::vector<Rect> grounds;
constexpr std::size_t kMostHeard=256;

// The host's word, once a second (voxel_runtime.h Accord): off, on, or that it is still to be given; till it is, a guest answers it once a
// second whether its machine can.
enum : std::uint32_t { kOff=0,kOn=1,kCannot=2,kWaiting=3,kCan=4 };
struct SwitchWord { std::uint32_t magic=net::kMagic,version=net::kVersion,on=0,hit=0; };    // hit: a guest's, with kCan: hits wait there for the word
static_assert(sizeof(SwitchWord)==16 && sizeof(SwitchWord)<net::kHead,"no message of the ledger's");
std::uint32_t hostSays=kWaiting;
double saidAt=0;
Accord accord;
RoomWord word=RoomWord::waiting;                // for this machine, of this tick
bool closing=false;                             // switched off: the yard goes when the last of its buildings has
struct Early { BuildingKey key=0;float point[3]{};std::uint16_t damage=0; };
std::vector<Early> early;                       // rounds before the word was given (the blasts wait where they are heard)
std::vector<BuildingKey> razed;                 // by a script, before the word was given
bool guestHit=false;                            // host: a guest has hits that wait for the word

bool Failed() { return began && !closing && !TheYard().Live(); }
Able Own() {
    if(!installed || Failed())return Able::no;
    if(began)return Able::yes;
    if(known.empty() && accord.Answered()==0)return Able::unknown;     // a guest answers once it has buildings: they may all be round it
    AskFracture();
    VertexLayout inside;
    const Readback material=GameScreen().Ready() ? GameScreen().Fracture(&inside) : Readback::refused;
    const Able worker=Working();
    if(material==Readback::refused || worker==Able::no)return Able::no;
    return material==Readback::ready && worker==Able::yes ? Able::yes : Able::unknown;
}
// Hits are kept for whoever they are for in the end.
bool Asking() { return !began && word==RoomWord::waiting && !known.empty(); }

// A hit on a building that is not taken over yet is not the stock's any more, and not ours for good either: its model may be refused,
// its surfaces may not be built. What the stock was not told is kept till ours stand, and told if the building stays the stock's: the
// damage as it came, whose it is and its contacts with it. Past kMostOwed the last takes the rest up.
struct Blow : KeptHit { WeakRef whose; };
std::map<BuildingKey,std::vector<Blow>> owed;
constexpr std::size_t kMostOwed=256,kMostContacts=64;
// Whether anything hit a building before the word was given.
bool Waiting() {
    return !owed.empty() || !early.empty() || TheHearing().Any();
}
constexpr std::size_t kDamageSlot=13,kClassOf=0x1C8;     // the map object's def, its type first
void Owe(BuildingKey key,const Byte* damage) {
    std::vector<Blow>& all=owed[key];
    const float amount=At<float>(damage,0x50);
    if(!(amount>0))return;
    if(all.size()>=kMostOwed){Put<float>(all.back().damage.data(),0x50,At<float>(all.back().damage.data(),0x50)+amount);return;}
    Blow b;
    std::memcpy(b.damage.data(),damage,b.damage.size());
    b.whose=ObjRef{At<const void*>(damage,0x10),At<const void*>(damage,0x18)};
    const Byte* const contact=At<const Byte*>(damage,0x78);
    const std::size_t n=(std::min)(static_cast<std::size_t>(At<std::uint64_t>(damage,0x88)),kMostContacts);
    if(n!=0 && Readable(contact,n*0x30)){b.contacts.resize(n);std::memcpy(b.contacts.data(),contact,n*0x30);}
    all.push_back(std::move(b));
}
void PayBack() {
    for(auto it=owed.begin();it!=owed.end();) {
        const BuildingKey key=it->first;
        const auto at=known.find(key);
        if(at!=known.end() && !TheYard().Stock(key) && !TheYard().Stands(key)){++it;continue;}
        const bool stock=at!=known.end() && TheYard().Stock(key);
        std::vector<Blow> blows=std::move(it->second);
        it=owed.erase(it);
        if(!stock || blows.empty())continue;
        auto* const object=static_cast<Byte*>(at->second.object);
        Log("VOXEL hands %zu hits back to the stock key=%llx",blows.size(),static_cast<unsigned long long>(key));
        for(Blow& b:blows) {
            if(!Readable(object,mapspawn::kObjSpan) || At<Byte>(object,mapspawn::kObjDestroyed)!=0)break;
            Byte* const d=b.damage.data();
            Put<const void*>(d,0x10,b.whose.Ref().obj);Put<const void*>(d,0x18,b.whose.Ref().ctrl);
            Put<void*>(d,0x78,b.contacts.data());
            Put<std::uint64_t>(d,0x80,b.contacts.size());Put<std::uint64_t>(d,0x88,b.contacts.size());
            reinterpret_cast<void(__fastcall*)(Byte*,Byte*)>(At<void**>(object,0)[kDamageSlot])(object,d);
        }
    }
}

// What became of every hit, in one line (HeardLine): when it has changed, once in ten seconds, and when the mission's ends.
std::string saidLine;
double saidLineAt=0;
std::string Heard() {
    char state[96];
    std::snprintf(state,sizeof state,"word=%s began=%d known=%zu ",word==RoomWord::on ? "on" : word==RoomWord::off ? "off" : "waiting",began ? 1 : 0,known.size());
    return state+HeardLine(TheHearing().Counts(),began ? &TheYard() : nullptr)+CitySaid();
}
void SayHeard(double now) {
    if(known.empty() || now-saidLineAt<10)return;
    saidLineAt=now;
    std::string line=Heard();
    if(line==saidLine)return;
    Log("VOXEL heard %s",line.c_str());
    saidLine=std::move(line);
}

void LayIn(const Placement& at) {
    TheYard().In(at);
    // Dug while it was not here: asked again now.
    constexpr float kAbout=64;
    const float* const p=at.pose.position;
    if(StreamWorldDugIn(p[0]-kAbout,p[2]-kAbout,p[0]+kAbout,p[2]+kAbout))OnGroundChanged(p[0]-kAbout,p[2]-kAbout,p[0]+kAbout,p[2]+kAbout);
}
void Start(double now) {
    TheYard().Begin(net::RunKey{TerrainDestructFingerprint(),plugin_net::NewOrigin()},now);
    began=true;
    Log("VOXEL on: %zu buildings, host=%d",known.size(),OnlineHostOnly() ? 1 : 0);
    for(const auto& [key,k]:known)LayIn(k);
    for(const Early& e:early)TheYard().Round(e.key,e.point,e.damage,false);
    early.clear();
    for(const BuildingKey key:razed)TheYard().Demolish(key);   // the stock began on them: its own, on every machine
    razed.clear();
}
void Stop(const char* why) noexcept {
    TheWorker().Stop();                         // it may be up for the asking alone
    if(!began)return;
    try { Log("VOXEL heard %s",Heard().c_str()); } catch(...) {}
    TheYard().End();
    began=closing=false;
    Log("VOXEL off: %s",why);
}
std::unique_ptr<SelfCheck> selfCheck;
bool selfChecked=false;

void Clear(const char* why) noexcept {
    const bool had=began || selfCheck!=nullptr;
    if(selfCheck){TheWorker().Stop();selfCheck.reset();}       // what the worker has of it first
    selfChecked=false;
    Stop(why);
    if(had) {                                   // a draw on its way may hold a table with buildings: two fences, as the props' Preloads
        WaitRenderFence();
        WaitRenderFence();
    }
    ResetRender();
    DropFracture();
    CityClear();
    known.clear();byObject.clear();owed.clear();
    ForgetPeers();MarkClear();
    TheHearing().Clear();saidLine.clear();saidLineAt=0;
    const std::lock_guard<std::mutex> own(groundLock);
    grounds.clear();
    early.clear();razed.clear();guestHit=false;accord.Reset();word=RoomWord::waiting;
    hostSays=kWaiting;saidAt=0;ticked=0;
}

// Which building a hit is on, and which body of it: the one place that says so. The structure is the game's own answer (its slot 9
// finds it by the body the contact is with, body property 0, and every body of ours has its building's); the contact says the rest:
// the damage's +0x78, +0x88 of them, 0x30 bytes each, the point first and the body at +0x20 (docs/voxel-havok-re.md).
struct Touched { BuildingKey key=0;std::uint32_t body=0xFFFFFFFFu;std::uint64_t contacts=0;float point[3]{}; };
bool FindHit(const Byte* object,const Byte* damage,Touched* out) noexcept {
    const auto it=byObject.find(object);
    if(it==byObject.end())return false;
    out->key=it->second;
    std::memcpy(out->point,damage+0x30,sizeof out->point);
    out->contacts=At<std::uint64_t>(damage,0x88);
    const Byte* const contact=At<const Byte*>(damage,0x78);
    if(out->contacts!=0 && Readable(contact,0x30)) {
        std::memcpy(out->point,contact,sizeof out->point);
        out->body=At<std::uint32_t>(contact,0x20);
    }
    return true;
}

// The room's word, on this machine.
void Agree(double now) {
    const Able own=Own();
    const RoomWord was=word;
    if(OnlineHostOnly()) {
        if(began && !closing)accord.Keep();     // this machine was a guest till now
        const std::size_t peers=InSession() ? plugin_net::PeerCount() : 0;
        if(!Cfg().voxelBuildings || Failed())word=RoomWord::off;
        else {
            const bool hit=guestHit || Waiting();
            const bool given=accord.Decide(own,peers,hit,now)!=RoomWord::waiting;
            word=accord.Decide(own,peers,hit,now);
            if(given && was==RoomWord::waiting) {
                if(word==RoomWord::on)Log("VOXEL room: on, %zu of %zu guests can",accord.Answered(),peers);
                else if(accord.Who()!=0)Log("VOXEL off: guest %u cannot have voxel buildings: none in the room for this mission",accord.Who());
                else Log("VOXEL off: this machine cannot have voxel buildings (draws=%d): none in the room for this mission",RenderReady());
            }
        }
        if(word!=was)saidAt=0;
        if(InSession() && now-saidAt>=1) {
            saidAt=now;
            SwitchWord w;w.on=word==RoomWord::on ? kOn : word==RoomWord::off ? kOff : kWaiting;
            SaySwitch(&w,sizeof w);
        }
        return;
    }
    if(hostSays==kWaiting && own!=Able::unknown && now-saidAt>=1) {
        saidAt=now;
        SwitchWord w;w.on=own==Able::yes ? kCan : kCannot;w.hit=Waiting() ? 1u : 0u;
        plugin_net::SendHost(&w,sizeof w);
    }
    word=own==Able::no || hostSays==kOff ? RoomWord::off : hostSays==kOn && own==Able::yes ? RoomWord::on : RoomWord::waiting;
    if(word==RoomWord::off && was!=word && hostSays==kOn)
        Log("VOXEL off: this machine cannot have voxel buildings; the room goes on with them, here every building is the stock's");
}

void Tick(double now) {
    const ULONGLONG ms=GameMs();
    const float seconds=ticked!=0 && ms>ticked ? (std::min)(static_cast<float>(ms-ticked)/1000.0f,0.1f) : 0.0f;
    ticked=ms;
    SayWorldFilter();
    CityTick(now);
    Agree(now);
    MarksOn(word!=RoomWord::off);
    TheHearing().Age(GameFrame());
    SayHeard(now);
    if(Asking())return;                         // what hit them stays where it is kept
    std::vector<Rect> dug;
    {
        const std::lock_guard<std::mutex> own(groundLock);
        dug.swap(grounds);
    }
    // A host with guests has it going with no building near itself: theirs are its to answer for.
    if(word==RoomWord::on && !began && (!known.empty() || (InSession() && OnlineHostOnly())))Start(now);
    // A failed one stays as it is, everything the stock's: begun again it would only fail again. The next mission tries anew.
    else if(word==RoomWord::off && began && !closing && !Failed()){closing=true;TheYard().Abandon("switched off");}
    if(closing && TheYard().Empty())Stop("switched off");
    if(!began){TheHearing().Take();early.clear();razed.clear();PayBack();return;}  // switched off with hits still owed
    Yard& yard=TheYard();
    if(TheWorker().Broken())yard.Abandon("the worker is down");
    TheWorker().Take();
    Deliver(TheHearing(),yard,&BlastModelAirRadius);
    for(const Rect& r:dug)yard.GroundChanged(r.low,r.high);
    const std::uint32_t was=yard.Flipped();
    yard.Tick(seconds,now);
    CityAfter();
    PayBack();
    if(yard.Flipped()!=was)Log("VOXEL shown n=%u frame=%llu",yard.Flipped()-was,static_cast<unsigned long long>(RenderFrame()));     // beside VOXEL DRAW flip=
}

// Shut down out of a mission, the game ends no scene (map_packs.cpp GameOver). The worker holds Havok's memory for its thread as long as
// it is up, and Havok's own end stops on a breakpoint (EDF+0xA3A27F) while any thread does: it goes here at the latest. The world is gone
// by now, and with it our bodies and what we held (VoxelBuildingsWorldOver).
void GameOver() noexcept { Clear("the game is over"); }

std::wstring GameFolder() {
    wchar_t path[MAX_PATH]={};
    std::wstring s(path,GetModuleFileNameW(nullptr,path,MAX_PATH));
    const std::size_t cut=s.find_last_of(L"\\/");
    s.resize(cut==std::wstring::npos ? 0 : cut);
    return s;
}

OriginShiftHook originShift([](const float* off) noexcept { VoxelShift(off); });
}  // namespace

bool InstallVoxelBuildings() noexcept {
    const bool port=GamePortReady(),render=RenderReady(),frame=thermal::Hooked();      // frame: where its surfaces are built (RunBuilds)
    const bool ends=TeardownsHooked();          // without: a building held past its world's end takes the game with it (EDF+0x17E734)
    installed=port && render && frame && ends;
    if(installed){InstallMarks();CityOn(GameFolder().c_str());edf41c::AtGameShutdown(&GameOver);Log("HOOK voxel buildings ready");}
    else Log("HOOK voxel buildings NOT ready (havok=%d render=%d world_begin=%d world_end=%d): every building stays the stock's",port,render,frame,ends);
    return installed;
}

void VoxelBuildingsTick() noexcept {
    const double now=Seconds();
    if(!installed) {                            // the room is to know, and that is all there is to do
        if(InSession() && !OnlineHostOnly() && hostSays==kWaiting && now-saidAt>=1) {
            saidAt=now;
            SwitchWord w;w.on=kCannot;
            plugin_net::SendHost(&w,sizeof w);
        } else if(InSession() && OnlineHostOnly() && now-saidAt>=1) {
            saidAt=now;
            SwitchWord w;
            SaySwitch(&w,sizeof w);
        }
        return;
    }
    Guarded("tick",[&] { Tick(now); });
}

void VoxelMapLoading(const wchar_t* map) noexcept { if(installed)CityLoading(map); }
void ResetVoxelBuildings() noexcept { Clear("a new mission"); }
void VoxelBuildingsSceneOver() noexcept { Clear("the scene is over"); }
void VoxelBuildingsWorldOver() noexcept { if(installed)Clear("its world goes"); }

plugin_net::Channel VoxelNetChannel() noexcept {
    plugin_net::Channel c;
    c.name="voxel buildings";c.magic=net::kMagic;c.version=net::kVersion;c.minSize=sizeof(SwitchWord);c.maxSize=net::kMaxPayload;
    c.receive=[](std::uint32_t peer,const char*,const void* bytes,std::size_t size,std::uint64_t) noexcept {
        if(size==sizeof(SwitchWord)) {
            SwitchWord w;
            std::memcpy(&w,bytes,sizeof w);
            if(OnlineHostOnly()) {
                if(w.on!=kCan && w.on!=kCannot)return false;
                Guarded("answer",[&] { accord.Said(peer,w.on==kCan); });
                guestHit=guestHit || w.hit!=0;
                return true;
            }
            if(peer!=plugin_net::HostPeer() || (w.on!=kOff && w.on!=kOn && w.on!=kWaiting))return false;
            hostSays=w.on;
            return true;
        }
        if(began)Guarded("message",[&] { TheYard().Receive(peer,bytes,size,Seconds()); });
        return true;
    };
    c.reset=[]() noexcept {
        hostSays=kWaiting;ForgetPeers();        // till the host of the room now says: what has begun goes on
        if(began)TheYard().RoomChanged();
    };
    c.joined=[](std::uint32_t peer) noexcept { if(began)Guarded("join",[&] { TheYard().Joined(peer); }); };
    c.left=[](std::uint32_t peer) noexcept { accord.Left(peer);if(began)TheYard().Left(peer); };
    c.takesState=[](const void* bytes,std::size_t size) noexcept { return size==sizeof(SwitchWord) || net::StateKind(bytes,size); };
    return c;
}

// ---------------------------------------------------------------------------------------------------- what hits a building
void OnBlast(const unsigned char* damage) noexcept {
    if(!installed || !Readable(damage,0x64))return;
    Guarded("blast",[&] { TheHearing().Area(damage,GameFrame()); });
}

void OnMelt(const float point[3],float damage) noexcept {
    if(!installed || !(damage>0))return;
    Guarded("melt",[&] { TheHearing().Melt(point,damage,GameFrame()); });
}

bool OnStructureDamage(unsigned char* object,unsigned char* damage) noexcept {
    Touched met;
    const bool asking=installed && Asking();
    if((!began && !asking) || !Readable(damage,0x90) || !FindHit(object,damage,&met) || (began && TheYard().Stock(met.key)))return false;
    const float amount=At<float>(damage,0x50),radius=At<float>(damage,0x58);
    const std::uint16_t flags=At<std::uint16_t>(damage,0x60);
    const bool fallen=VoxelFallen(met.body);
    if(Cfg().debug)
        Log("VOXEL HIT key=%llx body=%06X block=%d slot=13 contacts=%llu flags=0x%x damage=%.2f radius=%.2f at=%.2f,%.2f,%.2f",
            static_cast<unsigned long long>(met.key),met.body&0xFFFFFFu,fallen ? 1 : 0,static_cast<unsigned long long>(met.contacts),flags,amount,
            radius,met.point[0],met.point[1],met.point[2]);
    // A script takes it down: no hit, and no hole. Whole, it is the stock's to fell; broken, all that is left comes down (Yard::Demolish).
    if(ScriptRazes(flags)) {
        bool ours=false;
        Guarded("raze",[&] { if(began)ours=TheYard().Demolish(met.key);else razed.push_back(met.key); });
        Log("VOXEL razed key=%llx flags=0x%x: %s",static_cast<unsigned long long>(met.key),flags,ours ? "what is left of it comes down" : "the stock's to fell");
        return ours;
    }
    if(!TheYard().Stands(met.key))Guarded("hit",[&] { Owe(met.key,damage); });
    const auto k=known.find(met.key);
    Hearing::On on=Hearing::On::nothing;
    Guarded("hit",[&] { on=TheHearing().Structure(damage,k!=known.end() && k->second.frail,GameFrame()); });
    if(on!=Hearing::On::round || !std::isfinite(met.point[0]+met.point[1]+met.point[2]))return true;
    if(asking) {
        if(early.size()<kMostHeard)
            Guarded("hit",[&] { Early e;e.key=met.key;e.damage=Points(amount);std::memcpy(e.point,met.point,sizeof e.point);early.push_back(e); });
        return true;
    }
    Guarded("hit",[&] { TheYard().Round(met.key,met.point,Points(amount),fallen); });
    return true;
}

bool OnDemolished(unsigned char* object) noexcept {
    const auto it=byObject.find(object);
    bool ours=false;
    if(!began || it==byObject.end() || !Guarded("demolish",[&] { ours=TheYard().Demolish(it->second); }) || !ours)return false;
    Log("VOXEL demolished key=%llx: all of it comes down",static_cast<unsigned long long>(it->second));
    return true;
}

void OnGroundChanged(float lowX,float lowZ,float highX,float highZ) noexcept {
    if(!installed)return;
    Guarded("ground",[&] {
        const std::lock_guard<std::mutex> own(groundLock);
        grounds.push_back(Rect{{lowX,lowZ},{highX,highZ}});
    });
}

// ---------------------------------------------------------------------------------------------------- where the buildings are
void BuildingIn(const Placement& placement) noexcept {
    if(!installed || !placement.origin || placement.object==nullptr)return;
    Guarded("building in",[&] {
        StreamWorldHookCollapse();              // slot 15 is told of (OnDemolished) from the first building on
        if(const auto was=known.find(placement.building);was!=known.end())byObject.erase(was->second.object);
        Placement& at=known[placement.building]=placement;
        const auto* const type=At<const std::int32_t*>(placement.object,kClassOf);
        at.frail=Readable(type,sizeof *type) && FrailClass(*type);
        byObject[placement.object]=placement.building;
        MarkIn(placement.building,placement.pose,placement.origin->Where());
        if(began)LayIn(at);
    });
}
void BuildingOut(BuildingKey building,bool again) noexcept {
    if(began)Guarded("building out",[&] { TheYard().Out(building,again); });
    if(!again)owed.erase(building);
    const auto it=known.find(building);
    if(it==known.end())return;
    MarkOut(building);
    byObject.erase(it->second.object);
    known.erase(it);
}
bool VoxelHolds(const void* object) noexcept {
    const auto it=installed ? byObject.find(object) : byObject.end();
    return it!=byObject.end() && (began ? !TheYard().Stock(it->second) : Asking());
}
bool VoxelMarked(BuildingKey building) noexcept { return began && TheYard().Marked(building); }
std::uint64_t VoxelMarks() noexcept { return began ? TheYard().Marks() : 0; }
Room VoxelRoom(BuildingKey building,const float feet[3],const Girth& who) noexcept {
    Room r=Room::none;
    if(began)Guarded("room",[&] { r=TheYard().RoomIn(building,feet,who); });
    return r;
}
bool VoxelWayOut(BuildingKey building,const float feet[3],const Girth& who,float radius,float at[3]) noexcept {
    bool found=false;
    float reach[kMaterials];
    if(began && ReachOf(radius,reach))Guarded("way out",[&] { found=TheYard().WayOutOf(building,feet,reach,at,who); });
    return found;
}
bool VoxelStands(BuildingKey building) noexcept { return began && TheYard().Stands(building); }

void VoxelShift(const float offset[3]) noexcept {
    for(auto& [key,at]:known)AddOffset(at.pose.position,offset);
    MarkShift(offset);
    Guarded("shift",[&] { TheHearing().Shift(offset); });
    {
        const std::lock_guard<std::mutex> own(groundLock);
        for(Rect& r:grounds)for(float* const p:{r.low,r.high}){p[0]+=offset[0];p[1]+=offset[2];}
    }
    for(Early& e:early)AddOffset(e.point,offset);
    for(auto& [key,blows]:owed)for(Blow& b:blows)b.Shift(offset);
    WorldMoved();
    if(selfCheck)selfCheck->Shift(offset);
    if(began)TheYard().Shift(offset);
}

// ---------------------------------------------------------------------------------------------------- the probe's
// Nothing in the plugin calls these two: kept past the linker's /OPT:REF, so the acceptance finds them by the map (voxel_probe.cpp).
#pragma comment(linker,"/INCLUDE:?VoxelWorking@voxel@crew@@YAHPEAKH@Z")
#pragma comment(linker,"/INCLUDE:?VoxelTotals@voxel@crew@@YA?AUTotals@12@XZ")
#pragma comment(linker,"/INCLUDE:?VoxelRay@voxel@crew@@YA_N_KQEBM1PEAM@Z")
#pragma comment(linker,"/INCLUDE:?VoxelTorn@voxel@crew@@YA_N_KQEBM1@Z")
#pragma comment(linker,"/INCLUDE:?VoxelFallenTorn@voxel@crew@@YA_NIQEBM0@Z")
#pragma comment(linker,"/INCLUDE:?VoxelDrawMs@voxel@crew@@YANXZ")
#pragma comment(linker,"/INCLUDE:?VoxelDrawWallMs@voxel@crew@@YANXZ")
Totals VoxelTotals() noexcept {
    Totals t=began ? TheYard().Count() : Totals{};
    t.sootMs=MarkGpuMs();
    return t;
}
bool VoxelRay(BuildingKey building,const float from[3],const float to[3],float* distance) noexcept {
    return began && TheYard().Ray(building,from,to,distance);
}
bool VoxelTorn(BuildingKey building,const float from[3],const float to[3]) noexcept { return began && TheYard().Torn(building,from,to); }
bool VoxelFallenTorn(std::uint32_t body,const float from[3],const float to[3]) noexcept { return began && TheYard().Torn(BodyHandle{body},from,to); }
#pragma comment(linker,"/INCLUDE:?VoxelSootShown@voxel@crew@@YAX_N@Z")
void VoxelSootShown(bool on) noexcept { MarkShown(on); }
double VoxelDrawMs() noexcept { return DrawCpuMs(); }
double VoxelDrawWallMs() noexcept { return DrawWallMs(); }
#pragma comment(linker,"/INCLUDE:?VoxelStands@voxel@crew@@YA_N_K@Z")
#pragma comment(linker,"/INCLUDE:?VoxelHeard@voxel@crew@@YAXPEADH@Z")
int VoxelWorking(unsigned long* threads,int most) noexcept {
    if(most<=0)return 0;
    const int n=TheWorker().Busy(threads,most);
    return n+CityWorking(threads+n,most-n);
}
void VoxelHeard(char* out,int size) noexcept {
    if(size<=0)return;
    *out=0;
    try { strncpy_s(out,static_cast<std::size_t>(size),Heard().c_str(),_TRUNCATE); } catch(...) {}
}
bool VoxelFallen(std::uint32_t body) noexcept { return installed && GamePort().Fallen({body}); }

#pragma comment(linker,"/INCLUDE:?VoxelSelfCheck@voxel@crew@@YA_N_K@Z")
bool VoxelSelfCheck(BuildingKey first) noexcept {
    if(selfChecked)return true;
    static ULONGLONG at=0;
    const ULONGLONG now=GetTickCount64();
    bool over=false;
    if(!Guarded("self-check",[&] {
        if(!selfCheck) {
            at=now;
            std::vector<SelfCheck::Subject> all;
            for(const auto& [key,p]:known)all.push_back({p});
            std::sort(all.begin(),all.end(),[](const auto& a,const auto& b) {
                return GameWorld().Player(a.at.pose.position)<GameWorld().Player(b.at.pose.position);
            });
            const auto named=std::find_if(all.begin(),all.end(),[&](const auto& s) { return s.at.building==first; });
            const bool there=named!=all.end();
            if(there)std::rotate(all.begin(),named,named+1);
            selfCheck=std::make_unique<SelfCheck>(GamePort(),GameScreen(),GameWorld(),&Give,
                []() { return DrawnSince(); },std::move(all));
            selfCheck->Row("spare",there,there ? "it is tried on the building named for it" : "the building named for it is not here: tried on the nearest");
            const bool port=GamePortReady();
            selfCheck->Row("havok",port,port ? "every address is what was read" : "VOXEL havok says which address");
            selfCheck->Row("render",RenderReady(),RenderReady() ? "its calls are ours" : "HOOK voxel render says why");
            selfCheck->Row("frame",thermal::Hooked(),thermal::Hooked() ? "surfaces are built before a frame" : "nothing builds a surface: HOOK of the world's begin");
            float reach[kMaterials]{};
            const bool breaks=ReachOf(8,reach);
            selfCheck->Row("reach",breaks && reach[1]>=reach[4],"8 m blast: curtain "+std::to_string(reach[1])+" concrete "+std::to_string(reach[4]));
            AskFracture();
            if(!port)over=true;                 // nothing of Havok's may be called
        }
        const Able worker=Working();
        if(!over && worker==Able::unknown && now-at<10000)return;
        if(!over && worker==Able::no){selfCheck->Row("worker",false,"VOXEL worker says why");over=true;}
        if(over)return;
        TheWorker().Take();
        over=selfCheck->Tick(1.0f/60);
    }))over=true;
    if(!over)return false;
    selfChecked=true;
    selfCheck.reset();
    return true;
}

}  // namespace crew::voxel
