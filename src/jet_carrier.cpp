// The drone carrier and its drones (jet.cpp): the carrier's station, orbit, sidestep and drone launches; a
// drone's way back and docking; the blast and doll drones' charges and the dolls they carry.
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "jet_internal.h"
#include "combined_arms.h"
#include "pvp.h"
#include "support_drone.h"
#include "support_net.h"
#include "online_authority.h"
#include "support_soldier.h"
#include "config.h"
#include "plugin_log.h"
#include "playerjet.h"
#include "netprobe.h"
#include "origin_shift.h"
#include "doll_logic.h"
#include "doll_voice.h"
#include "arsenal_anim.h"

namespace crew {
namespace jet {
namespace {
// The carrier and its drones (LaunchDrones, Recover): CarrierOf(its role).perLaunch drones every kLaunchGapMs while
// the carrier has a target, from its bays (BayAt: CarrierSpec::below under it, spread across its span); back after
// kDroneSortieMs out (or damaged, out of ammo or fuel, no target for kIdleMs, the carrier leaving), docked within
// CarrierSpec::dock of the point CarrierSpec::dockBelow under it, ready again kRearmMs later. A drone shot down is lost: the carrier
// has a new one kReplaceMs later.
constexpr ULONGLONG kLaunchGapMs=1500,kRearmMs=10000,kReplaceMs=30000;
// The way back: a drone far off heads for a point kDockBehind behind and kDockUnder under the dock (along
// the carrier's track), drawn in to the dock itself as it nears (kDockLine metres out), so it comes in
// from behind and below instead of through the carrier's body.
constexpr float kDockBehind=80.0f,kDockUnder=25.0f,kDockLine=200.0f;
// A blast or doll drone's charge (see kBlastTrigger): fired kBlastFireMs, the drone deleted kBlastMs on.
constexpr ULONGLONG kBlastMs=300,kBlastFireMs=100;
// The carrier's work (CarrierGoal), instead of hovering still over its anchor (its numbers its CarrierSpec's):
//  - its station: over its anchor, moved up to CarrierSpec::shift toward its target, but kept CarrierSpec::standoff
//    from it (out of the fight its drones are sent into); with no shift, its anchor (the Arsenal Bird keeps its beat);
//  - it circles the station slowly (CarrierSpec::orbit, orbitSpeed, carrots kOrbitLead ahead on the circle; every
//    other carrier of a flight the other way round), facing its target, or along its way with none (a carrier that
//    does not hover always along its way: it flies its circle nose first);
//  - a hovering one (CarrierSpec::hovers): for kLaunchHoldMs after a launch it slows to kLaunchSpeed (the drone
//    leaves along its track); while a drone of its own comes back within kDockHold, it holds still (stops over where
//    it is); hit (its HP fallen kEvadeHit of its most since the last sidestep), it sidesteps kEvadeShift across the
//    line from its target (or its track), the way it was drifting, for kEvadeMs, then not again for kEvadeGapMs.
// Withdrawing (damaged, fuel, out of drones) stays the withdrawal's.
constexpr float kOrbitLead=0.5f,kLaunchSpeed=6.0f;
constexpr float kDockHold=300.0f,kEvadeShift=180.0f,kEvadeHit=0.01f;
constexpr ULONGLONG kLaunchHoldMs=1200,kEvadeMs=5000,kEvadeGapMs=6000;

// A doll drone carries a doll (docs/re/decoy-blast-re.md 2; which one: doll_logic.h): a Decoy object made with
// the drone the way the Recruiter's core makes it (InitParam@Decoy, team 4, which only the enemy is hostile
// to: they go for it), which sings and dances on its own (its SGO's random_action) and follows the matrix
// the plugin keeps for it (dolls[], set as Decoy+0x10D0 by Decoy_Setup) kDollBelow under the drone,
// upright, turned as the drone. kDollHp HP, its life the drone's fuel. Deleted with the drone (shot down,
// docked, blown, gone), +0x10D0 cleared first (DollFree). The hololive dolls are stock SGOs in Root.cpk (the DLC
// only owns the Recruiter's weapons), the plugin's the installer's (Mods/OBJECT/EDF6VC_DOLL_*.SGO): a drone whose
// doll cannot be made (the install broken) flies without, logged. The plugin's dolls speak (doll_logic.h Talk,
// DollVoices): their lines played by the plugin where the doll is, stopped the moment it goes.
constexpr unsigned kPreload=0x7A3780;
constexpr unsigned kDecoyParamVtable=0x17A4FF0,kDecoyVtable=0x17D3F88,kDecoySetup=0x5ACC30;
constexpr std::size_t kDecoyFollow=0x10D0;
constexpr std::int32_t kTeamDecoy=4;
constexpr float kDollHp=2000.0f;
const unsigned char kDecoySetupSig[]={0x0F,0x28,0xC2,0xF3,0x0F,0x11,0x91,0xF4,0x02,0x00,0x00};
bool dollOk=false;

// The dolls, one per jet entry: the Decoy and its control block, the matrix it follows, its voice. The matrices are
// never freed (static), so the pointer a doll keeps never dangles.
struct Doll { unsigned char* obj; const void* ctrl; alignas(16) float m[16]; doll::Talk talk; };
Doll dolls[kMaxJets]{};
OriginShiftHook dollShift([](const float* off) noexcept { for(Doll& d:dolls)if(d.obj)AddOffset(d.m+12,off); });
std::uint32_t talkRng=0x2545F491u;   // this machine's own (the lines' timing need not agree between machines)
// InitParam@Decoy as 0x29E780 builds it (0x38 bytes, padded to 0x40): the vtable, zeros; +0x30 = 0, owned
// here (not a remote copy).
struct alignas(16) InitParamDecoy { const void* vtable; unsigned char rest[0x38]; };
using DecoyCreateFn=unsigned char*(*)(void*,const float*,const wchar_t*,InitParamDecoy*);
using DecoySetupFn=void(__fastcall*)(void*,const float*,float,std::int32_t);

// Doll `i`'s matrix: kDollBelow under drone `v`, upright, its nose's heading; its feet never under the ground (or the
// roof) beneath the drone, `clear` (GroundClearance) under it (the user, 2026-10-05: "人偶无人机的人偶会穿到地里面").
// The doll has no body of its own (the Decoy copies this matrix every frame, docs/re/decoy-blast-re.md), so this is the
// one place that keeps it out of the ground: a drone flies down to 1 m (HoldOffGround), lands, parks, docks under a
// carrier set down.
void DollPose(int i,const unsigned char* v,float clear) noexcept {
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    const float* p=reinterpret_cast<const float*>(v+kPosition);
    float f[3]={m[8],0.0f,m[10]};
    if(!Normalize(f)){f[0]=0;f[2]=1;}
    const float below=clear!=kNoGround && clear<kDollBelow ? clear : kDollBelow;
    const float pose[16]={f[2],0,-f[0],0, 0,1,0,0, f[0],0,f[2],0, p[0],p[1]-below,p[2],1};
    std::memcpy(dolls[i].m,pose,sizeof(pose));
}

// Its voice stopped and let go of (a doll deleted, gone, or the mission over).
void DollHush(Doll& d) noexcept {
    const int voice=doll::Stop(d.talk);
    if(voice>=0)dollvoice::Close(voice);
}
// Doll `d` still the Decoy made (not deleted, its block its own), as DollFree tests it before deleting it.
bool DollStands(const Doll& d) noexcept {
    const unsigned char* const o=d.obj;
    __try {
        return o && Readable(o,kDecoyFollow+8) && At<const void*>(o,0)==image+kDecoyVtable && At<const void*>(o,kSelfCtrl)==d.ctrl &&
               !(o[kObjFlags]&kObjDeleted);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

unsigned char* DollCreate(const wchar_t* sgo,const float* m) noexcept {
    InitParamDecoy ip{image+kDecoyParamVtable,{}};
    __try { return reinterpret_cast<DecoyCreateFn>(image+kCreateObject)(At<void*>(image,kObjectMgr),m,sgo,&ip); }
    __except(FaultLog("JET doll create",GetExceptionInformation())) { return nullptr; }
}

// Its station (see CarrierSpec::shift) at `height`, logged when its target changes.
void CarrierStation(Jet& c,const float* pos,const float* anchor,float height,float* st) noexcept {
    st[0]=anchor[0];st[1]=height;st[2]=anchor[2];
    const float* aim=c.t.aim;
    const CarrierSpec& spec=CarrierOf(c.role);
    if(c.t.target && spec.shift>0.0f) {
        float away[3]={anchor[0]-aim[0],0.0f,anchor[2]-aim[2]};
        const float apart=Len(away);
        if(!Normalize(away)) {
            away[0]=pos[0]-aim[0];away[1]=0.0f;away[2]=pos[2]-aim[2];
            if(!Normalize(away)){away[0]=1;away[1]=0;away[2]=0;}
        }
        const float keep=apart-spec.shift>spec.standoff ? apart-spec.shift : spec.standoff;   // from the target
        st[0]=aim[0]+away[0]*keep;st[2]=aim[2]+away[2]*keep;
    }
    if(c.t.target==c.carrier.stationFor)return;
    c.carrier.stationFor=c.t.target;
    if(Cfg().debug)Log("JET v=%p carrier: station (%.0f,%.0f), %.0f m from its anchor%s",c.Vehicle(),st[0],st[2],HorizDist(st,anchor),
                     c.t.target ? ", off its target" : " (no target)");
}

// Whether a drone of the carrier's is coming back within kDockHold of it.
bool DroneDocking(const Jet& c,const float* pos,ULONGLONG ms) noexcept {
    for(const auto& d:jets) {
        if(!Flown(d,ms) || d.drone.mother!=c.ref.ctrl || d.phase!=jetphase::Phase::recover || d.reap)continue;
        const float to[3]={d.m.prevPos[0]-pos[0],d.m.prevPos[1]-pos[1],d.m.prevPos[2]-pos[2]};
        if(Dot(to,to)<kDockHold*kDockHold)return true;
    }
    return false;
}

// Hit: the sidestep (see kEvadeShift) starts, unless `hold` (a drone docking: a sidestep then dragged out its
// last approach). Returns whether it is sidestepping.
bool CarrierEvade(Jet& c,const float* pos,float height,float hp,float hpMax,bool hold,ULONGLONG ms) noexcept {
    CarrierState& cs=c.carrier;
    // hpSeen: its HP since the last sidestep (or healing): small hits add up.
    const bool hit=hpMax>0.0f && hp<cs.hpSeen-hpMax*kEvadeHit;
    if(hp>cs.hpSeen || hit || ms<cs.evadeAgain)cs.hpSeen=hp;
    if(hit && !hold && ms>=cs.evadeAgain) {
        float line[3]={c.m.vel[0],0.0f,c.m.vel[2]};
        if(c.t.target){line[0]=pos[0]-c.t.aim[0];line[2]=pos[2]-c.t.aim[2];}
        float side[3]={line[2],0.0f,-line[0]};
        if(!Normalize(side)){side[0]=1;side[2]=0;}
        if(side[0]*c.m.vel[0]+side[2]*c.m.vel[2]<0.0f){side[0]=-side[0];side[2]=-side[2];}
        cs.evadeTo[0]=pos[0]+side[0]*kEvadeShift;cs.evadeTo[1]=height;cs.evadeTo[2]=pos[2]+side[2]*kEvadeShift;
        cs.evadeUntil=ms+kEvadeMs;cs.evadeAgain=cs.evadeUntil+kEvadeGapMs;
        if(Cfg().debug)Log("JET v=%p carrier hit (hp %.0f/%.0f): sidesteps %.0f m to (%.0f,%.0f)",c.Vehicle(),hp,hpMax,kEvadeShift,
                         cs.evadeTo[0],cs.evadeTo[2]);
    }
    return ms<cs.evadeUntil;
}

// Whether drone place `i` of carrier `c` has its drone out (flying, not leaving for the dock or deleted).
bool DroneOut(const Jet& c,int i) noexcept {
    for(const auto& d:jets)
        if(d.ref && d.drone.mother==c.ref.ctrl && d.drone.slot==i && !d.reap && Alive(d.ref) && !d.Vehicle()[kDead])return true;
    return false;
}

// A drone place whose drone is gone (shot down) gets a new one kReplaceMs on.
void ReplaceLost(Jet& c,ULONGLONG ms) noexcept {
    CarrierState& cs=c.carrier;
    for(int i=0;i<CarrierOf(c.role).places;++i) {
        if(cs.transaction[i].pending || cs.dock[i]!=kDroneOut || DroneOut(c,i))continue;
        cs.dock[i]=ms+kReplaceMs;
        Log("JET v=%p carrier: drone %d lost, a new one in %.0f s",c.Vehicle(),i,static_cast<float>(kReplaceMs)*0.001f);
    }
}

// Where drone place `i` of a carrier at `pos` with its nose along `nose` launches from: CarrierSpec::below under it,
// a hovering carrier's under its middle, the Arsenal Bird's from its bays under its wing (AC7's: the places in pairs,
// one each side, pair n bayIn + n bayStep out along the span).
void BayAt(const CarrierSpec& spec,int i,const float* pos,const float* nose,float* from) noexcept {
    float side[3]={nose[2],0.0f,-nose[0]};
    if(!Normalize(side)){side[0]=1.0f;side[2]=0.0f;}
    const float out=spec.bayStep>0.0f ? (i%2 ? 1.0f : -1.0f)*(spec.bayIn+static_cast<float>(i/2)*spec.bayStep) : 0.0f;
    from[0]=pos[0]+side[0]*out;from[1]=pos[1]-spec.below;from[2]=pos[2]+side[2]*out;
}

void HoldArsenalRack(Jet& carrier,ULONGLONG ms,ULONGLONG duration) noexcept {
    auto& s=carrier.carrier;
    if(!s.latchUntil || (ms>=s.latchUntil && ms-s.latchUntil>=arsenalanim::kRackCloseMs))s.latchAt=ms;
    if(ms+duration>s.latchUntil)s.latchUntil=ms+duration;
}

void ArsenalReleased(Jet& carrier,const float* from,ULONGLONG ms) noexcept {
    if(carrier.role!=Role::arsenal)return;
    HoldArsenalRack(carrier,ms,arsenalanim::kRackReleaseMs);
    if(ms>=carrier.carrier.releaseCueUntil) {
        carrier.carrier.releaseCueUntil=ms+120;
        ArsenalDockSound(from,false);
    }
}

// One drone launched from a ready place (the first from `first` on, of the CarrierSpec::places its kind uses) at
// `aim` (`target`: what it is sent at, for the log): from its bay (BayAt) along its heading, faster than it, in its
// flight. The place, or -1: no place ready, the table full (FreeSlot says so in the log, at most every few seconds),
// the game could not make it.
int LaunchOne(Jet& c,const float* pos,const float* nose,const float* aim,const void* target,ULONGLONG ms,int first=0) noexcept {
    CarrierState& cs=c.carrier;
    const CarrierSpec& spec=CarrierOf(c.role);
    int i=first;
    const bool guest=InSession() && !OnlineHostOnly();
    // The two rear stations share the air patrol with eighteen deck drones.
    // Keep two attack/escort pairs per station, leaving called carriers alone.
    const int places=c.role==Role::arsenal && !c.launched && c.cmd.order==Order::none &&
                     SteelTideActive() ? 4 : spec.places;
    while(i<places && (cs.transaction[i].token || DroneOut(c,i) || (!guest && cs.dock[i]>ms)))++i;
    int reserved=0;for(const auto& slot:cs.transaction)reserved+=slot.pending ? 1 : 0;
    if(i>=places || (!guest && (cs.sorties<=reserved || !SlotFree())))return -1;
    cs.launchAt=ms;
    float from[3];
    BayAt(spec,i,pos,nose,from);
    // Toward its target from a hovering carrier; along the nose of one that never hovers (CarrierSpec::hovers: out from
    // under its wing the short way, then on to its target).
    float heading[3]={aim[0]-from[0],0.0f,aim[2]-from[2]};
    if(!spec.hovers || !Normalize(heading)){heading[0]=nose[0];heading[1]=0.0f;heading[2]=nose[2];}
    if(!Normalize(heading)){heading[0]=0.0f;heading[2]=1.0f;}
    // The one drone its body's mark launches (jet_internal.h CarrierDrone: its blast / doll drones, else its gun drone,
    // online SupportDroneKind::gun, which every peer makes of the carrier's mark: jet_spawn.cpp GunDroneOf). Not there
    // this mission (an install without its file): it launches none.
    const Body b=CarrierDrone(cs.drones,cs.gunDrone);
    if(!Preloaded(b))return -1;
    if(InSession()) {
        const SupportDroneKind kind=b==Body::blast ? SupportDroneKind::blast : b==Body::doll ? SupportDroneKind::doll : SupportDroneKind::gun;
        const auto token=SubmitCarrierSupportDrone(c.ref,from,heading,aim,kind,static_cast<unsigned>(i));
        if(!token)return -1;
        if(token==kCarrierDroneRequestQueued)return i; // guest request only: native Session prepare will reserve later
        if(!ReserveCarrierSupportDrone(c.ref,static_cast<unsigned>(i),token)){ReportSupportFailure(token);return -1;}
        return i; // a slot remains reserved until every peer has prepared and activated the exact body
    }
    const Kind& child=KindOf(Row(b).role);
    const float speed=child.flight==FlightModel::rotor ? child.cruise : std::fmax(child.minSpeed,Len(c.m.vel)+20.0f);
    Jet* d=Launch(b,from,heading,aim,Cfg().jetFuelSec,speed,c.Vehicle());
    if(!d)return -1;
    d->drone.mother=c.ref.ctrl;d->drone.carried=true;d->drone.slot=i;
    JoinFlight(*d,c.flight);
    cs.dock[i]=kDroneOut;--cs.sorties;
    ArsenalReleased(c,from,ms);
    if(KindOf(*d).doll)DollMake(IndexOf(*d),d->Vehicle(),Cfg().jetFuelSec);
    Log("JET v=%p carrier %p launched %s %d%s at %p",d->Vehicle(),c.Vehicle(),KindOf(*d).name,i,
        EscortsMother(*d,c) ? " (its escort)" : "",target);
    Publish(true);
    return i;
}
}  // namespace

bool CarrierMetadataReady(Jet& carrier,ULONGLONG ms) noexcept {
    if(!carrier.supportMetadata)return true;
    // Metadata describes the same native carrier, not an enduring remote owner.
    // A guest can leave its previously empty carrier and a real NPC can board on
    // the host. Promote that existing entry at the actual authority boundary;
    // recreating it would lose live child slots, tokens and the spent sorties.
    if(carrier.reap || !Alive(carrier.ref))return false;
    auto* const v=carrier.Vehicle();
    Role role{};unsigned char nativeId[32]{};
    if(v[kDead] || !IsJetVehicle(v,&role,nullptr) || role!=carrier.role || KindOf(role).weapon!=Weapon::drones ||
       !ReadNativeObjectId(v,nativeId) || !IsOnlineAuthority(v) || !OnlineRunsHere(v) || PlayerJetHolds(v) ||
       !NpcDriver(v) || !SeatCount(v))return false;
    const auto* seat=SeatAt(v,0);
    if(AnyPlayerIn(seat) || !edf::LivingSoldierInSeat(image,seat))return false;
    const float clear=GroundClearance(reinterpret_cast<const float*>(v+kPosition));
    carrier.supportMetadata=false;carrier.bornAt=carrier.seen=carrier.modeAt=ms;carrier.lastStep=0;
    carrier.fuelMs=static_cast<ULONGLONG>(static_cast<float>(Cfg().jetFuelSec)*KindOf(carrier).fuel*1000.0f);
    std::memcpy(carrier.anchor,v+kPosition,12);
    carrier.m.ready=false;carrier.m.prevAt=0;carrier.m.blockedFor=0;
    std::memset(carrier.m.omega,0,sizeof(carrier.m.omega));std::memset(carrier.m.acc,0,sizeof(carrier.m.acc));
    carrier.t=Aim{};
    SetMode(carrier,clear!=kNoGround && clear<kTakeoffClear ? Mode::takeoff : Mode::patrol,ms);
    Log("JET v=%p carrier metadata adopted by its native NPC authority; %d sorties retained",v,carrier.carrier.sorties);
    return true;
}

namespace {
Jet* CarrierEntry(const ObjRef& parent,bool create) noexcept {
    if(!Alive(parent))return nullptr;
    auto* v=static_cast<unsigned char*>(const_cast<void*>(parent.obj));
    if(v[kDead])return nullptr;
    Jet* c=FindJet(v);
    if(!c && create) {
        Role role{};if(!IsJetVehicle(v,&role,nullptr) || KindOf(role).weapon!=Weapon::drones)return nullptr;
        c=NewEntry(v,GameMs());if(!c)return nullptr;
        c->supportMetadata=true;c->mode=Mode::patrol;
        std::memcpy(c->anchor,v+kPosition,12);JoinFlight(*c,NewFlight());
    }
    return c && c->ref.ctrl==parent.ctrl && KindOf(*c).weapon==Weapon::drones ? c : nullptr;
}
}
bool ReserveCarrierSupportDroneImpl(const ObjRef& parent,unsigned slot,std::uint64_t token) noexcept {
    if(slot>=kCarrierDrones || !token || token==kCarrierDroneRequestQueued)return false;
    Jet* c=CarrierEntry(parent,true);if(!c || slot>=static_cast<unsigned>(CarrierOf(c->role).places))return false;
    auto& held=c->carrier.transaction[slot];
    if(held.token==token)return true;
    const bool guest=InSession() && !OnlineHostOnly();
    if(held.token || token<=held.lastToken || DroneOut(*c,static_cast<int>(slot)) || (!guest && c->carrier.dock[slot]==kDroneOut))return false;
    int reserved=0;for(const auto& item:c->carrier.transaction)reserved+=item.pending ? 1 : 0;
    if(!guest && c->carrier.sorties<=reserved)return false;
    held.token=held.lastToken=token;held.pending=true;return true;
}
bool ConfirmCarrierSupportDroneImpl(const ObjRef& parent,unsigned slot,std::uint64_t token) noexcept {
    if(slot>=kCarrierDrones || !token || token==kCarrierDroneRequestQueued)return false;
    Jet* c=CarrierEntry(parent,false);if(!c)return false;
    auto& held=c->carrier.transaction[slot];
    if(held.token!=token)return false;
    if(!held.pending)return true;
    if(c->carrier.sorties<=0 && !(InSession() && !OnlineHostOnly()))return false;
    held.pending=false;c->carrier.dock[slot]=kDroneOut;
    if(c->role==Role::arsenal) {
        const unsigned char* v=c->Vehicle();
        float from[3];BayAt(CarrierOf(c->role),static_cast<int>(slot),reinterpret_cast<const float*>(v+kPosition),
                            reinterpret_cast<const float*>(v+kMatrix)+8,from);
        ArsenalReleased(*c,from,GameMs());
    }
    if(c->carrier.sorties>0)--c->carrier.sorties;
    if(held.ordered) {
        std::memcpy(c->carrier.order,held.order,12);c->carrier.ordered=true;
        for(auto& child:jets)if(child.ref && child.drone.mother==parent.ctrl)child.t.target=nullptr;
        held.ordered=false;
    }
    return true;
}
bool CancelCarrierSupportDroneImpl(const ObjRef& parent,unsigned slot,std::uint64_t token) noexcept {
    if(slot>=kCarrierDrones || !token || token==kCarrierDroneRequestQueued)return false;
    // A deleted parent's cached metadata can still drain its exact pending token.
    for(auto& c:jets)if(c.ref.obj==parent.obj && c.ref.ctrl==parent.ctrl && c.ref.obj) {
        auto& held=c.carrier.transaction[slot];
        if(!held.token)return held.lastToken==token;
        if(held.token!=token)return false;
        if(!held.pending && c.carrier.dock[slot]==kDroneOut)c.carrier.dock[slot]=GameMs()+kReplaceMs;
        held.token=0;held.pending=false;held.ordered=false;return true;
    }
    return false;
}

Jet* MotherOf(const Jet& d) noexcept {
    if(!d.drone.mother)return nullptr;
    for(auto& c:jets)
        if(c.ref && c.ref.ctrl==d.drone.mother && !c.reap && Alive(c.ref) && !c.Vehicle()[kDead])return &c;
    return nullptr;
}

void DockPoint(const Jet& d,const Jet& mother,float lead,float* dock) noexcept {
    const auto& spec=CarrierOf(mother.role);
    const unsigned char* v=mother.Vehicle();
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    std::memcpy(dock,pos,12);
    if(mother.role==Role::arsenal && d.drone.slot>=0)
        BayAt(spec,d.drone.slot,pos,reinterpret_cast<const float*>(v+kMatrix)+8,dock);
    dock[1]=pos[1]-spec.dockBelow;
    for(int i=0;i<3;++i)dock[i]+=mother.m.vel[i]*lead;
}

void ArsenalPose(Jet& j,ULONGLONG ms) noexcept {
    if(j.Vehicle()[kDead])return;
    if(j.role==Role::arsenal) {
        auto& s=j.carrier;
        const float extension=arsenalanim::Rack(ms,s.latchAt,s.latchUntil);
        if((extension>0.0f || s.latchPosed) && PoseArsenalRack(j.Vehicle(),extension*arsenalanim::kRackTravel)) {
            if(Cfg().debug && s.latchPosed!=(extension>0.0f))
                Log("JET Arsenal Bird v=%p clamps %s",j.Vehicle(),extension>0.0f ? "extending" : "stowed");
            s.latchPosed=extension>0.0f;
        }
        return;
    }
    auto& s=j.drone;
    const ULONGLONG age=j.supportPending || ms<j.bornAt ? 0 : ms-j.bornAt;
    float folded=s.carried ? arsenalanim::LaunchFold(age) : 0.0f;
    if(s.carried && age>=arsenalanim::kReleaseHoldMs+arsenalanim::kOpenMs) {
        if(Jet* mother=MotherOf(j)) {
            float dock[3];DockPoint(j,*mother,0.5f,dock);
            const float* at=reinterpret_cast<const float*>(j.Vehicle()+kPosition);
            const float delta[3]={dock[0]-at[0],dock[1]-at[1],dock[2]-at[2]};
            const float distance=Len(delta);
            // Replica wing poses follow the same approach corridor from the native positions.
            const float* nose=reinterpret_cast<const float*>(j.Vehicle()+kMatrix)+8;
            const float* motherNose=reinterpret_cast<const float*>(mother->Vehicle()+kMatrix)+8;
            const bool replicaApproach=j.supportDrone && !OnlineRunsHere(j.Vehicle()) && age>4000 &&
                delta[1]>-12.0f && delta[1]<30.0f && Dot(nose,motherNose)>0.7f && (s.recoveryCue || Dot(delta,nose)>0.0f);
            folded=(j.phase==jetphase::Phase::recover || replicaApproach) ? arsenalanim::RecoverFold(distance) : 0.0f;
            s.recoveryCue=folded>0.0f;
            if(folded>0.05f)HoldArsenalRack(*mother,ms,arsenalanim::kRackRecoveryMs);
        }
    }
    if((folded>0.0f || s.wingsPosed) && PoseArsenalWings(j.Vehicle(),folded)) {
        if(Cfg().debug && s.wingsPosed!=(folded>0.0f))
            Log("JET M101 v=%p wings %s",j.Vehicle(),folded==0.0f ? "open" : s.recoveryCue ? "folding for capture" : "stowed at release");
        s.wingsPosed=folded>0.0f;
    }
}

// A drone's way back (jetphase::Phase::recover): at the point CarrierSpec::dockBelow under its carrier where the carrier
// will be half a second on, at the carrier's speed plus what the distance adds; true once within CarrierSpec::dock.
bool Recover(const Jet& d,const Jet& mother,const float* pos,float* want,float* speed) noexcept {
    const CarrierSpec& spec=CarrierOf(mother.role);
    const float dockDist=spec.dock;
    const float* mv=mother.m.vel;
    float dock[3];DockPoint(d,mother,0.5f,dock);
    const float to[3]={dock[0]-pos[0],dock[1]-pos[1],dock[2]-pos[2]};
    const float dist=Len(to),own=Len(mv);
    if(dist<dockDist)return true;
    float track[3]={mv[0],0.0f,mv[2]};
    if(!Normalize(track)){track[0]=0;track[2]=0;}
    const float out=Clamp(dist/kDockLine,0.0f,1.0f);
    const float in[3]={dock[0]-track[0]*kDockBehind*out,dock[1]-kDockUnder*out,dock[2]-track[2]*kDockBehind*out};
    Toward(pos,in,want);
    *speed=Clamp(own+dist*0.25f,own+10.0f,KindOf(d).attack);
    return false;
}

// Docked: the drone is deleted (JetReap) and its place on the carrier ready kRearmMs on.
void Dock(Jet& d,Jet& mother,ULONGLONG ms) noexcept {
    if(mother.role==Role::arsenal) {
        HoldArsenalRack(mother,ms,arsenalanim::kRackRecoveryMs);
        ArsenalDockSound(reinterpret_cast<const float*>(d.Vehicle()+kPosition),true);
    }
    if(d.drone.slot>=0 && d.drone.slot<kCarrierDrones &&
       (!d.drone.token || mother.carrier.transaction[d.drone.slot].token==d.drone.token))
        mother.carrier.dock[d.drone.slot]=ms+kRearmMs;
    Log("JET v=%p docked on carrier %p (place %d), ready again in %.0f s",d.Vehicle(),mother.Vehicle(),d.drone.slot,
        static_cast<float>(kRearmMs)*0.001f);
    d.reap=true;d.drone.mother=nullptr;d.drone.carried=false;d.why="docked";
}

// Where the carrier flies this frame (`goal`, at `height`), what it faces and how fast (see kOrbitLead).
void CarrierGoal(Jet& c,const Kind& k,const float* pos,const float* anchor,float height,float hp,float hpMax,ULONGLONG ms,
                 float* goal,float* face,float* speed) noexcept {
    float st[3];
    CarrierStation(c,pos,anchor,height,st);
    const CarrierSpec& spec=CarrierOf(c.role);
    const bool coming=spec.hovers && DroneDocking(c,pos,ms);
    const bool evading=spec.hovers && CarrierEvade(c,pos,height,hp,hpMax,coming,ms);
    const bool docking=!evading && coming;
    if(docking!=c.carrier.docking) {
        c.carrier.docking=docking;
        if(Cfg().debug)Log("JET v=%p carrier: %s",c.Vehicle(),docking ? "a drone is coming in: holds still" : "back on its orbit");
    }
    if(evading) {
        std::memcpy(goal,c.carrier.evadeTo,12);*speed=k.cruise;
    } else if(docking) {
        goal[0]=pos[0];goal[1]=height;goal[2]=pos[2];*speed=0.0f;
    } else {
        const float rel[3]={pos[0]-st[0],0.0f,pos[2]-st[2]};
        const float dist=Len(rel),way=c.wing%2 ? 1.0f : -1.0f;
        const float a=(dist>1.0f ? std::atan2(rel[2],rel[0]) : 0.0f)+kOrbitLead*way;
        goal[0]=st[0]+std::cos(a)*spec.orbit;goal[1]=height;goal[2]=st[2]+std::sin(a)*spec.orbit;
        // A hovering one: at its cruise out past half its orbit again, else at its orbit's speed. One that never hovers (Cruise)
        // eases from the one to the other between its orbit and half as far again: a step between them was a lurch
        // (2026-11-29 log: the Arsenal Bird's command 45 -> 25 m/s at once on the line).
        if(spec.hovers)*speed=dist>spec.orbit*1.5f ? k.cruise : ms-c.carrier.launchAt<kLaunchHoldMs ? kLaunchSpeed : spec.orbitSpeed;
        else *speed=spec.orbitSpeed+(k.cruise-spec.orbitSpeed)*Clamp((dist-spec.orbit)/(spec.orbit*0.5f),0.0f,1.0f);
    }
    std::memcpy(face,c.t.target && spec.hovers ? c.t.aim : goal,12);
}

// A carrier's launch (see CarrierSpec): CarrierSpec::perLaunch ready drones every kLaunchGapMs while it has a target
// (the Arsenal Bird's in pairs, AC7's), from its bays along its heading, faster than it, in its flight. With the
// table full it waits for an entry (FreeSlot says so in the log, at most every few seconds), trying nothing meanwhile.
void LaunchDrones(Jet& c,const float* pos,const float* nose,ULONGLONG ms) noexcept {
    ReplaceLost(c,ms);
    if(!c.t.target || c.phase==jetphase::Phase::withdraw || c.carrier.sorties<=0 || ms-c.carrier.launchAt<kLaunchGapMs)return;
    int next=0;
    for(int n=0;n<CarrierOf(c.role).perLaunch && c.carrier.sorties>0;++n) {
        const int at=LaunchOne(c,pos,nose,c.t.aim,c.t.target,ms,next);
        if(at<0)break;
        next=at+1;
    }
}

// Whether drone `d` is its carrier `mother`'s escort: the Arsenal Bird's odd places (AC7's MQ-101s, half sent at the
// enemy, half kept round their carrier) work round the carrier instead of where they were sent (jet.cpp JetFrame).
bool EscortsMother(const Jet& d,const Jet& mother) noexcept {
    return CarrierOf(mother.role).escorts && d.drone.slot>=0 && d.drone.slot%2==1;
}

// The player flying carrier `v` sends a drone at `at` (playerjet_board.inc), at most one every kLaunchGapMs: its drones
// then work round that point (jet.cpp JetFrame: CarrierState::order) until they come back or the player leaves.
bool PlayerLaunchDrone(unsigned char* v,const float* at,ULONGLONG ms) noexcept {
    Jet* const c=FindJet(v);
    if(!c || KindOf(*c).weapon!=Weapon::drones)return false;
    ReplaceLost(*c,ms);
    if(ms-c->carrier.launchAt<kLaunchGapMs)return false;
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    if(!InSession()) {
        std::memcpy(c->carrier.order,at,12);c->carrier.ordered=true;
        for(auto& d:jets)if(d.ref && d.drone.mother==c->ref.ctrl)d.t.target=nullptr;
    } // online order changes commit with the authenticated child transaction, not a local key press
    return LaunchOne(*c,pos,m+8,at,nullptr,ms)>=0;
}

// Its drones out called back to it (jetphase::Phase::recover: Recover, Dock); how many.
int ApplyCarrierSupportRecallImpl(const ObjRef& parent,ULONGLONG ms) noexcept {
    Jet* const c=CarrierEntry(parent,false);if(!c)return 0;
    c->carrier.ordered=false;
    int n=0;
    for(auto& d:jets) {
        if(!d.ref || d.supportPending || d.drone.mother!=c->ref.ctrl || d.reap || jetphase::Leaving(d.phase) ||
           d.drone.blastAt)continue;
        if(EnterPhase(d,jetphase::Event::recover,ms))++n;
    }
    if(n)Log("JET v=%p carrier: %d drones recalled by authenticated driver",parent.obj,n);
    return n;
}
int RecallDrones(unsigned char* v,ULONGLONG ms) noexcept {
    Jet* const c=FindJet(v);if(!c)return 0;
    if(InSession())return SubmitCarrierSupportRecall(c->ref) ? 1 : 0;
    return ApplyCarrierSupportRecallImpl(c->ref,ms);
}
bool CarrierSupportSlotAvailableImpl(const ObjRef& parent,unsigned slot) noexcept {
    if(slot>=kCarrierDrones || (InSession() && !OnlineHostOnly()))return false;
    unsigned char id[32]{};
    if(!Alive(parent) || !ReadNativeObjectId(static_cast<const unsigned char*>(parent.obj),id))return false;
    Jet* c=CarrierEntry(parent,true);if(!c)return false;
    int reserved=0;for(const auto& item:c->carrier.transaction)reserved+=item.pending ? 1 : 0;
    return slot<static_cast<unsigned>(CarrierOf(c->role).places) && !c->carrier.transaction[slot].token && c->carrier.dock[slot]<=GameMs() &&
        c->carrier.sorties>reserved && !DroneOut(*c,static_cast<int>(slot));
}

int DronesLeft(const unsigned char* v) noexcept {
    const Jet* const c=FindJet(v);
    if(!c || KindOf(*c).weapon!=Weapon::drones)return 0;
    int pending=0;for(const auto& item:c->carrier.transaction)pending+=item.pending ? 1 : 0;
    return c->carrier.sorties>pending ? c->carrier.sorties-pending : 0;
}

bool OutOfDrones(const Jet& c) noexcept {
    if(c.carrier.sorties>0)return false;
    for(const auto at:c.carrier.dock)if(at==kDroneOut)return false;
    return true;
}

void Detonate(Jet& j,Jet* mother,float dist,ULONGLONG ms) noexcept {
    j.drone.blastAt=ms;
    if(mother && j.drone.slot>=0 && j.drone.slot<kCarrierDrones &&
       (!j.drone.token || mother->carrier.transaction[j.drone.slot].token==j.drone.token))
        mother->carrier.dock[j.drone.slot]=ms+kRearmMs;
    j.drone.mother=nullptr;
    Log("JET v=%p %s detonates %.1f m from %p",j.Vehicle(),KindOf(j).name,dist,j.t.target);
}

// A blast or doll drone's charge (see kBlastTrigger): fired, the drone held still, deleted kBlastMs on.
void Blast(Jet& j,unsigned char* v,ULONGLONG ms) noexcept {
    std::memset(j.m.vel,0,sizeof(j.m.vel));std::memset(j.m.omega,0,sizeof(j.m.omega));j.m.ready=true;
    v[kFireGun]=0;v[kFireMissile]=ms-j.drone.blastAt<kBlastFireMs;
    if(ms-j.drone.blastAt<kBlastMs || j.reap)return;
    j.reap=true;j.why="blown";
    DollFree(IndexOf(j));
}

// The doll of doll drone `i` (`v`), the five in turn (doll_logic.h PickOf), living `lifeSec`; none when it cannot be made.
bool DollReady() noexcept {return dollOk;}
bool DollMake(int i,const unsigned char* v,DWORD lifeSec) noexcept {
    DollFree(i);
    if(!dollOk || !At<void*>(image,kObjectMgr))return false;
    static std::uint32_t next=0;
    std::uint32_t variant=next++;
    if(jets[i].supportDrone) {
        unsigned char id[32]{};if(!ReadNativeObjectId(v,id))return false;
        variant=doll::IdVariant(id,sizeof(id));
    }
    const doll::Pick pick=doll::PickOf(variant);
    const wchar_t* const sgo=doll::SgoOf(pick);
    DollPose(i,v,GroundClearance(reinterpret_cast<const float*>(v+kPosition)));
    unsigned char* const d=DollCreate(sgo,dolls[i].m);
    if(!d){Log("JET doll %ls: not made (its SGO not loaded: the install is broken)",sgo);return false;}
    bool kept=false;
    __try {
        if(At<const void*>(d,0)!=image+kDecoyVtable)Log("JET doll %ls: %p is no Decoy: deleted",sgo,d);
        else {
            reinterpret_cast<SetTeamFn>(image+kSetTeam)(d,kTeamDecoy,true);
            const DWORD frames=lifeSec<0x1000000 ? lifeSec*60 : 0x3C000000;
            reinterpret_cast<DecoySetupFn>(image+kDecoySetup)(d,dolls[i].m,kDollHp,static_cast<std::int32_t>(frames));
            const ObjRef child=ObjRef::Of(d);
            if(PvpInheritSupport(ObjRef::Of(v),&child,1)) {
                dolls[i].obj=d;dolls[i].ctrl=child.ctrl;kept=true;
                doll::Begin(dolls[i].talk,doll::kKinds[pick.kind].voice,GameMs(),doll::Rand01(talkRng));
                Log("JET doll %ls (%p) on drone %p",sgo,d,v);
            }
        }
    } __except(FaultLog("JET doll setup",GetExceptionInformation())){}
    if(!kept) __try {
        if(At<const void*>(d,0)==image+kDecoyVtable)Put<const void*>(d,kDecoyFollow,nullptr);
        PvpForgetSupportObject(ObjRef::Of(d));
        reinterpret_cast<DeleteFn>(image+kDelete)(d);
    } __except(FaultLog("JET doll rollback",GetExceptionInformation())){}
    return kept;
}

// Doll `i` deleted (if it is still the one made), after it stops following the plugin's matrix.
void DollFree(int i) noexcept {
    if(i<0 || i>=kMaxJets)return;
    Doll& d=dolls[i];
    DollHush(d);
    unsigned char* const o=d.obj;
    d.obj=nullptr;
    if(!o)return;
    PvpForgetSupportObject(ObjRef{o,d.ctrl});
    __try {
        if(Readable(o,kDecoyFollow+8) && At<const void*>(o,0)==image+kDecoyVtable && At<const void*>(o,kSelfCtrl)==d.ctrl &&
           !(o[kObjFlags]&kObjDeleted)) {
            Put<const void*>(o,kDecoyFollow,nullptr);
            reinterpret_cast<DeleteFn>(image+kDelete)(o);
        }
    } __except(FaultLog("JET doll delete",GetExceptionInformation())){}
}

// Every doll posed under its drone, once a game frame (jet.cpp Sweep), whoever moves the drone this frame: the plugin's
// NPC flight (JetFrame), the player's (playerjet_board.inc HoverDone), its catch or hail, or nobody (no pilot, the
// player got out, a copy flown on another machine), the drone then pushed, rammed or falling. The doll is posed by the
// drone's own matrix, never by the flight step: posed from the flight steps (each called DollFrame) a drone moved
// without one (bumped, falling with its seat empty, 2026-10-09 "人偶无人机，被碰到的时候会把人偶和无人机分开")
// left its doll hanging where the last step put it.
void DollsFollow() noexcept {
    for(int i=0;i<kMaxJets;++i) {
        if(!dolls[i].obj || !Alive(jets[i].ref))continue;
        const unsigned char* const v=jets[i].Vehicle();
        DollPose(i,v,GroundClearance(reinterpret_cast<const float*>(v+kPosition)));
    }
}

// The plugin's dolls' lines, once a game frame (jet.cpp Sweep, after DollsFollow: heard where the doll was just posed):
// started and ended on their timing (doll_logic.h), each heard at its doll; a doll gone on its own (shot down, its life
// out) silenced, its entry still DollFree's.
void DollVoices(ULONGLONG ms) noexcept {
    for(Doll& d:dolls) {
        if(d.talk.group<0)continue;
        if(!d.obj || !DollStands(d)){DollHush(d);continue;}
        doll::Talk& t=d.talk;
        switch(doll::Step(t,ms)) {
        case doll::Do::close:
            dollvoice::Close(t.voice);
            doll::Ended(t,ms,doll::Rand01(talkRng));
            break;
        case doll::Do::start:
            if(dollvoice::There(t.group)) {
                const int line=doll::Line(t,doll::kVoiceClips[t.group],doll::Rand01(talkRng));
                const int voice=dollvoice::Open(t.group,line);
                if(voice>=0)doll::Started(t,voice,line,ms,dollvoice::Seconds(t.group,line));
            }
            break;
        case doll::Do::nothing: break;
        }
        if(t.playing)dollvoice::Place(t.voice,d.m+12);
    }
}

// The mission's end: the dolls went with it; their voices stop.
void ResetDolls() noexcept {
    for(auto& d:dolls){DollHush(d);PvpForgetSupportObject(ObjRef{d.obj,d.ctrl});d.obj=nullptr;d.ctrl=nullptr;}
}

bool PreloadDolls(void* mgr,bool dollBody) noexcept {
    if(!dollOk || !dollBody)return false;
    for(const doll::Kind& k:doll::kKinds)
        for(int look=0;look<k.looks;++look)
            reinterpret_cast<void(*)(void*,const wchar_t*,std::int32_t,std::int32_t)>(image+kPreload)(mgr,k.sgo[look],2,-1);
    return true;
}

bool InstallDolls() noexcept {
    dollOk=Matches(kDecoySetup,kDecoySetupSig,sizeof(kDecoySetupSig)) && Readable(image+kDecoyParamVtable,8) && Readable(image+kDecoyVtable,8);
    return dollOk;
}
}  // namespace jet
bool CarrierSupportSlotAvailable(const ObjRef& parent,unsigned slot) noexcept {
    __try {return jet::CarrierSupportSlotAvailableImpl(parent,slot);} __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
int ApplyCarrierSupportRecall(const ObjRef& parent) noexcept {
    if(InSession() && !OnlineHostOnly())return 0;
    __try {return jet::ApplyCarrierSupportRecallImpl(parent,GameMs());} __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
bool ReserveCarrierSupportDrone(const ObjRef& parent,unsigned slot,std::uint64_t token) noexcept {
    __try {return jet::ReserveCarrierSupportDroneImpl(parent,slot,token);} __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool ConfirmCarrierSupportDrone(const ObjRef& parent,unsigned slot,std::uint64_t token) noexcept {
    __try {return jet::ConfirmCarrierSupportDroneImpl(parent,slot,token);} __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
void CancelCarrierSupportTransaction(std::uint64_t token) noexcept {
    if(!token || token==kCarrierDroneRequestQueued)return;
    __try {
        // Entries hold weak identities. No native object/driver/source access is permitted in this teardown path.
        for(auto& carrier:jet::jets) {
            if(!carrier.ref || jet::KindOf(carrier).weapon!=jet::Weapon::drones)continue;
            for(unsigned slot=0;slot<jet::kCarrierDrones;++slot)
                if(carrier.carrier.transaction[slot].token==token)
                    jet::CancelCarrierSupportDroneImpl(carrier.ref,slot,token);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
bool CancelCarrierSupportDrone(const ObjRef& parent,unsigned slot,std::uint64_t token) noexcept {
    __try {return jet::CancelCarrierSupportDroneImpl(parent,slot,token);} __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
}  // namespace crew
