// The squads' transports (transport.h; the rules and the user's words: transport_logic.h).
//  - Pairs: a squad (its top NPC) and its vehicle. Made by the map's BOARD (npcai.cpp), a crewed APC / truck's delivery
//    and a helicopter assault (support_dispatch.cpp TransportDeliver). Let go when either is gone, on WITHDRAW, when the
//    squad joins another (npcai.cpp Succeed), at a new mission, and when a support delivery's trip ends at rest (its
//    vehicle then goes back: Trip::leave, 2026-10-10 "载具送过来以后就会直接回去").
//    A point order goes by the vehicle only for a squad aboard it (2026-10-10: the far-order ride, which held a squad on
//    foot in place while a vehicle came for it, was removed: "站原地冷暴力我").
//  - Trips: one a vehicle at a time, carrying up to kRiders of its paired squads (a 12-soldier platoon is three), each with
//    the order it carries out once off. The vehicle comes for them (pickup) or they walk to an empty one, they board, it
//    goes (a ground vehicle along a ground route: GroundNavigate, as a support vehicle comes in; a helicopter's ferry:
//    heli.cpp HeliFerry), stops / lands short of the order's point, they get off, it waits there.
//  - Drops: a transport plane's passengers jump over its point one after another (a stick); a support helicopter's go
//    down from its hover over the drop point (Trip::hover, Act::rope). Each comes down by class (transport_logic.h
//    DescentOf, JumpFrame): a canopy over a Ranger / an Air Raider out of a plane (playerjet.cpp ChuteCanopyMake, the
//    fall held as the player's parachute holds it), a rope under the helicopter for them out of a helicopter (RopeMake),
//    a Wing Diver's own jets (TransportJumperIntent), a Fencer's free fall onto his feet.
// No soldier or vehicle is made or teleported here: the soldiers board and get off by the stock ride (npcai.cpp), the
// vehicles are driven / flown by their NPC drivers through the plugin's own controllers.
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "heli.h"
#include "drivegear.h"
#include "jet.h"
#include "playerjet.h"
#include "transport.h"
#include "transport_logic.h"
#include "npcai.h"
#include "mapcmd.h"
#include "body506.h"
#include "ground_navigation.h"
#include "online_authority.h"
#include "layout.h"
#include "memory.h"
#include "origin_shift.h"
#include "lazy_rows.h"
#include <cmath>
#include <cstring>

