// The stock vehicles' HUD (the user, 2026-10-06: "give every stock vehicle our display, a HUD of its own, and the impact
// points too"; ini StockVehicleHud): while the player drives or mans a stock vehicle (any class crew.cpp hooks: the tanks,
// the Grape and the trucks, the Depth Crawler, the Begaruta / Nix mechs, the bikes, the flak, the Naegling and the
// howitzer, the Maser...; not the plugin's aircraft and carrier, which have their own), what its seat holds and does,
// gathered here once a frame on the game thread and drawn by hud.cpp StockVehicleHud (docs/re/hud-re.md §7):
//  - the vehicle: its kind, its nose and the way its first weapon points (the hull / turret indicator against the
//    camera's look: CameraRay), its level speed (its own position's change over the game clock), its HP, whether the
//    seat's gun stabilizer holds it (stab.cpp StabState);
//  - the seat's weapons (holders seat+0xC8, at most kStockArms): label by the round's class (rounds.cpp), rounds left of
//    the magazine (+0xBE8 / AmmoCount +0x248), the reload as the stock gauge reads it (weapon status 0x692100: once
//    empty, 1 - left / ReloadTime: +0xE68 / +0x20C, or +0xE7C / +0x22C where that one is set);
//  - each firing weapon's actual muzzles: up to four independent RoundLands paths, never a mean muzzle. Hit means a
//    predicted terrain/building intersection; no hit retains the finite path endpoint and is drawn differently.
//  - weapon_mount.h matches the holder's vehicle-bone ancestry to native seat-axis mappings. Only a proven
//    independently yaw/pitch movable mount gets optional target lead guides and a range ladder. The target never
//    overwrites physical at/hit/flight; fixed/body and pitch-only artillery retain real bore and ground prediction.
//  - PayloadSightWeapons is the active trigger's co-fired group. Each weapon keeps its path, with one optic owner.
//  - the selected store, where something lets the player pick one (SetStockSelectedStore; feat/ov-payload);
//  - the fuel tank (v_fuel01, which every seat of a heli or a bike lists): no weapon, so not among the arms; its FuelTank
//    is read instead (stockgauge.cpp FuelGauge: the share left and the time at its burn);
//  - the threats: missiles homing on it, jets locking it (the jets' threat ring's sources).
// A stock heli gets only the stores here (its sight is helisight.cpp's, its instruments HeliHud's). With the HUD on, the
// player's seat's stock aim lines are hidden (crew.cpp AimLines, PlayerStockOwnSight): its impact points replace them.
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "plugin_body.h"
#include "heli.h"
#include "highcam.h"
#include "hud.h"
#include "jet.h"
#include "launchers.h"
#include "missile.h"
#include "sightzoom_api.h"
#include "stab_api.h"
#include "subcarrier.h"
#include "turretcam_api.h"
#include "vhud.h"
#include "ammo_ballistics.h"
#include "payload.h"
#include "proteus.h"
#include "npcai.h"
#include "support_call.h"
#include "transport.h"
#include "layout.h"
#include "memory.h"
#include "origin_shift.h"
#include "lockon.h"
#include "stores.h"
#include "vecmath.h"
#include "edf/weapon.h"
#include "weapon_mount.h"
#include "hud_cue.h"
#include "drivegear.h"
#include "vehicle_shield.h"
#include <cmath>
#include <cstring>

