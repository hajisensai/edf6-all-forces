// EDF6AutoTurret: a Vehicle603_Flak whose guns carry our mark (LockonTargetType kMarkAir / kMarkGround,
// turret.h) slews its turret onto an enemy inside its tracking range by itself: anti-air guns prefer air
// targets, ground-attack guns (the Bohr's grenade launchers) ground ones. The aim solves the round's
// ballistic arc (a lofted launcher's, the Katyusha's, the high one). The rider keeps the trigger, and aims by hand
// while holding the stick; a lofted launcher the player rides is not steered at all (PlayerLofted).
// Enemies come straight from the game's lock-target registry (every lockable enemy, all around),
// not from the guns' lock lists, which only cover the front hemisphere and churn.
// It also time-fuses the anti-air shells to the target's range and proximity-fuses them near any enemy of
// the side that fired them. The guns themselves are ordinary no-lock guns (LockonType 0): they fire in the
// stock game with or without this plugin, which only adds the aim and the fuses.
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46; see docs/re-notes.md.
#include <Windows.h>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#pragma warning(push)
#pragma warning(disable:4201)
#include "PluginAPI.h"
#pragma warning(pop)
#include "edf/host.h"
#include "edf/patch.h"
#include "autoturret_version.h"
#include "build_id.h"
#include "edf/input_source.h"
#include "edf/katyusha_cab.h"
#include "edf/keybind.h"
#include "log.h"
#include "edf/game_frame.h"
#include "edf/npc_grid.h"
#include <algorithm>
#include <atomic>
#include <climits>
#include <limits>
#include "turret.h"