namespace crew {
bool SupportWithdrawVehicle(const void* vehicle) noexcept;   // support_dispatch.cpp: a support vehicle sent off the field
bool SupportWithdrawable(const void* vehicle) noexcept;      // ...whether it is one (this machine's support vehicle, live)
namespace {
using transport::Act;
using transport::Carrier;
using transport::Phase;
// kDrops: one a deployment (support_dispatch.cpp kDeployments): a plane with no drop would fly its call with its soldiers
// aboard and never let them out.
constexpr int kPairs=32,kTrips=8,kRiders=4,kDrops=16,kJumpers=32,kDropTops=16,kRopes=8,kRopesPerHeli=2;
constexpr ULONGLONG kBoardEveryMs=2000,kUnloadEveryMs=1500,kWalkEveryMs=3000,kLogMs=2000;
constexpr ULONGLONG kJumpMostMs=180000;              // a jump not down after this long is let go
constexpr float kChuteSink=6.0f,kChuteBleed=0.6f;    // as the player's parachute (playerjet.cpp EjectTick)
constexpr float kChuteLand=1.5f;
constexpr float kHeliBeside=25.0f;                   // m from the squad a helicopter lands to pick it up
constexpr float kVehicleHold=1.0f;                   // m: a held vehicle's route post radius (npcpost.cpp)
// The soldier's walk controller (playerjet.cpp: kHumanVel, kHumanSupport).
constexpr std::size_t kHumanVel=0x6B0,kHumanSupport=0x711;
// The soldier's intent block (docs/notes/npc-ai-design.md §3.1): the jump pressed this frame / held.
constexpr std::size_t kIntentJumpPress=0xD76,kIntentJumpHold=0xD77;
// A rope: kRopeShare m (level) from where a jumper got out it is his (else a new one, kRopesPerHeli a helicopter); its top
// kRopeTop m over the helicopter's origin; gone kRopeKeepMs after its last use.
constexpr float kRopeShare=3.0f,kRopeTop=1.0f;
constexpr ULONGLONG kRopeKeepMs=3000;

// `temp`: the auto ride's (AutoTick: a vehicle borrowed for one trip, nobody's or its own), let go with its trip (EndTrip,
// LeaveTrips) so the vehicle is free for the next squad's (NpcAutoCarriers); a pairing of the player's (TransportPair)
// stays until WITHDRAW.
struct Pair { ObjRef top,vehicle; bool temp; };
struct TripRider { ObjRef top; mapcmd::Command after; };
struct Trip {
    ObjRef vehicle;
    transport::Trip t;
    TripRider riders[kRiders];
    int count;
    float sample[3];ULONGLONG sampleAt;float speed;
    ULONGLONG actAt,loggedAt;
    Act last;
    npc::navigation::State nav;
    bool leave;   // a support delivery: once over, the vehicle goes back (SupportWithdrawVehicle), unpaired
    // The auto ride's (AutoTick): `chase` the squad walks on to its order while its vehicle comes for it (nobody stands
    // waiting: 2026-10-10 「站原地冷暴力我」); `held` it was stopped once the vehicle came within kChaseHold x its reach, so
    // the last of the pickup (a landing beside them, the stop) has a still squad to meet.
    bool chase,held;
};
// The auto ride's orders of this frame (TransportAutoRide), weighed together at the next TransportTick (AutoTick).
struct AutoAsk { ObjRef top; mapcmd::Command c; };
constexpr float kChaseHold=2.0f;
// `wayLogged`: its way out of the plane logged (the drift StickLead assumes, transport_logic.h kJumpInherit).
// `descent`: how it comes down (DescentOf); `carrier`: what it jumped from; `burning`: a Wing Diver's jets on, `pressed`:
// their jump pressed since (TransportJumperIntent); `rope`: the rope it goes down (index into ropes, -1 none yet).
struct Jumper { ObjRef human,canopy,carrier; ULONGLONG at; transport::Descent descent; bool wayLogged,burning,pressed;
                int rope; };
// A helicopter's rope: the object (empty when not made: not installed; the descent goes on all the same), the helicopter it
// hangs from, its place off the helicopter's origin (level), its last use.
struct Rope { ObjRef obj,heli; float off[2]; ULONGLONG used; bool on; };
// tops: the squads that jumped, by identity (a squad's top killed on the way down may be freed and its memory reused
// before the stick ends: a bare pointer would hand the guard order to whatever lives there then).
// `seen` / `seenAt`: the plane's place last frame (its way: StickStarts).
struct Drop { ObjRef plane; float target[3]; int jumped; ULONGLONG lastJump; ObjRef tops[kDropTops]; int topCount;
              float seen[3]; ULONGLONG seenAt; };
Pair pairs[kPairs]{};
LazyRows<Trip,kTrips> trips;   // heap from the first trip (plugin_image_size_guard: no image table)
Drop drops[kDrops]{};
Jumper jumpers[kJumpers]{};
Rope ropes[kRopes]{};
AutoAsk asks[transport::kAutoSquads]{};
int askCount=0;
// The room's origin moved: the trips' and sticks' points, their last samples and the orders waiting move with it; a trip's
// route is planned again from where it now is.
OriginShiftHook originShift([](const float* off) noexcept {
    for(Trip& t:trips)if(t.count>0) {
        AddOffset(t.t.drop,off);
        if(t.sampleAt)AddOffset(t.sample,off);
        for(int i=0;i<t.count && i<kRiders;++i)AddOffset(t.riders[i].after.at,off);
        t.nav.initialized=false;
    }
    for(Drop& d:drops)if(d.plane) {
        AddOffset(d.target,off);
        if(d.seenAt)AddOffset(d.seen,off);
    }
    for(int i=0;i<askCount;++i)AddOffset(asks[i].c.at,off);
});
transport::Tuning tuning{};
Jumper* FreeJumper() noexcept;
int NextJumper(unsigned char* vehicle) noexcept;
void DropAsk(const void* top) noexcept;

using objref::Alive;
const float* Pos(const void* o) noexcept { return reinterpret_cast<const float*>(static_cast<const unsigned char*>(o)+kPosition); }
unsigned char* Vehicle(const ObjRef& r) noexcept { return static_cast<unsigned char*>(const_cast<void*>(r.obj)); }
bool Transportable(const void* v) noexcept {
    auto* vehicle=const_cast<unsigned char*>(static_cast<const unsigned char*>(v));
    if(!vehicle || !Readable(vehicle,kSeatCount+8) || vehicle[kDead] || IsJet(vehicle) ||
       !(IsHelicopter(vehicle) || NpcDrivable(vehicle)))return false;
    const unsigned seats=SeatCount(vehicle);
    for(unsigned i=1;i<seats && i<edf::kMaxSeats;++i)
        if(At<std::uint64_t>(SeatAt(vehicle,i),kSeatWeaponCount)==0)return true;
    return false;
}
Carrier CarrierOf(const void* v) noexcept { return IsHelicopter(v) ? Carrier::heli : Carrier::ground; }
float Standoff(Carrier c) noexcept { return c==Carrier::heli ? tuning.heliStandoff : tuning.groundStandoff; }

Pair* PairOf(const void* top) noexcept {
    for(auto& p:pairs)if(p.top && p.top.Is(top))return &p;
    return nullptr;
}
Trip* TripOf(const void* v) noexcept {
    for(auto& t:trips)if(t.count>0 && t.vehicle.Is(v))return &t;
    return nullptr;
}
TripRider* RiderOf(Trip& t,const void* top) noexcept {
    for(int i=0;i<t.count;++i)if(t.riders[i].top.Is(top))return &t.riders[i];
    return nullptr;
}
void Hold(unsigned char* v) noexcept { NpcPrepareVehicleRoutePost(v,Pos(v),kVehicleHold); }
// The auto ride's pairs to `vehicle` (of squad `top`; nullptr: any) let go: its trip is over or the squad left it. By the
// reference itself (the vehicle may be gone: nothing read through it).
void UnpairAuto(const void* top,const ObjRef& vehicle) noexcept {
    for(auto& p:pairs) {
        if(!p.temp || p.vehicle.obj!=vehicle.obj || p.vehicle.ctrl!=vehicle.ctrl || (top && p.top.obj!=top))continue;
        Log("TRANSPORT squad %p: the auto ride's v=%p let go",p.top.obj,vehicle.obj);
        p=Pair{};
    }
}

// Every soldier still in a seat of `v` past the driver's put off (the stock get-off, npcai.cpp NpcMoveSeat; a player is
// never kicked: NpcCanYieldSeat). Returns how many are left in those seats. A delivery's squad need not be on its trip
// any more when the trip ends (LeaveTrips: an engage / stop / passenger-only DISMOUNT, a merge took it off the list while
// it was still aboard): the vehicle must not take them home, where Retire / WithdrawGround delete whoever is seated.
int PassengersOff(unsigned char* v) noexcept {
    int left=0;
    for(unsigned seat=1;seat<SeatCount(v);++seat) {
        unsigned char* const s=SeatAt(v,seat);
        if(At<std::uint64_t>(s,kSeatWeaponCount)>0 || SeatRider(s)!=Rider::other || !IsSoldierClass(At<const void*>(s,kSeatRider)))continue;
        if(!NpcMoveSeat(v,seat,-1))++left;
    }
    return left;
}

// The trip's end: each rider takes its order on foot (`off`: the riding ones get off first, when the vehicle is at rest),
// the vehicle waits where it is (a helicopter's ferry ends: it guards the drop point).
void EndTrip(Trip& t,bool off,const char* why) noexcept {
    unsigned char* const v=Alive(t.vehicle) ? Vehicle(t.vehicle) : nullptr;
    for(int i=0;i<t.count;++i) {
        const TripRider& r=t.riders[i];
        if(!Alive(r.top))continue;
        if(off && v)NpcSquadDisembark(r.top.obj,v);
        NpcSquadSetOrder(r.top.obj,r.after,false);
    }
    // A hovering delivery whose riders are all out (down its ropes) need not land to go back; one that ends any other way
    // in the air (an order, a succession) is not at rest: nobody is put out of it up there.
    const bool hoverDone=v && t.t.hover && t.t.phase==Phase::unloading && NextJumper(v)<0;
    const bool still=v && (t.t.carrier==Carrier::heli ? HeliGrounded(v) || hoverDone : t.speed<=tuning.stopped);
    int left=0;
    if(v && t.leave && still) {
        // Nobody may go back with it: the riders still listed get off, and so does anyone else in a seat past the
        // driver's (a squad that left the trip while aboard is no longer listed here: LeaveTrips).
        for(int i=0;i<t.count;++i)if(Alive(t.riders[i].top))NpcSquadDisembark(t.riders[i].top.obj,v);
        left=PassengersOff(v);
        if(left)Log("TRANSPORT v=%p delivered, but %d still aboard will not get off: it stays",t.vehicle.obj,left);
    }
    if(v && t.leave && still && !left) {
        // The delivery is over and its seats past the driver's are empty: the pairs to it go and it leaves the field (a
        // helicopter flies off, a truck drives back to its entry; Retire / WithdrawGround remove it out there with its
        // own crew).
        for(auto& p:pairs)if(p.vehicle.Is(v))p=Pair{};
        if(SupportWithdrawVehicle(v))Log("TRANSPORT v=%p delivered: it goes back",t.vehicle.obj);
        else if(t.t.carrier==Carrier::heli){HeliFerry(v,nullptr,false);HeliStartLeaving(v);}
        else Hold(v);
    } else if(v) {
        if(t.t.carrier==Carrier::heli) {
            HeliFerry(v,nullptr,false);
            const float* at=t.t.phase==Phase::pickup || t.t.phase==Phase::boarding ? Pos(v) : t.t.drop;
            HeliCommand(v,mapcmd::Command{mapcmd::Order::guard,{at[0],at[1],at[2]}});
        } else Hold(v);
    }
    Log("TRANSPORT v=%p trip over (%s): %d squad(s) on with their orders",t.vehicle.obj,why,t.count);
    UnpairAuto(nullptr,t.vehicle);
    t.count=0;t.t=transport::Trip{};t.leave=false;
}

transport::View ViewOf(Trip& t,ULONGLONG ms) noexcept {
    transport::View view{};
    view.ms=ms;
    view.vehicleLive=Alive(t.vehicle);
    if(!view.vehicleLive){view.squadLive=false;return view;}
    unsigned char* const v=Vehicle(t.vehicle);
    const float* vp=Pos(v);
    int alive=0,aboard=0;float farthest=0.0f;
    for(int i=0;i<t.count;++i) {
        SquadSeats s{};
        if(!Alive(t.riders[i].top) || !NpcSquadSeats(t.riders[i].top.obj,v,&s))continue;
        alive+=s.alive-s.crew;aboard+=s.aboard-s.crew;
        if(s.onFoot>0){const float d=transport::Level(Pos(t.riders[i].top.obj),vp);if(d>farthest)farthest=d;}
    }
    view.squadLive=alive>0;
    view.aboardAny=aboard>0;view.aboardAll=alive>0 && aboard==alive;
    view.squadToVehicle=farthest;
    view.vehicleToDrop=transport::Level(vp,t.t.drop);
    if(t.sampleAt && ms>t.sampleAt) {
        const float dt=static_cast<float>(ms-t.sampleAt)*0.001f;
        const float d[3]={vp[0]-t.sample[0],vp[1]-t.sample[1],vp[2]-t.sample[2]};
        const float now=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2])/dt;
        t.speed+=(now-t.speed)*0.3f;
    }
    std::memcpy(t.sample,vp,12);t.sampleAt=ms;
    view.speed=t.speed;
    view.grounded=t.t.carrier==Carrier::heli ? HeliGrounded(v) : true;
    if(t.t.carrier==Carrier::heli && t.t.hover) {
        const float clear=GroundClearance(vp);
        view.hovering=transport::Hovering(view.vehicleToDrop,view.speed,clear==kNoGround ? -1.0f : clear);
        for(const auto& j:jumpers) {
            if(j.descent==transport::Descent::rope && j.carrier.Is(v) && Alive(j.human)) {
                view.ropeOccupied=true;
                break;
            }
        }
    }
    view.driven=NpcDriver(v);
    return view;
}