namespace crew {
namespace {
constexpr ULONGLONG kFreshMs=200;        // a readout not refreshed this long (game ms) is gone: the player got out
constexpr std::uint64_t kMostMuzzles=64;
constexpr float kReach=3000.0f;          // m: the farthest an impact point is looked for (the near camera's far clip)
constexpr float kThreatRadius=30.0f;     // m: a missile's lock point this near the vehicle is homing on it (playerjet.cpp's)
constexpr float kSolveClose=3.0f;        // m: a fire-control solution passing the target this near meets it (roundaim::Solve)
constexpr float kPickCone=0.087f;        // rad (5 deg) off the screen's centre an enemy is ranged on
constexpr float kKeepCone=0.26f;         // rad (15 deg): the ranged one is kept this far off (the lead and the drop move the
                                         // view off it while the pipper is put on its lead mark)
constexpr float kTargetTau=0.3f,kTargetMost=300.0f;   // s, m/s: its velocity smoothed; a jump faster is a respawn
constexpr std::size_t kWeaponLockRange=0x6D0;
// The weapon status the stock gauge reads (0x692100): rounds, magazine, the reload's counters and their full times.
constexpr std::size_t kAmmoMax=0x248,kReloadFrames=0x20C,kReloadLeft=0xE68,kChargeTime=0x22C,kChargeLeft=0xE7C;
constexpr std::size_t kCooldown=0xE0C,kAmmoSource=0xF18;
// What the sight is chosen by (reticle.h Classify), as the weapon loader 0x68A920 stores the SGO: FireInterval (int frames,
// 0x68CE36), SecondaryFire_Type (int, 0x68D0A4: 1 the game's own scope, docs/re/zoom-re.md §1), AmmoExplosion (float, 0x68D82F).
constexpr std::size_t kFireInterval=0x36C,kScopeType=0x690,kBlast=0x8B0;

StockHudReadout latest{};
ULONGLONG latestMs=0;
// The player's vehicle's last place (its speed), and the selection published for it.
struct Track { ObjRef ref; float pos[3]; ULONGLONG ms; float speed; } track{};
struct Selection { const void* vehicle; unsigned seat; int store; ULONGLONG frame; } selection{nullptr,0,-1,0};
// The enemy the guns are ranged on (see the top), and its velocity.
struct Target { ObjRef ref; float at[3],vel[3]; ULONGLONG ms; bool ok; } target{};
// The streaming world moved the local origin (`latest` is gathered anew by every input step).
OriginShiftHook originShift([](const float* off) noexcept {
    if(track.ms)AddOffset(track.pos,off);
    if(target.ok)AddOffset(target.at,off);
});

bool StockVehicle(const void* v) noexcept {
    return BodyOf(v)==PluginBody::none && !IsPlayerJet(v) && !IsSub(v);
}

// The seat the player sits in (its index), or -1.
int PlayerSeatOf(unsigned char* v) noexcept {
    const unsigned count=SeatCount(v);
    for(unsigned i=0;i<count;++i)if(SeatRider(SeatAt(v,i))==Rider::player &&
        At<const void*>(SeatAt(v,i),kSeatRider)==PlayerHuman())return static_cast<int>(i);
    return -1;
}

// The round loaded between shots (the user, 2026-10-12: 「载具加个装填时间显示」): after a shot the weapon waits +0xE0C
// frames, set to FireInterval (+0x36C; docs/re/sound-re.md §9.2), before the next. Shown for a gun laid shot by shot (an
// interval of kShownCycleFrames or more: the tank guns, the howitzers, the long cannons), not a machine gun's 3-5 frames;
// a wait longer than the interval is no loading (the Proteus' taken-over launcher holds 1e9: proteus.h).
constexpr std::int32_t kShownCycleFrames=30;
void Cycle(const unsigned char* w,StockArm& a) noexcept {
    a.cycle=1.0f;a.cycleSec=-1.0f;
    const float cool=At<float>(w,kCooldown);
    const std::int32_t interval=At<std::int32_t>(w,kFireInterval);
    if(a.ammo<=0 || interval<kShownCycleFrames || !(cool>0.0f) || cool>static_cast<float>(interval))return;
    a.cycle=vec::Clamp(1.0f-cool/static_cast<float>(interval),0.0f,1.0f);
    a.cycleSec=cool/60.0f;
}

// The reload as 0x692100 shows it: while empty (and not cooling down, nor fed from elsewhere), the share done.
void Reload(const unsigned char* w,StockArm& a) noexcept {
    a.reload=1.0f;a.reloadSec=-1.0f;
    a.canReload=At<std::int32_t>(w,kReloadFrames)>=0;
    Cycle(w,a);
    if(a.ammo>0 || At<float>(w,kCooldown)>=1.1920929e-7f || At<const void*>(w,kAmmoSource))return;
    const float charge=At<float>(w,kChargeTime);
    if(charge>0.0f) {
        a.reload=vec::Clamp(1.0f-At<float>(w,kChargeLeft)/charge,0.0f,1.0f);
        return;
    }
    const std::int32_t full=At<std::int32_t>(w,kReloadFrames),left=At<std::int32_t>(w,kReloadLeft);
    if(full<=0)return;
    a.reload=vec::Clamp(1.0f-static_cast<float>(left)/static_cast<float>(full),0.0f,1.0f);
    a.reloadSec=left>0 ? static_cast<float>(left)/60.0f : 0.0f;
}

// How far left of vehicle `v`'s middle the weapon in `holder` (of `seat`) is, m, in the hull's frame (the strip's order,
// hud_cue.h SideOrder / HullSide); 0 unknown. Its first muzzle, and the pivot the seat's yaw axis turns it about
// (weapon_mount.h YawPivot: the root-most yaw-turned bone of its mount bone's ancestry; none for a hull-fixed weapon).
// Neither the camera's view (2026-10-21: "鼠标中键移动视角的时候，底下的挂载会变化，应该挂载顺序不动才对") nor the bore alone:
// in the turret camera the mouse turns the turret, and across the bore a turret whose yaw axis is off the hull's origin
// carried its weapons' sides round with it (2026-11-21: 「载具的挂载不要跟随视角变位置」). A mount whose ancestry cannot be
// read is unknown (0), never guessed hull-fixed.
float SideOf(const unsigned char* v,const unsigned char* seat,const unsigned char* holder) noexcept {
    __try {
        if(!Readable(v+kMatrix,48) || !Readable(holder,kHolderWeapon+8))return 0.0f;
        const unsigned char* const w=At<const unsigned char*>(holder,kHolderWeapon);
        if(!Readable(w,edf::kMuzzleCount+8))return 0.0f;
        const auto muzzles=At<const unsigned char*>(w,edf::kMuzzles);
        const auto count=At<std::uint64_t>(w,edf::kMuzzleCount);
        if(!count || count>kMostMuzzles || !Readable(muzzles,edf::kMuzzleStride))return 0.0f;
        float pos[3],dir[3],pivot[3];
        if(!edf::MuzzleFrame(w,muzzles,pos,dir))return 0.0f;
        const int turned=weaponmount::YawPivot(v,seat,holder,pivot);
        if(turned<0)return 0.0f;
        const float* m=reinterpret_cast<const float*>(v+kMatrix);
        return hudcue::HullSide(pos,dir,turned ? pivot : nullptr,reinterpret_cast<const float*>(v+kPosition),m,m+4);
    } __except(EXCEPTION_EXECUTE_HANDLER){return 0.0f;}
}

// The seat of `v` and its holder that hold weapon `w` (a Proteus seat's borrowed mounts are another seat's): false if none.
bool HolderOf(unsigned char* v,const unsigned char* w,const unsigned char** seat,const unsigned char** holder) noexcept {
    const unsigned seats=SeatCount(v);
    for(unsigned s=0;s<seats;++s) {
        const unsigned char* const at=SeatAt(v,s);
        const auto holders=At<unsigned char* const*>(at,kSeatWeapons);
        const auto n=At<std::uint64_t>(at,kSeatWeaponCount);
        if(n>16 || !Readable(holders,n*8))continue;
        for(std::uint64_t i=0;i<n;++i)
            if(Readable(holders[i],kHolderWeapon+8) && At<const unsigned char*>(holders[i],kHolderWeapon)==w){*seat=at;*holder=holders[i];return true;}
    }
    return false;
}

// The enemy under the view (see the top): each enemy's lock point off the camera's ray (`eye`, `look`), the nearest
// within kPickCone, or the one already ranged while within kKeepCone; its velocity off its lock point's moves.
struct TargetPick { float eye[3],look[3],best; const void* found; float at[3]; bool keep; float keepAt[3]; };
void PickVisit(void* ctx,const void* object,const float* aim) noexcept {
    auto& p=*static_cast<TargetPick*>(ctx);
    const float d[3]={aim[0]-p.eye[0],aim[1]-p.eye[1],aim[2]-p.eye[2]};
    const float l=vec::Len(d);
    if(!(l>1.0f) || l>kReach)return;
    const float off=std::acos(vec::Clamp(vec::Dot(d,p.look)/l,-1.0f,1.0f));
    if(target.ref.Is(object) && off<=kKeepCone){p.keep=true;std::memcpy(p.keepAt,aim,12);}
    if(off>=p.best)return;   // p.best starts at the acquisition cone
    p.best=off;p.found=object;std::memcpy(p.at,aim,12);
}
// `cone`: how far off the line of sight a new target is acquired (firecontrol.h Kit::pickCone: a radar's is wider).
void RangeTarget(const unsigned char* v,const StockHudReadout& r,const float* eye,ULONGLONG ms,float cone) noexcept {
    TargetPick p{};
    p.best=cone>kPickCone ? cone : kPickCone;
    if(!r.lookOk || r.heli){target=Target{};return;}
    std::memcpy(p.eye,eye,12);std::memcpy(p.look,r.look,12);
    VisitEnemies(v,&PickVisit,&p);
    const void* obj=p.keep ? target.ref.obj : p.found;
    const float* at=p.keep ? p.keepAt : p.at;
    if(!obj){target=Target{};return;}
    if(!p.keep){target=Target{ObjRef::Of(obj),{at[0],at[1],at[2]},{0.0f,0.0f,0.0f},ms,true};return;}
    const float dt=static_cast<float>(ms-target.ms)*0.001f;
    if(dt>0.0f) {
        float vel[3];
        for(int i=0;i<3;++i)vel[i]=(at[i]-target.at[i])/dt;
        if(!(vec::Len(vel)<=kTargetMost))std::memset(target.vel,0,12);
        else for(int i=0;i<3;++i)target.vel[i]+=(vel[i]-target.vel[i])*(1.0f-std::exp(-dt/kTargetTau));
        target.ms=ms;
    }
    std::memcpy(target.at,at,12);
}

// An arc gun's sight (see the top) from its muzzle `pos` along `dir`, its map hit worked out (a.hit, a.at, a.flight).
void GunMarkOf(const unsigned char* w,const RoundModel& m,const float* pos,const float* dir,StockArm& a) noexcept {
    roundaim::Round round{};
    float shooter[3];
    if(a.physicalOnly || EnergyWeapon(m.style) || m.lobbed || !ArcRoundOf(w,m,&round,shooter))return;
    a.ladder=gunsight::Of(round,pos,dir,shooter);
    // The fire control's solution (firecontrol.h; the review of 2026-10-25: the old guide was where the target would be when
    // a round fired along the bore now passed it, not where to aim): the way to fire so the round meets the ranged target,
    // its lead and its drop together (roundaim::Solve), shown as the point that far along that way. A still target's too:
    // the gun's superelevation. A telescope computes none.
    if(!target.ok || !fcs::KitOf(a.fcs).lead)return;
    float aim[3];
    roundaim::Pass pass{};
    const bool solved=roundaim::Solve(round,pos,shooter,target.at,target.vel,kSolveClose,aim,&pass);
    if(!pass.ok)return;
    // A target behind the map (a ridge, a building): the solved round meets the map before it, so there is no solution.
    float land[3],landSec=0.0f;
    if(RoundLands(w,m,pos,aim,vec::Dist(pos,target.at)+kSolveClose,land,&landSec) && landSec*60.0f<pass.frames-1.0f)return;
    a.ranged=true;
    a.inReach=solved && pass.frames<static_cast<float>(round.alive)-1.0f;
    // A target guide is not where this shot hits terrain. Keep RoundLands' physical endpoint/hit/time intact.
    a.targetRange=vec::Dist(pos,target.at);
    for(int i=0;i<3;++i)a.lead[i]=pos[i]+aim[i]*a.targetRange;
    a.leadFlight=pass.frames/60.0f;
    a.targetSpeed=vec::Len(target.vel);
}

// The sight weapon `w` (its round `m`) gets: reticle.h Classify on the weapon's own numbers; `antiAir` the vehicle's role.
void SightOf(const unsigned char* w,const RoundModel& m,bool antiAir,StockArm& a) noexcept {
    reticle::Traits t{};
    t.homing=m.kind==RoundKind::homing;t.rocket=m.kind==RoundKind::rocket;t.lobbed=m.lobbed;t.energy=EnergyWeapon(m.style);
    const char* label=m.label ? m.label : "";
    t.sprayer=!std::strcmp(label,"FLAME") || !std::strcmp(label,"ACID") || !std::strcmp(label,"NAPALM");
    t.shellClass=!std::strcmp(label,"CANNON");
    t.scoped=At<std::int32_t>(w,kScopeType)==1;
    t.antiAir=antiAir;
    t.interval=At<std::int32_t>(w,kFireInterval);
    t.speed=std::isfinite(m.speed) ? m.speed*60.0f : 0.0f;
    const float blast=At<float>(w,kBlast);
    t.blast=std::isfinite(blast) ? blast : 0.0f;
    a.reticle=m.kind==RoundKind::none ? reticle::Style::none : reticle::Classify(t);
    a.shell=reticle::ShellOf(t);
    // A catalogued round the numbers misname (a HEAT round bursts but is no HE): its store says what it is.
    if(const StoreSpec* spec=a.shell!=reticle::Shell::none ? StoreOf(w) : nullptr) {
        if(spec->shell==StoreShell::heat)a.shell=reticle::Shell::heat;
        else if(spec->shell==StoreShell::canister)a.shell=reticle::Shell::canister;
    }
    a.roundSpeed=t.speed;
    std::size_t length=0;
    const wchar_t* file=WeaponFile(w,&length);
    a.fcs=fcs::Of(file,length,antiAir);
}

// One weapon's line and its impact point (see the top). `aim`: work the point out (not for a heli's).
void Arm(const unsigned char* w,bool aim,StockArm& a,bool rangeTarget=true,bool antiAir=false) noexcept {
    const auto name=At<const wchar_t*>(w,0x1B0);
    if(name)for(std::size_t i=0;i+1<_countof(a.name) && Readable(name+i,sizeof(wchar_t)) && name[i];++i)a.name[i]=name[i];
    RoundModel m{};
    if(!ReadRound(w,&m))m.label="WPN";
    strncpy_s(a.label,m.label ? m.label : "WPN",_TRUNCATE);
    a.ammo=At<std::int32_t>(w,kWeaponAmmo);
    a.ammoMax=WeaponStatusOk() ? At<std::int32_t>(w,kAmmoMax) : -1;
    if(WeaponStatusOk())Reload(w,a);
    else{a.reload=1.0f;a.reloadSec=-1.0f;a.canReload=true;}
    a.kind=m.kind;a.style=m.style;a.lobbed=m.lobbed;
    SightOf(w,m,antiAir,a);
    a.lofted=edf::Lofted(At<std::int32_t>(w,edf::kWeaponMark));
    if(a.lofted)strncpy_s(a.label,"ROCKETS",_TRUNCATE);
    if(!aim || a.lofted || m.kind==RoundKind::none)return;
    const auto muzzles=At<const unsigned char*>(w,edf::kMuzzles);
    const auto muzzleCount=At<std::uint64_t>(w,edf::kMuzzleCount);
    if(!muzzleCount || muzzleCount>kMostMuzzles || !Readable(muzzles,muzzleCount*edf::kMuzzleStride))return;
    float pos[3],dir[3];
    if(!edf::MuzzleFrame(w,muzzles,pos,dir) || !vec::Normalize(dir))return;
    std::memcpy(a.bore,dir,12);
    a.aimed=true;
    if(m.kind==RoundKind::homing) {
        const float range=At<float>(w,kWeaponLockRange);
        a.range=std::isfinite(range) && range>0.0f ? range : 0.0f;
        a.lock=WeaponLock(w,a.at,&a.lockProgress);
        if(a.lock)a.range=vec::Dist(pos,a.at);
        return;
    }
    float gravity[3];
    if(!edf::WorldGravity(image,gravity)){a.aimed=false;return;}
    for(std::uint64_t i=0;i<muzzleCount && a.paths<roundaim::kSightPaths;++i) {
        float p[3],d[3];
        if(!edf::MuzzleFrame(w,muzzles+i*edf::kMuzzleStride,p,d) || !vec::Normalize(d))continue;
        auto& path=a.path[a.paths++];
        path.hit=RoundLands(w,m,p,d,kReach,path.at,&path.seconds);path.range=vec::Dist(p,path.at);
    }
    if(!a.paths){a.aimed=false;return;}
    a.hit=a.path[0].hit;std::memcpy(a.at,a.path[0].at,12);a.flight=a.path[0].seconds;a.range=a.path[0].range;
    if(m.kind==RoundKind::arc && rangeTarget)GunMarkOf(w,m,pos,dir,a);
}

void Kind(const unsigned char* v,StockHudReadout& r) noexcept {
    const char* name=VehicleClassName(v);
    std::size_t n=0;
    for(;name && name[n] && n+1<sizeof(r.kind);++n) {
        const char c=name[n];
        r.kind[n]=c=='_' ? ' ' : (c>='a' && c<='z') ? static_cast<char>(c-'a'+'A') : c;
    }
    r.kind[n]='\0';
}

void Speed(unsigned char* v,StockHudReadout& r,ULONGLONG ms) noexcept {
    const float* p=reinterpret_cast<const float*>(v+kPosition);
    if(!track.ref.Is(v) || !track.ms || ms-track.ms>500){track=Track{ObjRef::Of(v),{p[0],p[1],p[2]},ms,0.0f};}
    else if(ms>track.ms) {
        const float dt=static_cast<float>(ms-track.ms)*0.001f,now=vec::Flat(p,track.pos)/dt;
        track.speed+=(now-track.speed)*vec::Clamp(dt/0.25f,0.0f,1.0f);   // 0.25 s smoothing: the frame's jitter out
        std::memcpy(track.pos,p,12);track.ms=ms;
    }
    r.speed=track.speed;
}

void Threats(const unsigned char* v,StockHudReadout& r) noexcept {
    int n=MissilesHomingAt(r.pos,kThreatRadius,r.threatAt,kStockThreats);
    if(n>kStockThreats)n=kStockThreats;
    for(int i=0;i<n;++i)r.threatKind[i]=2;
    const int locks=jet::LockersOf(v,r.threatAt+n,kStockThreats-n);
    for(int i=n;i<n+locks;++i)r.threatKind[i]=1;
    r.threats=n+locks;
}

void DebugLog(const StockHudReadout& r) noexcept {
    static ULONGLONG at=0;
    const ULONGLONG now=GetTickCount64();
    if(!Cfg().debug || now-at<2000)return;
    at=now;
    Log("VHUD %s seat %u: %.0f km/h hp %.0f/%.0f arms %d selected %d threats %d fuel %d %.3f %.0fs",r.kind,r.seat,r.speed*3.6f,r.hp,
        r.hpMax,r.arms,r.selected,r.threats,r.fuel.ok,r.fuel.share,r.fuel.sec);
    for(int i=0;i<r.arms;++i) {
        const StockArm& a=r.arm[i];
        Log("VHUD   %d %s %d/%d reload %.2f (%.1fs) kind %d aimed %d hit %d ranged %d%s %.0fm %.1fs lock %d",i,a.label,a.ammo,a.ammoMax,
            a.reload,a.reloadSec,static_cast<int>(a.kind),a.aimed,a.hit,a.ranged,a.ranged && !a.inReach ? " (out of reach)" : "",a.range,
            a.flight,a.lock);
    }
}
}  // namespace

void SetStockSelectedStore(const void* vehicle,unsigned seat,int store) noexcept {
    selection=Selection{vehicle,seat,store,GameFrame()};
}

bool SeatGunLine(const void* vehicle,unsigned seat,float* dir) noexcept {
    __try {
        auto v=static_cast<unsigned char*>(const_cast<void*>(vehicle));
        if(!v || seat>=SeatCount(v))return false;
        const unsigned char* const s=SeatAt(v,seat);
        const unsigned char* const gun=PayloadSightPicked(v,seat);
        const auto holders=At<unsigned char* const*>(s,kSeatWeapons);
        const auto n=At<std::uint64_t>(s,kSeatWeaponCount);
        if(!gun || !n || n>16 || !Readable(holders,n*8))return false;
        for(std::uint64_t i=0;i<n;++i) {
            if(!Readable(holders[i],kHolderWeapon+8) || At<const unsigned char*>(holders[i],kHolderWeapon)!=gun)continue;
            const auto freedom=weaponmount::Of(v,s,holders[i]);
            if(!freedom.known || !freedom.yaw || !freedom.pitch)return false;
            const auto muzzles=At<const unsigned char*>(gun,edf::kMuzzles);
            const auto count=At<std::uint64_t>(gun,edf::kMuzzleCount);
            float pos[3];
            if(!count || count>kMostMuzzles || !Readable(muzzles,edf::kMuzzleStride) || !edf::MuzzleFrame(gun,muzzles,pos,dir))return false;
            return vec::Normalize(dir);
        }
        return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool PlayerStockOwnSight(const void* vehicle) noexcept {
    if(!Cfg().enabled || !Cfg().stockVehicleHud)return false;
    __try { return HudReady() && StockVehicle(vehicle) && !IsHelicopter(vehicle); }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

void StockHudFrame(unsigned char* v) noexcept {
    if(!Cfg().stockVehicleHud || v[kDead] || !StockVehicle(v))return;
    const int seatIndex=PlayerSeatOf(v);
    if(seatIndex<0)return;
    const unsigned char* const seat=SeatAt(v,static_cast<unsigned>(seatIndex));
    const ULONGLONG ms=GameMs();
    StockHudReadout r{};
    r.zoom=SightZoomNow(v);
    r.zero=SightZoomRange(v);
    Kind(v,r);
    r.seat=static_cast<unsigned>(seatIndex);
    r.heli=IsHelicopter(v);
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    std::memcpy(r.pos,v+kPosition,12);
    std::memcpy(r.hull,m+8,12);
    float eye[3];
    r.lookOk=CameraRay(eye,r.look);
    r.hp=At<float>(v,kHp);r.hpMax=At<float>(v,kHpMax);
    if(!VehicleShieldOf(v,&r.shield,&r.shieldMax))r.shield=r.shieldMax=0.0f;
    Speed(v,r,ms);
    r.gear=r.seat==0 ? DriveGearOf(v) : kNoDriveGear;
    r.stab=StabState(v,r.seat);
    const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
    const auto n=At<std::uint64_t>(seat,kSeatWeaponCount);
    // The store the payload switch has picked (payload.cpp: the secondary fires it), found by its weapon: selected.
    const unsigned char* const picked=PayloadPicked(v);
    const unsigned char* const ownPicked=PayloadOwnSecondaryPicked(v);   // the missile the secondary fires (both are shown)
    const unsigned char* const sight=PayloadSightPicked(v,r.seat);
    const bool antiAir=reticle::AntiAirClass(VehicleClassName(v));
    {   // the target is acquired as the sight's fire control acquires it (firecontrol.h: a radar's wider cone)
        std::size_t length=0;
        const wchar_t* file=sight ? WeaponFile(sight,&length) : nullptr;
        RangeTarget(v,r,eye,ms,fcs::KitOf(fcs::Of(file,length,antiAir)).pickCone);
    }
    const unsigned char* const turret=PlayerTurretGun(v,seat);
    unsigned char* fired[kStockArms]{};
    const int firing=PayloadSightWeapons(v,r.seat,fired,kStockArms);
    // Every trigger's weapons (the main gun and the coaxial gun / hull gatling on the other button): each keeps its marks
    // whichever is the fire-control pick (the user, 2026-10-12: 「应该两个准星都同时显示才对」).
    unsigned char* triggered[kStockArms]{};
    const int triggers=PayloadTriggerWeapons(v,r.seat,triggered,kStockArms);
    // SetStockSelectedStore's index is the holder's, the arms' skip the tank: its arm found as the list is walked.
    const int store=selection.vehicle==v && selection.seat==r.seat && GameFrame()-selection.frame<=2 ? selection.store : -1;
    int pickedArm=-1,storeArm=-1;
    if(n<=16 && Readable(holders,n*8))
        for(std::uint64_t i=0;i<n && r.arms<kStockArms;++i) {
            if(!Readable(holders[i],kHolderWeapon+8))continue;
            const auto ctrl=At<const unsigned char*>(holders[i],kHolderCtrl);
            if(!Readable(ctrl,12) || At<std::int32_t>(ctrl,8)<=0)continue;
            const unsigned char* const w=At<const unsigned char*>(holders[i],kHolderWeapon);
            if(!Readable(w,kChargeLeft+4) || IsFuelTank(w))continue;
            if(picked && w==picked)pickedArm=r.arms;
            if(sight && w==sight)r.sight=r.arms;
            if(turret && w==turret)r.turret=r.arms;
            if(static_cast<int>(i)==store)storeArm=r.arms;
            StockArm& a=r.arm[r.arms++];
            a.ownPick=ownPicked && w==ownPicked;
            const auto freedom=weaponmount::Of(v,seat,holders[i]);
            a.physicalOnly=!(freedom.known && freedom.yaw && freedom.pitch);
            for(int k=0;k<firing;++k)if(fired[k]==w)a.coFired=true;
            for(int k=0;k<triggers;++k)if(triggered[k]==w)a.armed=true;
            // The range to what it is aimed at: the pick's, and every gun on a trigger (each keeps its own sight, hud.cpp
            // OtherTriggerSight: the Titan's Requiem cannon while its machine gun is picked).
            // V605's cannon while the Balam's marker draws its sweep (barga_aim.cpp): not one more point for the live muzzle.
            Arm(w,!r.heli && (a.coFired || a.armed) && !BargaOwnsCannon(w),a,(w==sight || a.armed) && !(HighCamOn(v) || TurretCamHighTransition(v)),antiAir);
            a.fuze[0]=0;
            const char* clsName=VehicleClassName(v);
            const bool is505=clsName && std::strcmp(clsName,"505_Tank")==0;
            AmmoWeaponFuzeTag(w,is505,a.fuze,_countof(a.fuze));
            a.side=SideOf(v,seat,holders[i]);
            if(!r.aimOk && a.aimed){std::memcpy(r.aim,a.bore,12);r.aimOk=true;}
        }
    // A Proteus seat also works the stock mounts it borrows (proteus.cpp: the driver both cannons with nobody at the
    // guns and the launcher deployed, the gunner the right cannon): they are listed as its own, from their own muzzles.
    {
        const unsigned char* borrowed[kStockArms];
        const int lent=ProteusBorrowedWeapons(v,r.seat,borrowed,kStockArms-r.arms);
        for(int i=0;i<lent && r.arms<kStockArms;++i) {
            auto& a=r.arm[r.arms++];a.coFired=true;
            Arm(borrowed[i],true,a,false);
            const unsigned char *lender=nullptr,*holder=nullptr;
            a.side=HolderOf(v,borrowed[i],&lender,&holder) ? SideOf(v,lender,holder) : 0.0f;
            if(!r.aimOk && a.aimed){std::memcpy(r.aim,a.bore,12);r.aimOk=true;}
        }
    }
    r.selected=pickedArm>=0 ? pickedArm : storeArm;
    FuelGauge(v,&r.fuel);
    Threats(v,r);
    latest=r;latestMs=ms;
    DebugLog(r);
}

bool PlayerStockHud(StockHudReadout* out) noexcept {
    if(!latestMs || GameMs()-latestMs>kFreshMs)return false;
    *out=latest;
    return true;
}

void ResetStockHud() noexcept {
    latest=StockHudReadout{};latestMs=0;track=Track{};selection=Selection{nullptr,0,-1,0};target=Target{};
}
}  // namespace crew