namespace autoturret {
unsigned char* image=nullptr;
HMODULE module=nullptr;
wchar_t iniPath[MAX_PATH]{};

Config cfg{};
bool lockWanted=true;
int iniAutoAimKey=0;   // the ini's AutoAimKey as LoadConfig read it (ApplyStockKeys seeds the store's slot with it)
edf::IniWatch ini{};

VehicleInputFn nextInput[2]{};   // the flak's (0) and the rocket launcher's (1) input slots, as found

// GrenadeBullet01 (the flak round): slot 1 deleting dtor, slot 5 per-frame update.
constexpr unsigned kGrenadeVtable=0x17A17E0,kGrenadeDtor=0x265B10,kGrenadeUpdate=0x264AB0;
constexpr std::size_t kGrenadeDtorSlot=1,kGrenadeUpdateSlot=5;
// Weapon slot 17 = "round spawned" (weapon, bullet), called once per round by fire 0x696FD0.
constexpr std::size_t kSpawnSlot=17;
// Bullet: weak-this control block, and the flight control block C at +0x140 with its flags,
// age/lifetime in frames (expires when age >= lifetime, 0x236899), position, velocity (m/s)
// and the stuck-to-something byte.
constexpr std::size_t kBulletWeakCtrl=0x30,kCtl=0x140;
constexpr std::size_t kCtlFlags=0xAF4,kCtlAge=0xAF8,kCtlAlive=0xA08,kCtlPos=0xB80,kCtlVel=0xB90,kCtlStuck=0xC00;
// Blast radius: the damage sphere uses C+0x788 (copied from AmmoExplosion at C+0xA20 at spawn,
// 0x2320A9), while the burst effect is drawn with size C+0xA20/5 (0x264B92). Scaling only C+0xA20
// right before the burst enlarges the fireball without touching the damage.
constexpr std::size_t kCtlBlast=0x788,kCtlBlastVisual=0xA20;
constexpr std::uint32_t kRoundDead=0x1,kRoundBurstOnExpiry=0x20;
constexpr float kStoppedSpeed=60.0f;     // m/s; the flak leaves the barrel at ~480
constexpr ULONGLONG kEnemyMs=150;        // the world snapshot the proximity fuse trusts is at most this old

using SpawnFn=void(__fastcall*)(void*,void*);
using UpdateFn=void(__fastcall*)(void*,void*);
using DtorFn=void*(__fastcall*)(void*,unsigned);
// What the hooks call through: the stock update / dtor, or another plugin's hook ending in it (EDF6VehicleCrew wraps
// the same update for the Andryusha's rockets, src/andryusha.cpp): both chain (edf::ChainVtableSlot), so the load order
// does not matter. Set before the slot is written.
void* originalUpdate=nullptr;
void* originalDtor=nullptr;
// The weapon classes whose spawn slot is routed through SpawnHook (one per class of flak-round gun: the
// mod's flak guns are all one class, so this is a margin, not a limit anyone should meet).
struct SpawnPatch { const void* vtable; SpawnFn original; };
constexpr int kMaxSpawnPatches=4;
SpawnPatch spawnPatches[kMaxSpawnPatches]{};
bool spawnFullLogged=false;
bool proximityReady=false;

// Rounds fired by our flak guns, keyed by address and the bullet's own weak-this control block (a new
// round at a freed one's address is another round): the fuse its gun had when it was fired (frames, applied
// on its first update, kNoFuse: none or already applied), the team of the vehicle that fired it, and when.
// Bullet updates may run on several threads, hence the lock.
constexpr std::int32_t kNoFuse=-1,kNoTeam=-1;
struct Round { const void* bullet; const void* ctrl; std::int32_t fuse; std::int32_t team; ULONGLONG at; };
constexpr int kMaxRounds=128;
Round rounds[kMaxRounds]{};
SRWLOCK roundLock=SRWLOCK_INIT;

// The time fuse and the team each flak gun's rounds get, as the gun's vehicle stamped them on its input this
// frame (NoteGuns): read by SpawnHook for the round the gun fires. An entry counts only when stamped this
// game frame or the last (GunStamp), so a gun no longer stamped (its vehicle gone, the weapon freed and its
// address reused) is never matched: nothing is kept past its frame, and no weapon field is ever written.
// The frame is the scene step (Frame): a stamp of step N holds through step N+1 (a round its gun spawns before the next
// stamp, in N's update or N+1's before N+1's input) and no later, however many vehicles' inputs ran in a step.
struct GunFuse { const void* weapon; std::int32_t fuse; std::int32_t team; ULONGLONG frame; };
constexpr int kMaxGunFuses=64;
GunFuse gunFuses[kMaxGunFuses]{};
SRWLOCK gunLock=SRWLOCK_INIT;
bool gunsFullLogged=false;

// The frame counter (SeeFrame): the scene steps that really ran, as gameframe::RunClock counts them (game thread; a
// paused step is no frame, so a lock and a stamp outlast the pause menu), and its value as last seen there, for Frame()
// on any thread.
gameframe::RunClock frameClock;
std::atomic<ULONGLONG> frameNow{1};

// The world's lock points this frame (RefreshWorld; turret.h kFirstWorld): rows 0..worldCount-1, their horizontal
// extent, and their grid (built by the first scan of the frame that a smaller box helps: WorldGrid).
std::vector<Enemy> worldEnemies(kFirstWorld);
std::vector<enemypoints::Point> worldPoints;
npc::grid::Grid worldGrid;
bool worldGridBuilt=false;
float worldLo[2]{},worldHi[2]{};
constexpr float kWorldCell=64.0f;   // m: the grid's cell side (a gun's range covers a few)
int worldCount=0;
ULONGLONG worldFrame=0,worldAt=0;

// Tracks by (vehicle, seat): a slot is free when unused, its vehicle is gone (another weak-this control
// block at the address, or none) or it has not been steered for kTrackIdleMs.
constexpr int kMaxTracks=64;
constexpr ULONGLONG kTrackIdleMs=10000;
Track tracks[kMaxTracks]{};
bool tracksFullLogged=false;

// Once-a-second snapshot of where Steer stopped, for Debug=1.
struct Diag {
    ULONGLONG at;
    unsigned calls,ridden;
    unsigned weapons,enemies,registry;
    unsigned tagged,proximity,contact,evicted;
    float nearest;         // closest any tagged round came to an enemy aim point, metres
    const char* stop;
};
Diag diag{};

// Data built before 0.3.0 (turret.h kLegacyLockonType): fire-start (0x690BB0) refuses a lock-on weapon with
// an empty lock list unless LockonType is 0 or 5, and those guns are type 4 with LockonRange 0, so they only
// fire with "cmp eax,5 / je" turned into "cmp eax,4 / jae". Patched only once such a gun is seen, so an
// install with current data never has the game's fire gate changed. Remove with kLegacyLockonType.
constexpr std::size_t kFireGate=0x690C2E;
constexpr unsigned char kFireGateStock[]={0x83,0xF8,0x05,0x74,0x23};
constexpr unsigned char kFireGateFree[]={0x83,0xF8,0x04,0x73,0x23};
bool legacySeen=false;

// The log: common/log.h (buffered on the caller's thread, written by its own thread, rotated to .log.1 past 32 MB).
void Log(const char* format,...) noexcept {
    va_list args;va_start(args,format);edf::logfile::Line(format,args);va_end(args);
}

void SeeFrame() noexcept {
    gameframe::See(frameClock,image);
    frameNow.store(frameClock.logical,std::memory_order_release);
}
ULONGLONG Frame() noexcept { return frameNow.load(std::memory_order_acquire); }

// The object at `obj` is still the one whose weak-this control block was `ctrl`, and alive. Under __try.
bool Same(const void* obj,const void* ctrl) noexcept {
    if(!ctrl || !Readable(obj,kSelfCtrl+8) || At<const void*>(obj,kSelfCtrl)!=ctrl)return false;
    return Readable(ctrl,edf::kCtrlUses+4) && At<std::int32_t>(ctrl,edf::kCtrlUses)>0;
}

Track* TrackFor(const unsigned char* vehicle,unsigned seat,bool player) noexcept {
    const auto ctrl=At<const void*>(vehicle,kSelfCtrl);
    const auto now=GetTickCount64();
    Track* free=nullptr;
    Track* npc=nullptr;   // the least recently refreshed NPC seat's: what a player's seat may take
    for(auto& t:tracks) {
        if(t.vehicle==vehicle && t.ctrl==ctrl && t.seat==seat){t.player=player;return &t;}
        if(!free && (!t.vehicle || now-t.at>kTrackIdleMs || !Same(t.vehicle,t.ctrl)))free=&t;
        if(!t.player && (!npc || t.at<npc->at))npc=&t;
    }
    if(!free && player && npc) {
        Log("TRACK all %d tracks in use: the player's seat (v=%p seat=%u) takes NPC v=%p seat=%u's",kMaxTracks,vehicle,seat,
            npc->vehicle,npc->seat);
        free=npc;
    }
    if(!free) {
        if(!tracksFullLogged){tracksFullLogged=true;Log("TRACK all %d tracks in use: v=%p seat=%u left stock",kMaxTracks,vehicle,seat);}
        return nullptr;
    }
    *free=Track{};free->vehicle=vehicle;free->ctrl=ctrl;free->seat=seat;free->at=now;free->player=player;
    return free;
}

bool Finite(const unsigned char* base,std::size_t offset,float* out) noexcept {
    for(int i=0;i<3;++i){out[i]=At<float>(base,offset+i*4);if(!std::isfinite(out[i]))return false;}
    return true;
}

// Target position in the vehicle's frame, measured from the turret pivot.
void ToLocal(const unsigned char* vehicle,const float* world,float* local) noexcept {
    const float* m=reinterpret_cast<const float*>(vehicle+kMatrix);
    const float d[3]={world[0]-m[12],world[1]-m[13],world[2]-m[14]};
    local[0]=Dot(d,m);local[1]=Dot(d,m+4)-cfg.pivotHeight;local[2]=Dot(d,m+8);
}

// Takes the world snapshot once a frame (the first scan of the frame): the registry walk every side shares
// (enemypoints::Collect with no side, edf/enemy_points.h), each point with its object's origin, and their grid. Game
// thread, under the caller's __try; the registry is the game's own and only changes on this thread.
void RefreshWorld() noexcept {
    const ULONGLONG now=Frame();
    if(worldFrame==now)return;
    worldFrame=now;worldAt=GetTickCount64();worldCount=0;
    worldGrid.Clear();worldGridBuilt=false;
    const unsigned char* head=nullptr;
    std::uint64_t nodes=0;
    if(!edf::LockList(image,head,nodes))return;
    diag.registry+=static_cast<unsigned>(enemypoints::Collect(head,nullptr,worldPoints,nodes));
    if(worldEnemies.size()<worldPoints.size())worldEnemies.resize((std::max)(worldEnemies.size()*2,worldPoints.size()));
    for(const enemypoints::Point& p:worldPoints) {
        Enemy& e=worldEnemies[static_cast<std::size_t>(worldCount)];
        if(!Finite(static_cast<const unsigned char*>(p.object),kPosition,e.origin))continue;
        std::memcpy(e.pos,p.aim,12);e.object=p.object;e.team=p.team;
        // The extent of every point (a non-finite one makes it infinite: no box covers it, the grid keeps it apart).
        if(!worldCount){worldLo[0]=worldHi[0]=e.pos[0];worldLo[1]=worldHi[1]=e.pos[2];}
        for(int k=0;k<2;++k) {
            const float v=e.pos[k*2];
            if(!(v>=worldLo[k]))worldLo[k]=std::isnan(v) ? -std::numeric_limits<float>::infinity() : v;
            if(!(v<=worldHi[k]))worldHi[k]=std::isnan(v) ? std::numeric_limits<float>::infinity() : v;
        }
        ++worldCount;
    }
}
// The frame's grid, built once on first use.
const npc::grid::Grid& WorldGrid() noexcept {
    if(!worldGridBuilt) {
        worldGrid.Build(worldCount,[](int i){ return static_cast<const float*>(worldEnemies[static_cast<std::size_t>(i)].pos); },kWorldCell);
        worldGridBuilt=true;
    }
    return worldGrid;
}

const Enemy* World(int* count) noexcept {
    RefreshWorld();
    *count=worldCount;
    return worldEnemies.data();
}

// The world-space radius round the vehicle's pivot (m[12..14]) outside which no point can be within `range` of the
// turret pivot in the vehicle's frame (ToLocal: local = A (p - pivot) - (0, pivotHeight, 0), A the matrix's three rows):
// |p - pivot| <= |A^-1| (range + |pivotHeight|), |A^-1| bounded by its Frobenius norm, with room for ToLocal's float
// rounding. Infinite (a singular matrix, a range or pivot not finite): no bound, every row is tested.
float ScanRadius(const float* m,float range) noexcept {
    const double a=m[0],b=m[1],c=m[2],d=m[4],e=m[5],f=m[6],g=m[8],h=m[9],k=m[10];
    const double co[9]={e*k-f*h,c*h-b*k,b*f-c*e,f*g-d*k,a*k-c*g,c*d-a*f,d*h-e*g,b*g-a*h,a*e-b*d};
    const double det=a*co[0]+b*co[3]+c*co[6];
    double sum=0.0;
    for(double v:co)sum+=v*v;
    const double r=std::sqrt(sum)/std::fabs(det)*(static_cast<double>(range)+std::fabs(static_cast<double>(cfg.pivotHeight)))*1.001+1.0;
    if(!std::isfinite(r) || r>1.0e7 || !std::isfinite(m[12]) || !std::isfinite(m[13]) || !std::isfinite(m[14]))
        return std::numeric_limits<float>::infinity();
    return static_cast<float>(r);
}

void ScanEnemies(const unsigned char* vehicle,float range,Nearby& out) noexcept {
    out.count=0;
    RefreshWorld();
    const auto relation=edf::Relations(image,At<std::int32_t>(vehicle,kTeam));
    if(!relation)return;
    if(out.e.size()<static_cast<std::size_t>(worldCount))out.e.resize(static_cast<std::size_t>(worldCount));
    const auto keep=[&](int i) noexcept {
        const Enemy& e=worldEnemies[static_cast<std::size_t>(i)];
        if(e.object==vehicle || relation[e.team]!=kEnemyRelation)return false;
        float local[3];ToLocal(vehicle,e.pos,local);
        return Dot(local,local)<=range*range;
    };
    const float* m=reinterpret_cast<const float*>(vehicle+kMatrix);
    const float r=ScanRadius(m,range);
    // A box round the pivot that holds every point already: the grid would visit them all (in the same order).
    const bool covers=!(m[12]-r>worldLo[0] || m[12]+r<worldHi[0] || m[14]-r>worldLo[1] || m[14]+r<worldHi[1]);
    if(std::isfinite(r) && !covers) {
        static std::vector<int> rows;   // kept: its room grows to the battle once
        WorldGrid().FirstAround(m+12,r,INT_MAX,keep,rows);
        for(int i:rows)out.e[static_cast<std::size_t>(out.count++)]=&worldEnemies[static_cast<std::size_t>(i)];
    } else {
        for(int i=0;i<worldCount;++i)if(keep(i))out.e[static_cast<std::size_t>(out.count++)]=&worldEnemies[static_cast<std::size_t>(i)];
    }
    diag.enemies+=static_cast<unsigned>(out.count);
}

Mark GunMark(const unsigned char* weapon,bool* legacy) noexcept {
    if(legacy)*legacy=false;
    const auto target=At<std::int32_t>(weapon,kLockonTargetType);
    if(target==kMarkAir)return Mark::air;
    if(target==kMarkGround)return Mark::ground;
    if(target==kMarkLofted)return Mark::lofted;
    if(target==kMarkKatyusha)return Mark::katyusha;
    if(At<std::int32_t>(weapon,kLockonType)!=kLegacyLockonType)return Mark::none;
    if(legacy)*legacy=true;
    return target==kLegacyGroundTargetType ? Mark::ground : Mark::air;
}

// One of our anti-air guns firing GrenadeBullet01, the only round the fuses can burst early. The
// Bohr fires the same class (so its blast hits buildings) but keeps its stock impact fuse.
bool FlakRounds(const unsigned char* weapon) noexcept {
    if(GunMark(weapon)!=Mark::air)return false;
    const auto factory=At<const unsigned char*>(weapon,kAmmoFactory);
    return Readable(factory,8) && At<const unsigned char*>(factory,0)==image+kGrenadeFactoryVtable;
}

void LegacyFireGate() noexcept {
    if(legacySeen)return;
    legacySeen=true;
    const bool ok=edf::PatchCode(image+kFireGate,kFireGateStock,kFireGateFree,sizeof(kFireGateFree));
    Log("LEGACY weapon data (LockonType 4, built before 0.3.0): fire gate patched=%d. Rerun "
        "autoturret/tools/build.py install: the rebuilt guns fire without any patch, with or without this plugin",ok);
}

void Tag(const void* bullet,std::int32_t fuse,std::int32_t team) noexcept {
    const Round round{bullet,At<const void*>(bullet,kBulletWeakCtrl),fuse,team,GetTickCount64()};
    AcquireSRWLockExclusive(&roundLock);
    // A free slot, else the round tagged longest ago: rounds live a few seconds at most, so a full table
    // means rounds that died untagged (their update never saw the dead flag); the eviction is counted.
    Round* slot=&rounds[0];
    for(auto& r:rounds) {
        if(!r.bullet){slot=&r;break;}
        if(r.at<slot->at)slot=&r;
    }
    if(slot->bullet)++diag.evicted;
    *slot=round;
    ReleaseSRWLockExclusive(&roundLock);
    ++diag.tagged;
}

void Untag(const void* bullet,const void* ctrl) noexcept {
    AcquireSRWLockExclusive(&roundLock);
    for(auto& r:rounds)if(r.bullet==bullet && r.ctrl==ctrl)r=Round{};
    ReleaseSRWLockExclusive(&roundLock);
}

// The round's tag (a copy); its fuse is handed out once, on the round's first update.
bool TakeRound(const void* bullet,Round& out) noexcept {
    const void* ctrl=At<const void*>(bullet,kBulletWeakCtrl);
    int at=-1;
    AcquireSRWLockShared(&roundLock);
    for(int i=0;i<kMaxRounds;++i)if(rounds[i].bullet==bullet && rounds[i].ctrl==ctrl){out=rounds[i];at=i;break;}
    ReleaseSRWLockShared(&roundLock);
    if(at<0)return false;
    if(out.fuse!=kNoFuse) {   // only this round's own update reaches here, so no other thread takes it
        AcquireSRWLockExclusive(&roundLock);
        if(rounds[at].bullet==bullet && rounds[at].ctrl==ctrl)rounds[at].fuse=kNoFuse;
        ReleaseSRWLockExclusive(&roundLock);
    }
    return true;
}

// Stamps `weapon` with the fuse and team its next rounds get (game thread).
void StampGun(const void* weapon,std::int32_t fuse,std::int32_t team) noexcept {
    const ULONGLONG now=Frame();
    AcquireSRWLockExclusive(&gunLock);
    GunFuse* slot=nullptr;
    for(auto& g:gunFuses) {
        if(g.weapon==weapon){slot=&g;break;}
        if(!slot && (!g.weapon || g.frame+1<now))slot=&g;
    }
    if(slot)*slot=GunFuse{weapon,fuse,team,now};
    ReleaseSRWLockExclusive(&gunLock);
    if(!slot && !gunsFullLogged){gunsFullLogged=true;Log("FUSE more than %d flak guns this frame: the rest fire unfused",kMaxGunFuses);}
}

// The stamp of `weapon` from this frame or the last, else {kNoFuse, kNoTeam}.
GunFuse GunStamp(const void* weapon) noexcept {
    GunFuse out{weapon,kNoFuse,kNoTeam,0};
    const ULONGLONG now=Frame();
    AcquireSRWLockShared(&gunLock);
    for(const auto& g:gunFuses)if(g.weapon==weapon && g.frame+1>=now){out=g;break;}
    ReleaseSRWLockShared(&gunLock);
    return out;
}

void __fastcall SpawnHook(void* weapon,void* bullet) {
    const void* vtable=*static_cast<void**>(weapon);
    for(auto& p:spawnPatches)if(p.vtable==vtable){if(p.original)p.original(weapon,bullet);break;}
    __try {
        if(bullet && *static_cast<void**>(bullet)==image+kGrenadeVtable && FlakRounds(static_cast<const unsigned char*>(weapon))) {
            const GunFuse g=GunStamp(weapon);
            Tag(bullet,g.fuse,g.team);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

// Route the gun class's "round spawned" slot through SpawnHook, once per vtable.
void HookSpawn(const unsigned char* weapon) noexcept {
    if(!proximityReady)return;
    const auto vtable=At<void**>(weapon,0);
    SpawnPatch* free=nullptr;
    for(auto& p:spawnPatches) {
        if(p.vtable==vtable)return;
        if(!p.vtable && !free)free=&p;
    }
    if(!free) {
        if(!spawnFullLogged){spawnFullLogged=true;Log("HOOK spawn: %d gun classes already hooked, vtable=+0x%llX left unfused",kMaxSpawnPatches,
            static_cast<unsigned long long>(reinterpret_cast<const unsigned char*>(vtable)-image));}
        return;
    }
    if(!Readable(vtable+kSpawnSlot,8))return;
    void* original=vtable[kSpawnSlot];
    free->original=reinterpret_cast<SpawnFn>(original);free->vtable=vtable;
    const bool ok=edf::PatchVtableSlot(vtable+kSpawnSlot,original,reinterpret_cast<void*>(&SpawnHook));
    Log("HOOK spawn vtable=+0x%llX original=+0x%llX ok=%d",
        static_cast<unsigned long long>(reinterpret_cast<const unsigned char*>(vtable)-image),
        static_cast<unsigned long long>(static_cast<unsigned char*>(original)-image),ok);
}

// Closest approach of this frame's flight segment to the enemies of `team` seen this frame.
const Enemy* NearTarget(const float* pos,const float* step,std::int32_t team,float* burst) noexcept {
    if(GetTickCount64()-worldAt>kEnemyMs)return nullptr;
    const auto relation=edf::Relations(image,team);
    if(!relation)return nullptr;
    const float stepLength=Dot(step,step);
    float best=1.0e18f;const Enemy* hit=nullptr;
    for(int i=0;i<worldCount;++i) {
        const Enemy& m=worldEnemies[i];
        if(relation[m.team]!=kEnemyRelation)continue;
        const float d[3]={m.pos[0]-pos[0],m.pos[1]-pos[1],m.pos[2]-pos[2]};
        const float t=stepLength>1e-6f ? Clamp(Dot(d,step)/stepLength,0.0f,1.0f) : 0.0f;
        const float q[3]={pos[0]+step[0]*t,pos[1]+step[1]*t,pos[2]+step[2]*t};
        const float e[3]={m.pos[0]-q[0],m.pos[1]-q[1],m.pos[2]-q[2]};
        if(Dot(e,e)<best){best=Dot(e,e);hit=&m;std::memcpy(burst,q,sizeof(q));}
    }
    if(std::sqrt(best)<diag.nearest)diag.nearest=std::sqrt(best);
    return best<cfg.proximity*cfg.proximity ? hit : nullptr;
}

// Runs before the round's own update. On the first one the round's lifetime becomes its gun's time fuse
// (never past the lifetime the data gave it). A fused round gets its age set to its lifetime, so the stock
// expiry check in the same update bursts it at its (moved) position.
void Fuze(unsigned char* bullet,const Round& round) noexcept {
    unsigned char* c=bullet+kCtl;
    const auto flags=At<std::uint32_t>(c,kCtlFlags);
    if(flags&kRoundDead)return;
    std::int32_t alive=At<std::int32_t>(c,kCtlAlive);
    if(round.fuse!=kNoFuse && round.fuse<alive) {
        alive=round.fuse>cfg.fuseMin ? round.fuse : (cfg.fuseMin<alive ? cfg.fuseMin : alive);
        Put<std::int32_t>(c,kCtlAlive,alive);
    }
    const auto age=At<std::int32_t>(c,kCtlAge);
    if(age<cfg.fuseMin || age>=alive)return;
    float pos[3],vel[3];
    for(int i=0;i<3;++i){pos[i]=At<float>(c,kCtlPos+i*4);vel[i]=At<float>(c,kCtlVel+i*4);}
    bool burst=false;
    if(cfg.contact && (c[kCtlStuck] || Dot(vel,vel)<kStoppedSpeed*kStoppedSpeed)){burst=true;++diag.contact;}
    if(!burst && cfg.proximity>0.0f && round.team!=kNoTeam) {
        const float step[3]={vel[0]/60.0f,vel[1]/60.0f,vel[2]/60.0f};
        float at[3];
        if(const Enemy* m=NearTarget(pos,step,round.team,at)) {
            burst=true;++diag.proximity;
            if(cfg.debug && diag.proximity<=4) {
                const float a[3]={m->pos[0]-at[0],m->pos[1]-at[1],m->pos[2]-at[2]};
                const float o[3]={m->origin[0]-at[0],m->origin[1]-at[1],m->origin[2]-at[2]};
                Log("BURST age=%d/%d aim=%.1fm origin=%.1fm blast=%.1fm",age,alive,std::sqrt(Dot(a,a)),std::sqrt(Dot(o,o)),At<float>(c,kCtlBlast));
            }
            for(int i=0;i<3;++i)Put<float>(c,kCtlPos+i*4,at[i]);
        }
    }
    if(burst || age+1>=alive)Put<float>(c,kCtlBlastVisual,At<float>(c,kCtlBlast)*cfg.burstVisual);   // bursting this update
    if(!burst)return;
    Put<std::uint32_t>(c,kCtlFlags,flags|kRoundBurstOnExpiry);
    Put<std::int32_t>(c,kCtlAge,alive);
}

void __fastcall UpdateHook(void* bullet,void* ctx) {
    bool ours=false;
    const void* ctrl=nullptr;
    __try {
        Round round{};
        ours=cfg.enabled && TakeRound(bullet,round);
        if(ours){ctrl=round.ctrl;Fuze(static_cast<unsigned char*>(bullet),round);}
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    reinterpret_cast<UpdateFn>(originalUpdate)(bullet,ctx);
    if(!ours)return;
    __try { if(At<std::uint32_t>(bullet,kCtl+kCtlFlags)&kRoundDead)Untag(bullet,ctrl); }
    __except(EXCEPTION_EXECUTE_HANDLER) {}
}

void* __fastcall DtorHook(void* bullet,unsigned flags) {
    __try { Untag(bullet,At<const void*>(bullet,kBulletWeakCtrl)); }
    __except(EXCEPTION_EXECUTE_HANDLER) {}
    return reinterpret_cast<DtorFn>(originalDtor)(bullet,flags);
}

// Gravity along the vehicle's down axis, m/s^2: the world gravity vector rotated into the vehicle
// frame and its down component taken, as the game's vehicle aim does. 0 if it can't be read (the
// aim then flies straight lines, as before gravity was solved).
float Down(const unsigned char* vehicle) noexcept {
    float g[3];
    if(!edf::WorldGravity(image,g))return 0.0f;
    const float* m=reinterpret_cast<const float*>(vehicle+kMatrix);
    const float down=-Dot(g,m+4);
    return std::isfinite(down) ? down : 0.0f;
}

// Elevation (rad, up positive) and flight time (frames) to hit a point (x across, y up) on one arc: common/weapon.cpp
// edf::BallisticArc (the per-frame step's drop aimed over the point; pylib/ballistics.py arc is its Python copy).
bool Arc(double x,double y,const Shot& shot,bool high,float& elevation,float& time) noexcept {
    return edf::BallisticArc(x,y,shot.speed,shot.drop,high,elevation,time);
}

// Elevation (rad, up positive) and flight time (frames) to hit a point in the vehicle frame: the lower of the two
// arcs, the solve the game's vehicle aim runs (0x50350); a lofted gun's the higher, while its pitch is within the
// axis' stops (shot.pitchMin..pitchMax), else the lower. False when out of reach. The Katyusha (shot.cab: its own mark,
// kMarkKatyusha; not every lofted gun, the TOS-1 has no cab before its rack) takes no arc under the floor over its cab
// toward the point (common/edf/katyusha_cab.h, test site #36): EDF6VehicleCrew poses
// its launcher no lower there, so its rockets would land long; the point is out of its reach.
bool Ballistic(const float* local,const Shot& shot,float& elevation,float& time) noexcept {
    const double x=std::sqrt(local[0]*local[0]+local[2]*local[2]),y=local[1];
    const float cab=shot.cab ? edf::katyusha::CabFloor(std::atan2(local[0],local[2])) : -kPi;
    if(shot.lofted && Arc(x,y,shot,true,elevation,time) && elevation>=cab) {
        const float pitch=cfg.pitchSign*elevation+cfg.pitchOffset;
        if(pitch>=shot.pitchMin && pitch<=shot.pitchMax)return true;
    }
    return Arc(x,y,shot,false,elevation,time) && elevation>=cab;
}

// Wanted turret yaw/pitch and flight time (frames) for a point in the vehicle frame.
bool AimAngles(const float* local,const Shot& shot,float& yaw,float& pitch,float& time) noexcept {
    float elevation;
    if(!Ballistic(local,shot,elevation,time))return false;
    yaw=cfg.yawSign*std::atan2(local[0],local[2])+cfg.yawOffset;
    pitch=cfg.pitchSign*elevation+cfg.pitchOffset;
    return true;
}

// The seat's weapons, each passed to `visit` (holder count sanity-checked). Under the caller's __try.
template<class Visit> void ForEachGun(const unsigned char* seat,Visit visit) noexcept {
    const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
    const auto count=At<std::uint64_t>(seat,kSeatWeaponCount);
    if(count>kMaxHolders || !Readable(holders,count*8))return;
    for(std::uint64_t i=0;i<count;++i) {
        if(!Readable(holders[i],kHolderWeapon+8))continue;
        const auto weapon=At<unsigned char*>(holders[i],kHolderWeapon);
        if(Readable(weapon,kAmmoGravity+4))visit(weapon);
    }
}

// The seat's marked guns as one round (the last one's speed and drop; whether any hunts the ground or lobs) and the
// farthest reach (m); false with none of ours (a stock flak: left alone).
bool ReadShot(const unsigned char* vehicle,const unsigned char* seat,Shot& shot,float& range) noexcept {
    bool armed=false;shot=Shot{};range=0.0f;
    float gravity=0.0f;
    ForEachGun(seat,[&](const unsigned char* weapon) noexcept {
        const Mark mark=GunMark(weapon);
        if(mark==Mark::none)return;
        armed=true;++diag.weapons;
        shot.speed=At<float>(weapon,kAmmoSpeed);
        gravity=At<float>(weapon,kAmmoGravity);
        // The mark's role from the one table (common/edf/weapon.h kGunRoles), the legacy mark read as its new one.
        constexpr std::int32_t kValue[]={0,kMarkAir,kMarkGround,kMarkLofted,kMarkKatyusha};   // Mark::none, air, ground, lofted, katyusha
        const edf::GunRole role=edf::RoleOf(kValue[static_cast<int>(mark)]);
        shot.ground=shot.ground || role.prefer==edf::Prefer::ground;
        shot.lofted=shot.lofted || role.lofted;
        shot.cab=shot.cab || role.cab;
        const float reach=shot.speed*static_cast<float>(At<std::int32_t>(weapon,kAmmoAlive));
        if(reach>range)range=reach;
    });
    const unsigned char* actual=nullptr;
    if(ActualWeapon(vehicle,0,SeatGun(seat),&actual)) {
        if(!actual)return false;
        armed=true; // Crew's verified managed controller also owns mark-0 native ammunition and add-on weapons.
        shot.speed=At<float>(actual,kAmmoSpeed);gravity=At<float>(actual,kAmmoGravity);
        range=shot.speed*static_cast<float>(At<std::int32_t>(actual,kAmmoAlive));
    }
    if(armed && std::isfinite(gravity) && gravity>0.0f)shot.drop=gravity*Down(vehicle)/kFramesPerSecondSq;
    return armed;
}

// The tracked enemy stays the target while it lives within the gun's full range (dropping it at the
// tracking-range edge made the turret flip between targets every second or two). A new one comes
// from within tracking range: any target of the gun's kind (air, or ground for a ground-attack gun)
// beats any other, then distance plus the turn it costs from where the guns point now. Returns the
// enemy object; `world` is its aim point, always taken from the object's first lock point so the lead
// sees a steady track. `only` (the player's lock, designate.cpp): that one alone, kept while the gun can reach it,
// and nothing else while it cannot.
const void* PickTarget(const unsigned char* vehicle,const unsigned char* seat,const void* keep,const void* dropped,const void* only,
                       bool team,Shot& shot,float range,float* world) noexcept {
    static Nearby nearby;   // kept: its room grows to the battle once
    ScanEnemies(vehicle,range,nearby);
    const float track=cfg.trackRange*range;
    const auto axes=seat+kSeatAim+kAimAxes;
    const float yaw=At<float>(axes,kAxisAngle),pitch=At<float>(axes+kAxisStride,kAxisAngle);
    const bool aimed=std::isfinite(yaw) && std::isfinite(pitch);
    // Targets the guns cannot elevate (or depress) to, or lob a round onto, are out: chasing one
    // overhead pinned the pitch at its stop while the yaw whipped around, and every round went under it.
    const float pitchMin=At<float>(axes+kAxisStride,kAxisMin)-kPitchMargin,pitchMax=At<float>(axes+kAxisStride,kAxisMax)+kPitchMargin;
    // A lofted gun takes the high arc only where its pitch can get to it (Ballistic): the stops themselves.
    shot.pitchMin=At<float>(axes+kAxisStride,kAxisMin);shot.pitchMax=At<float>(axes+kAxisStride,kAxisMax);
    // A yaw short of the full circle has its stops too (Steer turns it without wrapping then): a target past them is
    // out, as one past the pitch's; the full circle any bearing.
    const float yawMin=At<float>(axes,kAxisMin),yawMax=At<float>(axes,kAxisMax);
    const bool fullCircle=!(yawMax-yawMin<2*kPi-0.01f);
    const auto reachable=[&](const float* l,float& wantYaw,float& wantPitch) noexcept {
        float time;
        return AimAngles(l,shot,wantYaw,wantPitch,time) && wantPitch>=pitchMin && wantPitch<=pitchMax &&
               (fullCircle || (wantYaw>=yawMin-kPitchMargin && wantYaw<=yawMax+kPitchMargin));
    };
    const Enemy* best=nullptr;float bestScore=0.0f;
    bool kept=false;
    if(only)keep=only;
    for(int i=0;keep && i<nearby.count;++i) {
        if(nearby.e[i]->object!=keep)continue;    // the scan already limits it to full range
        float l[3],wantYaw,wantPitch;ToLocal(vehicle,nearby.e[i]->pos,l);
        if(reachable(l,wantYaw,wantPitch)){best=nearby.e[i];kept=true;}
        break;
    }
    for(int i=0;!kept && !only && i<nearby.count;++i) {
        const Enemy* e=nearby.e[i];
        if(e->object==dropped)continue;
        float l[3],wantYaw,wantPitch;ToLocal(vehicle,e->pos,l);
        const float distance=std::sqrt(Dot(l,l));
        if(distance>track || !reachable(l,wantYaw,wantPitch))continue;
        const float turn=aimed ? std::fabs(Wrap(wantYaw-yaw))+std::fabs(wantPitch-pitch) : 0.0f;
        const bool preferred=(l[1]>cfg.airHeight)!=shot.ground;
        // EDF6VehicleCrew's Proteus behind its front shield: enemies near it, or after it, first (PriorityWeight).
        // An AI gun (`team`) in EDF6VehicleCrew's side layer: the help calls, the guard and key weights, the others' cover.
        const float score=distance*PriorityWeight(*e)+turn*cfg.slewWeight+(preferred ? 0.0f : 1.0e6f)-
                          (team ? TeamPull(seat,e->object) : 0.0f);
        if(!best || score<bestScore){best=e;bestScore=score;}
    }
    if(!best)return nullptr;
    for(int i=0;i<nearby.count;++i)   // the object's first lock point
        if(nearby.e[i]->object==best->object){std::memcpy(world,nearby.e[i]->pos,sizeof(nearby.e[i]->pos));break;}
    return best->object;
}

// Steer runs once per game frame, so the target's velocity is its per-call displacement
// (smoothed against bone jitter). Lead with the flight time to the lead point itself.
void Lead(const unsigned char* vehicle,Track& track,const void* target,const float* world,float* local,const Shot& shot) noexcept {
    const bool same=track.target==target && GetTickCount64()-track.at<200;
    if(!same){track.frames=0;std::memset(track.vel,0,sizeof(track.vel));}
    else {
        for(int i=0;i<3;++i) {
            const float v=world[i]-track.last[i];
            track.vel[i]=track.frames ? track.vel[i]+0.3f*(v-track.vel[i]) : v;
        }
        ++track.frames;
    }
    track.target=target;std::memcpy(track.last,world,sizeof(track.last));
    float aim[3];std::memcpy(aim,world,sizeof(aim));
    if(cfg.lead && track.frames>=2) {
        for(int pass=0;pass<2;++pass) {
            ToLocal(vehicle,aim,local);
            float elevation,t;
            if(!Ballistic(local,shot,elevation,t))break;
            for(int i=0;i<3;++i)aim[i]=world[i]+track.vel[i]*t;
        }
    }
    ToLocal(vehicle,aim,local);
}

// Turret input for one axis: feed-forward at the wanted angle's own rate plus a correction on the
// error. A pure proportional input lags a crossing target by rate/(gain x k), which put every
// round behind the target.
float AxisInput(Track& track,int a,float want,float angle,float error,bool wrap,float gain,float hull) noexcept {
    if(track.k[a]<=0.0f)track.k[a]=kTurnPerInput;
    if(track.frames>=1) {
        const float wanted=(wrap ? Wrap(want-track.want[a]) : want-track.want[a])-hull;
        track.rate[a]+=0.3f*(wanted-track.rate[a]);
        const float moved=(wrap ? Wrap(angle-track.axis[a]) : angle-track.axis[a])-hull;
        if(std::fabs(track.in[a])>0.15f) {
            const float k=moved/track.in[a];
            if(k>kTurnPerInputMin && k<kTurnPerInputMax)track.k[a]+=0.05f*(k-track.k[a]);
        }
    } else track.rate[a]=0.0f;
    const float ff=cfg.feedForward ? track.rate[a]/track.k[a] : 0.0f;
    const float in=Clamp(ff+error*gain,-1.0f,1.0f);
    track.want[a]=want;track.axis[a]=angle;track.in[a]=in;
    return in;
}

// A lofted launcher (the Katyusha) the player on this machine rides: they aim it with the camera, which follows the
// seat's aim axes (the vehicle's turn input, +0x2AA0, is what Steer writes; docs/re-notes.md "The Katyusha's camera
// and pose": inferred, EDF6VehicleCrew's LOFT debug line checks it), so any steering here turns the player's view
// (2026-10-05: lofted to 75..79 deg it stared at the sky). EDF6VehicleCrew lifts the launcher alone onto
// the high arc to the ground point the camera looks at (src/katyusha.cpp); NPC crews keep this plugin's aim.
bool PlayerLofted(const unsigned char* seat) noexcept {
    if(edf::SeatRider(image,seat)!=edf::Rider::player)return false;
    bool lofted=false;
    ForEachGun(seat,[&](const unsigned char* weapon) noexcept { const Mark m=GunMark(weapon);lofted=lofted || m==Mark::lofted || m==Mark::katyusha; });
    return lofted;
}

// The seat's gun's barrel (its first holder's muzzles, rebuilt from the bones) and its round's life in frames.
struct Barrel { bool ok; float pos[3],dir[3]; float life; const unsigned char* weapon; };
Barrel SeatBarrel(const unsigned char* vehicle,const unsigned char* seat) noexcept {
    Barrel b{};
    const unsigned char* gun=SeatGun(seat);
    const unsigned char* actual=nullptr;
    if(ActualWeapon(vehicle,0,gun,&actual))gun=actual;
    b.weapon=gun;
    if(!gun || !Readable(gun,kAmmoGravity+4) || !Readable(gun+edf::kWeaponMatrix,0x40))return b;
    b.ok=edf::MeanMuzzle(gun,8,b.pos,b.dir);
    b.life=static_cast<float>(At<std::int32_t>(gun,kAmmoAlive));
    return b;
}

// Aims the ridden flak's turret (seat 0); returns the flight time (frames) to the aim point, the time fuse
// its rounds get, or -1 (no target, aimed by hand, out of reach: the rounds burst at max range). For this machine's
// player it keeps their lock binding and lock (designate.cpp) and publishes the HUD's readout; with EDF6VehicleCrew's
// turret camera it tracks and fuses as ever but turns the turret only onto their lock (aimlink.h PlayerGunRule).
float Steer(unsigned char* vehicle,const unsigned char* seat) noexcept {
    if(PlayerLofted(seat)){diag.stop="player-lofted";return -1.0f;}
    Track* track=TrackFor(vehicle,0,true);   // the flak is aimed only for its rider (hasInput)
    if(!track){diag.stop="no-track";return -1.0f;}
    const auto now=GetTickCount64();
    float world[3]{},local[3]{},range=0.0f;Shot shot{};
    if(!ReadShot(vehicle,seat,shot,range)){diag.stop="unarmed";return -1.0f;}   // a stock flak: leave it alone
    const bool pilot=edf::SeatRider(image,seat)==edf::Rider::player;
    const Barrel barrel=pilot ? SeatBarrel(vehicle,seat) : Barrel{};
    const float* muzzle=barrel.ok ? barrel.pos : nullptr;
    const float* bore=barrel.ok ? barrel.dir : nullptr;
    if(pilot)PilotFrame(vehicle,0,seat,muzzle,bore,range);
    const void* only=pilot ? Designated(vehicle,nullptr) : nullptr;
    // Who turns the gun (common/edf/aimlink.h PlayerGunRule): an NPC's always this plugin; the player's, while their own
    // view turns it (EDF6VehicleCrew's turret camera, or its first person in this seat), only onto their lock, the stick
    // never a drag; otherwise as ever (the auto-aim). Holding the aim stick then aims by hand (the stock input already
    // turned it); letting go hands the turret back at once, to a target near where it was dragged, never the one
    // dragged away from.
    edf::aimlink::PlayerGun rule=pilot ? PlayerControlRule(vehicle,0,only!=nullptr)
                                             : edf::aimlink::PlayerGun{true,true};
    // EDF6VehicleCrew's turret camera is the one hand on the player's flak (aimlink.h V4): it steers onto the lead
    // PlayerAimV4 gives, the same as every other ground vehicle's; here the turret is only tracked (the fuse, the readout).
    if(pilot && CrewAims(vehicle,0))rule=edf::aimlink::PlayerGun{false,false};
    if(pilot && !rule.steer)track->steered=0; // observation camera cannot drive this gun
    const float stick[2]={At<float>(seat,kStick),At<float>(seat,kStick+4)};
    const bool drag=rule.drag && cfg.dragDeadzone>0.0f && (std::fabs(stick[0])>cfg.dragDeadzone || std::fabs(stick[1])>cfg.dragDeadzone);
    if(drag && !track->dragging && track->target){track->dropped=track->target;track->droppedUntil=now+cfg.dragDropMs;}
    track->dragging=drag;
    if(drag)track->target=nullptr;
    const void* dropped=now<track->droppedUntil ? track->dropped : nullptr;
    const auto target=drag ? nullptr : PickTarget(vehicle,seat,track->target,dropped,only,!pilot,shot,range,world);
    TeamStake(seat,rule.steer ? target : nullptr);   // what it turns onto is on the side's board
    if(!target) {
        diag.stop=drag ? "manual" : "no-target";track->at=now;track->target=nullptr;
        if(pilot)PublishAim(vehicle,true,nullptr,nullptr,barrel.weapon);
        return -1.0f;
    }
    diag.stop=rule.steer ? "aiming" : "tracking";
    Lead(vehicle,*track,target,world,local,shot);
    track->at=now;
    if(pilot)PublishAim(vehicle,true,rule.steer ? target : nullptr,world,barrel.weapon);   // a fuse-only track rings nothing
    float wantYaw,wantPitch,flight;
    if(!AimAngles(local,shot,wantYaw,wantPitch,flight)){diag.stop="out-of-reach";return -1.0f;}
    if(!rule.steer)return flight;   // the time fuse still bursts the flak at the target's range
    const auto axes=seat+kSeatAim+kAimAxes;
    const float stock[2]={At<float>(axes,kAxisAngle),At<float>(axes+kAxisStride,kAxisAngle)};
    if(!std::isfinite(stock[0]) || !std::isfinite(stock[1])){diag.stop="bad-axis";return flight;}
    // A gun EDF6VehicleCrew's stabilizer holds is steered from where it holds it, the hull's turn not counted twice.
    float held[2],hull[2];
    Stabilized(vehicle,0,stock,held,hull);
    const float yaw=held[0],pitch=held[1];
    wantPitch=Clamp(wantPitch,At<float>(axes+kAxisStride,kAxisMin),At<float>(axes+kAxisStride,kAxisMax));
    const bool fullCircle=At<float>(axes,kAxisMax)-At<float>(axes,kAxisMin)>=2*kPi-0.01f;
    const float yawError=fullCircle ? Wrap(wantYaw-yaw) : wantYaw-yaw;
    const float in[2]={AxisInput(*track,0,wantYaw,yaw,yawError,fullCircle,cfg.gain,hull[0]),
                       AxisInput(*track,1,wantPitch,pitch,wantPitch-pitch,false,cfg.gain,hull[1])};
    if(!std::isfinite(in[0]) || !std::isfinite(in[1])){diag.stop="bad-input";return flight;}
    Put<float>(vehicle,kTurn,in[0]);Put<float>(vehicle,kTurn+4,in[1]);
    track->steered=Frame();
    if(cfg.debug && now-track->loggedAt>500) {
        track->loggedAt=now;
        Log("AIM %s flight=%.0ff drop=%.5f v=%p t=%p local=(%.1f,%.1f,%.1f) yaw=%.3f->%.3f pitch=%.3f->%.3f in=(%.2f,%.2f) rate=(%.2f,%.2f)/s k=(%.2f,%.2f)/s speed=%.0fm/s",
            shot.lofted?"lofted":shot.ground?"ground":"air",flight,shot.drop,vehicle,target,local[0],local[1],local[2],yaw,wantYaw,pitch,wantPitch,in[0],in[1],
            track->rate[0]*60.0f,track->rate[1]*60.0f,track->k[0]*60.0f,track->k[1]*60.0f,std::sqrt(Dot(track->vel,track->vel))*60.0f);
    }
    return flight;
}

// Every flak's guns, ridden or not (NPC Keplers fire flak too), once a frame: a gun with pre-0.3.0 data
// gets the legacy fire gate; a flak-round gun has its class's spawn slot hooked and is stamped with the
// fuse its rounds get (`flight` frames to the target, < 0: none, they burst at the data's max range) and
// its vehicle's team (the side whose enemies its rounds burst near).
void NoteGuns(const unsigned char* vehicle,const unsigned char* seat,float flight) noexcept {
    std::int32_t fuse=kNoFuse;
    if(cfg.fuse && flight>=0.0f) {
        const float frames=std::ceil(flight+cfg.fuseBias);
        fuse=frames>static_cast<float>(cfg.fuseMin) ? (frames<1.0e6f ? static_cast<std::int32_t>(frames) : 1000000) : cfg.fuseMin;
    }
    const auto team=At<std::int32_t>(vehicle,kTeam);
    ForEachGun(seat,[&](const unsigned char* weapon) noexcept {
        bool legacy=false;
        if(GunMark(weapon,&legacy)!=Mark::none && legacy)LegacyFireGate();
        if(!FlakRounds(weapon))return;
        HookSpawn(weapon);
        StampGun(weapon,fuse,team);
    });
}

void Flak(unsigned char* vehicle,bool ridden) noexcept {
    diag.stop="vehicle";
    if(!Readable(vehicle,kTurn+kTurnStride,true) || vehicle[kDead] || edf::SeatCount(vehicle)==0)return;
    const auto seat=edf::SeatAt(vehicle,0);
    float flight=-1.0f;
    if(ridden && cfg.enabled){++diag.ridden;flight=Steer(vehicle,seat);}
    NoteGuns(vehicle,seat,flight);
}

void FlushDiag(const void* vehicle) noexcept {
    const auto now=GetTickCount64();
    if(!cfg.debug || now-diag.at<1000)return;
    if(diag.at)Log("DIAG v=%p calls=%u ridden=%u weapons=%u registry=%u enemies=%u world=%d rounds=%u evicted=%u prox=%u contact=%u nearest=%.1fm last=%s",
        vehicle,diag.calls,diag.ridden,diag.weapons,diag.registry,diag.enemies,worldCount,
        diag.tagged,diag.evicted,diag.proximity,diag.contact,diag.nearest,diag.stop?diag.stop:"-");
    diag=Diag{};diag.at=now;diag.nearest=1.0e9f;
}

// Slot 55 of the flak, chained (edf::VehicleInputFn: all four register arguments forwarded, as
// EDF6VehicleCrew's hook on the same slot forwards them).
template<int K> void __fastcall HookInput(void* vehicle,std::uintptr_t hasInput,void* r8,void* r9) {
    nextInput[K](vehicle,hasInput,r8,r9);
    ++diag.calls;
    FlushDiag(vehicle);
    ReloadConfigIfChanged();
    __try {
        SeeFrame();
        Flak(static_cast<unsigned char*>(vehicle),(hasInput&0xFF)!=0);   // no rider: the stock code just zeroed the turn
    } __except(EXCEPTION_EXECUTE_HANDLER) {diag.stop="fault";}
}

// The flak's code, unpatched by anyone else (its input slot may hold another plugin's hook that ends
// in it: EDF6VehicleCrew chains the same slots on the first mission frame).
bool CheckProfile() noexcept {
    __try {
        const unsigned char input[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x0F,0xB6,0xDA};
        const unsigned char stick[]={0xF3,0x0F,0x10,0x83,0xD0,0x02,0x00,0x00};   // movss xmm0,[rbx+2D0]
        const unsigned char turn[]={0xF3,0x0F,0x11,0x87,0xA0,0x2A,0x00,0x00};    // movss [rdi+2AA0],xmm0
        const unsigned char apply[]={0x48,0x8D,0x93,0xA0,0x2A,0x00,0x00};        // lea rdx,[rbx+2AA0] (slot 4)
        const unsigned char lockType[]={0x89,0x86,0xB0,0x06,0x00,0x00};          // mov [rsi+6B0],eax
        return edf::Matches(image,kFlakInput,input,sizeof(input)) && edf::Matches(image,0x6214D8,stick,sizeof(stick))
            && edf::Matches(image,0x6214E7,turn,sizeof(turn)) && edf::Matches(image,0x621872,apply,sizeof(apply))
            && edf::Matches(image,0x68D124,lockType,sizeof(lockType));
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

// The proximity and time fuses ride on GrenadeBullet01's update; they stay off if the layout differs.
// Returns the number of slots patched.
int HookGrenade() noexcept {
    const auto vtable=reinterpret_cast<void**>(image+kGrenadeVtable);
    const unsigned char age[]={0x8B,0x8D,0xF8,0x0A,0x00,0x00,0xFF,0xC1};   // mov ecx,[rbp+AF8] / inc ecx
    const unsigned char expire[]={0x3B,0x8D,0x08,0x0A,0x00,0x00};          // cmp ecx,[rbp+A08]
    // The slots may hold another plugin's hook already (chained, see originalUpdate): the code they end in is checked.
    const bool layout=vtable[kGrenadeUpdateSlot] && vtable[kGrenadeDtorSlot]
        && edf::Matches(image,0x236888,age,sizeof(age)) && edf::Matches(image,0x236899,expire,sizeof(expire));
    if(!layout){Log("HOOK grenade: unexpected layout, fuses off");return 0;}
    if(vtable[kGrenadeUpdateSlot]!=image+kGrenadeUpdate || vtable[kGrenadeDtorSlot]!=image+kGrenadeDtor)
        Log("HOOK grenade: chaining onto update=%p dtor=%p (another plugin's)",vtable[kGrenadeUpdateSlot],vtable[kGrenadeDtorSlot]);
    const bool update=edf::ChainVtableSlot(vtable+kGrenadeUpdateSlot,reinterpret_cast<void*>(&UpdateHook),&originalUpdate);
    const bool dtor=edf::ChainVtableSlot(vtable+kGrenadeDtorSlot,reinterpret_cast<void*>(&DtorHook),&originalDtor);
    proximityReady=update && dtor;
    Log("HOOK grenade update=%d dtor=%d",update,dtor);
    return static_cast<int>(update)+static_cast<int>(dtor);
}

float ReadFloat(const wchar_t* key,float fallback) noexcept {
    wchar_t text[64]{};
    GetPrivateProfileStringW(L"AutoTurret",key,L"",text,64,iniPath);
    if(!text[0])return fallback;
    float value=fallback;
    if(!edf::ParseFloat(text,&value))Log("CONFIG %ls=%ls is not a number: %g used",key,text,fallback);
    return value;
}

// An integer key held to [lo, hi] (a key code, a button mask, milliseconds).
int ReadInt(const wchar_t* key,int fallback,int lo,int hi) noexcept {
    const int v=static_cast<int>(GetPrivateProfileIntW(L"AutoTurret",key,fallback,iniPath));
    return v<lo ? lo : v>hi ? hi : v;
}

void LoadConfig() noexcept {
    Config next{};
    next.enabled=GetPrivateProfileIntW(L"AutoTurret",L"Enabled",1,iniPath)!=0;
    next.debug=GetPrivateProfileIntW(L"AutoTurret",L"Debug",0,iniPath)!=0;
    next.gain=ReadFloat(L"Gain",next.gain);
    next.yawSign=ReadFloat(L"YawSign",next.yawSign);
    next.yawOffset=ReadFloat(L"YawOffset",next.yawOffset);
    next.pitchSign=ReadFloat(L"PitchSign",next.pitchSign);
    next.pitchOffset=ReadFloat(L"PitchOffset",next.pitchOffset);
    next.pivotHeight=ReadFloat(L"PivotHeight",next.pivotHeight);
    next.airHeight=ReadFloat(L"AirHeight",next.airHeight);
    next.lead=GetPrivateProfileIntW(L"AutoTurret",L"Lead",1,iniPath)!=0;
    next.trackRange=Clamp(ReadFloat(L"TrackRange",next.trackRange),0.0f,1.0f);
    next.feedForward=GetPrivateProfileIntW(L"AutoTurret",L"FeedForward",1,iniPath)!=0;
    next.slewWeight=Clamp(ReadFloat(L"SlewWeight",next.slewWeight),0.0f,5000.0f);
    next.dragDeadzone=Clamp(ReadFloat(L"DragDeadzone",next.dragDeadzone),0.0f,1.0f);
    next.dragDropMs=GetPrivateProfileIntW(L"AutoTurret",L"DragDropMs",next.dragDropMs,iniPath);
    next.fuse=GetPrivateProfileIntW(L"AutoTurret",L"FuseToTarget",1,iniPath)!=0;
    next.fuseBias=ReadFloat(L"FuseBiasFrames",next.fuseBias);
    next.fuseMin=GetPrivateProfileIntW(L"AutoTurret",L"FuseMinFrames",next.fuseMin,iniPath);
    next.proximity=ReadFloat(L"ProximityRadius",next.proximity);
    next.contact=GetPrivateProfileIntW(L"AutoTurret",L"ContactFuse",1,iniPath)!=0;
    next.burstVisual=Clamp(ReadFloat(L"BurstVisualScale",next.burstVisual),0.2f,10.0f);
    next.gunnerAi=GetPrivateProfileIntW(L"AutoTurret",L"GunnerAI",1,iniPath)!=0;
    next.gunnerAssist=GetPrivateProfileIntW(L"AutoTurret",L"GunnerAssist",1,iniPath)!=0;
    next.gunnerRange=Clamp(ReadFloat(L"GunnerRange",next.gunnerRange),10.0f,3000.0f);
    next.gunnerCone=Clamp(ReadFloat(L"GunnerCone",next.gunnerCone),0.001f,0.5f);
    next.gunnerMinDistance=Clamp(ReadFloat(L"GunnerMinDistance",next.gunnerMinDistance),0.0f,500.0f);
    next.gunnerYawSign=ReadFloat(L"GunnerYawSign",next.gunnerYawSign)>=0.0f ? 1.0f : -1.0f;
    next.gunnerPitchSign=ReadFloat(L"GunnerPitchSign",next.gunnerPitchSign)>=0.0f ? 1.0f : -1.0f;
    next.autoAim=GetPrivateProfileIntW(L"AutoTurret",L"AutoAim",0,iniPath)!=0 ? 1 : 0;
    next.autoAimKey=ReadInt(L"AutoAimKey",next.autoAimKey,0,0xFE);
    next.autoAimButton=ReadInt(L"AutoAimButton",next.autoAimButton,0,0xFFFF);
    next.lockKey=ReadInt(L"LockKey",next.lockKey,0,0xFE);
    next.lockButton=ReadInt(L"LockButton",next.lockButton,0,0xFFFF);
    next.lockCone=Clamp(ReadFloat(L"LockCone",next.lockCone),1.0f,90.0f);
    next.lockRange=Clamp(ReadFloat(L"LockRange",next.lockRange),0.0f,5000.0f);
    next.lockClearMs=static_cast<DWORD>(ReadInt(L"LockClearMs",static_cast<int>(next.lockClearMs),200,5000));
    cfg=next;
    lockWanted=cfg.lockKey!=0;   // the ini's LockKey: 0 none, else the stock spot's key (ApplyStockKeys)
    iniAutoAimKey=cfg.autoAimKey;
    Log("CONFIG enabled=%d debug=%d gain=%.2f yaw=%.0f%+.3f pitch=%.0f%+.3f pivot=%.1f air=%.1f lead=%d track=%.2f ff=%d slew=%.0f drag=%.2f/%lums fuse=%d%+.1f min=%d proximity=%.1f contact=%d",
        cfg.enabled,cfg.debug,cfg.gain,cfg.yawSign,cfg.yawOffset,cfg.pitchSign,cfg.pitchOffset,cfg.pivotHeight,
        cfg.airHeight,cfg.lead,cfg.trackRange,cfg.feedForward,cfg.slewWeight,cfg.dragDeadzone,cfg.dragDropMs,cfg.fuse,cfg.fuseBias,cfg.fuseMin,cfg.proximity,cfg.contact);
    Log("CONFIG gunners ai=%d assist=%d range=%.0f cone=%.3f min=%.0f sign=(%+.0f,%+.0f)",
        cfg.gunnerAi,cfg.gunnerAssist,cfg.gunnerRange,cfg.gunnerCone,cfg.gunnerMinDistance,cfg.gunnerYawSign,cfg.gunnerPitchSign);
    Log("CONFIG player auto-aim=%d key=0x%X button=0x%X, lock key=0x%X button=0x%X cone=%.0fdeg range=%.0fm clear=%lums",
        cfg.autoAim,cfg.autoAimKey,cfg.autoAimButton,cfg.lockKey,cfg.lockButton,cfg.lockCone,cfg.lockRange,cfg.lockClearMs);
}

// The keys in the game's key store (common/edf/keybind.h, EDF6VehicleCrew's key config pages): this plugin's slot (the
// auto-aim toggle) seeded once from the ini (its marker), then read from the store; the lock key is the stock 「标记」's
// (Spot), as EDF6VehicleCrew's Q mark (LockKey 0: none, as ever). Only while EDF6VehicleCrew says its 「插件」 pages are
// offered (kb::kPagesExport): alone, or without the pages, nothing could set the slot, so the ini's keys stay the keys.
// Nothing changed while the store is not built yet.
namespace {
namespace kb=edf::keybind;
bool storeSeedLogged=false;
kb::PagesOfferedFn pagesOffered=nullptr;
ULONGLONG pagesTried=0;
int pagesLogged=-1;   // the state last logged: 0 the ini's keys, 1 the store's
bool PagesOffered() noexcept {
    const bool on=edf::aimlink::Resolve(edf::aimlink::kCrewDll,kb::kPagesExport,pagesOffered,pagesTried) && pagesOffered();
    if(pagesLogged!=(on ? 1 : 0)) {
        Log(on ? "KEYCONFIG EDF6VehicleCrew offers the 「插件」 pages: AutoAimKey and the lock key from the game's key config"
               : "KEYCONFIG no 「插件」 pages of EDF6VehicleCrew (not loaded yet, not installed, or its pages not offered): "
                 "AutoAimKey and LockKey from the ini");
        pagesLogged=on ? 1 : 0;
    }
    return on;
}
unsigned char* KeyStore() noexcept {
    __try {
        if(!image)return nullptr;
        unsigned char* options=At<unsigned char*>(image,kb::kOptions);
        if(!options || !Readable(options+kb::kStore,kb::kStoreSize,true))return nullptr;
        unsigned char* store=options+kb::kStore;
        return At<std::int32_t>(store,kb::kReady)==1 ? store : nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER){return nullptr;}
}
// This plugin's one slot is AutoAimKey (keybind.h kSlots): seeded with the ini's value as LoadConfig read and checked it.
static_assert(kb::SlotsOf(kb::Owner::turret)==1 && kb::SlotOf(0x57) && kb::SlotOf(0x57)->owner==kb::Owner::turret,
              "EDF6AutoTurret's slots: AutoAimKey alone");
int IniKey(const kb::Slot&) noexcept { return iniAutoAimKey; }
void ApplyStockKeys() noexcept {
    if(!PagesOffered())return;
    unsigned char* store=KeyStore();
    if(!store)return;
    __try {
        if(!kb::Seeded(store,kb::Owner::turret)) {
            const int from=kb::SeededEnd(store,kb::Owner::turret);
            const int written=kb::Seed(store,kb::Owner::turret,&IniKey);
            if(from>kb::kFirstAction)
                Log("KEYCONFIG %d key(s) added since the store was seeded (slots 0x%X..) seeded from the ini; the others kept",
                    written,from);
            else Log("KEYCONFIG AutoAimKey seeded from the ini into the game's key store%s; from now on it is set in the game's "
                     "key config (EDF6VehicleCrew's 「插件」 page), the ini's value is no longer read",storeSeedLogged ? " again" : "");
            storeSeedLogged=true;
        }
        int autoAimKey=cfg.autoAimKey,lockKey=cfg.lockKey;
        for(const kb::Slot& s:kb::kSlots)
            if(s.owner==kb::Owner::turret)autoAimKey=kb::SlotVk(store,s.action);
        lockKey=lockWanted ? kb::SlotVk(store,kb::kSpotAction) : 0;
        if(autoAimKey!=cfg.autoAimKey || lockKey!=cfg.lockKey) {
            Log("CONFIG keys from the game's key config: auto-aim 0x%X (was 0x%X), lock 0x%X (the stock spot; was 0x%X)",autoAimKey,
                cfg.autoAimKey,lockKey,cfg.lockKey);
            cfg.autoAimKey=autoAimKey;cfg.lockKey=lockKey;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
}  // namespace

// Edits to the ini apply within a second; no game restart needed. The keys are the game's key store's.
void ReloadConfigIfChanged() noexcept {
    if(ini.Changed())LoadConfig();
    ApplyStockKeys();
}

// The rocket launcher (Vehicle402_Rocket, the Naegling's class: EDF6VehicleCrew's Katyusha is one): its input slot
// is the flak's line for line up to the turn it writes (+0x2AA0; 0x5FD958 stores it whole, the flak's per axis), so
// the same hook aims its marked guns. Its stock missiles carry no mark: left alone. 1 when hooked.
constexpr unsigned kRocketVtable=0x17D8B50,kRocketInput=0x5FD8E0;
int HookRocket() noexcept {
    __try {
        const unsigned char input[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x0F,0xB6,0xDA};
        const unsigned char turn[]={0x0F,0x11,0x87,0xA0,0x2A,0x00,0x00};     // movups [rdi+2AA0],xmm0
        const unsigned char apply[]={0x48,0x8D,0x93,0xA0,0x2A,0x00,0x00};    // lea rdx,[rbx+2AA0] (slot 4)
        if(!edf::Matches(image,kRocketInput,input,sizeof(input)) || !edf::Matches(image,0x5FD958,turn,sizeof(turn))
           || !edf::Matches(image,0x5FDB5B,apply,sizeof(apply))) {
            Log("HOOK rocket launcher: unexpected layout, its guns stay unaimed");
            return 0;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
    auto slot=reinterpret_cast<void**>(image+kRocketVtable)+edf::kSlotInput;
    void* const current=*slot;
    if(!edf::ChainVtableSlot(slot,reinterpret_cast<void*>(&HookInput<1>),reinterpret_cast<void**>(&nextInput[1]))) {
        Log("HOOK rocket launcher input: slot changed under us");
        return 0;
    }
    if(current!=image+kRocketInput)Log("HOOK rocket launcher input: chaining onto %p (another plugin)",current);
    Log("HOOK rocket launcher input slot=1");
    return 1;
}

// The flak: its input slot, then the round hooks the fuses need. Returns the number of slots patched.
int HookFlak() noexcept {
    if(!CheckProfile()){Log("HOOK flak: unexpected layout or conflicting patch, flak off");return 0;}
    auto slot=reinterpret_cast<void**>(image+kFlakVtable)+edf::kSlotInput;
    void* const current=*slot;
    if(!edf::ChainVtableSlot(slot,reinterpret_cast<void*>(&HookInput<0>),reinterpret_cast<void**>(&nextInput[0]))) {
        Log("HOOK flak input: slot changed under us, flak off");
        return 0;
    }
    if(current!=image+kFlakInput)Log("HOOK flak input: chaining onto %p (another plugin)",current);
    Log("HOOK flak input slot=1");
    return 1+HookGrenade()+HookRocket();
}
// Two source files patching one code byte (edf/code_owner.h): the second's patch is refused or undoes the first's.
void LogClaimConflict(const edf::ClaimConflict& c) noexcept {
    const auto at=reinterpret_cast<const unsigned char*>(c.at);
    if(image && at>=image && at<image+0x4000000)
        Log("PATCH conflict: %s and %s both patch EDF.dll+0x%llX (%zu bytes): only one may own a site",c.first,c.second,
            static_cast<unsigned long long>(at-image),c.size);
    else Log("PATCH conflict: %s and %s both patch %p (%zu bytes): only one may own a site",c.first,c.second,
             static_cast<const void*>(at),c.size);
}
}  // namespace autoturret

// A background host's keyboard and foreground window for this plugin (common/edf/input_source.h); null: user32's.
extern "C" __declspec(dllexport) void __cdecl EDF6AutoTurret_SetInputSourceV1(edf::AsyncKeyFn key,edf::ForegroundFn window) {
    edf::SetInputSource(key,window);
    autoturret::Log("INPUT keyboard and foreground window %s",key || window ? "handed over by the host (a background run)" : "user32's again");
}

extern "C" __declspec(dllexport) bool EDFMLAPI EML6_Load(PluginInfo* info) {
    using namespace autoturret;
    if(!info)return false;
    GetModuleFileNameW(module,iniPath,MAX_PATH);
    auto dot=wcsrchr(iniPath,L'.');if(!dot)return false;
    wcscpy_s(dot,MAX_PATH-(dot-iniPath),L".ini");
    wchar_t logPath[MAX_PATH];
    wcscpy_s(logPath,iniPath);
    dot=wcsrchr(logPath,L'.');wcscpy_s(dot,MAX_PATH-(dot-logPath),L".log");
    edf::logfile::Start(logPath);
    info->infoVersion=PluginInfo::MaxInfoVer;info->name="EDF6 Auto Turret";info->version=PLUG_VER(EDF6AT_VERSION_MAJOR,EDF6AT_VERSION_MINOR,EDF6AT_VERSION_PATCH,0);
    char file[96];
    edf::DescribeModuleFile(module,file,sizeof(file));
    Log("EDF6AutoTurret %s loading (build %s, %s)",EDF6AT_VERSION,EDF6_BUILD_ID,file);
    ini.Start(iniPath);
    LoadConfig();
    unsigned char* const edfImage=edf::IdentifyImage(GetModuleHandleW(L"EDF.dll"));
    if(!edfImage){Log("REFUSED: unsupported EDF.dll (the weapon data still works stock: the guns fire unaimed, unfused)");return false;}
    if(!gameframe::CounterAsExpected(edfImage) || !gameframe::RunTimeAsExpected(edfImage)) {
        Log("REFUSED: the scene step / scene time code (0x1198FD0 / 0x1193551 / 0x1198E07) is not the stock one: no game frame to count by");
        return false;
    }
    // Only now: every export answers false (does nothing) while image is null, a refused load included.
    image=edfImage;
    edf::SetClaimConflictSink(&LogClaimConflict);   // before the first patch
    // The flak and the tank gunners stand alone: either one's code being patched by someone else
    // leaves only that one stock. The DLL stays loaded while any slot points into it.
    const int flak=HookFlak();
    const int gunners=HookGunners();
    Log("LOADED patches flak=%d gunners=%d",flak,gunners);
    if(const unsigned n=edf::ProtectRestoreFailures())Log("PATCH %u code writes left their pages writable (the protection restore failed)",n);
    const edf::ClaimStats claims=edf::GetClaimStats();
    Log("PATCH owners: %u claims at load, %u conflicts, %u not registered (no room), %u let go (put back)",claims.claims,
        claims.conflicts,claims.dropped,claims.released);
    return flak+gunners>0;
}

// EDF6VehicleCrew's turret camera asks whether this plugin turned `vehicle`'s seat `seat` this game frame (aimlink.h
// Steers): it then leaves the turret to it for the frame. The aim step it asks from runs after this frame's input slot.
extern "C" __declspec(dllexport) bool __cdecl EDF6AutoTurret_SteersV2(const void* vehicle,unsigned seat) {
    using namespace autoturret;
    if(!vehicle || !image)return false;
    __try {
        SeeFrame();
        const auto ctrl=At<const void*>(vehicle,kSelfCtrl);
        for(const Track& t:tracks)
            if(t.vehicle==vehicle && t.seat==seat && t.ctrl==ctrl)return t.steered!=0 && t.steered==Frame();
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    return false;
}

// EDF6VehicleCrew's gun stabilizer asks whether this plugin steers its guns from the held axes (aimlink.h V3): an older
// one would count the hull's turn twice, and gets no stabilizer on the seats it steers.
extern "C" __declspec(dllexport) bool __cdecl EDF6AutoTurret_StabilizerAwareV3() { return autoturret::image!=nullptr; }

// A crash anywhere in the game: EDF6VehicleCrew's crash dump calls this after its dump (common/log.h kCrashFlush), so
// the lines still buffered here reach EDF6AutoTurret.log. Never waits (the crashed thread may own a log lock), neither
// rotates nor formats, and opens the log only if it was not open yet (common/log.h CrashFlush).
extern "C" __declspec(dllexport) void __cdecl EDF6AutoTurret_CrashFlushLogV1() { edf::logfile::CrashFlush(); }

BOOL WINAPI DllMain(HINSTANCE instance,DWORD reason,LPVOID) {
    if(reason==DLL_PROCESS_ATTACH){autoturret::module=instance;DisableThreadLibraryCalls(instance);}
    else if(reason==DLL_PROCESS_DETACH)edf::logfile::Flush();   // process exit: the last lines still buffered (log.h)
    return TRUE;
}