// The ground vehicle on its route to `goal` (stopping within `arrive` m): the route's next corner its post, else held.
void Drive(Trip& t,unsigned char* v,const float* goal,float arrive,ULONGLONG ms) noexcept {
    float waypoint[3];
    const auto path=GroundNavigate(t.nav,Pos(v),goal,arrive,ms,waypoint,GroundVehicleProfile());
    if(path==npc::navigation::Result::moving)NpcPrepareVehicleRoutePost(v,waypoint,kVehicleHold);
    else Hold(v);   // arrived, still searching or no route: it waits (never a straight line through a wall)
}

// The vehicle's top speed for the auto ride's estimate: a helicopter's as the plugin flies it, a ground vehicle's native
// top gear.
float TopSpeedOf(const void* v) noexcept { return IsHelicopter(v) ? HeliTopSpeed(v) : VehicleTopSpeed(v); }
// The squad's pace on foot (m/s, its slowest member's: WalkSpeed); 0: some of it not on foot, or nobody.
float SquadPace(const void* top) noexcept {
    ObjRef member[16];const int n=NpcSquadMembers(top,member,16);
    float pace=0.0f;
    for(int i=0;i<n;++i) {
        if(!Alive(member[i]))continue;
        if(!HumanOnFoot(static_cast<const unsigned char*>(member[i].obj)))return 0.0f;
        const float w=transport::WalkSpeed(NpcSoldierClass(member[i].obj));
        if(pace<=0.0f || w<pace)pace=w;
    }
    return pace;
}
// The auto ride's candidate `v` for a squad at `sp` ordered to `target` (transport_logic.h Option).
transport::Option OptionOf(const void* v,const float* sp,const float* target,bool driven) noexcept {
    transport::Option o;
    o.carrier=CarrierOf(v);o.toSquad=transport::Level(Pos(v),sp);o.toTarget=transport::Level(Pos(v),target);
    o.top=TopSpeedOf(v);o.driven=driven;
    return o;
}
// The auto ride's vehicle near the squad it came for, which walked on meanwhile: weighed again from where the squad is
// now. Still worth it: the drop point anew from there (the one from where the vehicle set out may lie behind them: it
// would drive back) and the pickup's limit by what is left of the margin (PickupBudget). False: riding no longer pays
// (they got near their point by now): they walk on.
bool ReweighChase(Trip& t,unsigned char* v,ULONGLONG ms) noexcept {
    const TripRider& r=t.riders[0];
    if(!Alive(r.top))return true;
    const float* sp=Pos(r.top.obj);
    const float pace=SquadPace(r.top.obj);
    const transport::Option o=OptionOf(v,sp,r.after.at,true);
    const float toTarget=transport::Level(sp,r.after.at);
    const float budget=pace>0.0f ? transport::PickupBudget(o,toTarget,pace,Standoff(o.carrier)) : 0.0f;
    if(!(budget>0.0f)) {
        Log("TRANSPORT v=%p by the squad it came for, %.0f m from its point now: riding no longer pays, they walk on",v,toTarget);
        return false;
    }
    transport::DropPoint(sp,r.after.at,Standoff(o.carrier),t.t.drop);
    const std::uint64_t age=ms>=t.t.since ? ms-t.t.since : 0;
    t.t.pickupMs=age+static_cast<std::uint64_t>(budget*1000.0f);
    Log("TRANSPORT v=%p by the squad it came for, %.0f m from its point: drop anew (%.0f,%.0f), pickup %.0f s more at most",v,
        toTarget,t.t.drop[0],t.t.drop[2],budget);
    return true;
}

