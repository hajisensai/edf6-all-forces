// Actual HeliCommand -> command travel gate -> SelectMode -> FlyMode, no game or installed files.
// Compile /Gy and link /OPT:REF with edf6common and user32; unused game entrypoints are discarded.
#include "../src/heli.cpp"
#include <cstdio>
#include <cstdlib>
#include "../src/hud.h"

namespace crew {
// body506.cpp is absent from this fixture. No web contacts.
bool HelicopterWebbed(const void*) noexcept { return false; }
bool StreamWorldParkedBody(std::uint32_t) noexcept { return false; }   // streamworld.cpp: no parked ground block here
void ClearHelicopterWebs() noexcept {}
void stepab::AddNote(stepab::Note) noexcept {}   // step_ab.cpp: no optimisations in turn here
void SupportAircraftFrame(unsigned char*) noexcept {}   // jet_spawn.cpp: no support aircraft here
// support_arrival.cpp: a departing heli's reap distance (the player's draw distance; none here: never gone but late).
bool ArrivalAircraftGone(const float*,const float*,bool late) noexcept { return late; }
float ArrivalAircraftGoneAt(const float*,const float*) noexcept { return 3300.0f; }
bool BodyWorldBox(const void*,float*) noexcept { return false; }   // body_box.cpp: no enemy body to measure here
void NoteAirTraffic(const unsigned char*,bool) noexcept {}   // jet.cpp: no jet traffic here
bool NpcDriver(const unsigned char* v) noexcept { return v && SeatCount(v)>0 && SeatRider(SeatAt(const_cast<unsigned char*>(v),0))==Rider::dummy; }

unsigned char* image=nullptr;
// Offline (online_authority.h): no session, every heli run here, the copies' owner unchanged.
bool gunnerFixture=false,gunnerSession=false,gunnerReady=true;
int gunnerQueries=0;
bool InSession() noexcept { return gunnerSession; }
bool OnlineRunsHere(const void*) noexcept { return true; }
bool WastedFire(const void*,const void*) noexcept { return false; }   // wastedfire.cpp: no fire wasted here
unsigned watched=0;
void WatchTarget(const void*) noexcept { ++watched; }
bool WastedOnEveryShooter(const void*) noexcept { return false; }   // wastedfire.cpp: none left out of the picks
bool HoldFire(const void*,const void*,const float*,float,float,float*) noexcept { return false; }
online::CopyOwner SetSpawnOwner(online::CopyOwner owner) noexcept { return owner; }
PlayerFix player{};
Config commandConfig{};
const Config& Cfg() noexcept { return commandConfig; }
ULONGLONG GameMs() noexcept { return 10000; }
ULONGLONG GameFrame() noexcept { return 600; }
SceneStep testStep{};
SceneStep SceneStepNow() noexcept { return testStep; }
void Log(const char*,...) noexcept {}
const wchar_t* WeaponFile(const unsigned char*,std::size_t* length) noexcept {
    constexpr wchar_t file[]=L"V_410HELI_GATLING01.SGO";
    *length=sizeof(file)/sizeof(file[0])-1;
    return L"V_410HELI_GATLING01.SGO";
}
bool CommandVehicleLive(const ObjRef& r) noexcept { return static_cast<bool>(r); }
// Fail closed if this command-only scenario reaches any unavailable game service.
void MissingDependency() noexcept { void(*volatile stop)()=std::abort;stop(); }
void SuppressBump(bool) noexcept { MissingDependency(); }
bool LastViewProj(float*) noexcept { MissingDependency();return false; }
bool CameraRay(float*,float*) noexcept { MissingDependency();return false; }
void SetObjectTeam(unsigned char*,std::int32_t) noexcept { MissingDependency(); }
bool SteelTideActive() noexcept { return false; }   // combined_arms.cpp: no Steel Tide here
bool IsJet(const void*) noexcept { MissingDependency();return false; }
bool JetFliesItself(const void*) noexcept { MissingDependency();return false; }
bool JetInLine(const float*,const float*,const void*) noexcept { MissingDependency();return false; }
void JetFrame(unsigned char*) noexcept { MissingDependency(); }
void JetPropellers(unsigned char*) noexcept { MissingDependency(); }
bool SupportRescueAt(const float*,wchar_t*,std::size_t) noexcept { MissingDependency();return false; }
PluginBody BodyOf(const void*) noexcept { MissingDependency();return PluginBody{}; }
bool IsSub(const void*) noexcept { MissingDependency();return false; }
bool SupportAircraftOwned(const void*) noexcept { return false; }   // no support deployment in this test
bool SubDeck(const float*,float*) noexcept { MissingDependency();return false; }
float SubHullGap(const float*) noexcept { MissingDependency();return 0.0f; }
bool IsPlayerJet(const void*) noexcept { MissingDependency();return false; }
bool InstallNpcGunnerAim() noexcept { MissingDependency();return false; }
bool NpcGunnerAimReady() noexcept { return gunnerReady; }
bool AiGunner(const unsigned char*,const unsigned char*) noexcept {
    if(!gunnerFixture)MissingDependency();++gunnerQueries;return false;
}
bool IsSazabi(const void*) noexcept { return false; }
void GunShakeShot(const unsigned char*) noexcept { MissingDependency(); }   // gun_shake.cpp
void FirstPersonShot(const unsigned char*) noexcept { MissingDependency(); }   // firstperson.cpp: no medic shot here
bool FirstPersonAimShot(unsigned char*,unsigned,bool,FpShotAim*) noexcept { MissingDependency();return false; }
void FirstPersonAimRestore(const FpShotAim&) noexcept { MissingDependency(); }
void ScopeSpreadShot(unsigned char*,bool,ScopeShot*) noexcept { MissingDependency(); }   // scope_spread.cpp: no medic shot here
void ScopeSpreadRestore(const ScopeShot&) noexcept { MissingDependency(); }
namespace insects {
bool FlameShot(unsigned char*,unsigned,bool,const float*) noexcept { return false; }
}
namespace gpufx {   // gpufx.cpp: no medic shot here
void ShotBegin(unsigned char*,unsigned,PendingShot&) noexcept { MissingDependency(); }
void ShotEnd(unsigned char*,const PendingShot&,bool) noexcept { MissingDependency(); }
}
bool IsDreadnought(const void*) noexcept { return false; }
namespace jet { int LockersOf(const void*,float (*)[3],int) noexcept { MissingDependency();return 0; } }
int MissilesHomingAt(const float*,float,float (*)[3],int) noexcept { MissingDependency();return 0; }
unsigned char* PlayerHuman() noexcept { MissingDependency();return nullptr; }
bool FuelGauge(const void*,FuelReading*) noexcept { MissingDependency();return false; }
PlayArea MapPlayArea() noexcept { MissingDependency();return PlayArea{}; }
bool MoveAreaBox(float*,float*) noexcept { MissingDependency();return false; }
bool MapHoldsKeys() noexcept { MissingDependency();return false; }
bool MapPadState(std::uint16_t*,std::uint8_t*,std::uint8_t*) noexcept { MissingDependency();return false; }
bool KnownVehicle(const void*) noexcept { MissingDependency();return false; }
bool ReadCommandUnit(const ObjRef&,const char*,const mapcmd::Command&,bool,CommandUnit*) noexcept { MissingDependency();return false; }
float GroundClearance(const float*) noexcept { MissingDependency();return 0.0f; }
float CeilingY() noexcept { MissingDependency();return 0.0f; }
float GameStep(ULONGLONG) noexcept { if(!gunnerFixture)MissingDependency();return 1.0f/60.0f; }
float ClosureIn(const float*,const float*,float,float,float,float,bool*) noexcept { MissingDependency();return 0.0f; }
Gpws GpwsOf(float,bool) noexcept { MissingDependency();return Gpws::none; }
// stores.cpp: the stand-in helicopters carry no stores (HeliMass: x1, their own lift and blend).
int ReadStores(unsigned char*,Store*,int) noexcept { return 0; }
Burden BurdenOver(float,const Store*,int,float) noexcept { MissingDependency();return Burden{1.0f,0.0f}; }
float SeatedCrewMass(const unsigned char*) noexcept { return 0.0f; }

}

