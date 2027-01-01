// Real support dispatcher, NPC Think/Drive/MoveTo, and GroundNavigate. Inert scene/actors and
// a deterministic movement consumer replace only the game, not the route or NPC movement adapters.
#include "../src/commander.h"
#define SUPPORT_INFANTRY_NATIVE_TEST
#define Plan NpcCombatPlan
#define now npcFixtureMs
#define kLeader kNpcLeaderOffset
#define vehicle npcFixtureVehicle
#include "../tools/npc_core_check.cpp"
#undef vehicle
#undef kLeader
#undef now
#undef Plan
#include "../src/support_dispatch.cpp"
#include "../src/support_config.cpp"
#include <memory>
namespace crew {
// support_arrival.cpp: no sky over this test's map (ground vehicles driven in), nothing arriving or sinking.
bool SupportHeavyChuteReady() noexcept {return true;}
bool ArrivalSkyClear(const float*) noexcept {return false;}
bool ArrivalCloudAt(const float*) noexcept {return false;}
bool ArrivalDropBegin(unsigned char*,float,float,float,const float*) noexcept {return true;}
void ArrivalEmergeBegin(unsigned char*) noexcept {}
bool ArrivalSinkBegin(unsigned char*) noexcept {return true;}
bool ArrivalSinking(const void*) noexcept {return false;}
bool ArrivalSunk(const void*) noexcept {return true;}
void ArrivalForget(const void*) noexcept {}
bool ArrivalSettled(const void*) noexcept {return true;}
bool ArrivalOutOfSight(const float*,float) noexcept {return true;}
bool ArrivalWithdrawPoint(const float*,float*) noexcept {return false;}
void ArrivalTick() noexcept {}
void ResetArrivals() noexcept {}
void PlayAreaTick() noexcept {}
void StreamWorldHoldLocal(const float*,float,unsigned) noexcept {}   // the streamed world (streamworld.cpp, not linked here)
int PvpSupportTeam(const char*) noexcept {return 0;}
unsigned routePvpForgotten=0;
bool PvpAttachSupportPlan(const support_net::Plan& plan,const ObjRef* refs,unsigned count) noexcept {
    if(!refs || count!=plan.count || count>support_net::kMaxUnits)return false;
    for(unsigned i=0;i<count;++i)if(!refs[i].obj || !refs[i].ctrl)return false;
    return true;
}
void PvpForgetSupportObject(const ObjRef& ref) noexcept {if(ref.obj)++routePvpForgotten;}
namespace {bool supportSessionActive=true;}
bool SupportSoldierRoom(unsigned) noexcept {return true;}            // support_soldier.cpp, npcpost.cpp: not linked here
bool NpcVehicleHasMapPost(const void*) noexcept {return false;}
int SupportAirCallCount() noexcept{return 21;}
const wchar_t* SupportAirCallName(int) noexcept{return L"air";}
const wchar_t* SupportAirCallKey(int) noexcept{return L"AIR";}
// The map's pt, strikes and warnings (support_points.cpp, airstrike.cpp, support_warning.cpp: not linked here): a pool that
// pays for anything, no strike, no warning.
std::uint32_t SupportAirCallPt(int) noexcept{return 0;}
int SupportStrikeCount() noexcept{return 0;}
const wchar_t* SupportStrikeKey(int) noexcept{return nullptr;}
const wchar_t* SupportStrikeName(int) noexcept{return L"strike";}
std::uint32_t SupportStrikePt(int) noexcept{return 0;}
int SupportStrikeBarrage(int) noexcept{return -1;}
bool SupportStrikeUltimate(int) noexcept{return false;}
bool SupportStrikeBlackhole(int) noexcept{return false;}
bool SupportStrikeAt(int,const float*,wchar_t*,std::size_t,const float*) noexcept{return false;}
support::Refusal PreviewAirRoute(const SupportAircraft&,const float*,const float*,support::Route*,const float*,float) noexcept{return support::Refusal::unsupported;}
void WarnDeployment(const support_net::Plan&,const ObjRef&) noexcept{}
std::int32_t SupportPoints() noexcept{return 1000000;}
std::int32_t SupportPointsPrice(std::uint32_t) noexcept{return 0;}
bool SupportPointsHold(std::int32_t) noexcept{return true;}
void SupportPointsKeepHeld() noexcept{}
void SupportPointsOweHeld(std::uint32_t) noexcept{}
void SupportPointsDropHeld() noexcept{}
void SupportPointsRefund(std::int32_t) noexcept{}
void SupportPointsSettle(std::uint32_t,bool) noexcept{}
bool SupportSoloHostWorld() noexcept{return false;}
bool SupportAircraftSpec(int,SupportAircraft*) noexcept{return false;}
bool SupportSubCatalog(int) noexcept{return false;}
unsigned char* SubLaunch(const float*,const float*) noexcept{return nullptr;}
bool PlanSupportSubmarine(const float*,const float*,float*,float*) noexcept{return false;}
bool ValidateSupportSubmarine(const float*,float) noexcept{return false;}
unsigned char* PrepareSupportSubmarine(const float*,float) noexcept{return nullptr;}
bool ActivateSupportSubmarine(const ObjRef&) noexcept{return false;}
bool DeleteSupportSubmarine(const ObjRef&) noexcept{return false;}
bool BindSupportSubmarineOwner(const ObjRef&,const unsigned char[32]) noexcept{return false;}
std::uint64_t SubmarineSupportKey(const ObjRef&) noexcept{return 0;}
bool ResolveSupportSubmarine(std::uint64_t,ObjRef*) noexcept{return false;}
bool AddSupportSubmarineDrone(const ObjRef&,const ObjRef&) noexcept{return false;}
bool SupportDroneReady() noexcept{return false;}
unsigned char* PrepareSupportDrone(const float*,const float*,const void*) noexcept{return nullptr;}
bool ActivateSupportDrone(const ObjRef&) noexcept{return false;}
bool DeleteSupportDrone(const ObjRef&) noexcept{return false;}
bool PvpRefreshSupportOwner(support_net::Plan*) noexcept{return false;}
std::uint64_t SubmitPreparedSupportPlan(const SupportPlan&) noexcept{return 0;}
bool SupportAuthenticatedRequester(std::uint32_t,ObjRef*) noexcept{return false;}
bool SupportDroneReady(SupportDroneKind) noexcept{return false;}
bool CarrierSupportDroneReady(const ObjRef&,SupportDroneKind,unsigned) noexcept{return false;}
bool CarrierSupportSlotAvailable(const ObjRef&,unsigned) noexcept{return false;}
bool ReserveCarrierSupportDrone(const ObjRef&,unsigned,std::uint64_t) noexcept{return false;}
unsigned char* PrepareCarrierSupportDrone(const float*,const float*,const ObjRef&,SupportDroneKind,unsigned,std::uint64_t,bool) noexcept{return nullptr;}
bool ConfirmCarrierSupportDrone(const ObjRef&,unsigned,std::uint64_t) noexcept{return false;}
bool CancelCarrierSupportDrone(const ObjRef&,unsigned,std::uint64_t) noexcept{return false;}
void CancelCarrierSupportTransaction(std::uint64_t) noexcept{}
bool SupportDroneLeft(const ObjRef&) noexcept{return false;}
int ApplyCarrierSupportRecall(const ObjRef&) noexcept{return -1;}
bool PvpNativeSupportDriver(const ObjRef&,ObjRef*) noexcept{return false;}
bool PvpMakeInheritedSupportPlan(const ObjRef&,support_net::Plan*) noexcept{return false;}
std::uint64_t SupportSourceKey(const ObjRef&) noexcept{return 0;}
bool ResolveSupportSource(std::uint64_t,ObjRef*) noexcept{return false;}
bool ResolveMarkIdentities(const unsigned char*,const unsigned char*,MarkIdentities*) noexcept{return false;}
bool SupportCommandRequesterMatches(void*,const char*) noexcept{return false;}
bool SubmitCarrierDroneNetworkRequest(const unsigned char*,unsigned,unsigned,const float*) noexcept{return false;}
support::Refusal PlanAirSupport(const SupportAircraft&,const float*,const float*,support::Route*,const float*,float) noexcept{return support::Refusal::unsupported;}
unsigned char* PrepareSupportAircraft(const SupportAircraft&,const float*,const wchar_t*) noexcept{return nullptr;}
bool ActivateSupportAircraft(unsigned char*,const SupportAircraft&,const float*,bool,const sortie::RunSpec&,const spread::Place&) noexcept{return false;}
bool DeleteSupportAircraft(const ObjRef&) noexcept{return false;}
bool SupportSoldiersReady() noexcept{return true;}
const wchar_t* SupportSoldierFailureText() noexcept{return L"";}
bool ApplySupportSoldierResource(const float*,std::uint32_t,const unsigned char*,bool,ObjRef*,const wchar_t*,std::uint64_t,std::uint64_t) noexcept{return false;}
bool CreateSupportSoldierUnregistered(const float*,std::uint32_t,const unsigned char*,bool,ObjRef*,const wchar_t*,std::uint64_t,std::uint64_t) noexcept{return false;}
bool SupportSoldierArmsReady() noexcept{return true;}
void LocalRequesterArms(support_net::RequesterArms* out) noexcept{*out=support_net::RequesterArms{};}
// commander.h: the commander mode's catalog (none in these tests).
support_net::PlanResult PlanCommander(std::uint32_t,const float*,std::uint64_t,SupportPlan*) noexcept {return support_net::PlanResult::refused;}
bool ValidateCommanderPlan(const SupportPlan&) noexcept {return false;}
bool ApplyCommanderPlan(std::uint64_t,const SupportPlan&,bool) noexcept {return false;}
void DestroyCommanderPlan(std::uint64_t) noexcept {}
bool CommanderRequestNotice(std::uint32_t,support_net::RequestStatus) noexcept {return false;}
// zw_vehicle_dispatch.h: the Vehicler's vehicles' catalogs (none in these tests).
support_net::PlanResult PlanZwVehicle(std::uint32_t,std::uint32_t,const float*,std::uint64_t,SupportPlan*) noexcept {return support_net::PlanResult::refused;}
bool ValidateZwVehiclePlan(const SupportPlan&) noexcept {return false;}
bool ApplyZwVehiclePlan(std::uint64_t,const SupportPlan&,bool) noexcept {return false;}
void NoteZwCrewVehicler(const ObjRef&) noexcept {}   // zw_vehicle_dispatch.cpp: a Vehicler NPC's own vehicle, not under test here
void DestroyZwVehiclePlan(std::uint64_t) noexcept {}
bool ZwVehicleRequestNotice(std::uint32_t,support_net::RequestStatus) noexcept {return false;}
void ZwVehicleTick() noexcept {}
void ResetZwVehicles() noexcept {}
bool PresetHandArms(int,int,std::uint64_t* a,std::uint64_t* b) noexcept{*a=0;*b=0;return false;}
support_net::PlanResult NpcArmsLoaded(const support_net::Plan&) noexcept{return support_net::PlanResult::ready;}
void RescueHeliDeployed(unsigned char*,const float*,bool,const ObjRef&) noexcept{}
bool SupportTransactionRequester(std::uint64_t,ObjRef*) noexcept{return false;}
bool SubDeck(const float*,float*) noexcept{return false;}
int RescueTakeoffPads(float (*)[3],int) noexcept{return 0;}
support::Refusal PlanTakeoffSupport(const SupportAircraft&,const float*,const float (*)[3],int,support::Route*) noexcept{return support::Refusal::noEntry;}
void RescueRequestFailed(const wchar_t*) noexcept{}
bool SupportAircraftReady(const SupportAircraft&) noexcept{return false;}
const wchar_t* SupportAircraftFile(const SupportAircraft&) noexcept {return L"EDF6VC_TEST.SGO";}
bool SupportRunLoad(const SupportAircraft&,const VehicleLoadout*,sortie::RunLoad*,float*) noexcept {return false;}
bool TransportDeliver(const void*,const void* const*,int,const float*,bool) noexcept{return false;}
bool TransportParadrop(const void*,const float*) noexcept{return false;}
bool JetFerry(const void*,const float*,const float*) noexcept{return false;}
bool AirdropReady(SupportVehicleKind) noexcept{return false;}
bool AirdropBegin(const void*,SupportVehicleKind,const float*,bool) noexcept{return false;}
void AirdropAbandon(const void*) noexcept{}
bool JetWithdrawNow(const void*,const char*) noexcept{return false;}
bool HeliStartLeaving(const void*) noexcept{return false;}
bool IsHelicopter(const void*) noexcept{return false;}
bool DeriveSupportSoldierNetId(const void*,unsigned,unsigned char*) noexcept{return false;}
bool RegisterSupportObject(const void*,const unsigned char*) noexcept{return false;}
bool FollowSupportSoldier(const ObjRef& who,const ObjRef& leader) noexcept {
    Follow(static_cast<unsigned char*>(const_cast<void*>(who.obj)),static_cast<unsigned char*>(const_cast<void*>(leader.obj)));return true;
}
bool DeleteSupportSoldier(const ObjRef&) noexcept{return false;}
bool HoldSupportSoldier(const ObjRef&,bool) noexcept{return true;}
bool SupportVehicleReady(SupportVehicleKind,SupportCrewMode) noexcept{return false;}
unsigned char* SpawnSupportVehicle(SupportVehicleKind,SupportCrewMode,const float*,const float*,const void*,const wchar_t*) noexcept{return nullptr;}
bool SupportDrillTransportReady() noexcept{return false;}
unsigned char* SpawnSupportDrillTransport(const float*,const float*,const void*) noexcept{return nullptr;}
bool SupportVariantReady(const wchar_t*) noexcept{return false;}
void NoteMissingVariant(const wchar_t*,const char*) noexcept{}
void SupportVariantHello(std::uint32_t*,unsigned char*) noexcept{}
bool SupportPeersApplyVariants() noexcept{return true;}
bool SupportPeersHaveVariantFile(std::uint64_t) noexcept{return true;}
bool DeleteSupportVehicle(unsigned char*) noexcept{return false;}
void ConfigureSupportNet(const support_net::Hooks&) noexcept{}
bool SubmitSupportRequest(int,const float*,wchar_t*,std::size_t,std::uint64_t,const sortie::RunSpec&) noexcept{return false;}
void SupportNetTick() noexcept{}
void ResetSupportNet() noexcept{}
void ReportSupportFailure(std::uint64_t) noexcept{}
bool SupportTransactionActive(std::uint64_t) noexcept{return supportSessionActive;}
const char* SupportPeerPuid(std::uint32_t) noexcept{return nullptr;}
namespace roomsync { bool RoomMemberConfig(const char*,SupportConfig*) noexcept{return false;} }
bool ValidateMissionCrewPlan(const SupportPlan&) noexcept{return false;}
bool ApplyMissionCrewPlan(std::uint64_t,const SupportPlan&,bool) noexcept{return false;}
void DestroyMissionCrewPlan(std::uint64_t) noexcept{}
void InstallMissionCrewSupport() noexcept{}
void ResetMissionCrewSupport() noexcept{}
void MissionCrewQuietTick() noexcept{}
bool InstallMissionParticipantGate(MissionParticipantAdmission,MissionPlayerCreated) noexcept{return true;}
bool MissionParticipantGateReady() noexcept{return true;}
bool SupportMissionPlayerAllowed(int) noexcept{return true;}
void NoteSupportMissionPlayerCreated(int,const ObjRef&) noexcept{}
bool MissionParticipantCreationsMatch(const ObjRef*,unsigned) noexcept{return true;}
bool ReadMissionParticipants(void**,unsigned,unsigned*,unsigned*) noexcept{return true;}
namespace support_net {bool ValidPlan(const Plan& p,bool) noexcept{return p.count>0&&p.count<=kMaxUnits;}}
bool NpcPrepareVehicleRoutePost(unsigned char*,const float*,float) noexcept{return false;}
bool HeliCommand(const void*,const Command&,const ObjRef&) noexcept{return false;}
bool JetCommand(const void*,const Command&,const ObjRef&,const ObjRef&) noexcept{return false;}
SupportEntry JetSupportEntry(const void*,const float*) noexcept{return SupportEntry::flying;}
SupportEntry HeliSupportEntry(const void*,const float*) noexcept{return SupportEntry::flying;}
PlayArea MapPlayArea() noexcept{return {{-930,-930},{930,930},true,0,true};}
float HavokHalf() noexcept {return 3000.0f;}
float HavokTop() noexcept {return 3000.0f;}
bool PlayAreaMeasured() noexcept{return true;}
bool SupportAircraftLeft(const ObjRef&) noexcept{return false;}
bool MapGroundNear(float,float,float,float* y,bool) noexcept{*y=0;return true;}
}
namespace {
int checks=0;
void Check(bool ok,const char* why){++checks;if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}}
alignas(16) unsigned char units[4][0x2200]{},identities[4][0x20]{},weapon[0xC00]{};
unsigned char* weaponList[]={weapon};
void Unit(unsigned i,float x) {
    using namespace crew;
    auto* h=units[i];std::memset(h,0,sizeof(units[i]));std::memset(identities[i],0,sizeof(identities[i]));
    Put<const void*>(h,0,image+kSoldiers[0].vtable);Put<void*>(h,kSelfCtrl,identities[i]);
    Put<long>(identities[i],8,1);Put<long>(identities[i],12,1);Put<int>(h,kTeam,kTeamFriend);
    Put<float>(h,kPosition,x);h[kListFlags]|=kInAiList;Put<unsigned>(h,kControlMask,kMaskMove);
    Put<float>(h,kHumanHp,100);Put<float>(h,kHumanHpMax,100);
    Put<void*>(h,kWeapons,weaponList);Put<std::uint64_t>(h,kWeaponCount,1);
}
void Tick(bool dispatch=true,bool move=true) {
    using namespace crew;
    npcFixtureMs+=16;++frame;world.frame=frame;
    if(dispatch)SupportDispatchTick();
    Think(units[0],0);
    for(unsigned i=1;i<4;++i) {
        // The original native follow intent is already present when the plugin's Think wrapper runs.
        Put<float>(units[i],kMoveX,0.25f);Put<float>(units[i],kMoveZ,0);
        Think(units[i],0);
    }
    if(move) {
        auto* h=units[0];const float x=At<float>(h,kPosition)+At<float>(h,kMoveX)*0.16f;
        const float z=At<float>(h,kPosition+8)+At<float>(h,kMoveZ)*0.16f;
        Put<float>(h,kPosition,x);Put<float>(h,kPosition+8,z);
        // Scene fixture advances existing followers near their real leader, without changing links.
        for(unsigned i=1;i<4;++i){Put<float>(units[i],kPosition,x-static_cast<float>(i));Put<float>(units[i],kPosition+8,z);}
    }
}
}
int main() {
    using namespace crew;
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x2200000,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));
    Check(image!=nullptr,"inert EDF image fixture allocated");
    Jump(kSetFollow,reinterpret_cast<const void*>(&FollowRec));Reset();ResetSupportDispatch();
    config.npcEvade=false;config.npcFireLane=false;config.npcGuardFormation=10;sessionOn=true;host=true;
    Put<float>(weapon,kArmReach,100);Put<float>(weapon,kArmDamage,10);Put<int>(weapon,kWeaponAmmo,100);
    for(unsigned i=0;i<4;++i)Unit(i,-900-static_cast<float>(i));
    Check(deployments.Append("fixture deployments")!=nullptr,"the fixture deployment rows exist (the spawn path allocates them first)");
    auto& d=deployments[0];d.used=true;d.assigned=true;d.networked=true;d.id=7001;d.born=npcFixtureMs;
    d.plan.catalogId=21;d.plan.count=4;
    for(unsigned i=0;i<4;++i){d.objects[i]=ObjRef::Of(units[i]);d.plan.units[i].resourceId=i ? kSoldier : kLeader;
        if(i)FollowSupportSoldier(d.objects[i],d.objects[0]);}
    SupportDispatchTick();
    Check(d.used && !d.started && !FindSquad(units[0]),"first activation waits for initial Think registration without rolling back new actors");
    Tick();Tick();Check(d.started && FindSquad(units[0])->routeActive,"online authority starts route once native squad is known");
    Check(follows==3 && At<void*>(units[1],kNpcLeaderOffset)==units[0],"support preserves real native follower links");
    // Ordinary MoveTo on the same direct 900 m order: before 2026-10-09 its whole-route search ran out of its bounds and
    // the soldier stood (the map's long move orders stood for most of a minute). Now it walks a first leg under its
    // horizon (ground_navigation.h Profile::horizon) on the same 2 m cell and node bound -- never the whole route at once.
    auto* fine=Entry(units[0],npcFixtureMs);bool ordinaryLongMoving=false;
    for(int i=0;i<2200 && !ordinaryLongMoving;++i) {
        npcFixtureMs+=16;++frame;world.frame=frame;
        MoveTo(units[0],Pos(units[0]),d.plan.target,kInfantryRouteStop,npcFixtureMs);
        ordinaryLongMoving=At<float>(units[0],kMoveX)!=0.0f || At<float>(units[0],kMoveZ)!=0.0f;
    }
    Check(ordinaryLongMoving && fine->navigation.partial && !fine->navigation.failed && fine->navigation.profile.cell==2 &&
          fine->navigation.profile.horizon>0.0f && fine->navigation.length<npc::navigation::kPath,
        "ordinary MoveTo walks the same direct 900m order in legs: a first leg under its horizon, not the whole route");
    // Testhub #41 / #47: the stick was eased by the distance to the next waypoint (the route's 2 m cells), so every
    // soldier walked its routes at 37-77 % of its speed; 900 m from its goal it is at full stick.
    Check(std::hypot(At<float>(units[0],kMoveX),At<float>(units[0],kMoveZ))>0.99f,
        "...at full stick far from its goal: eased only over the last metres, not at every waypoint");
    Check(fine->navigation.profile.ahead,"...with the next leg searched while it walks this one (Profile::ahead)");
    {   // Review 2026-11-21: eased by the straight distance to the goal, one 3 m behind a wall and 40 m round it was walked
        // to at 0.3-0.6 stick the whole way. Eased only on the route's last edge, by what is left of it.
        auto& nav=fine->navigation;const auto profile=nav.profile;
        const float* const p0=Pos(units[0]);const npc::navigation::Point at{p0[0],0,p0[2]};
        const float goal[3]={p0[0]+3.0f,0,p0[2]};
        auto route=[&](std::initializer_list<npc::navigation::Point> round) {
            npc::navigation::Begin(nav,at,{goal[0],goal[1],goal[2]},profile,npcFixtureMs);nav.hull=nullptr;
            for(const auto& q:round)nav.path[nav.length++]={at.x+q.x,0,at.z+q.z};
            npcFixtureMs+=16;++frame;world.frame=frame;
            MoveTo(units[0],p0,goal,1.0f,npcFixtureMs);
            return std::hypot(At<float>(units[0],kMoveX),At<float>(units[0],kMoveZ));
        };
        const float roundWall=route({{0,0,5},{0,0,10},{0,0,15},{0,0,20},{3,0,20},{3,0,15},{3,0,10},{3,0,5},{3,0,0}});
        Check(roundWall>0.99f && nav.length==9 && nav.cursor==0,"a goal 3 m off, 40 m round a wall: full stick (the route's first edge)");
        const float last=route({{3,0,0}});
        Check(std::fabs(last-((3.0f-1.0f)/6.0f+0.3f))<0.01f,"its last edge, 3 m of it left: eased by what is left of it");
    }
    fine->navigation={};
    Think(units[0],0); // the isolated negative-control loop did not run the normal Think registration
    const auto originalNodeLimit=npc::navigation::kNodes;
    int frames=0;bool progressed=false;
    for(;frames<2500 && !progressed;++frames){Tick();progressed=At<float>(units[0],kPosition)>-890;}
    Check(progressed && d.infantry[0].navigation.profile.cell==4 && soldiers[0].navigation.profile.cell==2,
        "dispatcher coarse route feeds ordinary cell2 MoveTo and actually advances a 900m entrance");
    Check(originalNodeLimit==1536,"long entrance does not expand global search capacity");
    auto* q=FindSquad(units[0]);Soldier* soldier=Entry(units[0],npcFixtureMs);
    const auto* oldLeader=At<void*>(units[1],kNpcLeaderOffset);const int oldFollows=follows;
    float same[3];std::memcpy(same,q->routePoint,12);
    soldier->target=ObjRef::Of(other);soldier->spotSet=true;soldier->spot[0]=123;
    NpcPrepareSquadRoute(units[0],same,1);
    Check(soldier->target.obj==other && soldier->spotSet && soldier->spot[0]==123 && follows==oldFollows,
        "waypoint refresh does not clear combat state or reparent followers");
    // The real combat branch remains before quiet route movement, even while ingress continues.
    Put<void*>(other,kSelfCtrl,ctrl);Put<long>(ctrl,8,1);Put<long>(ctrl,12,1);other[kDead]=0;
    const float x=At<float>(units[0],kPosition);
    world.enemies=1;world.enemy[0]=Enemy{other,{x+20,0,0},1};soldier->spotSet=true;
    soldier->spot[0]=x;soldier->spot[1]=0;soldier->spot[2]=5;soldier->spotAt=npcFixtureMs;
    Tick(true,false);
    Check(soldier->target.obj==other && q->routeActive,"nearby combat retains its target during route updates");
    const auto* battlePos=Pos(units[0]);const float battleEye[3]={battlePos[0],battlePos[1]+kEye,battlePos[2]};
    ArmsSeen battleArms{};
    const auto battle=Drive(*soldier,units[0],kSoldiers[0],ArmsOf(units[0],battleArms),nullptr,battleEye,battlePos,q,npcFixtureMs);
    Check(std::strcmp(battle.move,"combat spot")==0,"actual Drive selects combat movement ahead of the support route");
    world.enemies=0;wall=true;
    for(int i=0;i<12;++i)Tick(true,false);
    Check(At<float>(units[0],kMoveX)==0 && At<float>(units[0],kMoveZ)==0,"blocked coarse or fine route stops leader instead of walking through wall");
    wall=false;
    Check(At<void*>(units[1],kNpcLeaderOffset)==oldLeader && At<float>(units[1],kMoveX)==0.25f,
        "quiet followers keep their native follow input while leader waits");
    // Remote copies cannot acquire/update the route or have their intent rewritten here.
    Put<unsigned char>(units[0],edf::kRiderNet+edf::kNetFlags,1);Put<float>(units[0],kMoveX,0.73f);
    Check(!NpcPrepareSquadRoute(units[0],same,1),"remote leader cannot accept a local route");
    Think(units[0],0);Check(At<float>(units[0],kMoveX)==0.73f,"remote Think leaves replicated intent untouched");
    Put<unsigned char>(units[0],edf::kRiderNet+edf::kNetFlags,0);
    for(;frames<18000 && !d.delivered;++frames)Tick();
    Check(d.delivered && std::fabs(At<float>(units[0],kPosition))<=kInfantryArrival+0.1f,
        "ordinary NPC Think inputs carry leader all the way from 900m entrance to final destination");
    // Goals on (the default): the destination is the squad's own hold goal (npc_goal_logic.h), taken up on its next
    // frame as a guard there with the configured formation; no order of the player's is made for it.
    Check(q->cmd.order==Order::none && !q->routeActive && q->goal.base.kind==npcgoal::Kind::hold && q->goal.base.at[0][0]==d.plan.target[0],
        "arrival makes the destination the squad's own hold goal");
    Tick(false,false);Tick(false,false);
    Check(Exec(*q).order==Order::guard && Exec(*q).at[0]==d.plan.target[0] && q->goalDriving && q->guardShape==npc::formation::Shape::perimeter,
        "arrival restores final guard and configured formation once");
    Check(follows==3 && At<void*>(units[1],kNpcLeaderOffset)==units[0],"entire ingress never recreates follower relationships");
    q->cmd={};q->routeActive=true;sessionOn=false;
    const float takeover[3]={At<float>(units[0],kPosition),0,0};
    Check(SquadCommand(units[0],Command{Order::guard,{takeover[0],takeover[1],takeover[2]}}) &&
          !NpcPrepareSquadRoute(units[0],takeover,1) && q->routeCancelled,
          "explicit player squad order permanently takes ownership from this ingress route");
    Check(!routePvpForgotten,"infantry ownership remains bound throughout ingress and combat");
    Destroy(7001);
    Check(routePvpForgotten==4 && !d.used,"explicit squad rollback forgets all four actual infantry ownership records");
    ResetSupportDispatch();ResetNpcAi();VirtualFree(image,0,MEM_RELEASE);image=nullptr;
    std::printf("support_infantry_route_test: %d checks passed after %d frames\n",checks,frames);
}