void Act1(Trip& t,Act a,const transport::View& view,ULONGLONG ms) noexcept {
    unsigned char* const v=Vehicle(t.vehicle);
    const bool heli=t.t.carrier==Carrier::heli;
    const bool fresh=a!=t.last;
    t.last=a;
    switch(a) {
    case Act::comeTo: {
        const TripRider* farthest=nullptr;float d=-1.0f;
        for(int i=0;i<t.count;++i)if(Alive(t.riders[i].top)) {
            const float e=transport::Level(Pos(t.riders[i].top.obj),Pos(v));
            if(e>d){d=e;farthest=&t.riders[i];}
        }
        if(!farthest)return;
        const float* sp=Pos(farthest->top.obj);
        if(view.driven && t.chase && !t.held && view.squadToVehicle<=kChaseHold*transport::ReachOf(t.t.carrier,tuning)) {
            t.held=true;   // the vehicle all but there: they stop where they are for it (they walked on until now)
            if(!ReweighChase(t,v,ms)) {
                for(int i=0;i<t.count;++i)if(Alive(t.riders[i].top))DropAsk(t.riders[i].top.obj);
                EndTrip(t,false,"riding no longer pays");   // each on with its order on foot; the auto pair let go
                return;
            }
            for(int i=0;i<t.count;++i)if(Alive(t.riders[i].top)) {
                const float* rp=Pos(t.riders[i].top.obj);
                NpcSquadSetOrder(t.riders[i].top.obj,mapcmd::Command{mapcmd::Order::guard,{rp[0],rp[1],rp[2]}},true);
            }
            Log("TRANSPORT v=%p %.0f m from the squad it comes for: they stop for it",v,view.squadToVehicle);
        }
        if(view.driven) {
            if(heli) {   // down beside the squad, on its side of it
                float dir[3]={Pos(v)[0]-sp[0],0.0f,Pos(v)[2]-sp[2]};
                const float l=std::hypot(dir[0],dir[2]);
                if(l>1.0f){dir[0]/=l;dir[2]/=l;}else{dir[0]=1.0f;dir[2]=0.0f;}
                const float spot[3]={sp[0]+dir[0]*kHeliBeside,sp[1],sp[2]+dir[2]*kHeliBeside};
                HeliFerry(v,spot,true);
            } else Drive(t,v,sp,tuning.groundReach*0.5f,ms);
        } else if(fresh || ms-t.actAt>kWalkEveryMs) {   // nobody to drive it: they walk to it
            t.actAt=ms;
            const float* vp=Pos(v);
            for(int i=0;i<t.count;++i)if(Alive(t.riders[i].top))
                NpcSquadSetOrder(t.riders[i].top.obj,mapcmd::Command{mapcmd::Order::move,{vp[0],vp[1],vp[2]}},true);
        }
        return;
    }
    case Act::board:
        if(heli)HeliFerry(v,Pos(v),true);else Hold(v);
        if(fresh || ms-t.actAt>kBoardEveryMs) {
            t.actAt=ms;
            for(int i=0;i<t.count;++i)if(Alive(t.riders[i].top)) {
                const float* sp=Pos(t.riders[i].top.obj);
                NpcSquadSetOrder(t.riders[i].top.obj,mapcmd::Command{mapcmd::Order::guard,{sp[0],sp[1],sp[2]}},true);   // no walking off
                NpcSquadBoardVehicle(t.riders[i].top.obj,v);
            }
        }
        return;
    case Act::goTo:
        if(heli)HeliFerry(v,t.t.drop,false);else Drive(t,v,t.t.drop,tuning.groundArrive,ms);
        return;
    case Act::land:
        HeliFerry(v,t.t.drop,true);
        return;
    case Act::unload:
        if(heli)HeliFerry(v,Pos(v),true);else Hold(v);
        if(fresh || ms-t.actAt>kUnloadEveryMs) {
            t.actAt=ms;
            for(int i=0;i<t.count;++i)if(Alive(t.riders[i].top))NpcSquadDisembark(t.riders[i].top.obj,v);
        }
        return;
    case Act::hover:
        HeliFerry(v,t.t.drop,false,transport::kRopeHeight);
        return;
    case Act::rope:
        HeliFerry(v,t.t.drop,false,transport::kRopeHeight);
        if(fresh || ms-t.actAt>=transport::kRopeEveryMs) {
            const int seat=NextJumper(v);
            Jumper* const slot=seat>=0 ? FreeJumper() : nullptr;
            if(!slot)return;   // every place taken by those still coming down: the next waits for one
            auto* h=At<unsigned char*>(SeatAt(v,static_cast<unsigned>(seat)),kSeatRider);
            if(!NpcMoveSeat(v,static_cast<unsigned>(seat),-1)){t.actAt=ms;return;}
            t.actAt=ms;
            const auto descent=transport::DescentOf(NpcSoldierClass(h),true);
            *slot=Jumper{ObjRef::Of(h),{},t.vehicle,ms,descent,false,false,false,-1};
            Log("TRANSPORT v=%p hovering %.0f m from the drop: %p (seat %d) goes down (%s)",v,view.vehicleToDrop,h,seat,
                transport::kDescentNames[static_cast<int>(descent)]);
        }
        return;
    case Act::settle:
        // No hover came about (or they did not get down in time): it lands them as any other trip.
        Log("TRANSPORT v=%p no hover for the ropes (%s): it lands them",v,t.t.phase==Phase::unloading ? "too slow" : "never held");
        t.t.hover=false;t.t.phase=Phase::landing;t.t.since=ms;t.last=Act::none;
        HeliFerry(v,t.t.drop,true);
        return;
    case Act::release: EndTrip(t,false,"done");return;
    case Act::abort: EndTrip(t,view.aboardAny && (heli ? view.grounded : view.speed<=tuning.stopped),"cannot go on");return;
    default: return;
    }
}

void TripFrame(Trip& t,ULONGLONG ms) noexcept {
    if(Alive(t.vehicle) && !IsOnlineAuthority(t.vehicle.obj))return;   // driven on another machine: its trip is that one's
    const transport::View view=ViewOf(t,ms);
    const Phase was=t.t.phase;
    const transport::Step step=transport::Advance(t.t,view,tuning);
    if(step.next!=was && step.act!=Act::release && step.act!=Act::abort) {
        t.t.phase=step.next;t.t.since=ms;
        Log("TRANSPORT v=%p %s -> %s (%.0f m to the drop, %d squad(s), aboard %s)",t.vehicle.obj,transport::kPhaseNames[static_cast<int>(was)],
            transport::kPhaseNames[static_cast<int>(step.next)],view.vehicleToDrop,t.count,view.aboardAll ? "all" : view.aboardAny ? "some" : "none");
    }
    if(!view.vehicleLive){EndTrip(t,false,"the vehicle is gone");return;}
    Act1(t,step.act,view,ms);
    if(t.count>0 && Cfg().debug && ms-t.loggedAt>kLogMs) {
        t.loggedAt=ms;
        Log("TRANSPORT v=%p %s act=%s drop %.0f m, squad %.0f m, %.1f m/s%s%s",t.vehicle.obj,transport::kPhaseNames[static_cast<int>(t.t.phase)],
            transport::kActNames[static_cast<int>(step.act)],view.vehicleToDrop,view.squadToVehicle,view.speed,
            view.grounded ? " grounded" : "",view.driven ? "" : " (no driver)");
    }
}

// A trip for `v` with rider `top` (its order `after`): a new one, or `top` joining the vehicle's trip under way while it
// still gathers (or riding it already). False: the vehicle is busy elsewhere.
// The trip's drop point for `after` (the vehicle where it is now) and the phase it goes on in from there.
void Aim(Trip& t,unsigned char* v,const mapcmd::Command& after,ULONGLONG ms) noexcept {
    transport::DropPoint(Pos(v),after.at,Standoff(t.t.carrier),t.t.drop);
    t.t.pickupMs=0;
    const transport::View view=ViewOf(t,ms);
    t.t.phase=transport::Begin(t.t.carrier,view,tuning);t.t.since=ms;t.last=Act::none;
}