int main() {
    using namespace crew;
    int checks=0;
    auto check=[&](bool ok,const char* what){++checks;if(!ok){std::printf("FAIL %s\n",what);std::exit(1);}};
    {
        // Exact production collector decode and hknpWorld layout. Reuse
        // slot 1, preserving its index and changing only its generation.
        constexpr std::uint32_t first=0xAB000001u,next=0xAC000001u;
        RayHits hits{};
        Put<int>(hits.raw,0x0C,1);Put<float>(hits.raw,0x50,.5f);Put<std::uint32_t>(hits.raw,0x78,first);
        const float a[3]{},b[3]={0,0,8};
        std::uint32_t id=0;
        check(ReadRayHit(hits,a,b,nullptr,nullptr,nullptr,&id)==4.f && id==first,
              "a native hit preserves the complete body id");
        alignas(16) unsigned char global[0x70]{},holder[0x60]{},data[kBodySize*2]{};
        auto* world=holder+0x20;
        auto* live=data+kBodySize;
        auto* saved=image;
        image=static_cast<unsigned char*>(VirtualAlloc(nullptr,kHavokGlobal+8,MEM_RESERVE,PAGE_READWRITE));
        check(image && VirtualAlloc(image+kHavokGlobal,8,MEM_COMMIT,PAGE_READWRITE),"reserve the fake world pointer");
        Put<void*>(image,kHavokGlobal,global);Put<void*>(global,0x68,holder);
        Put<void*>(world,0,image+kWorldVtbl);Put<void*>(world,kWorldBodies,data);
        Put<std::uint32_t>(world,kWorldBodyCount,2);
        Put<std::uint32_t>(live,kBodyFlags,2);Put<std::uint32_t>(live,kBodyId,first);
        Put<std::uint32_t>(live,0x8C,11);Put<float>(live,0x34,45.f);
        const bool wasReady=bodyOk;bodyOk=true;
        HavokBody report{};
        check(HavokBodyAt(id,&report) && report.id==first && report.at[1]==45.f && report.filter==11 &&
              BodyKind(id)==mapfloor::Body::moving,"complete ray id resolves the hit body");
        check(!HavokBodyAt(1,&report) && !HavokBodyAtSlot(id,&report) && !HavokBodyAtSlot(2,&report) &&
              !HavokBodyAt(0xFFFFFFFFu,&report),"a slot is not an id and sentinel/out-of-range slots fail");
        check(HavokBodyAtSlot(1,&report) && report.id==first,"explicit enumeration returns the current full id");
        Put<std::uint32_t>(live,kBodyId,next);Put<std::uint32_t>(live,kBodyFlags,1);
        check(!HavokBodyAt(id,&report) && !HavokBodyAdded(id) && BodyKind(id)==mapfloor::Body::unknown,
              "a stale ray never resolves the replacement occupant");
        check(HavokBodyAt(next,&report) && report.id==next && BodyKind(next)==mapfloor::Body::fixed,
              "the new generation is live under its own id");
        Put<std::uint32_t>(live,kBodyFlags,0);
        check(!HavokBodyAt(next,&report) && !HavokBodyAtSlot(1,&report),"a freed slot is never live");
        Put<std::uint32_t>(live,kBodyFlags,1);Put<std::uint32_t>(live,kBodyId,0xAB000000u);
        check(!HavokBodyAtSlot(1,&report),"enumeration checks a slot's recorded index");
        bodyOk=wasReady;VirtualFree(image,0,MEM_RELEASE);image=saved;
    }
    {
        // The optional roof and landing probes share FlyLog's exact interval.
        alignas(16) unsigned char body[0x2100]{};
        Heli pilot{};pilot.top=32.0f;pilot.loggedAt=4000;
        Sense sample{};sample.v=body;sample.pos=reinterpret_cast<const float*>(body+kPosition);
        sample.dt=1.0f/60.0f;sample.grounded=true;
        const bool debug=commandConfig.debug;
        auto report=[&](ULONGLONG ms,bool enabled) {
            commandConfig.debug=enabled;sample.ms=ms;
            Want want{};
            const Control c=Steer(pilot,sample,Mode::land,want);
            FlyLog(pilot,sample,Mode::land,want,c,Shot{});
            return c.logDue;
        };
        check(!report(5000,true) && pilot.loggedAt==4000,"flight log waits past its exact interval");
        check(!report(5001,false) && pilot.loggedAt==4000,"debug off leaves the flight report pending");
        check(report(5002,true) && pilot.loggedAt==5002,"the next flight report takes its diagnostic probes");
        check(!report(5002,true),"catch-up at the same time does not repeat a report");
        commandConfig.debug=debug;
    }
    {
        LandingCheck landing;
        const float atRange[]={player.pos[0]+commandConfig.heliRange,0.0f,player.pos[2]};
        const float overhead[]={player.pos[0],player.pos[1]+2.0f*commandConfig.heliRange,player.pos[2]};
        landing.Visit(atRange);
        check(!landing.nearby,"landing range is exclusive");
        landing.Visit(overhead);
        landing.Visit(atRange);
        check(landing.nearby,"a high contact prevents landing even when followed by a distant one");
        check(!LandingCheck{}.nearby,"landing evidence is local to one decision");
    }
    alignas(16) unsigned char vehicle[0x2100]{},ctrl[16]{},enemy[0x200]{};
    Put<void*>(vehicle,kSelfCtrl,ctrl);Put<int>(ctrl,8,1);Put<void*>(enemy,kSelfCtrl,ctrl);
    {
        // Production pilot, then the first seat in the same step. Only a
        // contact in the last packed block prevents landing after focus won.
        alignas(16) unsigned char fixed[0x400]{},other[0x400]{};
        Put<void*>(fixed,kSelfCtrl,ctrl);Put<void*>(other,kSelfCtrl,ctrl);
        Heli pilot{};pilot.type=&kHeliTypes[1];pilot.focus=ObjRef::Of(fixed);
        auto& side=stepPoints[0];
        sceneStepOwner=true;testStep={vehicle,3,1};
        side.Refresh(vehicle,3,1,[&](auto& points) {
            points.push_back({fixed,1,{4000,500,0}});
            for(int i=0;i<10;++i)points.push_back({other,1,{-4000,0,0}});
            points.push_back({other,1,{0,5000,0}});
            return true;
        });
        const float centre[3]={0,0,0};
        float aim[3]{};LandingCheck landing;
        check(PickTarget(pilot,vehicle,centre,centre,80.f,aim,&landing) && pilot.target.Is(fixed) &&
              aim[0]==4000.f && landing.checked && landing.nearby,"focus outside order and overhead landing hazard");
        check(side.packed && !side.watched && watched==0,"pilot packs without advancing the damage watch");
        check(PointsThisStep(vehicle)==&side && watched==12,"first seat requests every damage watch");
        check(PointsThisStep(vehicle)==&side && watched==12,"later seats share the same watches");
        other[kDead]=1;landing={};
        check(PickTarget(pilot,vehicle,centre,centre,80.f,aim,&landing) && !landing.nearby,
              "a death since the copy removes the overhead landing hazard");
        side={};sceneStepOwner=false;testStep={};
    }
    Heli& h=helis[0];h=Heli{};h.ref=ObjRef::Of(vehicle);h.seenFrame=GameFrame();h.seen=GameMs();
    h.type=&kHeliTypes[1];h.top=30.0f;h.stopDecel=10.0f;
    h.hold[0]=-100.0f;
    h.target=ObjRef::Of(enemy);h.circleUntil=GameMs()+10000;h.extend=true;
    check(static_cast<bool>(h.target),"fixture has a live previous target");
    const Command guard{Order::guard,{800.0f,0.0f,0.0f}};
    check(HeliCommand(vehicle,guard),"409 accepts guard command");
    check(h.cmdMoving && !h.target && !h.circleUntil && !h.extend,"new order clears old attack and requires arrival");
    float pos[3]={0.0f,80.0f,0.0f};
    Sense s{};s.pos=pos;s.type=h.type;s.fwd[2]=1.0f;s.dt=1.0f/60.0f;s.ms=GameMs();s.guardOrbit=true;
    s.dist=100.0f;s.aimRange=300.0f;s.rocketsLeft=true;
    s.engage=!CommandMoving(h,pos,h.post); // an enemy remains available, as in the reported screenshot
    check(!s.engage && SelectMode(h,s)==Mode::guard,"enemy cannot override travel to the new post");
    const Want first=FlyMode(h,s,SelectMode(h,s));
    check(first.vel[0]>0.0f,"production guard velocity heads toward the assigned point");
    int steps=0;
    for(;steps<3600 && CommandMoving(h,pos,h.post);++steps) {
        const Want w=FlyMode(h,s,Mode::guard);
        pos[0]+=w.vel[0]*s.dt;pos[2]+=w.vel[2]*s.dt;
    }
    check(steps<3600 && !h.cmdMoving,"production guard guidance arrives despite an available enemy");
    s.engage=true;
    check(SelectMode(h,s)==Mode::aim,"409 may attack again after reaching the post");
    pos[0]=guard.at[0]+200.0f;pos[2]=0;
    check(!CommandMoving(h,pos,h.post),"combat has hysteresis beyond the arrival ring");
    pos[0]=guard.at[0]+commandConfig.heliRange+1.0f;
    check(CommandMoving(h,pos,h.post),"leaving the assigned combat area returns to the post");
    check(HeliCommand(vehicle,Command{Order::none,{}}) && !h.cmdMoving && !Guard(h) && h.hold[0]==-100.0f,
          "release restores the original duty and clears travel");
    check(!CommandMoving(h,pos,h.post),"ordinary uncommanded combat remains unrestricted by this gate");
    check(HeliCommand(vehicle,Command{Order::follow,{}}),"follow accepted");
    const float leader[3]={1000,0,1000};
    check(CommandMoving(h,pos,leader),"follow first joins the player instead of retaining its old fight");
    // The map's focus order (2026-10-09): nothing marked, refused; a focus held is let go by the next order.
    check(!HeliCommand(vehicle,Command{Order::focus,{}},ObjRef{}),"focus with no marked enemy is refused");
    h.focus=ObjRef::Of(enemy);
    check(HeliCommand(vehicle,Command{Order::follow,{}}) && !h.focus,"another order lets the focus target go");
    // A called heli on its way in (support_aircraft.h SupportEntry; support_dispatch.cpp AirArrival lets its guard of the
    // call point go with Order::none on `arrived`, which also drops a focus: HeliCommand). 2026-11-09 review.
    {
        const float* point=guard.at;const Command elsewhere{Order::guard,{500.0f,0.0f,0.0f}};
        check(HeliCommand(vehicle,guard) && HeliSupportEntry(vehicle,point)==SupportEntry::flying,"sent in: flying until there");
        h.cmdMoving=false;
        check(HeliSupportEntry(vehicle,point)==SupportEntry::arrived,"its guard orbit reached: arrived");
        h.focus=ObjRef::Of(enemy);
        check(HeliSupportEntry(vehicle,point)==SupportEntry::flying,"a focus order the player gave it: never let go over it");
        h.focus={};
        check(HeliCommand(vehicle,elsewhere) && HeliSupportEntry(vehicle,point)==SupportEntry::superseded,
              "the player's own guard elsewhere is never taken back");
        check(HeliCommand(vehicle,Command{Order::none,{}}) && HeliSupportEntry(vehicle,point)==SupportEntry::superseded,
              "let go already: nothing to let go");
        check(HeliCommand(vehicle,guard),"sent in again");h.cmdMoving=false;
        const heliphase::State before=h.mission;
        check(Enter(h,heliphase::Event::ferry) && HeliSupportEntry(vehicle,point)==SupportEntry::superseded,
              "a squad's ferry is its own order");
        check(Enter(h,heliphase::Event::ferryEnd) && !Ferrying(h),"ferry over");
        h.called=true;HeliSortie(vehicle,SortiePass::heliStrafe,point);
        check(h.sortie==SortiePass::heliStrafe && HeliSupportEntry(vehicle,point)==SupportEntry::sortie,
              "a sortie flies its own one pass, set the moment it is sent: not arrived");
        // The way out is one-way (heliphase: no transition back), so the fixture puts the state back by hand.
        check(Enter(h,heliphase::Event::leave) && HeliSupportEntry(vehicle,point)==SupportEntry::gone,
              "leaving: nothing to hand over");
        check(!Enter(h,heliphase::Event::guard) && !Enter(h,heliphase::Event::ferry) && Leaving(h),
              "leaving: no duty or ferry takes it back");
        h.sortie=SortiePass::none;h.called=false;
        check(Enter(h,heliphase::Event::reap) && Gone(h),"its way out done: gone");
        check(HeliSupportEntry(vehicle,point)==SupportEntry::gone,"being deleted: nothing to hand over");
        h.mission=before;
        check(HeliSupportEntry(vehicle,nullptr)==SupportEntry::gone && HeliSupportEntry(enemy,point)==SupportEntry::gone,
              "none of ours: gone");
        check(HeliCommand(vehicle,Command{Order::follow,{}}),"back to follow");
    }
    // A squad's transport (transport.cpp; the user, 2026-10-09: "飞机和直升机应该也有运输机"): a ferry holds over its point,
    // engaging nothing; landing, it comes down on that point (never beside the player); kept for its squad, it does not leave
    // for fuel or ammo; HeliFerry(nullptr) ends the ferry.
    const float drop[3]={300.0f,10.0f,200.0f};
    check(HeliFerry(vehicle,drop,false) && Ferrying(h) && !FerryLands(h) && !h.focus && h.hold[0]==300.0f &&
          h.hold[1]==10.0f+commandConfig.heliHeight,"a ferry holds HeliHeight over its point");
    Sense f{};f.pos=pos;f.type=h.type;f.fwd[2]=1.0f;f.dt=1.0f/60.0f;f.ms=GameMs();
    check(SelectMode(h,f)==Mode::hold,"ferrying: it holds its point (no orbit, no follow, no fight)");
    check(HeliFerry(vehicle,drop,true) && FerryLands(h),"...then lands there");
    f.land=true;
    check(SelectMode(h,f)==Mode::land,"landing mode");
    const Want down=FlyMode(h,f,Mode::land);
    check(down.height<drop[1] && std::fabs(down.off-std::hypot(pos[0]-drop[0],pos[2]-drop[2]))<0.01f,
          "it comes down on the ferry's point, not beside the player");
    h.leaveAt=0;const Loadout spent{};
    check(LeaveReason(h,vehicle,spent)!=nullptr,"a called heli out of fuel leaves");
    check(HeliKeep(vehicle) && LeaveReason(h,vehicle,spent)==nullptr,"a squad's transport stays (no leaving for fuel or ammo)");
    check(HeliFerry(vehicle,nullptr,false) && !Ferrying(h) && h.mission.phase==heliphase::Phase::follow,
          "the ferry ends, back to its duty");
    // Badly hit on its ferry, a called transport leaves: the ferry goes with it (it used to stay set and hold the drop point).
    check(HeliFerry(vehicle,drop,true) && HeliStartLeaving(vehicle) && Leaving(h) && !Ferrying(h),
          "leaving drops the ferry");
    check(!HeliFerry(vehicle,drop,false) && !HeliFerry(vehicle,nullptr,false) && Leaving(h),
          "leaving: no ferry starts or ends");
    h.mission=heliphase::State{};
    h.keep=false;
    // Enhanced door gunners are independent of local pilot controls; the online aim hook is required online only.
    alignas(16) unsigned char gunSeats[3*edf::kSeatStride]{},remotePilot[0x500]{};
    image=reinterpret_cast<unsigned char*>(0x10000000);
    Put<const void*>(vehicle,0,image+kVt410);Put<void*>(vehicle,kSeats,gunSeats);Put<std::uint64_t>(vehicle,kSeatCount,3);
    Put<void*>(gunSeats,kSeatRider,remotePilot);Put<void*>(gunSeats,kSeatRiderCtrl,ctrl);
    remotePilot[edf::kHumanPlayer]=1;Put<std::uint16_t>(remotePilot,0x128,1);
    check(SeatRider(gunSeats)==Rider::other && AnyPlayerIn(gunSeats),"fixture is another machine's player pilot");
    gunnerFixture=gunnerSession=true;doorOk=true;commandConfig.heliDoorGuns=true;
    CrewDoorGuns(vehicle);check(gunnerQueries==2,"remote player's pilot seat does not suppress local NPC gunner checks");
    gunnerQueries=0;gunnerReady=false;CrewDoorGuns(vehicle);
    check(gunnerQueries==0,"online door gunners stay off if native aim bridge could not install");
    gunnerSession=false;CrewDoorGuns(vehicle);
    check(gunnerQueries==2,"offline door gunners do not require the network aim bridge");
    remotePilot[edf::kHumanPlayer]=0;Put<std::uint16_t>(remotePilot,0x128,2);
    h.ref=ObjRef::Of(vehicle);h.seenFrame=GameFrame();h.mission.phase=heliphase::Phase::gone;h.top=37.0f;deleteOk=true;
    HeliReap(nullptr);
    check(h.ref.Is(vehicle) && Gone(h) && h.top==37.0f,
          "withdrawal never deletes a helicopter under real NPCs or erases their flight state");
    remotePilot[edf::kHumanPlayer]=1;Put<std::uint16_t>(remotePilot,0x128,1);
    HeliReap(nullptr);
    check(!h.ref,"player takeover releases called flight ownership without deleting aircraft");
    // The sea rescue's hand-over (support_dispatch.cpp RescueHeliDeployed): the heli is the deployment's, matched to this
    // machine's waiting request by the request's point; another machine's rescue (another point) is not taken.
    {
        alignas(16) static unsigned char copy[0x2100]{},copyCtrl[16]{};
        Put<void*>(copy,kSelfCtrl,copyCtrl);Put<int>(copyCtrl,8,1);Put<std::int32_t>(copy,kTeam,2);
        const float mine[3]={10,-2,30},theirs[3]={400,-2,30};
        call=RescueCall{};
        RescueHeliDeployed(copy,mine,false,ObjRef{});
        check(call.phase==CallPhase::idle,"no request waiting: a peer's rescue copy is not taken");
        call.phase=CallPhase::requested;std::memcpy(call.at,mine,12);call.requestedAt=GameMs();
        RescueHeliDeployed(copy,theirs,false,ObjRef{});
        check(call.phase==CallPhase::requested,"another machine's rescue (another point) is not this machine's heli");
        RescueHeliDeployed(copy,mine,false,ObjRef{});
        check(call.phase==CallPhase::assigned && call.vehicle==copy && call.ref.Is(copy) && !call.flown && call.team==2,
              "this machine's request gets the deployment's heli (a peer's copy, its own team kept for the end)");
        RescueRequestFailed(L"late refusal");
        check(call.phase==CallPhase::assigned,"a late failure notice cannot drop a heli already here");
        RescueCue banner{};
        check(PlayerRescueCue(&banner) && !banner.bad,"the banner says the heli is coming");
        call=RescueCall{};call.phase=CallPhase::requested;std::memcpy(call.at,mine,12);
        RescueRequestFailed(L"此处没有开放天空");
        check(call.phase==CallPhase::idle && call.retryAt==GameMs()+kRetryMs,"a refused request is asked again kRetryMs later");
        check(PlayerRescueCue(&banner) && banner.bad && std::wcsstr(banner.text,L"此处没有开放天空")!=nullptr,"and the player is told why");
        call=RescueCall{};
        // Flown here with no requester known (left the room meanwhile): no flight is kept for it (it is sent away).
        RescueHeliDeployed(copy,mine,true,ObjRef{});
        bool flying=false;for(const auto& r:rescues)flying=flying || r.phase!=RescuePhase::none;
        check(!flying,"a rescue heli with no requester never stays to look for someone else");
    }
    std::printf("heli_command_test: %d checks passed\n",checks);
    return 0;
}