bool StartOrJoin(unsigned char* v,const void* top,const mapcmd::Command& after,bool aboard,ULONGLONG ms) noexcept {
    if(Trip* t=TripOf(v)) {
        if(TripRider* r=RiderOf(*t,top)) {   // a new order for a squad on it: the trip goes there instead
            r->after=after;Aim(*t,v,after,ms);
            Log("TRANSPORT v=%p squad %p re-ordered: drop (%.0f,%.0f), %s",v,top,t->t.drop[0],t->t.drop[2],
                transport::kPhaseNames[static_cast<int>(t->t.phase)]);
            return true;
        }
        const bool gathering=t->t.phase==Phase::pickup || t->t.phase==Phase::boarding;
        if(t->count>=kRiders || !(gathering || aboard))return false;
        t->riders[t->count++]=TripRider{ObjRef::Of(top),after};
        Log("TRANSPORT v=%p squad %p joins its trip (%s)",v,top,transport::kPhaseNames[static_cast<int>(t->t.phase)]);
        return true;
    }
    if(!trips.Allocate("TRANSPORT trips"))return false;
    Trip* t=nullptr;
    for(auto& row:trips)if(row.count==0){t=&row;break;}
    if(!t){Log("TRANSPORT trips full (%d): squad %p walks",kTrips,top);return false;}
    t->vehicle=ObjRef::Of(v);t->count=1;t->riders[0]=TripRider{ObjRef::Of(top),after};t->leave=false;
    t->sampleAt=0;t->speed=0.0f;t->actAt=0;t->loggedAt=0;t->last=Act::none;t->nav.initialized=false;t->chase=t->held=false;
    t->t=transport::Trip{};t->t.carrier=CarrierOf(v);
    Aim(*t,v,after,ms);
    Log("TRANSPORT v=%p (%s) trip for squad %p to (%.0f,%.0f,%.0f): drop (%.0f,%.0f), %s",v,t->t.carrier==Carrier::heli ? "heli" : "ground",
        top,after.at[0],after.at[1],after.at[2],t->t.drop[0],t->t.drop[2],transport::kPhaseNames[static_cast<int>(t->t.phase)]);
    return true;
}

void DropAsk(const void* top) noexcept {
    for(int i=0;i<askCount;++i)if(asks[i].top.Is(top)){asks[i]=asks[--askCount];asks[askCount]=AutoAsk{};return;}
}

void LeaveTrips(const void* top) noexcept {
    for(auto& t:trips)for(int i=0;i<t.count;++i)if(t.riders[i].top.Is(top)) {
        UnpairAuto(top,t.vehicle);
        t.riders[i]=t.riders[--t.count];
        if(t.count==0)EndTrip(t,false,"its squads took other orders");   // the vehicle waits where it is
        break;
    }
}

// --- The drop ---
// A rope's top: kRopeTop over its helicopter's origin, at its place off it.
void RopeTop(const Rope& r,float* top) noexcept {
    const float* hp=Pos(r.heli.obj);
    top[0]=hp[0]+r.off[0];top[1]=hp[1]+kRopeTop;top[2]=hp[2]+r.off[1];
}
// The rope for a jumper just out of helicopter `heli` at `p`: one of its within kRopeShare (level), else a new one there
// (kRopesPerHeli at most: then the nearest of its). -1: no place for one (it goes down all the same, onto where it got out).
int RopeFor(const ObjRef& heli,const float* p,ULONGLONG ms) noexcept {
    if(!Alive(heli))return -1;
    const float* hp=Pos(heli.obj);
    int nearest=-1,mine=0;float best=1e9f;
    for(int i=0;i<kRopes;++i) {
        const Rope& r=ropes[i];
        if(!r.on || !r.heli.Is(heli.obj))continue;
        ++mine;
        float top[3];RopeTop(r,top);
        const float d=transport::Level(top,p);
        if(d<best){best=d;nearest=i;}
    }
    if(nearest>=0 && (best<=kRopeShare || mine>=kRopesPerHeli)){ropes[nearest].used=ms;return nearest;}
    for(int i=0;i<kRopes;++i)if(!ropes[i].on) {
        Rope& r=ropes[i];
        r=Rope{};r.on=true;r.heli=heli;r.off[0]=p[0]-hp[0];r.off[1]=p[2]-hp[2];r.used=ms;
        float top[3];RopeTop(r,top);
        r.obj=RopeMake(top);
        Log("TRANSPORT rope %d under heli %p at (%.0f,%.0f,%.0f)%s",i,heli.obj,top[0],top[1],top[2],r.obj ? "" : " (not shown: EDF6VC_ROPE.SGO not made)");
        return i;
    }
    return nearest;
}
void RopeFrame(Rope& r,ULONGLONG ms) noexcept {
    if(!Alive(r.heli) || ms-r.used>kRopeKeepMs){RopeFree(r.obj);r=Rope{};return;}
    if(r.obj){float top[3];RopeTop(r,top);RopeMove(r.obj,top);}
}

void JumpFrame(Jumper& j,ULONGLONG ms) noexcept {
    if(!Alive(j.human) || !HumanOnFoot(static_cast<const unsigned char*>(j.human.obj)) || ms-j.at>kJumpMostMs) {
        ChuteCanopyFree(j.canopy);j=Jumper{};return;
    }
    auto* h=static_cast<unsigned char*>(const_cast<void*>(j.human.obj));
    const float* p=Pos(h);
    const float clear=GroundClearance(p);
    const float clearance=clear==kNoGround ? -1.0f : clear;
    if(ms-j.at>300 && transport::Landed(h[kHumanSupport]!=0,clearance,kChuteLand)) {
        ChuteCanopyFree(j.canopy);
        Log("TRANSPORT %s %p down at (%.0f,%.0f,%.0f) after %.1f s",transport::kDescentNames[static_cast<int>(j.descent)],h,p[0],p[1],p[2],
            static_cast<float>(ms-j.at)*0.001f);
        j=Jumper{};return;
    }
    float* const vel=reinterpret_cast<float*>(h+kHumanVel);
    if(!j.wayLogged){j.wayLogged=true;Log("TRANSPORT jumper %p (%s) out at %.0f m/s level, %.0f m/s down, %.0f m up",h,
                                          transport::kDescentNames[static_cast<int>(j.descent)],std::sqrt(vel[0]*vel[0]+vel[2]*vel[2]),-vel[1],clearance);}
    switch(j.descent) {
    case transport::Descent::canopy:
        transport::ChuteStep(vel,kChuteSink,kChuteBleed);
        if(!j.canopy && vel[1]<=0.0f)j.canopy=ChuteCanopyMake(p,vel);
        else if(j.canopy)ChuteCanopyMove(j.canopy,p,vel);
        return;
    case transport::Descent::hardLanding:
        transport::FreeFallStep(vel,kChuteBleed);
        return;
    case transport::Descent::jets: {
        // Her jets are her own flight (the intent TransportJumperIntent writes from this): only the plane's way is bled.
        const bool burn=transport::JetBurn(j.burning,vel[1],clearance,ms-j.at);
        if(burn && !j.burning)j.pressed=false;
        j.burning=burn;
        if(!burn)transport::DriftBleed(vel,kChuteBleed);
        return;
    }
    case transport::Descent::rope: {
        // The slot can be reused when the carrier is destroyed during a descent.
        if(j.rope>=0 && (!ropes[j.rope].on || !j.carrier.Is(ropes[j.rope].heli.obj)))j.rope=-1;
        if(j.rope<0)j.rope=RopeFor(j.carrier,p,ms);
        float anchor[3]={p[0],p[1],p[2]};
        if(j.rope>=0 && ropes[j.rope].on && Alive(ropes[j.rope].heli)){RopeTop(ropes[j.rope],anchor);ropes[j.rope].used=ms;}
        transport::RopeStep(vel,p,anchor);
        return;
    }
    }
}

// A free jumper's place: a soldier is let out only with one (with none it would fall without its canopy).
Jumper* FreeJumper() noexcept {
    for(auto& j:jumpers)if(!j.human)return &j;
    return nullptr;
}

// The plane's passengers (soldiers in its seats past the pilot's): the first one's seat, or -1.
int NextJumper(unsigned char* plane) noexcept {
    for(unsigned seat=1;seat<SeatCount(plane);++seat) {
        const auto* at=SeatAt(plane,seat);
        if(At<std::uint64_t>(at,kSeatWeaponCount)==0 && SeatRider(at)==Rider::other && IsSoldierClass(At<const void*>(at,kSeatRider)))
            return static_cast<int>(seat);
    }
    return -1;
}

void DropFrame(Drop& d,ULONGLONG ms) noexcept {
    if(!Alive(d.plane)){Log("TRANSPORT drop: its plane is gone (%d out)",d.jumped);d=Drop{};return;}
    unsigned char* const plane=Vehicle(d.plane);
    if(!IsOnlineAuthority(plane))return;
    const int seat=NextJumper(plane);
    if(seat<0) {
        if(d.jumped>0 || ms-d.lastJump>60000) {   // all out (or nobody aboard after a minute): off it goes, they guard the point
            // On along its line to its end off the map, deleted there (jet.cpp JetFerryDone); a plane flying no line withdraws.
            if(!JetFerryDone(plane))JetWithdrawNow(plane,"paratroopers out");
            for(int i=0;i<d.topCount;++i)
                if(Alive(d.tops[i]))NpcSquadSetOrder(d.tops[i].obj,mapcmd::Command{mapcmd::Order::guard,{d.target[0],d.target[1],d.target[2]}},false);
            Log("TRANSPORT drop over (%d out): the plane leaves",d.jumped);
            d=Drop{};
        }
        return;
    }
    const float* pp=Pos(plane);
    const float dist=transport::Level(pp,d.target);
    if(d.jumped==0) {
        // Its way from last frame's place; the point along and across its track (StickStarts).
        const float dt=d.seenAt && ms>d.seenAt ? static_cast<float>(ms-d.seenAt)*0.001f : 0.0f;
        const float way[2]={dt>0.0f ? (pp[0]-d.seen[0])/dt : 0.0f,dt>0.0f ? (pp[2]-d.seen[2])/dt : 0.0f};
        std::memcpy(d.seen,pp,12);d.seenAt=ms;
        const float speed=std::sqrt(way[0]*way[0]+way[1]*way[1]);
        if(!(speed>1.0f))return;
        const float to[2]={d.target[0]-pp[0],d.target[2]-pp[2]};
        const float along=(to[0]*way[0]+to[1]*way[1])/speed,across=(to[0]*way[1]-to[1]*way[0])/speed;
        int aboard=0;
        for(unsigned s=1;s<SeatCount(plane);++s)
            aboard+=SeatRider(SeatAt(plane,s))==Rider::other && IsSoldierClass(At<const void*>(SeatAt(plane,s),kSeatRider));
        if(!transport::StickStarts(along,across,speed,aboard,kChuteBleed))return;
        Log("TRANSPORT stick of %d starts %.0f m short of the point along the track, %.0f m off it, at %.0f m/s (lead %.0f m)",aboard,along,
            across,speed,transport::StickLead(speed,aboard,kChuteBleed));
    } else if(!transport::JumpNow(d.jumped,d.jumped+1,ms,d.lastJump))return;
    Jumper* const slot=FreeJumper();
    if(!slot)return;   // every place taken by those still coming down: the next waits for one
    auto* h=At<unsigned char*>(SeatAt(plane,static_cast<unsigned>(seat)),kSeatRider);
    const void* top=NpcSquadTopOf(h);
    if(!NpcMoveSeat(plane,static_cast<unsigned>(seat),-1)){d.lastJump=ms;return;}
    ++d.jumped;d.lastJump=ms;
    const auto descent=transport::DescentOf(NpcSoldierClass(h),false);
    *slot=Jumper{ObjRef::Of(h),{},d.plane,ms,descent,false,false,false,-1};
    bool known=false;for(int i=0;i<d.topCount;++i)known=known || d.tops[i].Is(top);
    if(top && !known && d.topCount<kDropTops)d.tops[d.topCount++]=ObjRef::Of(top);
    Log("TRANSPORT jump %d from plane %p (seat %d) %.0f m from the point (%s)",d.jumped,plane,seat,dist,
        transport::kDescentNames[static_cast<int>(descent)]);
}
// --- The auto ride (transport_logic.h Allocate; test site #45 4) ---
// A vehicle the auto ride may give squad `top`: a transport of this machine's, on no trip, paired with no other live squad.
bool Free(const void* v,const void* top) noexcept {
    if(!Transportable(v) || !IsOnlineAuthority(v) || TripOf(v))return false;
    for(const auto& p:pairs)if(p.vehicle.Is(v) && Alive(p.top) && !p.top.Is(top))return false;
    return true;
}
// The auto ride's pairing of squad `top` with `v` for one trip (Pair::temp): its own transport (the player's pairing)
// stays as it is.
bool PairAuto(const void* top,const void* v) noexcept {
    Pair* p=PairOf(top);
    if(p && Alive(p->vehicle) && !p->temp)return p->vehicle.Is(v);
    if(!Transportable(v))return false;
    if(!p)for(auto& row:pairs)if(!row.top || !Alive(row.top) || !Alive(row.vehicle)){p=&row;break;}
    if(!p){Log("TRANSPORT pairs full (%d): squad %p walks",kPairs,top);return false;}
    *p=Pair{ObjRef::Of(top),ObjRef::Of(v),true};   // no HeliKeep: borrowed for this trip only
    Log("TRANSPORT squad %p borrows v=%p (%s) for the trip",top,v,IsHelicopter(v) ? "heli" : "ground");
    return true;
}
// This frame's asks weighed together: each squad's walk against a ride in each vehicle it could take, the vehicles shared
// out (Allocate), the chosen ones paired and their trips begun with the squad walking on (Trip::chase).
void AutoTick(ULONGLONG ms) noexcept {
    if(askCount<=0)return;
    const int squads=askCount;
    AutoAsk ask[transport::kAutoSquads];
    for(int i=0;i<squads;++i)ask[i]=asks[i];
    for(auto& a:asks)a=AutoAsk{};
    askCount=0;
    const void* carrier[transport::kAutoCarriers]{};int carriers=0;
    float walk[transport::kAutoSquads],pace[transport::kAutoSquads],toTarget[transport::kAutoSquads];
    float ride[transport::kAutoSquads][transport::kAutoCarriers];
    transport::Option option[transport::kAutoSquads][transport::kAutoCarriers];
    for(int s=0;s<squads;++s) {
        walk[s]=transport::kNoRide;
        for(float& r:ride[s])r=transport::kNoRide;
        const void* top=ask[s].top.obj;
        pace[s]=toTarget[s]=0.0f;
        if(!Alive(ask[s].top) || !IsOnlineAuthority(top))continue;
        pace[s]=SquadPace(top);
        const float* sp=Pos(top);
        toTarget[s]=transport::Level(sp,ask[s].c.at);
        if(pace[s]<=0.0f || toTarget[s]<transport::kRideLeast)continue;   // aboard (TransportOrder's), or near: they walk
        walk[s]=transport::WalkEta(toTarget[s],pace[s]);
        // The player's pairing (not the auto ride's): only that vehicle, never one borrowed over it (a squad has one pair).
        const Pair* own=PairOf(top);
        const void* mine=own && Alive(own->vehicle) ? own->vehicle.obj : nullptr;
        const bool manual=mine && !own->temp;
        NpcCarrier found[transport::kAutoCarriers];
        const int got=NpcAutoCarriers(top,mine,found,transport::kAutoCarriers);
        for(int k=0;k<got;++k) {
            const void* v=found[k].vehicle;
            if((manual && v!=mine) || !Free(v,top))continue;
            int c=0;while(c<carriers && carrier[c]!=v)++c;
            if(c==carriers){if(carriers>=transport::kAutoCarriers)continue;carrier[carriers++]=v;}
            option[s][c]=OptionOf(v,sp,ask[s].c.at,found[k].driven);
            ride[s][c]=transport::RideEta(option[s][c],toTarget[s],pace[s],Standoff(option[s][c].carrier));
        }
    }
    int pick[transport::kAutoSquads];
    transport::Allocate(walk,ride,squads,carriers,pick);
    for(int s=0;s<squads;++s) {
        const void* top=ask[s].top.obj;
        if(walk[s]>=transport::kNoRide)continue;
        float best=transport::kNoRide;
        for(int c=0;c<carriers;++c)if(ride[s][c]<best)best=ride[s][c];
        if(pick[s]<0) {
            Log("TRANSPORT auto: squad %p walks (%.0f s on foot; best ride %.0f s, %d vehicle(s) weighed)",top,walk[s],
                best>=transport::kNoRide ? -1.0f : best,carriers);
            continue;
        }
        auto* const v=static_cast<unsigned char*>(const_cast<void*>(carrier[pick[s]]));
        if(!Alive(ask[s].top) || !PairAuto(top,v) || !StartOrJoin(v,top,ask[s].c,false,ms))continue;
        const transport::Option& o=option[s][pick[s]];
        const float budget=transport::PickupBudget(o,toTarget[s],pace[s],Standoff(o.carrier));
        if(Trip* t=TripOf(v)) {
            t->chase=true;
            // The pickup's limit: as long as riding still beats walking (not the Tuning's fixed one).
            if(t->t.phase==Phase::pickup)t->t.pickupMs=static_cast<std::uint64_t>(budget*1000.0f);
        }
        Log("TRANSPORT auto: squad %p takes v=%p (%s): ride %.0f s against %.0f s on foot; it walks on meanwhile (pickup %.0f s at most)",
            top,v,IsHelicopter(v) ? "heli" : "ground",ride[s][pick[s]],walk[s],budget);
    }
}
}  // namespace

void TransportAutoRide(const void* top,const mapcmd::Command& c) noexcept {
    __try {
        if(!top || (c.order!=mapcmd::Order::move && c.order!=mapcmd::Order::attackMove) || !std::isfinite(c.at[0]+c.at[1]+c.at[2]))return;
        for(int i=0;i<askCount;++i)if(asks[i].top.Is(top)){asks[i].c=c;return;}
        if(askCount>=transport::kAutoSquads){Log("TRANSPORT auto: %d squads ordered this frame already: squad %p walks",askCount,top);return;}
        asks[askCount++]=AutoAsk{ObjRef::Of(top),c};
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

bool TransportPair(const void* top,const void* vehicle) noexcept {
    __try {
        if(!top || !Transportable(vehicle))return false;
        TransportCancel(top);
        Pair* p=PairOf(top);
        if(!p)for(auto& row:pairs)if(!row.top || !Alive(row.top) || !Alive(row.vehicle)){p=&row;break;}
        if(!p){Log("TRANSPORT pairs full (%d): squad %p not paired",kPairs,top);return false;}
        p->top=ObjRef::Of(top);p->vehicle=ObjRef::Of(vehicle);p->temp=false;
        if(IsHelicopter(vehicle))HeliKeep(vehicle);   // theirs until WITHDRAW (no leaving for fuel or ammo)
        Log("TRANSPORT squad %p paired with v=%p (%s)",top,vehicle,IsHelicopter(vehicle) ? "heli" : "ground");
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

const void* TransportOf(const void* top) noexcept {
    __try {
        const Pair* p=PairOf(top);
        return p && Alive(p->vehicle) ? p->vehicle.obj : nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER){return nullptr;}
}

const void* TransportRiderOf(const void* vehicle) noexcept {
    __try {
        for(const auto& p:pairs) {
            if(!p.vehicle.Is(vehicle) || !Alive(p.top))continue;
            SquadSeats s{};
            if(NpcSquadSeats(p.top.obj,vehicle,&s) && s.aboard>s.crew)return p.top.obj;
        }
        return nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER){return nullptr;}
}

const void* TransportTripTo(const void* unit,const float* at,float within) noexcept {
    __try {
        if(!unit)return nullptr;
        for(const auto& t:trips) {
            if(t.count<=0 || !Alive(t.vehicle))continue;
            const bool carrier=t.vehicle.Is(unit);
            for(int i=0;i<t.count;++i) {
                const TripRider& r=t.riders[i];
                if(!(carrier || r.top.Is(unit)) || !mapcmd::PointOrder(r.after.order))continue;
                if(std::hypot(r.after.at[0]-at[0],r.after.at[2]-at[2])<=within)return t.vehicle.obj;
            }
        }
        return nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER){return nullptr;}
}

bool TransportOrder(const void* top,const mapcmd::Command& c) noexcept {
    __try {
        const Pair* p=PairOf(top);
        if(!p || !Alive(p->vehicle) || !mapcmd::PointOrder(c.order))return false;
        unsigned char* const v=Vehicle(p->vehicle);
        if(!IsOnlineAuthority(v))return false;
        SquadSeats s{};
        if(!NpcSquadSeats(top,v,&s) || s.alive<=0)return false;
        if(!transport::Rides(true,s.aboard>s.crew))return false;   // a driver or gunner alone is crew, with nobody to deliver
        const ULONGLONG ms=GameMs();
        if(!StartOrJoin(v,top,c,s.aboard>0,ms))return false;
        // Held where it is until the trip lets it go (a move / attack-move would walk it off over its boarding).
        if(s.onFoot>0) {
            const float* tp=Pos(top);
            NpcSquadSetOrder(top,mapcmd::Command{mapcmd::Order::guard,{tp[0],tp[1],tp[2]}},true);
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

void TransportCancel(const void* top) noexcept {
    __try {DropAsk(top);LeaveTrips(top);} __except(EXCEPTION_EXECUTE_HANDLER){}
}

bool TransportWithdrawable(const void* top) noexcept {
    __try {
        const Pair* p=PairOf(top);
        return p && Alive(p->vehicle) && SupportWithdrawable(p->vehicle.obj);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

NpcCommandReason TransportWithdraw(const void* top) noexcept {
    __try {
        Pair* p=PairOf(top);
        if(!p || !Alive(p->vehicle))return NpcCommandReason::noTransport;
        unsigned char* const v=Vehicle(p->vehicle);
        if(!SupportWithdrawable(v))return NpcCommandReason::noTransport;   // only a support vehicle leaves the field
        if(!IsOnlineAuthority(v))return NpcCommandReason::notAuthority;
        // Its riders off first, at rest only (a vehicle under way would leave with them: refused).
        Trip* t=TripOf(v);
        const bool heli=IsHelicopter(v);
        const bool still=heli ? HeliGrounded(v) : !t || t->speed<=tuning.stopped;
        for(const auto& q:pairs) {
            if(!q.vehicle.Is(v) || !Alive(q.top))continue;
            SquadSeats s{};
            if(NpcSquadSeats(q.top.obj,v,&s) && s.aboard>s.crew && !still)return NpcCommandReason::noTransport;
        }
        if(!SupportWithdrawVehicle(v))return NpcCommandReason::noTransport;   // only a support vehicle leaves the field
        if(t)EndTrip(*t,true,"withdrawn");
        for(auto& q:pairs)if(q.vehicle.Is(v)) {
            if(Alive(q.top))NpcSquadDisembark(q.top.obj,v);
            q=Pair{};
        }
        Log("TRANSPORT v=%p withdrawn by order (squad %p)",v,top);
        return NpcCommandReason::none;
    } __except(EXCEPTION_EXECUTE_HANDLER){return NpcCommandReason::failed;}
}

void TransportSucceed(const void* dead,const void* lead) noexcept {
    __try {
        for(auto& p:pairs)if(p.top.obj==dead) {
            if(lead)p.top=ObjRef::Of(lead);
            else p=Pair{};
        }
        if(lead) {
            for(auto& t:trips)for(int i=0;i<t.count;++i)if(t.riders[i].top.obj==dead)t.riders[i].top=ObjRef::Of(lead);
        } else LeaveTrips(dead);   // joined another squad: its place in the trip goes as any other order's (EndTrip if the last)
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

bool TransportDeliver(const void* vehicle,const void* const* tops,int count,const float* target,bool here) noexcept {
    __try {
        if(!Transportable(vehicle) || !tops || count<=0 || !target)return false;
        auto* const v=static_cast<unsigned char*>(const_cast<void*>(vehicle));
        const ULONGLONG ms=GameMs();
        int carried=0;
        for(int i=0;i<count;++i) {
            if(!tops[i] || !TransportPair(tops[i],v))continue;
            SquadSeats s{};NpcSquadSeats(tops[i],v,&s);
            if(StartOrJoin(v,tops[i],mapcmd::Command{mapcmd::Order::guard,{target[0],target[1],target[2]}},s.aboard>0,ms))++carried;
        }
        if(Trip* t=carried>0 ? TripOf(v) : nullptr) {
            t->leave=true;
            t->t.hover=t->t.carrier==Carrier::heli && !here;   // it hovers and they go down from it (Act::rope)
            if(here) {   // off where it stands: the drop point is the vehicle's own place
                std::memcpy(t->t.drop,Pos(v),12);
                t->t.phase=transport::Begin(t->t.carrier,ViewOf(*t,ms),tuning);t->t.since=ms;t->last=Act::none;
            }
        }
        Log("TRANSPORT v=%p delivers %d squad(s) to (%.0f,%.0f,%.0f)%s: it goes back after",v,carried,target[0],target[1],target[2],
            here ? ", off where it stands" : IsHelicopter(v) ? ", down its ropes from a hover" : "");
        return carried>0;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool TransportParadrop(const void* plane,const float* target) noexcept {
    if(!plane || !target)return false;
    for(auto& d:drops)if(!d.plane || !Alive(d.plane)) {
        d=Drop{};d.plane=ObjRef::Of(plane);std::memcpy(d.target,target,12);d.lastJump=GameMs();
        Log("TRANSPORT plane %p: paratroop drop over (%.0f,%.0f,%.0f)",plane,target[0],target[1],target[2]);
        return true;
    }
    return false;
}

void TransportTick() noexcept {
    static ULONGLONG frame=~0ull;
    if(frame==GameFrame())return;
    frame=GameFrame();
    __try {
        const ULONGLONG ms=GameMs();
        for(auto& p:pairs)if(p.top && (!Alive(p.top) || !Alive(p.vehicle))) {
            if(Alive(p.top) && !Alive(p.vehicle))Log("TRANSPORT squad %p: its transport is gone",p.top.obj);
            p=Pair{};
        }
        AutoTick(ms);
        for(auto& t:trips)if(t.count>0)TripFrame(t,ms);
        for(auto& d:drops)if(d.plane)DropFrame(d,ms);
        for(auto& j:jumpers)if(j.human)JumpFrame(j,ms);
        for(auto& r:ropes)if(r.on)RopeFrame(r,ms);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

void TransportJumperIntent(unsigned char* human) noexcept {
    __try {
        for(auto& j:jumpers) {
            if(!j.human.Is(human) || j.descent!=transport::Descent::jets || !j.burning)continue;
            // Pressed on the first frame her jets are on, held after (a Wing Diver flies on the jump held: insertion-re.md §2;
            // the stock Think clears the block every frame, so the hold is written every frame).
            if(!j.pressed){human[kIntentJumpPress]=1;j.pressed=true;}
            human[kIntentJumpHold]=1;
            return;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}

void ResetTransports() noexcept {
    for(auto& p:pairs)p=Pair{};
    for(auto& t:trips){t.count=0;t.t=transport::Trip{};t.nav.initialized=false;}
    for(auto& d:drops)d=Drop{};
    for(auto& j:jumpers)j=Jumper{};   // the canopies went with the last mission's objects
    for(auto& r:ropes)r=Rope{};       // so did the ropes
    for(auto& a:asks)a=AutoAsk{};
    askCount=0;
}

int TransportLinks(TransportLink* out,int most) noexcept {
    int n=0;
    __try {
        for(const auto& p:pairs) {
            if(n>=most || !Alive(p.top) || !Alive(p.vehicle))continue;
            if(!HumanOnFoot(static_cast<const unsigned char*>(p.top.obj)))continue;   // aboard: its vehicle's mark stands for it
            std::memcpy(out[n].squad,Pos(p.top.obj),12);std::memcpy(out[n].vehicle,Pos(p.vehicle.obj),12);
            const Trip* t=TripOf(p.vehicle.obj);
            out[n].trip=t!=nullptr;
            out[n].pickup=t && t->t.phase==Phase::pickup;
            ++n;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    return n;
}
}  // namespace crew
