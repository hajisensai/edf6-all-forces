// Support requests select and verify an entry before any object exists. The host sends the resulting
// matrices to peers. Real soldiers board stationary hulls, then the existing vehicle controllers enter.
#include "campaign_field.h"
#include "arrival_frame.h"
#include "flight_plan.h"
#include "support_arrival.h"
#include "support_arrival_logic.h"
#include "streamworld.h"
#include "stream_navigation.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "scene.h"
#include "heli.h"
#include "jet.h"
#include "netprobe.h"
#include "strikes.h"
#include "view.h"
#include "mapcmd.h"
#include "scopereticle.h"
#include "lazy_rows.h"
#include "support_call.h"
#include "support_aircraft.h"
#include "support_submarine.h"
#include "support_source.h"
#include "carrier_drone_net.h"
#include "pvp_native.h"
#include "preload_set.h"   // SupportCatalogReach
#include "command_identity.h"
#include "support_drone.h"
#include "subcarrier.h"
#include "support_config.h"
#include "support_policy.h"
#include "support_soldier.h"
#include "npc_arms.h"
#include "support_spawn.h"
#include "support_net.h"
#include "support_protocol.h"
#include "apc_troops.h"
#include "pvp.h"
#include "mission_crew_support.h"
#include "mission_participants.h"
#include "mission_participant_gate.h"
#include "ground_navigation.h"
#include "ground_snap.h"
#include "npcai.h"
#include "config.h"
#include "online_authority.h"
#include "memory.h"
#include "origin_shift.h"
#include "hudtext.h"
#include "transport.h"
#include "support_variants.h"
#include "room_sync.h"
#include "airdrop.h"
#include "support_offline_logic.h"
#include "helipad.h"
#include "support_points.h"
#include "support_warning.h"
#include "commander.h"
#include "commander_logic.h"
#include "zw_vehicle_dispatch.h"
#include <cwchar>
#include <cstring>
#include <new>
#include <type_traits>
#include "i18n.h"

namespace crew {
// Implemented by the real-crew adapter; no imaginary rider participates in deployment.
int NpcBoardCrew(unsigned char*,unsigned char* const*,int) noexcept;
int NpcSeatCrewNow(unsigned char*,unsigned char* const*,int) noexcept;
bool NpcPrepareVehicleRoutePost(unsigned char*,const float*,float) noexcept;
bool NpcReleaseVehicleCrew(unsigned char*) noexcept;
bool RegisterSupportObject(const void*,const unsigned char*) noexcept;
void ReportSupportFailure(std::uint64_t) noexcept;
bool SupportTransactionActive(std::uint64_t) noexcept;
bool HoldSupportSoldier(const ObjRef&,bool) noexcept;
namespace {
constexpr std::uint32_t kSoldier=kSupportRangerResource,kLeader=kSupportLeaderResource,
    kAircraft=kSupportAircraftResource,kVehicle=kSupportVehicleResource;
constexpr int kDeployments=support_net::kDeploymentRows;
constexpr ULONGLONG kBoardLimit=120000;
constexpr ULONGLONG kStuckMs=20000;   // a delivery making no way this long gets off where it is (see Deployment::stuckSince)
constexpr float kStuckMove=5.0f;      // m: moved this far from where its wait began, it is making way
// A delivered squad's point: held as its own goal (npc_goal_logic.h: it may go to help a pressed friend or regroup, and
// comes back), with goals off (NpcGoals=0) as a guard order.
void HoldSupportPoint(const void* top,const float* target) noexcept {
    if(Cfg().npcGoals) {
        const char* why=nullptr;
        if(!NpcSquadSetGoal(top,npcgoal::HoldBase(target),ObjRef{},&why))
            Log("SUPPORT squad %p delivered at (%.0f,%.0f,%.0f): its hold goal not set (%s)",top,target[0],target[1],target[2],
                why ? why : "?");
    } else NpcSquadSetOrder(top,mapcmd::Command{mapcmd::Order::guard,{target[0],target[1],target[2]}},false);
}
// The deployments' trace (always on, rate-limited): every kTraceMs while it comes in, kTraceAfterMs on after delivery.
constexpr ULONGLONG kTraceMs=5000,kTraceAfterMs=60000;
constexpr float kVehicleWaypointRadius=1.5f,kVehicleDriverHold=1.0f,kVehicleArrival=5.0f;
constexpr float kInfantryWaypointRadius=1.5f,kInfantryRouteStop=1.0f,kInfantryArrival=3.0f;
constexpr int kPlanCallsPerFrame=3;
// The streamed ground (streamworld.h StreamWorldHoldLocal) held under a call's point while the call is planned and comes in.
constexpr float kStreamHoldRadius=256.0f;
constexpr unsigned kStreamHoldMs=180000;

// The planner is allowed to choose a provisional route over unloaded
// terrain. Before a plan can be issued, request its actual lanes and
// repeat the original roof, ground and corridor checks after they load.
// A sample covers the whole subsegment and the same 45 m envelope as
// airstrike.cpp EntryClear, including diagonal tile crossings.
bool AirCorridorLoaded(const float* from,const float* to,std::uint64_t ms) noexcept {
    if(!streamnav::access.ready || !streamnav::Valid(from) || !streamnav::Valid(to))return true;
    const float x=to[0]-from[0],z=to[2]-from[2],extent=std::fmax(std::fabs(x),std::fabs(z));
    // Segments stay shorter than a tile even after padding both sides.
    // Keep the ready-tile cache local: a later tick may move a tile.
    const int intervals=std::clamp(static_cast<int>(std::ceil(extent/512.f)),1,64);
    streamnav::Resident available;
    float last[3]={from[0],from[1],from[2]};
    bool ready=true;
    for(int i=1;i<=intervals;++i) {
        const float t=static_cast<float>(i)/static_cast<float>(intervals);
        const float sample[3]={from[0]+t*x,from[1],from[2]+t*z};
        const float* end=i==intervals ? to : sample;
        if(!streamnav::Segment(last,end,45.f,ms,available))ready=false;
        std::memcpy(last,end,sizeof(last));
    }
    return ready;
}

// Called both by the host before publishing an air plan and by every
// member during PREPARE. Reconstruct each lane from its actual matrix,
// never from this machine's aircraft preset or current camera.
support_net::PlanResult AirSupportGround(const SupportPlan& plan) noexcept {
    using support_net::PlanResult;
    if(!streamnav::access.ready || !plan.count || plan.count>support_net::kMaxUnits ||
       plan.catalogId>=static_cast<unsigned>(SupportCallCount()))return PlanResult::ready;
    const auto airborne=kAircraft+kSupportAirborneOffset+plan.catalogId;
    if(plan.units[0].resourceId!=airborne)return PlanResult::ready;
    const auto ms=GameMs();
    bool ready=streamnav::Landing(plan.target,kStreamHoldRadius,ms);
    const float* lead=plan.units[0].matrix+12;
    for(unsigned i=0;i<plan.count;++i) {
        const auto& unit=plan.units[i];
        if(unit.role || unit.resourceId!=airborne)continue;
        const float* start=unit.matrix+12;
        const float finish[3]={plan.target[0]+(start[0]-lead[0])+unit.matrix[8]*plan.run.half,
                               plan.target[1],
                               plan.target[2]+(start[2]-lead[2])+unit.matrix[10]*plan.run.half};
        if(!AirCorridorLoaded(start,finish,ms))ready=false;
    }
    return ready ? PlanResult::ready : PlanResult::pending;
}

// Preserve the call and both ends of the assigned run on peers, too.
// Its target can be different from the request after RunLengthen.
void HoldAirSupport(const SupportPlan& plan) noexcept {
    if(!streamnav::access.ready || !plan.count ||
       plan.units[0].resourceId!=kAircraft+kSupportAirborneOffset+plan.catalogId)return;
    if(!(plan.run.half>0.f)) {
        StreamWorldHoldLocal(plan.target,kStreamHoldRadius,kStreamHoldMs);
        return;
    }
    // A long run can span three or more tiles. Cover its entire band
    // with overlapping discs, each small enough for the building queue.
    int planes=0;
    for(unsigned i=0;i<plan.count;++i)if(!plan.units[i].role && plan.units[i].resourceId==plan.units[0].resourceId)++planes;
    const float width=spread::RunHalfWidth(planes);
    const int pieces=std::hypot(plan.run.half,width)<=kStreamHoldRadius-1.f ? 1 :
                     std::hypot(plan.run.half/3.f,width)<=511.f ? 3 : 5;
    const float span=plan.run.half/static_cast<float>(pieces);
    const float radius=std::fmax(kStreamHoldRadius,std::hypot(span,width)+1.f);
    const float* heading=plan.units[0].matrix+8;
    StreamWorldHoldLocal(plan.target,radius,kStreamHoldMs);
    for(int i=1;i<=pieces/2;++i)for(float side:{-1.f,1.f}) {
        const float d=side*static_cast<float>(i)*2.f*span;
        const float point[3]={plan.target[0]+heading[0]*d,plan.target[1],plan.target[2]+heading[2]*d};
        StreamWorldHoldLocal(point,radius,kStreamHoldMs);
    }
}
static_assert(kInfantryRouteStop<kInfantryWaypointRadius,"leader must advance before quiet movement stops");
static_assert(kVehicleDriverHold<kVehicleWaypointRadius,"a route must advance before its driver stops");
struct Planning {
    bool active=false;std::uint32_t catalog=0;float target[3]{};
    sortie::RunSpec run;
    // The request's composed load (support_call.h PackSupportLoadout; 0: the call's own) and, once Plan has looked at it,
    // whether it is planned (`composed`, the load in `load`) or the call's own load stands in.
    std::uint64_t loadout=0;bool loadKnown=false,composed=false;SupportLoadout load{};
    int edge=0,clearedEntry=-1;npc::navigation::RouteState navigation{};
    bool entriesMade=false;support::GroundEntries entries{};   // fixed at the request: the caller moves on meanwhile
    // Underground an infantry call is planned as a drill transport (DrillPlan) first; no entry connected to the point by a
    // route that hull can drive (the caves narrower than it), its soldiers walk in from the entries instead.
    bool onFoot=false;
    // A ground vehicle under open sky comes down on canopies near the point (support_arrival_logic.h DropCandidates, the
    // entries then its landing points); none of them fit (roofed, steep, no route): its ground entries as before.
    bool dropDecided=false,drop=false;
};
Planning planning{};
static_assert(arrival::kDropMost<=support::kGroundEntryMost,"the landing points fit the entries' table");
// The planning and deployment rows hold route states (ground_navigation.h RouteState, ~150 KB each): `row={}` would
// build the empty value as a stack temporary first. Renew value-initialises the row where it stands.
template<class T>
void Renew(T& row) noexcept {
    static_assert(std::is_trivially_destructible_v<T>,"rows are plain data");
    ::new(static_cast<void*>(&row)) T{};
}

struct InfantryRoute {
    npc::navigation::RouteState navigation{};
    bool given=false,done=false,released=false;
    ULONGLONG seekingSince=0;
    unsigned acting=0; // index + 1 of the native successor, if any
};
struct Deployment {
    bool used=false,remote=false,started=false,delivered=false,networked=false,assigned=false;
    std::uint64_t id=0;ULONGLONG born=0;
    SupportPlan plan{};ObjRef objects[support_net::kMaxUnits]{};
    npc::navigation::RouteState navigation{};
    float vehicleSample[3]{};ULONGLONG vehicleSampleAt=0;
    InfantryRoute infantry[3]{}; // one bounded coarse route per leader, not per follower
    ULONGLONG retiredFrame[support_net::kMaxUnits]{}; // an aircraft's crew deleted at this frame + 1 (Retire)
    bool withdrawing=false; // its ground vehicle sent off by a map order (SupportWithdrawVehicle): driven off, removed unseen
    // Where it drives to leave (support_arrival.h ArrivalWithdrawPoint: away from the player, out of sight first) and since
    // when it has been leaving (kWithdrawMostMs: removed where it is, logged, rather than driven about for ever).
    bool exitChosen=false;float exitAt[3]{};ULONGLONG withdrawSince=0;
    // The soldiers it delivered as a squad (handed to transport.cpp TransportDeliver): the player's now. Retire /
    // WithdrawGround put one still seated off, never delete it with the crew (2026-10-11 review: a squad that left its
    // trip while aboard went home with the vehicle and was deleted there).
    bool carried[support_net::kMaxUnits]{};
    // An aircraft handed over (AirArrival): its guard to the call point let go on its own arrival, or nothing left to let
    // go (lost, withdrawing, under the player's own order). `lost`: a unit died on the way in (logged once).
    bool released[support_net::kMaxUnits]{};
    bool lost=false;
    // Since when its ground vehicle (or an infantry leader's route, by index + 1) has made no way (GameMs; 0: it moves).
    // 2026-10-10 "我摇的人还没到目的地成棍木了": a route that stayed pending / blocked held the truck and its passengers (or a
    // walking squad's quiet movement) where they stood for the rest of the mission. Past kStuckMs they get off / are let go.
    ULONGLONG stuckSince=0,infantryStuck[3]{};
    float stuckAt[3]{},infantryAt[3][3]{};   // where each was when its stuckSince began
    // The trace (Trace): when last logged, when delivered, each unit's place at the last line.
    ULONGLONG tracedAt=0,deliveredAt=0;
    float traced[support_net::kMaxUnits][3]{};
};
IncrementalRows<Deployment,kDeployments> deployments;
// No cooldown after a delivery (the user, 2026-10-25: 「支援调度 30 秒的全局冷却 删掉」; a limit will be the calls' pt): a call
// waits only for the one still being planned.
bool offlinePending=false;std::uint64_t nextOffline=1;
// An offline request planned, its soldiers' player weapons loading (npc_arms.h NpcArmsLoaded) before it is made.
bool offlinePlanned=false;SupportPlan offlinePlan{};
ULONGLONG offlineSince=0;   // GameMs the offline request was accepted (support_offline_logic.h: its deadline)
wchar_t status[160]{};
struct LocalRequest {
    bool shown=false,acceptNotices=false,hasNotice=false;
    std::uint32_t id=0;
    support_net::RequestStatus state=support_net::RequestStatus::accepted;
    wchar_t text[128]{};
};
LocalRequest localRequest{};
bool configured=false,configNoticeShown=false;
ULONGLONG dispatchFrame=~ULONGLONG{0};
void Status(const wchar_t* text) noexcept {_snwprintf_s(status,_countof(status),_TRUNCATE,L"%ls",text);}
// The sea rescue's own outcome line (2026-10-10, the user: the rescue and the map's support do not touch each other):
// its request, refusals and deployment never write the map's status / request notice; heli.cpp shows this one.
wchar_t rescueNote[160]{};
bool rescueSubmitting=false,rescueEnded=false;std::uint32_t rescueRequest=0;   // the rescue's support_net request id (a guest's)
void RescueNote(const wchar_t* text) noexcept {_snwprintf_s(rescueNote,_countof(rescueNote),_TRUNCATE,L"%ls",text);}
bool IsRescue(std::uint32_t catalog) noexcept;
// A refusal: shown, and logged with an ASCII cause (the log is not wide; the 2026-10-09 report had no trace at all
// of why nothing came).
void Refuse(std::uint32_t catalog,const char* cause,const wchar_t* text) noexcept {
    if(IsRescue(catalog))RescueNote(text);else Status(text);
    Log("SUPPORT plan catalog=%u refused: %s",catalog,cause);
}
// Every online world, including a single admitted participant, uses the one registered Session/token lifecycle.
// Only a true offline mission may create local unregistered deployments.
bool LocalAuthority() noexcept {return !InSession();}
void RequestNotice(std::uint32_t request,support_net::RequestStatus state) noexcept {
    using support_net::RequestStatus;
    // A commander's NPC request (commander.cpp): its own, never the map's line nor a paid call's.
    if(CommanderRequestNotice(request,state))return;
    if(ZwVehicleRequestNotice(request,state))return;   // a Vehicler's vehicle (zw_vehicle_dispatch.cpp)
    // The rescue's own request: told to the rescue only (its id taken from the accepted notice of its submission).
    if(rescueSubmitting && state==RequestStatus::accepted && request){rescueRequest=request;rescueEnded=false;return;}
    if(request && request==rescueRequest) {
        if(state<RequestStatus::refused || rescueEnded)return;   // told once; its id is kept so it never reaches the map's line
        static const wchar_t* const kWhy[]={L"",L"",N_(L"开房者拒绝了救援请求：环境、资源或当前部署条件不满足"),N_(L"救援请求超时：部署规划或对象同步超时"),
                                            N_(L"这次救援部署已取消"),N_(L"联机会话中断，救援请求未完成")};
        Log("SUPPORT rescue request %u ended without a heli (status %u)",request,static_cast<unsigned>(state));
        rescueEnded=true;RescueRequestFailed(i18n::Tr(kWhy[static_cast<unsigned>(state)]));
        return;
    }
    // A paid call's pt (support_points.h): kept once delivered, given back when it came to nothing. A request not paid for
    // (a test's) owes nothing and settles nothing.
    if(request && state==RequestStatus::active)SupportPointsSettle(request,false);
    else if(request && state>=RequestStatus::refused)SupportPointsSettle(request,true);
    if(!localRequest.acceptNotices || !request || request<localRequest.id)return;
    if(request==localRequest.id && localRequest.hasNotice) {
        if(localRequest.state>=RequestStatus::refused)return;
        if(localRequest.state==RequestStatus::active && state==RequestStatus::accepted)return;
    }
    const wchar_t* text=nullptr;
    switch(state) {
    case RequestStatus::accepted:text=EDF_TR(L"支援调度中：规划入场路线并同步部署");break;
    case RequestStatus::active:text=EDF_TR(L"支援已出动");break;
    case RequestStatus::refused:text=EDF_TR(L"开房者拒绝了本机支援请求：环境、资源或当前部署条件不满足");break;
    case RequestStatus::timeout:text=EDF_TR(L"本机支援请求超时：部署规划或对象同步超时");break;
    case RequestStatus::cancelled:text=EDF_TR(L"本机这次支援部署已取消");break;
    case RequestStatus::interrupted:text=EDF_TR(L"联机会话中断，本机支援请求未完成");break;
    }
    if(!text)return;
    localRequest.id=request;localRequest.state=state;localRequest.shown=localRequest.hasNotice=true;
    _snwprintf_s(localRequest.text,_countof(localRequest.text),_TRUNCATE,L"%ls",text);
}
int AirCount() noexcept {return SupportAirCallCount();}
int GroundStart() noexcept {return AirCount()+2;}
bool InfantryCatalog(std::uint32_t catalog) noexcept {
    return catalog==static_cast<unsigned>(AirCount()) || catalog==static_cast<unsigned>(AirCount()+1);
}
// Underground the infantry calls come in a drill transport (support_spawn.h kSupportDrillTransport; the user: 「地底可以用
// 钻地坦克」, docs/re/insertion-re.md §5): it drives in from a ground entry with the soldiers aboard, they get off at the point
// as a crewed APC's passengers do (TransportDeliver) and it drives back to its entry (WithdrawGround). The same two
// entries, no entry of its own: a SupportVehicleKind or a catalog entry more would move every later index (the
// transports, the airdrops, the strikes, the rescue) and add an airdrop. Its plan: the hull, its driver, the riders.
bool DrillPlan(const SupportPlan& plan) noexcept {
    return plan.count && plan.units[0].resourceId==kSupportDrillTransportResource && InfantryCatalog(plan.catalogId);
}
// A ground hull of the dispatcher's (a stock kind's, the drill transport): not the submarine's / drones' (their own range).
bool GroundHullResource(std::uint32_t resource) noexcept {
    return (resource>=kVehicle && resource<kVehicle+static_cast<unsigned>(kSupportVehicleCount)) || resource==kSupportDrillTransportResource;
}
// A ground vehicle's plan whose hull comes down on canopies (support_arrival_logic.h IsDropPlan: made over its crew's ground).
bool DropPlan(const SupportPlan& plan) noexcept {
    return plan.count>=2 && plan.units[0].resourceId>=kVehicle && plan.units[0].resourceId<kVehicle+static_cast<unsigned>(kSupportVehicleCount) &&
           plan.units[1].role==1 && arrival::IsDropPlan(plan.units[0].matrix[13],plan.units[1].matrix[13]);
}
npc::navigation::Profile InfantryRouteProfile() noexcept {
    npc::navigation::Profile profile;profile.cell=4;profile.waypointRadius=kInfantryWaypointRadius;profile.greed=npc::navigation::kRouteGreed;return profile;
}
bool GroundCatalog(std::uint32_t id,SupportVehicleKind& kind,SupportCrewMode& mode) noexcept {
    const int index=static_cast<int>(id)-GroundStart();
    if(index<0 || index>=kSupportVehicleCount*2)return false;
    kind=static_cast<SupportVehicleKind>(index/2);
    mode=index%2 ? SupportCrewMode::unmanned : SupportCrewMode::soldiers;return true;
}
// The transports (transport.h; the user, 2026-10-09: "飞机和直升机应该也有运输机", "飞机就空降"): four entries after the
// ground ones (so every older index, ini key and wire value stands): a squad / a platoon flown in by a transport
// helicopter (EDF6VC_HELI_TRANSPORT: it lands short of the point, they get off, it stays theirs: transport.cpp), and one
// dropped by a transport plane's stick over the point (EDF6VC_C130_TRANSPORT; the plane leaves). One aircraft each: the
// helicopter seats twelve, the plane twelve (a platoon); the plan is the hull, its pilot and the soldiers aboard.
constexpr int kTransportEntries=4;
int TransportStart() noexcept {return GroundStart()+kSupportVehicleCount*2;}
bool TransportCatalog(std::uint32_t id,bool& platoon,bool& plane) noexcept {
    const int k=static_cast<int>(id)-TransportStart();
    if(k<0 || k>=kTransportEntries)return false;
    platoon=(k&1)!=0;plane=k>=2;return true;
}
bool TransportSpec(std::uint32_t id,SupportAircraft* out) noexcept {
    bool platoon=false,plane=false;
    if(!out || !TransportCatalog(id,platoon,plane))return false;
    SupportAircraft spec{};
    spec.count=1;spec.fuelSeconds=plane ? 600u : 3600u;   // the helicopter stays theirs: its fuel is the mission's
    if(plane)spec.transportPlane=true;else spec.heli=static_cast<int>(HeliBody::transport410);
    *out=spec;return true;
}
unsigned TransportRiders(bool platoon) noexcept {return platoon ? 12u : 4u;}
// The container airdrops (airdrop.cpp; the user, 2026-10-09: "运输机还要能空投载具"): one entry per ground support
// vehicle, after the transports (every older index, ini key and wire value stands). The transport helicopter carries the
// game's own container (the stock Air Raider request's) to the point, hovers over it, lets it go and leaves; the
// container makes the vehicle, empty, where it lands. One helicopter, one container, one vehicle. The plan: the
// helicopter and its pilot. (The transport plane was tried first: on its ~600 m turn it never came over the point.)
constexpr int kAirdropEntries=kSupportVehicleCount;
int AirdropStart() noexcept {return TransportStart()+kTransportEntries;}
bool AirdropCatalog(std::uint32_t id,SupportVehicleKind& kind) noexcept {
    const int k=static_cast<int>(id)-AirdropStart();
    if(k<0 || k>=kAirdropEntries)return false;
    kind=static_cast<SupportVehicleKind>(k);return true;
}
// Its helicopter: the air assault's hull (EDF6VC_HELI_TRANSPORT), one, ten minutes' fuel (it leaves once the container
// is let go).
bool AirdropSpec(std::uint32_t id,SupportAircraft* out) noexcept {
    SupportVehicleKind kind{};
    if(!out || !AirdropCatalog(id,kind))return false;
    SupportAircraft spec{};
    spec.count=1;spec.fuelSeconds=600u;spec.heli=static_cast<int>(HeliBody::transport410);
    *out=spec;return true;
}
// The riders a transport hull seats (tools/make_jets.py: the helicopter's two door gunners and ten passengers, the
// plane's twelve passengers): a composed load fills up to these.
constexpr unsigned kTransportSeats=12;
// The strikes (airstrike.cpp kStrikes: the barrages, then the ultimate; 2026-10-26, the user: 「所有插件支援改成m里面消耗pt
// 召唤」): after the airdrops. Never planned or deployed: the caller's machine starts it (SupportStrikeAt) and tells the
// others itself (barrage_net_protocol.h, ultimate_net_protocol.h). The room's protocol (mod_room.h 3) keeps every machine
// on this catalog.
int StrikeStart() noexcept {return AirdropStart()+kAirdropEntries;}
bool StrikeCatalog(std::uint32_t id,int& strike) noexcept {
    const int k=static_cast<int>(id)-StrikeStart();
    if(k<0 || k>=SupportStrikeCount())return false;
    strike=k;return true;
}
// The sea rescue (support_call.h SupportRescueCatalog): the catalog's last entry, after the strikes.
std::uint32_t RescueCatalog() noexcept {return static_cast<std::uint32_t>(StrikeStart()+SupportStrikeCount());}
bool IsRescue(std::uint32_t catalog) noexcept {return catalog==RescueCatalog();}
// Entries that bring aircraft made in the air as a flown call does (crew groups, formation): the flown calls, and the
// rescue. The transports and the airdrops have their own plans (TransportCatalog / AirdropCatalog).
bool AirCatalog(std::uint32_t catalog) noexcept {return catalog<static_cast<unsigned>(AirCount()) || IsRescue(catalog);}
// What an entry brings, as the mission's support rules read it (support_policy.h Allowed): an aircraft (the flown calls,
// the transports, the airdrops' helicopter), a support hull (a tank / an APC military, the light truck civilian), or
// soldiers walking in.
support::Capability CapabilityOf(std::uint32_t catalog) noexcept {
    SupportVehicleKind kind{};SupportCrewMode mode{};bool platoon=false,plane=false;int strike=0;
    // A strike comes out of the sky as an aircraft does (not underground, not where the mission forbids outside support).
    if(AirCatalog(catalog) || TransportCatalog(catalog,platoon,plane) || AirdropCatalog(catalog,kind) || StrikeCatalog(catalog,strike))
        return support::Capability::air;
    if(GroundCatalog(catalog,kind,mode))
        return SupportVehicleInfo(kind)->wasteland ? support::Capability::civilianGround : support::Capability::militaryGround;
    return support::Capability::infantry;
}
constexpr std::uint32_t kRescueFuelSec=900;   // the rescue heli's fuel (heli.cpp leaves on it), as the rescue always had
// The rescue's takeoff points (support_entry.h TakeoffRoute picks the nearest it can climb out of, all alike): the
// submarine carrier's deck nearest the swimmer, kDeckInset further into the deck than its nearest edge so the whole 410
// stands on it; and the ground helicopters stood on this mission (heli.cpp RescueTakeoffPads, helipad.h: the game's maps
// have no airfield or helipad piece to read).
constexpr float kDeckInset=20.0f;
constexpr int kTakeoffSpots=1+helipad::kMost;
int RescueTakeoffSpots(const float* target,float (*spots)[3]) noexcept {
    int n=0;
    float deck[3];
    if(SubDeck(target,deck)) {
        const float d=support::FlatDistance(deck,target);
        const float in[3]={d>=1.0f ? deck[0]+(deck[0]-target[0])/d*kDeckInset : deck[0],deck[1],
                           d>=1.0f ? deck[2]+(deck[2]-target[2])/d*kDeckInset : deck[2]};
        if(SubDeck(in,deck))std::memcpy(spots[n++],deck,12);
    }
    return n+RescueTakeoffPads(spots+n,kTakeoffSpots-n);
}
// Its heli: one 410 (its door seats: a gunner and the swimmer's), the rescue's fuel.
bool RescueSpec(std::uint32_t id,SupportAircraft* out) noexcept {
    if(!out || !IsRescue(id))return false;
    *out=SupportAircraft{};out->heli=static_cast<int>(HeliBody::brute410);out->count=1;out->fuelSeconds=kRescueFuelSec;
    return true;
}
// The aircraft of an entry: an air call's, a transport's, an airdrop's, or the rescue's.
bool AircraftSpecOf(std::uint32_t id,SupportAircraft* out) noexcept {
    return id<static_cast<unsigned>(AirCount()) ? SupportAircraftSpec(static_cast<int>(id),out) :
           TransportSpec(id,out) || AirdropSpec(id,out) || RescueSpec(id,out);
}
// Whether `soldier` sits in a seat of `hull` now.
bool Seated(const unsigned char* hull,const ObjRef& soldier) noexcept {
    if(!soldier || !hull)return false;
    for(unsigned seat=0;seat<SeatCount(hull);++seat)if(At<const void*>(SeatAt(const_cast<unsigned char*>(hull),seat),kSeatRider)==soldier.obj)return true;
    return false;
}
npc::navigation::Profile VehicleRouteProfile(const SupportVehicleSpec& spec) noexcept {
    npc::navigation::Profile profile;
    profile.radius=std::hypot(spec.halfWidth,spec.halfLength);profile.height=spec.height;profile.cell=4;
    profile.waypointRadius=kVehicleWaypointRadius;profile.greed=npc::navigation::kRouteGreed;
    return profile;
}
using objref::Alive;
void Matrix(const float* at,const float* heading,float* out) noexcept {
    const float matrix[16]={heading[2],0,-heading[0],0,0,1,0,0,heading[0],0,heading[2],0,at[0],at[1],at[2],1};
    std::memcpy(out,matrix,sizeof(matrix));
}
bool AddUnit(SupportPlan& plan,std::uint32_t resource,std::uint32_t parent,const float* at,const float* heading) noexcept {
    if(plan.count>=support_net::kMaxUnits)return false;
    auto& unit=plan.units[plan.count++];unit={};unit.resourceId=resource;unit.role=parent;Matrix(at,heading,unit.matrix);return true;
}
// The real crew gather beside their ground vehicle, on its own level (`rise`).
// `resources`: each one's (count of them).
// `bothSides`: in two files, one each side of it (the drill transport's thirteen: a file of them would reach 27 m back).
bool AddCrew(SupportPlan& plan,unsigned parent,const float* entry,const float* heading,unsigned count,float width,
             const std::uint32_t* resources,float rise,bool bothSides=false) noexcept {
    for(unsigned i=0;i<count;++i) {
        const unsigned row=bothSides ? i/2 : i;
        const float side=(bothSides && (i&1) ? -1.0f : 1.0f)*(width+2.0f),back=-3.0f-static_cast<float>(row)*2.0f;
        float at[3]={entry[0]+heading[2]*side+heading[0]*back,entry[1],entry[2]-heading[0]*side+heading[2]*back};
        if(!groundsnap::Find(at[0],at[2],entry[1],groundsnap::kStandHeight,npc::navigation::Profile{}.maxWaterDepth,&MapGroundNear,&SeaAt,&MapRay,&at[1]) || std::fabs(at[1]-entry[1])>rise)return false;
        if(!AddUnit(plan,resources[i],parent,at,heading))return false;
    }
    return true;
}
// The real crew an entry's aircraft carries: a 410 its pilot and both door gunners, else its pilot; the rescue's 410 its
// pilot and one door gunner (2026-10-10, the user: 「配炮手吧」). NpcSeatCrewNow seats them in seat order: the pilot in
// seat 0, the gunner in seat 1 (410_HELI_GUNNER_L, vehicle_riding_position's order: docs/re/rescue-re.md), and seat 2
// (410_HELI_GUNNER_R) stays free for the swimmer (heli.cpp DoorSeat finds the free one).
unsigned AirCrew(std::uint32_t catalog,const SupportAircraft& spec) noexcept {
    if(IsRescue(catalog))return 2u;
    return spec.heli==static_cast<int>(HeliBody::brute410) || spec.heli==static_cast<int>(HeliBody::medic410) ? 3u : 1u;
}
// The aircraft one call brings: the configured number (SupportAircraftCount_<key>) or the call's own, never past the
// plan's 16 units (each aircraft with its real crew).
// The loadout a plan is made with (2026-11-21, the player: 「要能在房间里面用界面调npc、挂载等」): the requester's own. Offline
// and for this machine's own requests that is this machine's configuration; the host planning another room member's
// request plans it with the loadout that member published in the room (room_sync.h RoomMemberConfig, member_config.h),
// or the defaults when it published none that reads (never the host's own: the call is the member's). Whether a support
// may be called at all (SupportDisabled) stays the host's rule. Set by PlanForRequester around Plan; the mission
// vehicles' crews (kMissionCrewCatalog) are nobody's request and keep this machine's.
// SoldierVariant and PresetHands share this configuration. Weapon stars still come from the planner's records.
const SupportConfig* planConfig=nullptr;
const SupportConfig& PlanCfg() noexcept { return planConfig ? *planConfig : SupportCfg(); }
// Out-of-game loadouts (support_loadout.h; docs/plans/feature-2026-10-09-loadout-editor.md): a soldier's colours and a vehicle's
// pylons are generated files (support_variants.h). A plan unit carries what it was meant to be (Unit::variant) and
// whether it is made so (kVariantApplied): only when this machine has the file and, online, every peer applies variants
// and has that file by its hello (support_protocol.h kExtVariants). Otherwise the unit is stock and says what it wanted,
// so a peer without the file lists it for its installer (NoteMissingVariant). Each stock fallback is logged and said once
// a request beside the support status (variantNote).
wchar_t variantNote[192]{};
void NoteVariant(const wchar_t* text,const wchar_t* file) noexcept {
    if(!variantNote[0])_snwprintf_s(variantNote,_countof(variantNote),_TRUNCATE,text,file);
}
// Whether a variant in `file` is made so here and on every peer (DecideVariant's three tests), unlogged: the map's preview
// (SupportRunLeast) asks it as the plan will decide it.
bool VariantApplies(const wchar_t* file) noexcept {
    return file && *file && SupportVariantReady(file) && SupportPeersApplyVariants() && SupportPeersHaveVariantFile(VariantHash(file));
}
std::uint64_t DecideVariant(std::uint32_t catalog,const wchar_t* file,std::uint64_t wanted) noexcept {
    if(!wanted || !file || !*file)return 0;
    if(!SupportVariantReady(file)) {
        NoteMissingVariant(file,"this machine's own preset");
        NoteVariant(EDF_TR(L"预设文件 %ls 还没生成：本次按原版出动（退出游戏后运行安装器菜单 7 保存即可生成）"),file);
        return wanted;
    }
    if(!SupportPeersApplyVariants()) {
        Log("SUPPORT plan catalog=%u: %ls stock: a peer runs an older All Forces (no unit variants)",catalog,file);
        NoteVariant(EDF_TR(L"房间里有旧版全军出击：%ls 本次按原版出动（全员更新后生效）"),file);
        return wanted;
    }
    if(!SupportPeersHaveVariantFile(VariantHash(file))) {
        Log("SUPPORT plan catalog=%u: %ls stock: a peer does not have that file (it lists it for its installer)",catalog,file);
        NoteVariant(EDF_TR(L"房间里有人还没有 %ls：本次按原版出动；对方退出游戏后运行安装器菜单 7 即可自动生成"),file);
        return wanted;
    }
    return wanted|kVariantApplied;
}
// Soldier `i` of a composed load: its preset colours and backpack weapon (PresetLookFor) as a variant of `resource`'s
// template (every machine of the room reads backpacks: mod_room.h kAllForcesRoomProtocol).
std::uint64_t SoldierVariant(std::uint32_t catalog,const SupportLoadout& load,int i,std::uint32_t resource) noexcept {
    if(catalog>=static_cast<unsigned>(kSupportConfigUnits))return 0;
    auto look=PresetLookFor(PlanCfg().preset[catalog],load,i);
    if(!look.On())return 0;
    wchar_t file[96];
    if(!SupportLookFile(SupportSoldierWeapon(resource),IsSupportLeaderResource(resource),look,file,_countof(file)))return 0;
    return DecideVariant(catalog,file,LookVariant(look));
}
// Soldier `i` of a composed load, a Fencer whose preset names both hands (support_loadout.h #R:L, PresetHandsFor): those
// as its weapon words (npc_arms.h PresetHandArms: this machine's player's stars, each one less), kept by GiveLocalArms
// and the host's Session (docs/plans/feature-npc-weapon-tier.md 2.5). Without them (none named, or no weapon can be given
// here: logged) the requester's own pick fills it later.
void PresetHands(std::uint32_t catalog,const SupportLoadout& load,int i,support_net::Unit& unit) noexcept {
    if(catalog>=static_cast<unsigned>(kSupportConfigUnits) || !IsSupportSoldierResource(unit.resourceId))return;
    const FencerHands h=PresetHandsFor(PlanCfg().preset[catalog],load,i);
    if(!h.On() || !HandsFit(h,SupportSoldierWeapon(unit.resourceId)))return;
    if(!PresetHandArms(h.right,h.left,&unit.arms,&unit.offhand))
        Log("SUPPORT plan catalog=%u: soldier %d's preset hands %d:%d not given (the weapon hooks / preload are not in): the requester's pick",
            catalog,i,h.right,h.left);
}
// The catalog entry whose SupportVehicle_<key> pylons entry `catalog`'s hull flies (the user, 2026-11-27: every air
// support flies the plane as configured outside the battle, no sortie with a loadout of its own): its own where its key
// names a body (support_loadout.h kVehicleKeys: the tank's, the support jets' STRIKE / FIGHTER / INTERCEPTOR / MULTIROLE --
// since 2026-11-29 each jet's one call, its sortie); -1 none (the helicopters take no pylons, the gunship and the
// Arsenal Bird none either). Derived from the call table alone, so the same on every machine of the room.
int HullOf(int catalog) noexcept {
    if(catalog<0 || catalog>=kSupportConfigUnits)return -1;
    return VehicleBodyOfKey(SupportCallKey(catalog))!=VehicleBody::none ? catalog : -1;
}
// Its hull catalog's configured pylons (PlanCfg: the requester's), or false: none configured for it.
bool HullLoadout(std::uint32_t catalog,VehicleLoadout* out,wchar_t* file,std::size_t capacity) noexcept {
    const int hull=HullOf(static_cast<int>(catalog));
    if(hull<0)return false;
    const auto& l=PlanCfg().vehicle[hull];
    if(!l.On() || l.body!=VehicleBodyOfKey(SupportCallKey(hull)) || !VehicleVariantFile(l,file,capacity))return false;
    *out=l;return true;
}
// Protocol 50: a jet has no infantry seats to compose. Its request payload carries the pilot's chosen
// pylons even when the optional room advertisement ran out of space. A bare vehicle tag means stock.
// Only the host can set kVariantApplied, after verifying the generated file across the room.
bool JetRequest(std::uint32_t catalog) noexcept {
    const int index=static_cast<int>(catalog);
    return catalog<static_cast<unsigned>(AirCount()) && HullOf(index)>=0;
}
std::uint64_t JetRequestLoad(std::uint32_t catalog) noexcept {
    VehicleLoadout l;wchar_t file[96];
    return HullLoadout(catalog,&l,file,_countof(file)) ? LoadoutVariant(l) : kVariantVehicle;
}
bool RequestedJetVariant(std::uint32_t catalog,std::uint64_t value,std::uint64_t& variant) noexcept {
    variant=0;
    if(value==kVariantVehicle)return true;
    const auto body=VehicleBodyOfKey(SupportCallKey(static_cast<int>(catalog)));
    VehicleLoadout load;wchar_t file[96];
    if((value&kVariantApplied) || !LoadoutOfVariant(value,body,&load) || !load.On() ||
       LoadoutVariant(load)!=value || !VehicleVariantFile(load,file,_countof(file)))return false;
    variant=DecideVariant(catalog,file,value);
    return true;
}
// The entry's tank / jets: its hull catalog's SupportVehicle_<key> pylons (HullOf) as a variant of the hull.
std::uint64_t HullVariant(std::uint32_t catalog) noexcept {
    VehicleLoadout l;wchar_t file[96];
    if(!HullLoadout(catalog,&l,file,_countof(file)))return 0;
    return DecideVariant(catalog,file,LoadoutVariant(l));
}
// A configured jet flies the job its actual stores can do. The plan already transmits this exact
// variant and its applied bit, so guests never consult their own presets for a received flight.
bool ResolvePass(std::uint32_t catalog,std::uint64_t variant,SupportAircraft& spec) noexcept {
    if(!(variant&kVariantApplied) || spec.jet<0 || spec.heli>=0)return true;
    const auto pass=static_cast<SortiePass>(spec.sortie);
    if(pass!=SortiePass::gunRun && pass!=SortiePass::missilePass && pass!=SortiePass::airSweep)return true;
    const int hull=HullOf(static_cast<int>(catalog));
    VehicleLoadout load;
    if(hull<0 || !LoadoutOfVariant(variant,VehicleBodyOfKey(SupportCallKey(hull)),&load))return false;
    sortie::RunLoad stores{};
    float speed=0;
    if(!SupportRunLoad(spec,&load,&stores,&speed))return false;
    spec.sortie=static_cast<int>(stores.bombs || stores.rockets ? SortiePass::gunRun :
                                 stores.missiles ? SortiePass::missilePass : SortiePass::airSweep);
    return true;
}
bool IsRun(const SupportAircraft& spec) noexcept {
    return spec.jet>=0 && spec.heli<0 && spec.sortie==static_cast<int>(SortiePass::gunRun);
}
std::uint64_t PreviewVariant(std::uint32_t catalog) noexcept {
    VehicleLoadout l;wchar_t file[96];
    return HullLoadout(catalog,&l,file,_countof(file)) && VariantApplies(file) ?
           LoadoutVariant(l)|kVariantApplied : 0;
}
// m: the shortest ground run's line (sortie_plan.h RunLeast) entry `catalog`'s jets let all their ground stores go down,
// flying `variant`'s pylons where it is applied (else their stock stores); 0 for an entry that flies no ground run.
float RunLeastOf(std::uint32_t catalog,std::uint64_t variant) noexcept {
    SupportAircraft spec;
    if(!PlannedAircraftSpec(catalog,variant,&spec) || !IsRun(spec))return 0.0f;
    VehicleLoadout l;
    const int hull=HullOf(static_cast<int>(catalog));
    const bool pylons=(variant&kVariantApplied) && hull>=0 &&
                      LoadoutOfVariant(variant,VehicleBodyOfKey(SupportCallKey(hull)),&l);
    sortie::RunLoad load;float speed=0.0f;
    if(!SupportRunLoad(spec,pylons ? &l : nullptr,&load,&speed))return 0.0f;
    return sortie::RunLeast(load,speed);
}
// The file of a plan unit's variant (look or pylons; `path`: the CreateObject spelling), or false: none it can be.
bool VariantFile(const SupportPlan& plan,const support_net::Unit& unit,wchar_t* out,std::size_t capacity,bool path) noexcept {
    if(!unit.variant)return false;
    if(IsSupportSoldierResource(unit.resourceId)) {
        SupportLook look;
        return LookOfVariant(unit.variant,&look) &&
            SupportLookFile(SupportSoldierWeapon(unit.resourceId),IsSupportLeaderResource(unit.resourceId),look,out,capacity,path)>0;
    }
    const int hull=HullOf(static_cast<int>(plan.catalogId));
    const VehicleBody body=hull>=0 ? VehicleBodyOfKey(SupportCallKey(hull)) : VehicleBody::none;
    VehicleLoadout l;
    return !unit.role && unit.resourceId>=kAircraft && LoadoutOfVariant(unit.variant,body,&l) && VehicleVariantFile(l,out,capacity,path)>0;
}
int AircraftCount(std::uint32_t catalog,const SupportAircraft& spec,unsigned group) noexcept {
    if(IsRescue(catalog))return 1;   // one heli for one swimmer, never configured
    const int chosen=catalog<static_cast<unsigned>(kSupportConfigUnits) ? PlanCfg().aircraft[catalog] : 0;
    const int most=static_cast<int>(support_net::kMaxUnits/group);
    const int wanted=chosen>0 ? chosen : spec.count;
    return wanted<1 ? 1 : wanted>most ? most : wanted;
}
// The infantry's resources (configured weapons, support_config.h): member i of a 4 / 12-person request.
std::uint32_t InfantryResource(bool platoon,unsigned i) noexcept {
    const auto& c=PlanCfg();
    if(i%4==0)return SupportSoldierResource(c.leader,true);
    return SupportSoldierResource(platoon ? c.platoon[(i/4)%3] : c.squad,false);
}
// The composed load the host plans for this request (the bar's composition panel; the user, 2026-10-09: "先点载具，然后选
// 里面的人并且可以点多次，直到座位满"): none asked, or malformed or past the entry's seats: the call's own load. Every member
// of the room runs this build (mod_room.h kAllForcesRoomProtocol), so every peer's Validate takes a composed load.
void ComposeOnce(std::uint32_t catalog) noexcept {
    if(planning.loadKnown)return;
    planning.loadKnown=true;planning.composed=false;planning.load={};
    if(!planning.loadout)return;
    SupportLoadout load;
    if(!UnpackSupportLoadout(planning.loadout,&load) || load.count>SupportCallSeats(static_cast<int>(catalog))) {
        Log("SUPPORT plan catalog=%u: composed load %llX malformed or past the seats: the call's own load",catalog,
            static_cast<unsigned long long>(planning.loadout));
        return;
    }
    planning.composed=true;planning.load=load;
    Log("SUPPORT plan catalog=%u: composed load of %d",catalog,load.count);
}
support_net::PlanResult PlanSubmarine(std::uint32_t catalog,const float* target,const float* from,
                                         std::uint64_t loadout,SupportPlan* out) noexcept {
    using support_net::PlanResult;
    if(!out || !target || !SupportSubCatalog(static_cast<int>(catalog)) || loadout ||
       !Cfg().enabled || !Cfg().jetAirRaider || !Cfg().customNpcAi || !Cfg().npcBoarding ||
       !SupportCfg().Enabled(static_cast<int>(catalog)) || !SupportSoldiersReady() || SupportMissionPolicy().underground)
        return PlanResult::refused;
    float matrix[16]{},afloat=0.0f;
    if(!PlanSupportSubmarine(target,from,matrix,&afloat)) {
        Refuse(catalog,"no verified water entry or submarine resources unavailable",EDF_TR(L"潜水母舰需要已核实水域、已预载资源及空余舰位"));
        return PlanResult::refused;
    }
    SupportPlan plan{};plan.catalogId=catalog;
    plan.target[0]=matrix[12];plan.target[1]=afloat;plan.target[2]=matrix[14];
    if(!AddUnit(plan,kSupportSubmarineResource,0,matrix+12,matrix+8) ||
       !AddUnit(plan,kSupportRangerResource,1,matrix+12,matrix+8))return PlanResult::refused;
    // Exact host-selected underwater transform: no peer reruns placement/terrain selection.
    std::memcpy(plan.units[0].matrix,matrix,sizeof(matrix));
    std::memcpy(plan.units[1].matrix,matrix,sizeof(matrix));
    *out=plan;return PlanResult::ready;
}
support_net::PlanResult PlanForRequester(std::uint32_t peer,std::uint32_t catalog,const float* target,
                                         std::uint64_t loadout,SupportPlan* out) noexcept;
support_net::PlanResult Plan(std::uint32_t catalog,const float* target,std::uint64_t loadout,SupportPlan* out) noexcept {
    using support_net::PlanResult;
    if(int strike=0;!out || !target || catalog>=static_cast<unsigned>(SupportCallCount()) || StrikeCatalog(catalog,strike)) {
        Refuse(catalog,"invalid request or target (a strike is never planned)",EDF_TR(L"支援请求或目标无效"));return PlanResult::refused;
    }
    StreamWorldHoldLocal(target,kStreamHoldRadius,kStreamHoldMs);   // the streamed ground under the call's point while it comes
    const auto run=out->run;
    if(!sortie::RunValid(run) || (run.half>0.0f && (catalog>=static_cast<unsigned>(AirCount()) || SupportSubCatalog(static_cast<int>(catalog)))) ||
       (sortie::HasHeading(run) && !SupportCatalogFlown(static_cast<int>(catalog))))return PlanResult::refused;
    // The heading it comes in on (the requester's: the map's turned entry, or from them toward the target, sortie_plan.h
    // RunSpec), the requester's own and not this machine's player's (online the host's): every flown entry's.
    const float runHeading[3]={run.x,0.0f,run.z};
    const float* const entryHeading=sortie::HasHeading(run) ? runHeading : nullptr;
    if(!SupportCfg().Enabled(static_cast<int>(catalog))) {
        Refuse(catalog,"disabled by SupportDisabled in EDF6VehicleCrew.ini",EDF_TR(L"该支援单位已在配置中停用（EDF6VehicleCrew.ini SupportDisabled）"));
        return PlanResult::refused;
    }
    if(!Cfg().customNpcAi){Refuse(catalog,"CustomNpcAi=0",EDF_TR(L"NPC 指挥功能未启用，无法调度支援机组"));return PlanResult::refused;}
    if(!SupportSoldiersReady()){Refuse(catalog,"support soldiers not ready",SupportSoldierFailureText());return PlanResult::refused;}
    // Both entries stand on the measured play area (playarea.cpp: once a mission, kMeasureAfterMs in, a side a frame).
    // Until then MapPlayArea is the physics square with no ground: a call made in those seconds was refused (an air one as
    // "no clear air corridor", 2026-10-09 16:52:26, 50 ms before the area was in; the same call worked later). It waits.
    // The rescue too (its deck takeoff and its edge both stand on that area): the host's transaction waits; offline,
    // RescueHere says why and heli.cpp asks again.
    if(SupportSubCatalog(static_cast<int>(catalog)))return PlanSubmarine(catalog,target,player.at ? player.pos : nullptr,loadout,out);
    if(!PlayAreaMeasured())return PlanResult::pending;
    // The rescue plans in one go and never touches the map's request in planning (its entry search state, its composed
    // load): it has no seats to compose (SupportCallSeats 0) and brings its own crew.
    const bool rescue=IsRescue(catalog);
    if(!rescue && (!planning.active || planning.catalog!=catalog || std::memcmp(planning.target,target,12)!=0 ||
        planning.loadout!=loadout || std::memcmp(&planning.run,&run,sizeof(run))!=0)) {
        Renew(planning);planning.active=true;planning.catalog=catalog;std::memcpy(planning.target,target,12);planning.loadout=loadout;planning.run=run;
        variantNote[0]=0;
    }
    if(!rescue && !JetRequest(catalog))ComposeOnce(catalog);
    const bool composed=!rescue && planning.composed;const SupportLoadout& load=planning.load;
    // A soldier kind this install lacks (support_call.h SupportKindInstalled: the X-Morph model pack) is never planned:
    // the whole request is refused, nothing made (every peer runs the same install; Validate refuses it there too).
    if(composed && !SupportLoadoutInstalled(load)) {
        Refuse(catalog,"composed load holds a soldier kind not installed here (the X-Morph model pack is missing)",
               hudtext::Tr(hudtext::Tx::supportKindNotInstalled));
        return PlanResult::refused;
    }
    SupportPlan plan{};plan.catalogId=catalog;std::memcpy(plan.target,target,12);plan.run=run;
    if(AirCatalog(catalog)) {
        // The rescue is not held to the mission's support rules (2026-10-10, the user: 「不用受限制吧」).
        if(!IsRescue(catalog) && !support::Allowed(SupportMissionPolicy(),support::Capability::air)) {
            Refuse(catalog,"mission forbids external air support or underground",EDF_TR(L"本关限制外部航空支援，或处于地下环境"));return PlanResult::refused;
        }
        SupportAircraft spec;support::Route route;
        if(!AircraftSpecOf(catalog,&spec)) {
            Refuse(catalog,"no verified entry for this unit",EDF_TR(L"该单位尚无可用的实际入场方式"));return PlanResult::refused;
        }
        if(IsRescue(catalog)) {
            // No Air Raider's call: it needs the rescue itself, a pilot the plugin flies, and real crews seated.
            if(!Cfg().seaRescue || !Cfg().npcBoarding || !Cfg().heliPilot) {
                Refuse(catalog,"SeaRescue/NpcBoarding/HeliPilot off",EDF_TR(L"海上救援、真实机组登乘或直升机驾驶功能未启用"));return PlanResult::refused;
            }
            // Its hull must be preloaded this mission (as the transports' are checked): else nothing would be made.
            if(!SupportAircraftReady(spec)) {
                Refuse(catalog,"EDF6VC_HELI_410.SGO not installed / preloaded",EDF_TR(L"救援直升机资源未安装或本关未预载：请用安装器重新安装"));
                return PlanResult::refused;
            }
        } else if(!Cfg().jetAirRaider || !Cfg().npcBoarding || (spec.heli>=0 ? !Cfg().heliPilot : !Cfg().jetPilot)) {
            Refuse(catalog,"JetAirRaider/NpcBoarding/HeliPilot/JetPilot off",EDF_TR(L"航空支援或真实机组驾驶功能未启用"));return PlanResult::refused;
        }
        // Its hull must be installed and preloaded (the strike jet / fighter / interceptor / multirole are the model pack's
        // real aircraft: jet_internal.h Body::sup*): refused before any pt is spent or route planned, never another body.
        if(!SupportAircraftReady(spec)) {
            Log("SUPPORT plan catalog=%u: %ls not installed / preloaded",catalog,SupportAircraftFile(spec));
            Refuse(catalog,"its aircraft's SGO not installed / preloaded",EDF_TR(L"这架支援飞机的资源未安装（模型包缺失？）：请装好模型包后用安装器重新安装"));
            return PlanResult::refused;
        }
        spec.count=AircraftCount(catalog,spec,1+AirCrew(catalog,spec));
        // Its jets' pylons (SupportVehicle_<key> of its hull catalog, HullOf), decided once; a ground run's line made as long
        // as they need to let every ground store go (sortie_plan.h RunLeast) from the same start on the same way: the
        // requester's map drew it that long already, unless this decision flies other stores than it previewed (a peer
        // lacks the pylons' file, so stock: DecideVariant).
        std::uint64_t hullVariant=0;
        if(JetRequest(catalog) && loadout) {
            if(!RequestedJetVariant(catalog,loadout,hullVariant))return PlanResult::refused;
        } else hullVariant=HullVariant(catalog);
        if(!ResolvePass(catalog,hullVariant,spec) || (plan.run.half>0.f && !IsRun(spec)))return PlanResult::refused;
        float aim[3]={target[0],target[1],target[2]};
        // Every ground run flies a line (2026-11-29, the user: 「那个入场轰炸又绕圈去了」): a request with none (no map: a
        // radio call, the debug spawn) gets its least one centred on the target, along the way in the route takes below;
        // never a dogfight's dive at a point with its lap round it (jet_sortie.cpp gunRun).
        if(IsRun(spec) && !(plan.run.half>0.0f)) {
            plan.run.half=std::fmax(RunLeastOf(catalog,hullVariant),sortie::kRunMin)*0.5f;
            Log("SUPPORT plan catalog=%u: no line asked for, its least %.0f m one on the target",catalog,2.0f*plan.run.half);
        }
        if(plan.run.half>0.0f) {
            const float least=RunLeastOf(catalog,hullVariant);
            if(2.0f*plan.run.half+0.5f<least) {
                Log("SUPPORT plan catalog=%u: its line %.0f m lengthened to %.0f m (its jets' ground stores, %s)",catalog,
                    2.0f*plan.run.half,least,(hullVariant&kVariantApplied) ? "its configured pylons" : "stock");
                sortie::RunLengthen(plan.run,aim,least);
                std::memcpy(plan.target,aim,12);
            }
        }
        // The rescue takes off from the nearest takeoff point (a submarine carrier's deck: support_entry.h TakeoffRoute),
        // the edge only when there is none it can climb out of (2026-10-10, the user: 「能从机场起飞就从机场起飞吧」).
        auto refusal=support::Refusal::noEntry;
        if(IsRescue(catalog)) {
            float spots[kTakeoffSpots][3];
            const int n=RescueTakeoffSpots(target,spots);
            refusal=n ? PlanTakeoffSupport(spec,target,spots,n,&route) : support::Refusal::noEntry;
            if(refusal==support::Refusal::none)Log("SUPPORT plan catalog=%u: takes off from (%.0f,%.0f,%.0f), the nearest of %d takeoff points",
                                                    catalog,route.from[0],route.from[1],route.from[2],n);
            else Log("SUPPORT plan catalog=%u: %s; from the map's edge",catalog,n ? "no takeoff point to climb out of" : "no takeoff point");
        }
        if(refusal!=support::Refusal::none)refusal=PlanAirSupport(spec,aim,player.pos,&route,entryHeading,plan.run.half);
        if(refusal!=support::Refusal::none) {
            if(refusal==support::Refusal::noSky)Refuse(catalog,"no open sky over the target",EDF_TR(L"此处没有开放天空，航空支援无法进入"));
            else if(refusal==support::Refusal::noArea)Refuse(catalog,"the measured play area is too small for an entry",EDF_TR(L"本图场地过小，无法安排空中入场"));
            else Refuse(catalog,"no clear air corridor from any map edge",EDF_TR(L"从地图边缘到目标没有净空的空中航线"));
            return PlanResult::refused;
        }
        // A line's way is the route's (support::AirRoute: the way asked for, else its reverse, else the clear bearing
        // nearest it), its centre and length kept: its jets made on it produced, heading down it, never beside it.
        if(plan.run.half>0.0f) {
            const float x=route.heading[0],z=route.heading[2],length=std::hypot(x,z);
            if(length>1e-4f) {
                if(sortie::HasHeading(plan.run) && plan.run.x*x/length+plan.run.z*z/length<0.999f)
                    Log("SUPPORT plan catalog=%u: its line turned from (%.2f,%.2f) to the route's (%.2f,%.2f)",catalog,plan.run.x,
                        plan.run.z,x/length,z/length);
                plan.run.x=x/length;plan.run.z=z/length;
            }
        }
        // Created in the air at the edge, in formation, flying in (support_entry.h AirFormationSlot); the real crew are
        // made inside their aircraft (the same matrix) and seated at once at spawn.
        const auto crew=SupportSoldierResource(PlanCfg().aircraftCrew,false);
        const float spacing=spec.heli>=0 ? 0.6f : 1.0f;
        for(int i=0;i<spec.count;++i) {
            // A run on a line (a jet's gun run): each made where its own lane starts, every other a layer up (flight_plan.h
            // EntrySlot; the user, 2026-11-30: 「应该在入场前就决定怎么入场，并且分配高度速度」), so the formation flies
            // its planned lanes straight in and none crosses or dodges another.
            float at[3];
            if(spec.heli<0 && plan.run.half>0.0f)flightplan::EntrySlot(route,i,spec.count,spread::kLaneGun,at);
            else support::AirFormationSlot(route,i,spacing,at);
            const unsigned parent=plan.count+1;
            if(!AddUnit(plan,kAircraft+kSupportAirborneOffset+catalog,0,at,route.heading)){Refuse(catalog,"plan full",EDF_TR(L"支援单位过多"));return PlanResult::refused;}
            plan.units[plan.count-1].variant=hullVariant;   // its pylons (SupportVehicle_<key> of HullOf)
            for(unsigned c=0;c<AirCrew(catalog,spec);++c) {
                if(!AddUnit(plan,crew,parent,at,route.heading)){Refuse(catalog,"plan full",EDF_TR(L"支援单位过多"));return PlanResult::refused;}
                plan.units[plan.count-1].variant=SupportCrewVariant(catalog,crew);   // its pilot's / gunners' colours
            }
        }
        if(AirSupportGround(plan)!=PlanResult::ready)return PlanResult::pending;
        Log("SUPPORT plan catalog=%u ready: %d aircraft in the air at (%.0f,%.0f,%.0f) heading (%.2f,%.2f), %u units",catalog,spec.count,
            route.from[0],route.from[1],route.from[2],route.heading[0],route.heading[2],plan.count);
        *out=plan;if(!IsRescue(catalog))planning.active=false;
        return PlanResult::ready;
    }
    if(bool platoon=false,plane=false;TransportCatalog(catalog,platoon,plane)) {
        if(!support::Allowed(SupportMissionPolicy(),support::Capability::air)) {
            Refuse(catalog,"mission forbids external air support or underground",EDF_TR(L"本关限制外部航空支援，或处于地下环境"));return PlanResult::refused;
        }
        SupportAircraft spec;TransportSpec(catalog,&spec);support::Route route;
        if(!Cfg().npcBoarding || (plane ? !Cfg().jetPilot : !Cfg().heliPilot)) {
            Refuse(catalog,"NpcBoarding/HeliPilot/JetPilot off",EDF_TR(L"真实机组驾驶或登乘功能未启用，无法空运"));return PlanResult::refused;
        }
        if(!SupportAircraftReady(spec)) {
            Refuse(catalog,plane ? "EDF6VC_C130_TRANSPORT.SGO not installed / preloaded" : "EDF6VC_HELI_TRANSPORT.SGO not installed / preloaded",
                   EDF_TR(L"运输机资源未安装：请用安装器重新安装"));
            return PlanResult::refused;
        }
        const auto refusal=PlanAirSupport(spec,target,player.pos,&route,entryHeading);
        if(refusal!=support::Refusal::none) {
            if(refusal==support::Refusal::noSky)Refuse(catalog,"no open sky over the target",EDF_TR(L"此处没有开放天空，运输机无法进入"));
            else if(refusal==support::Refusal::noArea)Refuse(catalog,"the measured play area is too small for an entry",EDF_TR(L"本图场地过小，无法安排空中入场"));
            else Refuse(catalog,"no clear air corridor from any map edge",EDF_TR(L"从地图边缘到目标没有净空的空中航线"));
            return PlanResult::refused;
        }
        // The hull in the air at the edge, its pilot and the soldiers made inside it and seated at once (BoardAirborne).
        const auto crew=SupportSoldierResource(PlanCfg().aircraftCrew,false);
        if(!AddUnit(plan,kAircraft+kSupportAirborneOffset+catalog,0,route.from,route.heading) ||
           !AddUnit(plan,crew,1,route.from,route.heading)){Refuse(catalog,"plan full",EDF_TR(L"支援单位过多"));return PlanResult::refused;}
        plan.units[1].variant=SupportCrewVariant(catalog,crew);   // its pilot's colours (the riders' are the preset's)
        const unsigned riders=composed ? static_cast<unsigned>(load.count) : TransportRiders(platoon);
        for(unsigned i=0;i<riders;++i) {
            const auto resource=composed ? SupportLoadoutResource(load,static_cast<int>(i)) : InfantryResource(platoon,i);
            if(!AddUnit(plan,resource,1,route.from,route.heading)) {
                Refuse(catalog,"plan full",EDF_TR(L"支援单位过多"));return PlanResult::refused;
            }
            if(composed) {
                plan.units[plan.count-1].variant=SoldierVariant(catalog,load,static_cast<int>(i),resource);
                PresetHands(catalog,load,static_cast<int>(i),plan.units[plan.count-1]);
            }
        }
        if(AirSupportGround(plan)!=PlanResult::ready)return PlanResult::pending;
        Log("SUPPORT plan catalog=%u ready: a transport %s in the air at (%.0f,%.0f,%.0f) heading (%.2f,%.2f), %u soldiers aboard",catalog,
            plane ? "plane (paratroop drop)" : "helicopter (air assault)",route.from[0],route.from[1],route.from[2],route.heading[0],
            route.heading[2],riders);
        *out=plan;planning.active=false;return PlanResult::ready;
    }
    if(SupportVehicleKind kind{};AirdropCatalog(catalog,kind)) {
        const auto* spec=SupportVehicleInfo(kind);
        if(!support::Allowed(SupportMissionPolicy(),support::Capability::air) ||
           !support::Allowed(SupportMissionPolicy(),spec->wasteland ? support::Capability::civilianGround : support::Capability::militaryGround)) {
            Refuse(catalog,"mission forbids external air support or this vehicle",EDF_TR(L"本关限制外部航空支援或该车辆"));return PlanResult::refused;
        }
        // Online as the stock chain is (airdrop_protocol.h): the helicopter registered on every machine by this
        // transaction, each machine makes the container under its copy by the identity derived from it (Assign).
        SupportAircraft air;AirdropSpec(catalog,&air);support::Route route;
        if(!Cfg().npcBoarding || !Cfg().heliPilot) {
            Refuse(catalog,"NpcBoarding/HeliPilot off",EDF_TR(L"真实机组驾驶或登乘功能未启用，无法空运"));return PlanResult::refused;
        }
        if(!SupportAircraftReady(air)) {
            Refuse(catalog,"EDF6VC_HELI_TRANSPORT.SGO not installed / preloaded",EDF_TR(L"运输直升机资源未安装：请用安装器重新安装"));
            return PlanResult::refused;
        }
        if(!AirdropReady(kind)) {
            Refuse(catalog,"container or vehicle not preloaded / airdrop profile off",EDF_TR(L"集装箱或该车辆的资源不可用，无法投送"));
            return PlanResult::refused;
        }
        const auto refusal=PlanAirSupport(air,target,player.pos,&route,entryHeading);
        if(refusal!=support::Refusal::none) {
            if(refusal==support::Refusal::noSky)Refuse(catalog,"no open sky over the target",EDF_TR(L"此处没有开放天空，运输直升机无法进入"));
            else if(refusal==support::Refusal::noArea)Refuse(catalog,"the measured play area is too small for an entry",EDF_TR(L"本图场地过小，无法安排空中入场"));
            else Refuse(catalog,"no clear air corridor from any map edge",EDF_TR(L"从地图边缘到目标没有净空的空中航线"));
            return PlanResult::refused;
        }
        const auto crew=SupportSoldierResource(PlanCfg().aircraftCrew,false);
        if(!AddUnit(plan,kAircraft+kSupportAirborneOffset+catalog,0,route.from,route.heading) ||
           !AddUnit(plan,crew,1,route.from,route.heading)){Refuse(catalog,"plan full",EDF_TR(L"支援单位过多"));return PlanResult::refused;}
        plan.units[1].variant=SupportCrewVariant(catalog,crew);   // its pilot's colours
        if(AirSupportGround(plan)!=PlanResult::ready)return PlanResult::pending;
        Log("SUPPORT plan catalog=%u ready: a transport helicopter carrying a container (%ls) in the air at (%.0f,%.0f,%.0f) heading "
            "(%.2f,%.2f)",catalog,spec->sgo,route.from[0],route.from[1],route.from[2],route.heading[0],route.heading[2]);
        *out=plan;planning.active=false;return PlanResult::ready;
    }
    const auto area=FrameFor(target,NearDrawDistance()).area;
    // The ground entries alone need the measured ground (the air ones plan in the play box, refusing noArea themselves:
    // a map with no ground found round its centre still takes an air call, as before the transports).
    if(!area.ground){Refuse(catalog,"no ground found round the map's centre",EDF_TR(L"无法测定本图的地面范围，无法规划支援入口"));return PlanResult::refused;}
    SupportVehicleKind kind{};SupportCrewMode mode{};const bool vehicle=GroundCatalog(catalog,kind,mode);
    const SupportVehicleSpec* spec=vehicle ? SupportVehicleInfo(kind) : nullptr;
    // Underground an infantry call comes in the drill transport (DrillPlan), unless NpcBoarding is off (no NPC boards
    // anything) or no entry had a route it can drive (planning.onFoot). Its SGO is the installer's: not preloaded, the
    // install is broken and the call is refused (nothing stands in for it).
    const bool drill=!vehicle && InfantryCatalog(catalog) && SupportMissionPolicy().underground && Cfg().npcBoarding && !planning.onFoot;
    if(drill && !SupportDrillTransportReady()) {
        Refuse(catalog,"EDF6VC_DRILL_TRANSPORT.SGO not installed / preloaded (underground the infantry comes by drill tank)",
               EDF_TR(L"钻地运兵车资源未安装：地下的步兵支援由钻地坦克运送，请用安装器重新安装"));
        return PlanResult::refused;
    }
    if(drill)spec=&kSupportDrillTransport;
    if(vehicle && !support::Allowed(SupportMissionPolicy(),CapabilityOf(catalog))) {
        Refuse(catalog,"mission forbids this vehicle (external military support, or underground)",SupportCallForbidden(static_cast<int>(catalog)));
        return PlanResult::refused;
    }
    if(vehicle && (!spec || !Cfg().npcBoarding || !SupportVehicleReady(kind,mode))) {
        Refuse(catalog,"vehicle resource not preloaded / NpcBoarding off",EDF_TR(L"该车辆的资源或交付能力不可用"));return PlanResult::refused;
    }
    // A ground vehicle on a map with open sky over the point is paradropped (2026-12-12, the user: 「地表地面载具的话降落伞
    // 不错吧」): its landing points round the point first. Its canopy is the installer's file: not preloaded, the install is
    // broken and the call is refused (nothing stands in for it). Underground / roofed over: driven in from an entry.
    if(vehicle && !planning.dropDecided) {
        planning.dropDecided=true;
        planning.drop=!SupportMissionPolicy().underground && ArrivalSkyClear(target);
        if(planning.drop && !SupportHeavyChuteReady()) {
            Refuse(catalog,"EDF6VC_CHUTE_HEAVY.SGO not installed / preloaded (ground vehicles are paradropped under open sky)",
                   L"载具伞降资源未安装：露天地图的地面载具支援由伞降送达，请用安装器重新安装");
            return PlanResult::refused;
        }
    }
    if(planning.drop && !planning.entriesMade) {
        const auto points=arrival::DropCandidates(target,player.at ? player.pos : nullptr,player.at ? player.pos : nullptr);
        planning.entries=support::GroundEntries{};
        for(int i=0;i<points.count;++i){planning.entries.at[i][0]=points.at[i][0];planning.entries.at[i][1]=points.at[i][1];}
        planning.entries.count=points.count;
        planning.entriesMade=true;planning.edge=0;
        Log("SUPPORT plan catalog=%u: %d landing points round (%.0f,%.0f,%.0f) for a paradrop",catalog,points.count,target[0],target[1],target[2]);
    }
    if(planning.drop && planning.edge>=planning.entries.count) {
        Log("SUPPORT plan catalog=%u: no landing point open, level and connected: driven in from a ground entry",catalog);
        planning.drop=false;planning.entriesMade=false;planning.edge=0;Renew(planning.navigation);return PlanResult::pending;
    }
    // Fix physical candidates at request start; visibility does not filter or reorder them.
    if(!planning.entriesMade) {
        planning.entries=support::GroundEntryCandidates(area,target,player.pos,NearDrawDistance(),[](const float*) noexcept {return false;});
        planning.entriesMade=true;
        Log("SUPPORT plan catalog=%u: %d physical ground entry candidates round (%.0f,%.0f,%.0f), visibility unrestricted",catalog,
            planning.entries.count,target[0],target[1],target[2]);
    }
    if(planning.edge>=planning.entries.count && drill) {
        Log("SUPPORT plan catalog=%u: no entry with a route the drill transport can drive: the soldiers walk in",catalog);
        planning.onFoot=true;planning.edge=0;Renew(planning.navigation);return PlanResult::pending;
    }
    if(planning.edge>=planning.entries.count) {
        Refuse(catalog,"no entry candidate connected to the target by a verified route",EDF_TR(L"找不到与目的地连通的支援入口（周围 100-500 米及场地边缘无安全入场通道）"));
        return PlanResult::refused;
    }
    float entry[3]={planning.entries.at[planning.edge][0],target[1],planning.entries.at[planning.edge][1]};
    const auto nextEdge=[&](const char* why) {
        Log("SUPPORT plan catalog=%u entry %d (%.0f,%.0f) rejected: %s",catalog,planning.edge,entry[0],entry[2],why);
        ++planning.edge;Renew(planning.navigation);return PlanResult::pending;
    };
    if(!planning.drop && planning.clearedEntry!=planning.edge) {
        if(!streamnav::ClearEntry(entry,target,area,support::kEntryInset,support::kGroundMinJourney))
            return nextEdge("the clear approach would be outside the ground entry limits");
        planning.entries.at[planning.edge][0]=entry[0];planning.entries.at[planning.edge][1]=entry[2];
        planning.clearedEntry=planning.edge;
    }
    if(!streamnav::Admission(entry,target,GameMs()))return PlanResult::pending;
    if(!groundsnap::Find(entry[0],entry[2],target[1],groundsnap::kStandHeight,npc::navigation::Profile{}.maxWaterDepth,&MapGroundNear,&SeaAt,&MapRay,&entry[1]))
        return nextEdge("no dry standable ground");
    if(planning.drop) {
        // The landing point: the sky clear over it and round it (the canopies' spread), its four corners on ground level
        // enough (support_arrival_logic.h JudgeSite), the hull facing the point.
        const float dx=target[0]-entry[0],dz=target[2]-entry[2],dl=std::sqrt(dx*dx+dz*dz);
        const float hx=dl>0.1f ? dx/dl : 0.0f,hz=dl>0.1f ? dz/dl : 1.0f;
        arrival::DropSite site{};
        constexpr float kCorner[4][2]={{-1,1},{1,1},{-1,-1},{1,-1}};   // (right, ahead) signs: front left, front right, back left, back right
        for(int c=0;c<4;++c) {
            const float r=kCorner[c][0]*spec->halfWidth,a=kCorner[c][1]*spec->halfLength;
            const float x=entry[0]+hz*r+hx*a,z=entry[2]-hx*r+hz*a;
            float h=0.0f;
            site.corner[c]=MapGroundNear(x,z,entry[1],&h,true) && std::isfinite(h) ? h : NAN;
        }
        site.sky[0]=ArrivalSkyClear(entry);
        for(int k=0;k<4;++k) {
            const float a=1.5707963f*static_cast<float>(k);
            const float at[3]={entry[0]+std::cos(a)*arrival::kDropSkyAside,entry[1],entry[2]+std::sin(a)*arrival::kDropSkyAside};
            site.sky[1+k]=ArrivalSkyClear(at);
        }
        if(const auto verdict=arrival::JudgeSite(site,spec->halfWidth,spec->halfLength);verdict!=arrival::SiteVerdict::ok)
            return nextEdge(arrival::SiteText(verdict));
    }
    auto profile=InfantryRouteProfile();
    if(spec)profile=VehicleRouteProfile(*spec);
    // Admission needs a safe initial movement corridor, not a complete cross-map A* search. The actual crew
    // continues terrain-checked navigation after deployment; remote peers still validate the same spawn plan.
    profile.horizon=2.0f*profile.cell;
    float waypoint[3];
    // A request plans across frames. It may take a few route steps a frame (each GroundNavigate call yields after
    // four edges); the navigator's shared per-frame query budget still bounds the work and keeps the NPCs' share.
    auto path=npc::navigation::Result::pending;
    for(int call=0;call<kPlanCallsPerFrame && path==npc::navigation::Result::pending;++call)
        path=GroundNavigate(planning.navigation,entry,target,2.0f,GameMs(),waypoint,profile);
    if(path==npc::navigation::Result::pending){Status(EDF_TR(L"正在核实支援入口及可达路线"));return PlanResult::pending;}
    if(path==npc::navigation::Result::blocked)return nextEdge("no route to the target");
    const float distance=support::FlatDistance(entry,target);
    const float heading[3]={(target[0]-entry[0])/distance,0,(target[2]-entry[2])/distance};
    if(drill) {
        entry[1]+=0.1f;
        // Its driver (the vehicles' crew weapon), then the call's soldiers aboard (its own 4 / 12, or the composed load: a
        // leader every four), each with what the walking call gives it (a composed load's preset colours).
        const bool platoon=catalog!=static_cast<unsigned>(AirCount());
        const unsigned riders=composed ? static_cast<unsigned>(load.count) : platoon ? 12u : 4u;
        std::uint32_t crew[support_net::kMaxUnits];
        crew[0]=SupportSoldierResource(PlanCfg().vehicleCrew,false);
        for(unsigned i=0;i<riders;++i)crew[1+i]=composed ? SupportLoadoutResource(load,static_cast<int>(i)) : InfantryResource(platoon,i);
        if(!AddUnit(plan,kSupportDrillTransportResource,0,entry,heading) ||
           !AddCrew(plan,1,entry,heading,1+riders,spec->halfWidth,crew,0.55f,true))
            return nextEdge("no level ground for the drill transport's crew");
        plan.units[1].variant=SupportCrewVariant(catalog,crew[0]);
        if(composed)for(unsigned i=0;i<riders;++i)plan.units[2+i].variant=SoldierVariant(catalog,load,static_cast<int>(i),crew[1+i]);
        Log("SUPPORT plan catalog=%u: underground: a drill transport, its driver and %u soldiers aboard",catalog,riders);
    } else if(vehicle) {
        entry[1]+=0.1f;
        // Its driver (the configured crew weapon), then its passengers: the composed load, or as many more crew.
        const auto driver=SupportSoldierResource(PlanCfg().vehicleCrew,false);
        std::uint32_t crew[support_net::kMaxUnits];unsigned count=mode==SupportCrewMode::unmanned ? 1u : spec->seats;
        if(mode==SupportCrewMode::soldiers && composed)count=1+static_cast<unsigned>(load.count);
        if(count>support_net::kMaxUnits-1)count=support_net::kMaxUnits-1;
        for(unsigned i=0;i<count;++i)crew[i]=i>0 && composed ? SupportLoadoutResource(load,static_cast<int>(i-1)) : driver;
        // Paradropped: the hull made kDropHeight over its landing point (into the lowest cloud over it, gpufx), its crew
        // planned on the ground there (made inside it at once: SpawnDeployment), which marks the plan a drop on every peer
        // (arrival::IsDropPlan).
        float hullAt[3]={entry[0],entry[1],entry[2]};
        if(planning.drop)hullAt[1]=entry[1]+arrival::DropAltitude(entry[1],[&](float y) noexcept {
            const float at[3]={entry[0],y,entry[2]};return ArrivalCloudAt(at);
        });
        if(!AddUnit(plan,kVehicle+static_cast<unsigned>(kind),0,hullAt,heading) ||
           !AddCrew(plan,1,entry,heading,count,spec->halfWidth,crew,0.55f))
            return nextEdge("no level ground for the crew");
        if(planning.drop)Log("SUPPORT plan catalog=%u: paradropped from %.0f m onto (%.0f,%.0f,%.0f), %.0f m from the point",catalog,
                             hullAt[1]-entry[1],entry[0],entry[1],entry[2],distance);
        // The hull's pylons (SupportVehicle_<key>); its crew's colours (SupportCrewColour: the driver, and every seat when
        // the call brings its own crew), a composed load's passengers' the preset's (unit 1 is the driver, 2.. the load).
        plan.units[plan.count-count-1].variant=HullVariant(catalog);
        for(unsigned i=0;i<count;++i) {
            plan.units[plan.count-count+i].variant=i>0 && composed ? SoldierVariant(catalog,load,static_cast<int>(i-1),crew[i]) :
                                                                       SupportCrewVariant(catalog,crew[i]);
            if(i>0 && composed)PresetHands(catalog,load,static_cast<int>(i-1),plan.units[plan.count-count+i]);
        }
    } else {
        const bool platoon=catalog!=static_cast<unsigned>(AirCount());
        const unsigned count=composed ? static_cast<unsigned>(load.count) : platoon ? 12u : 4u;
        for(unsigned i=0;i<count;++i) {
            float at[3]={entry[0]+static_cast<float>(i%4)*2.0f,entry[1],entry[2]+static_cast<float>(i/4)*2.0f};
            if(!groundsnap::Find(at[0],at[2],entry[1],groundsnap::kStandHeight,npc::navigation::Profile{}.maxWaterDepth,&MapGroundNear,&SeaAt,&MapRay,&at[1]) ||
               std::fabs(at[1]-entry[1])>0.55f)return nextEdge("no level ground for the squad");
            const auto resource=composed ? SupportLoadoutResource(load,static_cast<int>(i)) : InfantryResource(platoon,i);
            if(!AddUnit(plan,resource,0,at,heading))return nextEdge("plan full");
            if(composed) {
                plan.units[plan.count-1].variant=SoldierVariant(catalog,load,static_cast<int>(i),resource);
                PresetHands(catalog,load,static_cast<int>(i),plan.units[plan.count-1]);
            }
        }
    }
    Log("SUPPORT plan catalog=%u ready: entry (%.0f,%.0f,%.0f), %.0f m to the target, %u units",catalog,entry[0],entry[1],entry[2],
        distance,plan.count);
    *out=plan;planning.active=false;return PlanResult::ready;
}

// The loadout of room member `peer`'s requests (planConfig): looked up again for each request (the member may have saved
// a new one in the room), kept while that request plans across frames.
struct RequesterLoadout {
    std::uint32_t peer=~0u,catalog=~0u;float target[3]{};std::uint64_t loadout=0;
    bool known=false;
    SupportConfig config;
} requesterLoadout;
// The room's origin moved: the request being planned (its point is also its key), the offline plan and the deployments'
// own copies of theirs move with it (the session's copies: support_net::Session::MoveOrigin); their routes are planned again.
OriginShiftHook dispatchShift([](const float* off) noexcept {
    campaign::ShiftField(off);
    if(planning.active) {
        AddOffset(planning.target,off);
        if(planning.entriesMade)for(int i=0;i<planning.entries.count;++i) {
            planning.entries.at[i][0]+=off[0];planning.entries.at[i][1]+=off[2];
        }
        planning.navigation.initialized=false;
    }
    if(requesterLoadout.peer!=~0u)AddOffset(requesterLoadout.target,off);
    if(offlinePlanned)support_net::MovePositions(offlinePlan,off[0],off[2]);
    for(Deployment& d:deployments)if(d.used) {
        support_net::MovePositions(d.plan,off[0],off[2]);
        d.navigation.initialized=false;
        if(d.vehicleSampleAt)AddOffset(d.vehicleSample,off);
        if(d.exitChosen)AddOffset(d.exitAt,off);
        if(d.stuckSince)AddOffset(d.stuckAt,off);
        for(int i=0;i<3;++i) {
            d.infantry[i].navigation.initialized=false;
            if(d.infantryStuck[i])AddOffset(d.infantryAt[i],off);
        }
        if(d.tracedAt)for(auto& at:d.traced)AddOffset(at,off);
    }
});
const SupportConfig* LoadoutOfPeer(std::uint32_t peer,std::uint32_t catalog,const float* target,std::uint64_t loadout) noexcept {
    const char* puid=peer ? SupportPeerPuid(peer) : nullptr;
    if(!peer || !puid || !*puid)return nullptr;   // this machine's own request: its own configuration
    auto& r=requesterLoadout;
    if(r.peer==peer && r.catalog==catalog && r.loadout==loadout && target && !std::memcmp(r.target,target,sizeof(r.target)))
        return &r.config;
    r.peer=peer;r.catalog=catalog;r.loadout=loadout;
    if(target)std::memcpy(r.target,target,sizeof(r.target));
    r.known=roomsync::RoomMemberConfig(puid,&r.config);
    if(!r.known)r.config=SupportConfig{};
    Log("SUPPORT plan catalog=%u for peer %u (%.12s): %s",catalog,peer,puid,
        r.known ? "that member's own loadout from the room" : "that member published no loadout that reads: the defaults");
    return &r.config;
}
support_net::PlanResult PlanForRequester(std::uint32_t peer,std::uint32_t catalog,const float* target,
                                         std::uint64_t loadout,SupportPlan* out) noexcept {
    if(catalog==commander::kCatalog)return PlanCommander(peer,target,loadout,out);   // a commander's NPC (commander.cpp)
    if(IsZwCatalog(catalog))return PlanZwVehicle(peer,catalog,target,loadout,out);  // a Vehicler's vehicle (zw_vehicle_dispatch.cpp)
    struct Scope {
        explicit Scope(const SupportConfig* c) noexcept { planConfig=c; }
        ~Scope() { planConfig=nullptr; }
    } scope(LoadoutOfPeer(peer,catalog,target,loadout));
    if(SupportSubCatalog(static_cast<int>(catalog))) {
        ObjRef requester{};
        if(!SupportAuthenticatedRequester(peer,&requester) || !Alive(requester))return support_net::PlanResult::refused;
        return PlanSubmarine(catalog,target,static_cast<const float*>(static_cast<const void*>(
            static_cast<const unsigned char*>(requester.obj)+kPosition)),loadout,out);
    }
    const auto result=Plan(catalog,target,loadout,out);
    if(result!=support_net::PlanResult::pending)requesterLoadout.peer=~0u;   // the next request looks it up again
    return result;
}
bool Validate(const SupportPlan& plan) noexcept {
    SupportAircraft runSpec;
    if(!sortie::RunValid(plan.run) || (plan.run.half>0.f && (!plan.count || plan.catalogId>=static_cast<unsigned>(AirCount()) ||
       !PlannedAircraftSpec(plan.catalogId,plan.units[0].variant,&runSpec) || !IsRun(runSpec))) ||
       (sortie::HasHeading(plan.run) && !SupportCatalogFlown(static_cast<int>(plan.catalogId))))return false;
    if(plan.catalogId==support_net::kMissionCrewCatalog)return ValidateMissionCrewPlan(plan);
    if(plan.catalogId==commander::kCatalog)return ValidateCommanderPlan(plan);
    if(IsZwCatalog(plan.catalogId))return ValidateZwVehiclePlan(plan);
    const bool dynamicDrone=plan.count==1 &&
        (plan.units[0].resourceId==kSupportSubDroneResource || IsCarrierDroneResource(plan.units[0].resourceId));
    if(int strike=0;!support_net::ValidPlan(plan,false) || plan.catalogId>=static_cast<unsigned>(SupportCallCount()) ||
       StrikeCatalog(plan.catalogId,strike) || (!dynamicDrone && !SupportSoldiersReady()))return false;
    // A soldier kind whose bodies are not installed here (support_call.h SupportKindInstalled: the X-Morph model pack) is
    // refused before anything is made, whatever the entry (not half a deployment); every peer runs the same install.
    // A soldier given a player weapon (docs/plans/feature-npc-weapon-tier.md; ValidPlan checked it is its kind's) needs the
    // weapon hooks here: without them it would come as another soldier than the requester's. Refused, never stock.
    for(unsigned i=0;i<plan.count;++i)
        if(plan.units[i].arms && !SupportSoldierArmsReady()) {
            Log("SUPPORT validate catalog=%u: unit %u carries a player weapon and the weapon hooks are not in here",plan.catalogId,i);
            return false;
        }
    for(unsigned i=0;i<plan.count;++i)
        if(IsSupportSoldierResource(plan.units[i].resourceId) && !SupportKindInstalled(SupportSoldierWeapon(plan.units[i].resourceId))) {
            Log("SUPPORT validate catalog=%u: unit %u resource %X: its soldier kind is not installed here (the X-Morph model pack)",
                plan.catalogId,i,plan.units[i].resourceId);
            return false;
        }
    if(SupportSubCatalog(static_cast<int>(plan.catalogId))) {
        if(plan.count==2 && plan.units[0].resourceId==kSupportSubmarineResource) {
            return !SupportMissionPolicy().underground && !plan.units[0].role && !plan.units[0].variant && plan.units[1].role==1 &&
                plan.units[1].resourceId==kSupportRangerResource && !plan.units[1].variant &&
                !std::memcmp(plan.units[0].matrix,plan.units[1].matrix,sizeof(plan.units[0].matrix)) &&
                plan.target[0]==plan.units[0].matrix[12] && plan.target[2]==plan.units[0].matrix[14] &&
                ValidateSupportSubmarine(plan.units[0].matrix,plan.target[1]);
        }
        ObjRef parent{};
        if(plan.count==1 && IsCarrierDroneResource(plan.units[0].resourceId)) {
            const auto kind=static_cast<SupportDroneKind>(CarrierDroneKind(plan.units[0].resourceId));
            return !plan.units[0].role && plan.units[0].variant && ResolveSupportSource(plan.units[0].variant,&parent) &&
                CarrierSupportDroneReady(parent,kind,CarrierDroneSlot(plan.units[0].resourceId));
        }
        return plan.count==1 && plan.units[0].resourceId==kSupportSubDroneResource && !plan.units[0].role &&
            plan.units[0].variant && ResolveSupportSubmarine(plan.units[0].variant,&parent) && SupportDroneReady();
    }
    SupportAircraft aircraft;SupportVehicleKind kind{};SupportCrewMode mode{};
    const bool air=AirCatalog(plan.catalogId),ground=GroundCatalog(plan.catalogId,kind,mode);
    const auto capability=CapabilityOf(plan.catalogId);
    const auto member=[](std::uint32_t id) noexcept {return IsSupportSoldierResource(id) && !IsSupportLeaderResource(id);};
    // Unit variants (support_loadout.h): a look on a soldier, pylons on the entry's own hull, each one that decodes. A hull
    // made from its loaded file must have it here: another weapon list than the host's would not be the same vehicle (a
    // soldier's colours alone may come stock: the same class, weapon and AI). A backpack changes its weapons too, so
    // its applied file is mandatory: the hello's Bloom filter can have false positives. Missing files are listed.
    for(unsigned i=0;i<plan.count;++i) {
        const auto& unit=plan.units[i];
        if(!unit.variant)continue;
        wchar_t file[96];
        if(!VariantFile(plan,unit,file,_countof(file),false)) {
            Log("SUPPORT validate catalog=%u: unit %u variant %016llX does not decode for it",plan.catalogId,i,
                static_cast<unsigned long long>(unit.variant));
            return false;
        }
        SupportLook look;
        const bool weaponVariant=!IsSupportSoldierResource(unit.resourceId) || (LookOfVariant(unit.variant,&look) && look.pack);
        if((unit.variant&kVariantApplied) && weaponVariant && !SupportVariantReady(file)) {
            NoteMissingVariant(file,"the host's plan");
            NoteVariant(EDF_TR(L"开房者的武器预设需要 %ls，本机没有：本次支援未出动；退出游戏后运行安装器菜单 7 即可生成"),file);
            return false;
        }
    }
    if(bool platoon=false,plane=false;TransportCatalog(plan.catalogId,platoon,plane)) {
        // Its hull, its pilot, the soldiers aboard (a leader every four): all made inside the hull (role 1).
        if(!support::Allowed(SupportMissionPolicy(),support::Capability::air))return false;
        // Its riders: the call's own (4 / 12) or a composed load, one to the hull's seats.
        if(plan.count<3 || plan.count>2+kTransportSeats || plan.units[0].role || plan.units[0].resourceId!=kAircraft+kSupportAirborneOffset+plan.catalogId)return false;
        if(!member(plan.units[1].resourceId) || plan.units[1].role!=1)return false;
        for(unsigned i=2;i<plan.count;++i)
            if(plan.units[i].role!=1 || !IsSupportSoldierResource(plan.units[i].resourceId) ||
               IsSupportLeaderResource(plan.units[i].resourceId)!=((i-2)%4==0))return false;
        return true;
    }
    if(DrillPlan(plan)) {
        // Underground only: the drill transport (preloaded here too), its driver, the soldiers aboard (a leader every
        // four), all made beside it and boarded (role 1).
        if(!SupportMissionPolicy().underground || !SupportDrillTransportReady()) {
            Log("SUPPORT validate catalog=%u: a drill transport plan, not underground here or its SGO not preloaded",plan.catalogId);
            return false;
        }
        if(plan.count<3 || plan.count>2u+static_cast<unsigned>(kSupportLoadoutMost) || plan.units[0].role)return false;
        if(!member(plan.units[1].resourceId) || plan.units[1].role!=1)return false;
        for(unsigned i=2;i<plan.count;++i)
            if(plan.units[i].role!=1 || !IsSupportSoldierResource(plan.units[i].resourceId) ||
               IsSupportLeaderResource(plan.units[i].resourceId)!=((i-2)%4==0))return false;
        return true;
    }
    if(SupportVehicleKind dropped{};AirdropCatalog(plan.catalogId,dropped)) {
        // Its helicopter and its pilot (made inside it, role 1): the container is made on every machine when it flies in
        // (Assign), so the helicopter, the container and the vehicle must be installed and preloaded here too (a peer
        // without them answers READY !ok at PREPARE, before anything is made).
        if(!support::Allowed(SupportMissionPolicy(),support::Capability::air))return false;
        if(SupportAircraft heli{};!AirdropSpec(plan.catalogId,&heli) || !SupportAircraftReady(heli) || !AirdropReady(dropped)) {
            Log("SUPPORT validate catalog=%u: the transport helicopter, the container or the vehicle not preloaded here",plan.catalogId);
            return false;
        }
        return plan.count==2 && !plan.units[0].role && plan.units[0].resourceId==kAircraft+kSupportAirborneOffset+plan.catalogId &&
               member(plan.units[1].resourceId) && plan.units[1].role==1;
    }
    // The rescue is not held to the mission's support rules (Plan does not ask them either).
    if(!IsRescue(plan.catalogId) && !support::Allowed(SupportMissionPolicy(),capability))return false;
    if(air && (!plan.count || !PlannedAircraftSpec(plan.catalogId,plan.units[0].variant,&aircraft) ||
               (IsRun(aircraft) && !(plan.run.half>0.f))))return false;
    // Its hull must be installed and preloaded here too (as Plan checks the host's; the strike jet / fighter / interceptor /
    // multirole are the model pack's real aircraft, jet_internal.h Body::sup*): a peer without them answers READY !ok
    // at PREPARE, so the host refuses before anything is made instead of every machine making it and rolling it back.
    if(air && !SupportAircraftReady(aircraft)) {
        Log("SUPPORT validate catalog=%u: %ls not installed / preloaded here (the model pack)",plan.catalogId,SupportAircraftFile(aircraft));
        return false;
    }
    if(ground && !SupportVehicleReady(kind,mode))return false;
    // Weapons and the number of aircraft are the host's configuration: a peer checks the structure and that every
    // soldier is one of the stock templates, never against its own ini.
    if(air) {
        const unsigned group=1+AirCrew(plan.catalogId,aircraft);
        if(!plan.count || plan.count%group)return false;
        // The rescue: exactly one heli made in the air (no older host ever planned one on a runway).
        if(IsRescue(plan.catalogId) && (plan.count!=group || plan.units[0].resourceId!=kAircraft+kSupportAirborneOffset+plan.catalogId))
            return false;
        for(unsigned i=0;i<plan.count;++i) {
            const auto& unit=plan.units[i];
            // This version's airborne hull, or an older host's runway hull (applied as that host planned it).
            if(i%group==0) {
                if((unit.resourceId!=kAircraft+kSupportAirborneOffset+plan.catalogId && unit.resourceId!=kAircraft+plan.catalogId) ||
                   unit.role || plan.units[0].resourceId!=unit.resourceId || plan.units[0].variant!=unit.variant)return false;
            }
            else if(!member(unit.resourceId) || unit.role!=i-i%group+1)return false;
        }
    } else if(ground) {
        // Unmanned: its driver alone. Crewed: its driver and up to a seat each more (a full crew of the call's own, or a
        // composed load of passengers: any soldier, a leader every four after the driver).
        const unsigned rows=SupportVehicleInfo(kind)->seats;
        if((mode==SupportCrewMode::unmanned ? plan.count!=2 : plan.count<2 || plan.count>rows+1) || plan.units[0].role ||
           plan.units[0].resourceId!=kVehicle+static_cast<unsigned>(kind))return false;
        if(!member(plan.units[1].resourceId) || plan.units[1].role!=1)return false;
        for(unsigned i=2;i<plan.count;++i)if(!IsSupportSoldierResource(plan.units[i].resourceId) || plan.units[i].role!=1)return false;
        // A paradrop (its hull over its crew's ground): its canopies drawn here too, never under a roof of this mission's.
        if(arrival::IsDropPlan(plan.units[0].matrix[13],plan.units[1].matrix[13]) &&
           (SupportMissionPolicy().underground || !SupportHeavyChuteReady())) {
            Log("SUPPORT validate catalog=%u: a paradrop plan, underground here or EDF6VC_CHUTE_HEAVY.SGO not preloaded",plan.catalogId);
            return false;
        }
    } else {
        // The call's own 4 / 12, or a composed load of one to twelve.
        if(!plan.count || plan.count>static_cast<unsigned>(kSupportLoadoutMost))return false;
        for(unsigned i=0;i<plan.count;++i)
            if(plan.units[i].role || !IsSupportSoldierResource(plan.units[i].resourceId) ||
               IsSupportLeaderResource(plan.units[i].resourceId)!=(i%4==0))return false;
    }
    for(unsigned i=0;i<plan.count;++i) {
        const auto& unit=plan.units[i];
        if(unit.role && (unit.role>i || plan.units[unit.role-1].resourceId<kAircraft))return false;
        if(IsSupportSoldierResource(unit.resourceId))continue;
        if((unit.resourceId==kAircraft+plan.catalogId || unit.resourceId==kAircraft+kSupportAirborneOffset+plan.catalogId) &&
           AirCatalog(plan.catalogId))continue;
        if(unit.resourceId>=kVehicle && unit.resourceId<kVehicle+kSupportVehicleCount &&
           GroundCatalog(plan.catalogId,kind,mode) && unit.resourceId==kVehicle+static_cast<unsigned>(kind))continue;
        return false;
    }
    return true;
}
// A deployment's aircraft whose flight is over (SupportAircraftLeft: withdrawn far out for fuel, ammo or damage): its
// owner deletes the real crew it made, then the hull once the game has taken it as empty (team kTeamVehicle, the stock
// emptied step) or kRetireSettleFrames after (jet.cpp kReapSettleFrames: a hull deleted before that step stayed in team
// 5's set after it was freed). HeliReap / JetReap never delete under real soldiers, so nothing deleted them: out of fuel
// they hung at the map's edge for the rest of the mission (2026-10-09 16:59, two helis parked at x 1447 and -1450).
// A player aboard keeps the whole aircraft.
constexpr ULONGLONG kRetireSettleFrames=30;
// A support soldier taken out of its seat (the stock get-off: npcai.cpp NpcMoveSeat -> SeatKick 0x62E1A0) before it is
// deleted. Deleting a seated one left its seat owned by a freed object: the hull then counted as occupied
// (DeleteSupportVehicle refused it, the deployment let it go undriven) and the rider stood in its seat pose, updated by
// nothing (2026-10-10 "我摇的人...成棍木了 / 卡车也跟着虚化了"). True: it is not in a seat now.
constexpr std::size_t kSoldierVehicle=0x1548;   // Human: the vehicle it is in (edf_layout.h, by kHumanVehicleCtrl)
bool Unseat(const ObjRef& soldier) noexcept {
    __try {
        if(!Alive(soldier))return true;
        auto* h=static_cast<unsigned char*>(const_cast<void*>(soldier.obj));
        auto* v=At<unsigned char*>(h,kSoldierVehicle);
        if(!v)return true;
        if(!Readable(v,kSeatCount+8))return false;
        for(unsigned seat=0;seat<SeatCount(v);++seat)
            if(At<const void*>(SeatAt(v,seat),kSeatRider)==h)return NpcMoveSeat(v,seat,-1);
        return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
// One deployment's state in the log (2026-10-10, the user: "那你加日志啊" -- "我摇的人还没到目的地成棍木了 / 卡车也跟着
// 虚化了" came with no log to tell why). Every unit: alive, where, how far it went since the last line ("still" when it
// made no way while the deployment is still coming in), the vehicle it sits in and which seat, its team, its object
// flags, its distance from the player and whether that is past the near camera's draw distance; a vehicle also its
// riders and whether an NPC drives it.
// An air call's aircraft, each handed over on its own (2026-11-08 「部分援军无法正常跟随」): ActivateSupportAircraft sent it
// to the call point under a guard; once its own flight control says it is there (support_aircraft.h SupportEntry: a fixed
// wing on its patrol ring, a gunship inside its reach, a helicopter on its guard orbit) Order::none lets that guard go,
// and it keeps its call's own post or follows the player. Never a distance of the dispatcher's own: a 150 m test here
// was one no fixed wing (circling 600-1500 m out) ever passed, so a follow call guarded the point all mission. True once
// every aircraft is handed over (or lost, withdrawing, or under the player's own order). A sortie's aircraft is on its
// own one pass from the moment it is sent (SupportEntry::sortie): nothing to let go, and not done until it withdraws
// (gone), so its deployment is traced the whole pass and never told 「已抵达」 while still off the map.
bool AirArrival(Deployment& deployed) noexcept {
    SupportAircraft spec;
    if(!AircraftSpecOf(deployed.plan.catalogId,&spec))return true;   // nothing of ours to hand over (Validate refuses it)
    bool all=true;
    for(unsigned i=0;i<deployed.plan.count;++i) {
        if(deployed.released[i] || deployed.plan.units[i].role || deployed.plan.units[i].resourceId<kAircraft ||
           deployed.plan.units[i].resourceId>=kVehicle)continue;
        const void* object=deployed.objects[i].obj;
        const SupportEntry entry=!Alive(deployed.objects[i]) ? SupportEntry::gone :
                                 spec.heli>=0 ? HeliSupportEntry(object,deployed.plan.target) : JetSupportEntry(object,deployed.plan.target);
        if(entry==SupportEntry::flying || entry==SupportEntry::sortie){all=false;continue;}
        if(entry==SupportEntry::arrived) {
            // Not commandable this frame (its module has not flown it just now): asked again next frame.
            if(!(spec.heli>=0 ? HeliCommand(object,Command{}) : JetCommand(object,Command{}))){all=false;continue;}
            Log("SUPPORT deployment %llu: aircraft %u arrived: its guard of the call point let go (%s)",
                static_cast<unsigned long long>(deployed.id),i,spec.follow ? "follows the player" : "keeps its post");
        }
        deployed.released[i]=true;
    }
    return all;
}
void Trace(Deployment& d) noexcept {
    const ULONGLONG now=GameMs();
    if(d.delivered && !d.deliveredAt)d.deliveredAt=now;
    if(d.tracedAt && now-d.tracedAt<kTraceMs)return;
    if(d.delivered && now-d.deliveredAt>kTraceAfterMs && !d.withdrawing)return;
    const bool first=!d.tracedAt;
    d.tracedAt=now;
    __try {
        const float draw=NearDrawDistance();
        Log("SUPPORT TRACE %llu: catalog %u, %u units, age %.0f s, started %d assigned %d delivered %d withdrawing %d, stuck %.0f s, draw %.0f m",
            static_cast<unsigned long long>(d.id),d.plan.catalogId,d.plan.count,static_cast<float>(now-d.born)*0.001f,d.started,d.assigned,
            d.delivered,d.withdrawing,!d.delivered && d.stuckSince ? static_cast<float>(now-d.stuckSince)*0.001f : 0.0f,draw);
        for(unsigned i=0;i<d.plan.count;++i) {
            const ObjRef& ref=d.objects[i];
            if(!Alive(ref)){Log("SUPPORT TRACE %llu   #%u gone",static_cast<unsigned long long>(d.id),i);continue;}
            const auto* o=static_cast<const unsigned char*>(ref.obj);
            const float* p=reinterpret_cast<const float*>(o+kPosition);
            const float moved=first ? 0.0f : support::FlatDistance(p,d.traced[i]);
            std::memcpy(d.traced[i],p,12);
            const float away=support::FlatDistance(p,player.pos);
            const int team=At<std::int32_t>(o,kTeam);
            const unsigned flags=At<std::uint32_t>(o,kObjectFlags);
            if(d.plan.units[i].resourceId<kAircraft) {
                const auto* v=At<const unsigned char*>(o,kSoldierVehicle);
                int seat=-1;
                if(v && Readable(v,kSeatCount+8))
                    for(unsigned s=0;s<SeatCount(v);++s)if(At<const void*>(SeatAt(const_cast<unsigned char*>(v),s),kSeatRider)==o){seat=static_cast<int>(s);break;}
                Log("SUPPORT TRACE %llu   #%u soldier %p at (%.0f,%.0f,%.0f) moved %.1f m%s, in v=%p seat %d, team %d flags %08X, %.0f m from the player%s",
                    static_cast<unsigned long long>(d.id),i,ref.obj,p[0],p[1],p[2],moved,
                    !first && !d.delivered && !v && moved<0.5f ? " (still)" : "",v,seat,team,flags,away,away>draw ? " (past draw)" : "");
            } else {
                auto* v=const_cast<unsigned char*>(o);
                int riders=0;const unsigned seatCount=Readable(v,kSeatCount+8) ? SeatCount(v) : 0;
                for(unsigned s=0;s<seatCount;++s)riders+=SeatRider(SeatAt(v,s))!=Rider::none;
                Log("SUPPORT TRACE %llu   #%u vehicle %p at (%.0f,%.0f,%.0f) moved %.1f m%s, riders %d/%u, driven %d, team %d flags %08X, %.0f m from the player%s",
                    static_cast<unsigned long long>(d.id),i,ref.obj,p[0],p[1],p[2],moved,!first && !d.delivered && moved<0.5f ? " (still)" : "",
                    riders,seatCount,NpcDriver(v),team,flags,away,away>draw ? " (past draw)" : "");
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("SUPPORT TRACE %llu: fault while reading",static_cast<unsigned long long>(d.id));}
}
void DeleteSoldier(const ObjRef& soldier) noexcept {
    if(!Unseat(soldier))Log("SUPPORT soldier %p: not out of its seat before it is deleted",soldier.obj);
    DeleteSupportSoldier(soldier);
}
// A leaving hull's soldiers still seated: its own crew deleted, a squad it delivered (Deployment::carried) put off.
void ClearSeated(Deployment& deployed,unsigned hullIndex,unsigned char* hull) noexcept {
    for(unsigned k=0;k<deployed.plan.count;++k) {
        if(deployed.plan.units[k].role!=hullIndex+1 || !Seated(hull,deployed.objects[k]))continue;
        if(!deployed.carried[k]){DeleteSoldier(deployed.objects[k]);continue;}
        bool off=false;
        for(unsigned seat=0;seat<SeatCount(hull);++seat)
            if(At<const void*>(SeatAt(hull,seat),kSeatRider)==deployed.objects[k].obj){off=NpcMoveSeat(hull,seat,-1);break;}
        Log("SUPPORT deployment %llu: delivered soldier %p still aboard its leaving vehicle: %s, not deleted",
            static_cast<unsigned long long>(deployed.id),deployed.objects[k].obj,off ? "put off" : "could not be put off");
    }
}
void Retire(Deployment& deployed) noexcept {
    const auto& plan=deployed.plan;
    for(unsigned i=0;i<plan.count;++i) {
        const auto resource=plan.units[i].resourceId;
        if(plan.units[i].role || resource<kAircraft || resource>=kVehicle || !Alive(deployed.objects[i]))continue;
        auto* hull=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[i].obj));
        bool aboard=false;
        for(unsigned seat=0;seat<SeatCount(hull);++seat)aboard=aboard || AnyPlayerIn(SeatAt(hull,seat));
        if(aboard)continue;
        auto& retired=deployed.retiredFrame[i];
        if(!retired) {
            if(!SupportAircraftLeft(deployed.objects[i]))continue;
            campaign::LeftField(hull);
            // Only the ones still aboard: a transport's soldiers got off and fight on (transport.cpp); a delivered one
            // still seated is put off, never deleted (ClearSeated).
            ClearSeated(deployed,i,hull);
            retired=GameFrame()+1;
            Log("SUPPORT deployment %llu: aircraft %u has left: its crew deleted",static_cast<unsigned long long>(deployed.id),i);
            continue;
        }
        if(At<std::int32_t>(hull,kTeam)!=kTeamVehicle && GameFrame()+1-retired<kRetireSettleFrames)continue;
        if(DeleteSupportAircraft(deployed.objects[i]))
            Log("SUPPORT deployment %llu: aircraft %u gone (deleted)",static_cast<unsigned long long>(deployed.id),i);
    }
}
// A support ground vehicle withdrawn by a map order (SupportWithdrawVehicle): driven back along a ground route to the entry
// it came in at, there its own crew still aboard deleted and then the hull once its seats are empty (as Retire does an
// aircraft's). With no driver it goes where it stands. A player aboard keeps it (the withdrawal ends).
// The longest a withdrawn ground vehicle drives about to get out of sight before it is removed where it is.
constexpr ULONGLONG kWithdrawMostMs=90000;
void WithdrawGround(Deployment& deployed) noexcept {
    if(!Alive(deployed.objects[0])){deployed.withdrawing=false;return;}
    auto* hull=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[0].obj));
    for(unsigned seat=0;seat<SeatCount(hull);++seat)if(AnyPlayerIn(SeatAt(hull,seat))) {
        deployed.withdrawing=false;Status(EDF_TR(L"玩家已登乘，撤离取消"));return;
    }
    auto& retired=deployed.retiredFrame[0];
    if(retired) {
        if(DeleteSupportVehicle(hull)) {   // its arrival row ended with it (ArrivalForget)
            Log("SUPPORT deployment %llu: its vehicle withdrawn (deleted)",static_cast<unsigned long long>(deployed.id));
            deployed.withdrawing=false;return;
        }
        // Still occupied: anyone of ours (an NPC, never a player: checked above) is put off, then it is tried again. Frames
        // since as Retire counts them (retired is the frame + 1: no wrap on a second call in the same frame); a window,
        // not exact frames, so a frame this is not run on cannot skip the get-off.
        const ULONGLONG since=GameFrame()+1-retired;
        if(since>30) {
            for(unsigned seat=0;seat<SeatCount(hull);++seat)if(SeatRider(SeatAt(hull,seat))==Rider::other)NpcMoveSeat(hull,seat,-1);
        }
        if(since>121) {
            Log("SUPPORT deployment %llu: its withdrawn vehicle still has riders: left where it is",static_cast<unsigned long long>(deployed.id));
            deployed.withdrawing=false;
        }
        return;
    }
    SupportVehicleKind kind{};SupportCrewMode mode{};
    const SupportVehicleSpec* spec=DrillPlan(deployed.plan) ? &kSupportDrillTransport :
                                   GroundCatalog(deployed.plan.catalogId,kind,mode) ? SupportVehicleInfo(kind) : nullptr;
    if(!spec){deployed.withdrawing=false;return;}
    const float* position=reinterpret_cast<const float*>(hull+kPosition);
    const bool drill=DrillPlan(deployed.plan);
    // The drill transport bores down where it got to (its sink drawn on every machine: SupportWithdrawNote), then goes.
    if(ArrivalSinking(hull)) {
        if(!ArrivalSunk(hull))return;
    } else {
        // It drives away from the player to a point out of sight (ArrivalWithdrawPoint, chosen once) and is removed the
        // moment no one here can see it (behind the ground / buildings, or past the draw distance): never before the
        // player's eyes (2026-12-12: 「凭空出现」 the other way). Past kWithdrawMostMs it is removed where it is (logged).
        if(!deployed.exitChosen) {
            deployed.exitChosen=true;
            if(!ArrivalWithdrawPoint(position,deployed.exitAt))std::memcpy(deployed.exitAt,position,sizeof deployed.exitAt);
            Log("SUPPORT deployment %llu: withdrawing to (%.0f,%.0f,%.0f), %.0f m off",static_cast<unsigned long long>(deployed.id),
                deployed.exitAt[0],deployed.exitAt[1],deployed.exitAt[2],support::FlatDistance(position,deployed.exitAt));
        }
        const bool late=GameMs()-deployed.withdrawSince>kWithdrawMostMs;
        bool there=!NpcDriver(hull);
        if(!there) {
            float waypoint[3];
            const auto path=GroundNavigate(deployed.navigation,position,deployed.exitAt,kVehicleArrival,GameMs(),waypoint,VehicleRouteProfile(*spec));
            if(path==npc::navigation::Result::moving)NpcPrepareVehicleRoutePost(hull,waypoint,kVehicleDriverHold);
            else if(path==npc::navigation::Result::arrived || path==npc::navigation::Result::blocked)there=true;
            else NpcPrepareVehicleRoutePost(hull,position,kVehicleDriverHold);
        }
        if(drill) {
            if(!there && !late)return;
            NpcPrepareVehicleRoutePost(hull,position,kVehicleDriverHold);
            if(ArrivalSinkBegin(hull))return;
            Log("SUPPORT deployment %llu: its drill transport's sink refused (logged): removed where it is",static_cast<unsigned long long>(deployed.id));
        } else {
            if(!ArrivalOutOfSight(position,spec->height) && !late)return;
            if(late)Log("SUPPORT deployment %llu: still in sight after %llu s withdrawing: removed where it is",
                        static_cast<unsigned long long>(deployed.id),static_cast<unsigned long long>(kWithdrawMostMs/1000));
        }
    }
    ClearSeated(deployed,0,hull);
    retired=GameFrame()+1;
    Log("SUPPORT deployment %llu: its withdrawn vehicle is out: its crew deleted",static_cast<unsigned long long>(deployed.id));
}
void Destroy(std::uint64_t id) noexcept {
    // Session may fail during prepare before there is a Deployment row/native child to find below.
    CancelCarrierSupportTransaction(id);
    for(auto& deployed:deployments)if(deployed.used && deployed.id==id) {
        bool preserve[support_net::kMaxUnits]{};
        bool occupied=false;
        // A player can board a newly visible hull before support becomes Active. Cancellation must
        // not invalidate that player's live ride, including a player replicated from another peer.
        for(unsigned i=0;i<deployed.plan.count;++i) {
            if(!Alive(deployed.objects[i]))continue;
            auto* object=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[i].obj));
            if(deployed.plan.units[i].resourceId<kAircraft)preserve[i]=edf::IsAnyPlayer(object);
            else for(unsigned seat=0;seat<SeatCount(object);++seat)
                preserve[i]=preserve[i] || AnyPlayerIn(SeatAt(object,seat));
            occupied=occupied || preserve[i];
        }
        // Keep the real crew attached to a retained hull, releasing deployment holds. Do not kick
        // or delete its passengers as a side effect of rolling back unrelated, still-empty units.
        for(unsigned i=0;i<deployed.plan.count;++i) {
            const auto parent=deployed.plan.units[i].role;
            if(parent && parent<=deployed.plan.count && preserve[parent-1])preserve[i]=true;
            if(preserve[i] && deployed.plan.units[i].resourceId<kAircraft)HoldSupportSoldier(deployed.objects[i],false);
            if(!preserve[i]) {
                const auto resource=deployed.plan.units[i].resourceId;
                if(IsCarrierDroneResource(resource)) {
                    ObjRef parentRef{};
                    if(ResolveSupportSource(deployed.plan.units[i].variant,&parentRef))
                        CancelCarrierSupportDrone(parentRef,CarrierDroneSlot(resource),deployed.id);
                }
                PvpForgetSupportObject(deployed.objects[i]);
            }
        }
        // Remove crew first so native seat ownership is released before deleting hulls.
        for(unsigned i=0;i<deployed.plan.count;++i)
            if(!preserve[i] && deployed.plan.units[i].resourceId<kAircraft)DeleteSoldier(deployed.objects[i]);
        for(unsigned i=0;i<deployed.plan.count;++i) {
            if(preserve[i])continue;
            if(deployed.plan.units[i].resourceId==kSupportSubmarineResource)DeleteSupportSubmarine(deployed.objects[i]);
            else if(deployed.plan.units[i].resourceId==kSupportSubDroneResource || IsCarrierDroneResource(deployed.plan.units[i].resourceId))DeleteSupportDrone(deployed.objects[i]);
            else if(deployed.plan.units[i].resourceId>=kVehicle && Alive(deployed.objects[i]))DeleteSupportVehicle(static_cast<unsigned char*>(const_cast<void*>(deployed.objects[i].obj)));
            else if(deployed.plan.units[i].resourceId>=kAircraft) {
                if(SupportVehicleKind dropped{};AirdropCatalog(deployed.plan.catalogId,dropped))AirdropAbandon(deployed.objects[i].obj);
                DeleteSupportAircraft(deployed.objects[i]);
            }
        }
        const bool rescue=IsRescue(deployed.plan.catalogId);
        Renew(deployed);
        const wchar_t* why=occupied ? EDF_TR(L"部署已取消，保留玩家已经登乘的车辆及其机组") : EDF_TR(L"支援部署取消，已撤销未完成的部署");
        if(rescue)RescueNote(why);else Status(why);
        return;
    }
    DestroyMissionCrewPlan(id);
    DestroyCommanderPlan(id);
    DestroyZwVehiclePlan(id);
}
// Aircraft `unit`'s place in its plan's formation (flight_spread.h Place): the plan makes its aircraft in slot order
// (PlanSupport: AirFormationSlot 0, 1, ..., each one's crew after it), so its slot is the aircraft before it and its
// offset where it was planned from where the first (the lead) was.
spread::Place AircraftPlace(const SupportPlan& plan,unsigned unit) noexcept {
    spread::Place place{};place.count=0;
    const float* lead=nullptr;
    for(unsigned i=0;i<plan.count;++i) {
        if(plan.units[i].role || !IsSupportAircraft(plan.units[i].resourceId))continue;
        if(!lead)lead=plan.units[i].matrix+12;
        if(i<unit)++place.slot;
        if(i==unit){place.offset[0]=plan.units[i].matrix[12]-lead[0];place.offset[2]=plan.units[i].matrix[14]-lead[2];}
        ++place.count;
    }
    if(place.count<1)place.count=1;
    return place;
}
// `networked`: a committed support_net transaction (registered IDs on every peer); else this machine's own
// deployment (LocalAuthority): unregistered objects only it simulates.
// Airborne aircraft of a just created deployment: each one's real crew (made inside it, unregistered) take their seats
// at once (NpcSeatCrewNow, the stock RideVehicle), then hull and crew are registered (networked) and, where the flight is
// run (not a remote copy), it flies on at once: a hull in the air must not wait for the all-peer barrier unflown. The
// held crew's AI and any native ride/follow work still wait for Active (Assign).
bool BoardAirborne(Deployment& deployed,bool networked) noexcept {
    const auto& plan=deployed.plan;
    for(unsigned i=0;i<plan.count;++i) {
        if(!IsSupportAirborneAircraft(plan.units[i].resourceId))continue;
        auto* vehicle=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[i].obj));
        unsigned char* crew[support_net::kMaxUnits];int count=0;
        for(unsigned k=0;k<plan.count;++k)if(plan.units[k].role==i+1)crew[count++]=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[k].obj));
        const int seated=NpcSeatCrewNow(vehicle,crew,count);
        if(seated!=count) {
            Log("SUPPORT spawn %llu: %d of %d crew seated in aircraft %u",static_cast<unsigned long long>(deployed.id),seated,count,i);
            return false;
        }
        if(networked) {
            if(!RegisterSupportObject(vehicle,plan.units[i].netId))return false;
            for(unsigned k=0;k<plan.count;++k)if(plan.units[k].role==i+1 && !RegisterSupportObject(deployed.objects[k].obj,plan.units[k].netId))return false;
        }
        if(!deployed.remote) {
            SupportAircraft spec;
            if(!PlannedAircraftSpec(plan.catalogId,plan.units[i].variant,&spec) || !ActivateSupportAircraft(vehicle,spec,plan.target,true,plan.run,AircraftPlace(plan,i)))return false;
            // The paratroop plane flies its passes from the first frame (ferry_line.h): along the line it was planned on
            // (the heading in its matrix, support_entry.h AirRoute), not the strike body's patrol until every peer acks.
            if(bool platoon=false,plane=false;TransportCatalog(plan.catalogId,platoon,plane) && plane &&
               !JetFerry(vehicle,plan.target,plan.units[i].matrix+8))
                Log("SUPPORT spawn %llu: the paratroop plane has no pass line (it flies its call)",static_cast<unsigned long long>(deployed.id));
            deployed.started=true;
        }
    }
    return true;
}
// A ground hull of a just created deployment (a tank / APC / truck, the drill transport): its real crew (made unregistered
// beside it) seated in it at once (NpcSeatCrewNow: the stock RideVehicle, no walk), then hull and crew registered
// (networked), as BoardAirborne does an aircraft's: no ride event crosses the network before peers know the objects.
// Then its arrival as it is seen starts on every machine (support_arrival.h): a paradrop falls under its canopies to
// its landing point (the crew's planned ground), the drill transport bores up out of the ground at its entry.
bool BoardGround(Deployment& deployed,bool networked) noexcept {
    const auto& plan=deployed.plan;
    for(unsigned i=0;i<plan.count;++i) {
        if(plan.units[i].role || !GroundHullResource(plan.units[i].resourceId))continue;
        auto* vehicle=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[i].obj));
        unsigned char* crew[support_net::kMaxUnits];int count=0;
        unsigned first=0;
        for(unsigned k=0;k<plan.count;++k)if(plan.units[k].role==i+1){if(!count)first=k;crew[count++]=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[k].obj));}
        const int seated=count ? NpcSeatCrewNow(vehicle,crew,count) : 0;
        if(seated!=count) {
            Log("SUPPORT spawn %llu: %d of %d crew seated in its ground vehicle %u",static_cast<unsigned long long>(deployed.id),seated,count,i);
            return false;
        }
        if(networked) {
            if(!RegisterSupportObject(vehicle,plan.units[i].netId))return false;
            for(unsigned k=0;k<plan.count;++k)if(plan.units[k].role==i+1 && !RegisterSupportObject(deployed.objects[k].obj,plan.units[k].netId))return false;
        }
        if(plan.units[i].resourceId==kSupportDrillTransportResource)ArrivalEmergeBegin(vehicle);
        else if(count && arrival::IsDropPlan(plan.units[i].matrix[13],plan.units[first].matrix[13])) {
            SupportVehicleKind kind{};SupportCrewMode mode{};
            const SupportVehicleSpec* spec=GroundCatalog(plan.catalogId,kind,mode) ? SupportVehicleInfo(kind) : nullptr;
            const float landing[3]={plan.units[i].matrix[12],plan.units[first].matrix[13],plan.units[i].matrix[14]};
            // Made high over its landing point: never left there unheld (no spec, or every arrival row taken: rolled back).
            if(!spec || !ArrivalDropBegin(vehicle,spec->halfWidth,spec->halfLength,spec->height,landing)) {
                Log("SUPPORT spawn %llu: its paradropped vehicle %u has no drop: rolled back",static_cast<unsigned long long>(deployed.id),i);
                return false;
            }
        }
    }
    return true;
}
bool SpawnDeployment(std::uint64_t id,const SupportPlan& plan,bool remote,bool networked) noexcept {
    if((InSession() && !networked) || !Validate(plan))return false;
    unsigned needed=0;
    for(unsigned i=0;i<plan.count;++i)if(plan.units[i].resourceId<kAircraft)++needed;
    if(needed && !SupportSoldierRoom(needed)) {
        Log("SUPPORT spawn %llu: refused whole group of %u before construction",static_cast<unsigned long long>(id),needed);
        return false;
    }
    HoldAirSupport(plan);
    Deployment* deployed=deployments.FindOrAppend("support deployments",[](const Deployment& row){return !row.used;});
    if(!deployed)return false;
    deployed->used=true;deployed->id=id;deployed->plan=plan;deployed->remote=remote;deployed->born=GameMs();deployed->networked=networked;
    for(unsigned i=0;i<plan.count;++i) {
        const auto& unit=plan.units[i];ObjRef object;
        // An airborne aircraft's crew: made unregistered, seated below, then registered (no ride event before peers
        // know the objects); every other soldier as before.
        // A ground hull's crew (the drill transport's, a paradropped one's, one driven in) the same: they come seated
        // (2026-12-12, the user: 「乘员改用 NpcSeatCrewNow 直接坐进车里出场是肯定的」).
        const bool aboard=unit.role && (IsSupportAirborneAircraft(plan.units[unit.role-1].resourceId) ||
                                        GroundHullResource(plan.units[unit.role-1].resourceId));
        // The unit's variant file (Validate decoded it): made from it when applied and here; a wanted one this machine
        // lacks goes on its pending list (the host's preset), a soldier whose applied look is missing here comes stock.
        wchar_t file[96]{},path[128]{};
        const bool hasVariant=VariantFile(plan,unit,file,_countof(file),false) && VariantFile(plan,unit,path,_countof(path),true);
        const bool here=hasVariant && SupportVariantReady(file);
        if(hasVariant && !here)NoteMissingVariant(file,remote ? "the host's preset" : "this machine's own preset");
        const wchar_t* const made=here && (unit.variant&kVariantApplied) ? path : nullptr;
        if(unit.resourceId<kAircraft) {
            if(!(aboard ? CreateSupportSoldierUnregistered : ApplySupportSoldierResource)(unit.matrix,unit.resourceId,
                    networked ? unit.netId : nullptr,!networked,&object,made,unit.arms,unit.offhand)) {
                Log("SUPPORT spawn %llu: soldier %u (resource %X) not created: %ls",
                    static_cast<unsigned long long>(id),i,unit.resourceId,SupportSoldierFailureText());
                Destroy(id);return false;
            }
            deployed->objects[i]=object;
            if(!HoldSupportSoldier(object,true)){Destroy(id);return false;}
        } else {
            unsigned char* vehicle=nullptr;
            if(unit.resourceId==kSupportSubmarineResource)vehicle=PrepareSupportSubmarine(unit.matrix,plan.target[1]);
            else if(unit.resourceId==kSupportSubDroneResource) {
                ObjRef parent{};
                if(ResolveSupportSubmarine(unit.variant,&parent))vehicle=PrepareSupportDrone(unit.matrix,plan.target,parent.obj);
            } else if(IsCarrierDroneResource(unit.resourceId)) {
                ObjRef parent{};
                if(ResolveSupportSource(unit.variant,&parent))vehicle=PrepareCarrierSupportDrone(unit.matrix,plan.target,parent,
                    static_cast<SupportDroneKind>(CarrierDroneKind(unit.resourceId)),CarrierDroneSlot(unit.resourceId),id,
                    CarrierDroneOrdered(unit.resourceId));
            } else if(unit.resourceId<kVehicle) {
                SupportAircraft spec;
                if(PlannedAircraftSpec(plan.catalogId,unit.variant,&spec))vehicle=PrepareSupportAircraft(spec,unit.matrix,made);
            } else if(unit.resourceId==kSupportDrillTransportResource) {
                if(DrillPlan(plan))vehicle=SpawnSupportDrillTransport(unit.matrix+12,unit.matrix+8,nullptr);
            } else {
                SupportVehicleKind kind{};SupportCrewMode mode{};
                if(GroundCatalog(plan.catalogId,kind,mode))vehicle=SpawnSupportVehicle(kind,mode,unit.matrix+12,unit.matrix+8,nullptr,made);
            }
            if(!vehicle) {
                Log("SUPPORT spawn %llu: hull %u (resource %X) not created",static_cast<unsigned long long>(id),i,unit.resourceId);
                Destroy(id);return false;
            }
            object=ObjRef::Of(vehicle);deployed->objects[i]=object;
            if(networked && !IsSupportAirborneAircraft(unit.resourceId) && !GroundHullResource(unit.resourceId) &&
               !RegisterSupportObject(vehicle,unit.netId)){Destroy(id);return false;}
        }
        deployed->objects[i]=object;
    }
    // Every peer binds the authenticated plan's native requester identity and changes the actual soldier/hull/weapon
    // teams before any airborne pilot can enter combat. Failure rolls the entire support transaction back.
    if(!PvpAttachSupportPlan(plan,deployed->objects,plan.count)){Destroy(id);return false;}
    if(SupportSubCatalog(static_cast<int>(plan.catalogId))) {
        if(plan.units[0].resourceId==kSupportSubmarineResource) {
            if(!BindSupportSubmarineOwner(deployed->objects[0],plan.requester)){Destroy(id);return false;}
        } else if(plan.units[0].resourceId==kSupportSubDroneResource) {
            ObjRef parent{};
            if(!ResolveSupportSubmarine(plan.units[0].variant,&parent) ||
               !AddSupportSubmarineDrone(parent,deployed->objects[0])){Destroy(id);return false;}
        }
    }
    if(!BoardAirborne(*deployed,networked) || !BoardGround(*deployed,networked)){Destroy(id);return false;}
    // A support Vehicler (the ZwVehicler factory's body) gets a vehicle of its own once it stands on its feet: the host's
    // (offline this machine's) to ask (zw_vehicle_dispatch.h NoteZwCrewVehicler; it checks the class and the authority).
    if(!remote)
        for(unsigned i=0;i<plan.count;++i)
            if(plan.units[i].resourceId<kAircraft)NoteZwCrewVehicler(deployed->objects[i]);
    Log("SUPPORT spawn %llu: catalog %u, %u units created (%s)",static_cast<unsigned long long>(id),plan.catalogId,plan.count,
        networked ? "networked" : InSession() ? "host of a one-player world" : "offline");
    // Its route on every machine's view and map (support_warning.h): a map support, not a carrier's drone or the rescue.
    const bool child=plan.count==1 &&
        (plan.units[0].resourceId==kSupportSubDroneResource || IsCarrierDroneResource(plan.units[0].resourceId));
    if(!child && !IsRescue(plan.catalogId))WarnDeployment(plan,deployed->objects[0]);
    if(IsRescue(plan.catalogId)) {
        // The rescue's own logic (heli.cpp) flies it where it is flown and boards the swimmer on the swimmer's machine;
        // the dispatcher keeps only the deployment's bookkeeping (held crew, cancel, losses), never the arrival order
        // every other air entry gets. Where it is flown it is the requester's (2026-10-10, the user: 「为什么会找不到」):
        // this machine's player for its own deployment, a guest's by the transaction's requester identity.
        deployed->delivered=true;
        ObjRef requester{};
        if(!remote) {
            if(!networked){if(unsigned char* own=PlayerHuman())requester=ObjRef::Of(own);}
            else if(!SupportTransactionRequester(id,&requester))
                Log("SUPPORT spawn %llu: the rescue's requester is not found among the mission's players",static_cast<unsigned long long>(id));
        }
        RescueHeliDeployed(static_cast<unsigned char*>(const_cast<void*>(deployed->objects[0].obj)),plan.target,!remote,requester);
        RescueNote(EDF_TR(L"救援直升机已起飞，正在飞往落水的玩家"));
        return true;
    }
    if(deployed->started)Status(EDF_TR(L"空中支援已从场外空中入场，正在飞往目标"));
    else if(DropPlan(plan))Status(EDF_TR(L"支援载具正在伞降，机组已在车内"));
    else if(DrillPlan(plan))Status(EDF_TR(L"钻地运兵车正在钻出地面"));
    else Status(networked ? EDF_TR(L"支援已在入口集结，正在自动同步部署对象") : EDF_TR(L"支援已在入口集结，机组已在车内"));
    return true;
}
bool Spawn(std::uint64_t id,const SupportPlan& plan,bool remote) noexcept {
    if(plan.catalogId==support_net::kMissionCrewCatalog)return ApplyMissionCrewPlan(id,plan,remote);
    if(plan.catalogId==commander::kCatalog)return ApplyCommanderPlan(id,plan,remote);
    if(IsZwCatalog(plan.catalogId))return ApplyZwVehiclePlan(id,plan,remote);
    return SpawnDeployment(id,plan,remote,InSession());
}
bool Assign(Deployment& deployed) noexcept {
    const auto& plan=deployed.plan;ObjRef leader;
    if(SupportSubCatalog(static_cast<int>(plan.catalogId))) {
        if(plan.units[0].resourceId==kSupportSubmarineResource) {
            if(!HoldSupportSoldier(deployed.objects[1],false))return false;
            if(!deployed.remote) {
                auto* hull=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[0].obj));
                unsigned char* crew[]={static_cast<unsigned char*>(const_cast<void*>(deployed.objects[1].obj))};
                if(NpcSeatCrewNow(hull,crew,1)!=1)return false;
            }
            if(!ActivateSupportSubmarine(deployed.objects[0]))return false;
        } else {
            if(!ActivateSupportDrone(deployed.objects[0]))return false;
            if(IsCarrierDroneResource(plan.units[0].resourceId)) {
                ObjRef parent{};
                if(!ResolveSupportSource(plan.units[0].variant,&parent) ||
                   !ConfirmCarrierSupportDrone(parent,CarrierDroneSlot(plan.units[0].resourceId),deployed.id))return false;
            }
        }
        deployed.assigned=deployed.started=deployed.delivered=true;
        Status(plan.units[0].resourceId==kSupportSubmarineResource ? EDF_TR(L"全员已确认，潜水母舰正在上浮") : EDF_TR(L"舰载无人机已由全员确认并出动"));
        return true;
    }
    // Native ride/follow events use a different channel. Never emit one until every peer has ACKed
    // construction, or it can arrive before that peer knows the soldier/vehicle's native identity.
    for(unsigned i=0;i<plan.count;++i)if(plan.units[i].resourceId<kAircraft)
        if(!HoldSupportSoldier(deployed.objects[i],false))return false;
    for(unsigned i=0;i<plan.count;++i) {
        const auto& unit=plan.units[i];
        if(IsSupportLeaderResource(unit.resourceId)){leader=deployed.objects[i];continue;}
        if(IsSupportSoldierResource(unit.resourceId) && !unit.role && leader && !FollowSupportSoldier(deployed.objects[i],leader))return false;
        if(unit.resourceId<kAircraft || deployed.remote || IsSupportAirborneAircraft(unit.resourceId) ||
           GroundHullResource(unit.resourceId))continue;   // aboard already (BoardAirborne / BoardGround)
        unsigned char* crew[support_net::kMaxUnits];int count=0;
        for(unsigned k=0;k<plan.count;++k)if(plan.units[k].role==i+1)crew[count++]=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[k].obj));
        if(NpcBoardCrew(static_cast<unsigned char*>(const_cast<void*>(deployed.objects[i].obj)),crew,count)!=count)return false;
    }
    if(bool platoon=false,plane=false;TransportCatalog(plan.catalogId,platoon,plane)) {
        // The soldiers aboard as squads (a leader every four, from unit 2), then handed to their transport: a helicopter
        // flies them in and lands short of the point (transport.cpp TransportDeliver), a plane drops them over it.
        const void* tops[3]{};int squadCount=0;ObjRef top;
        for(unsigned i=2;i<plan.count;++i) {
            if(IsSupportLeaderResource(plan.units[i].resourceId)){top=deployed.objects[i];if(squadCount<3)tops[squadCount++]=top.obj;continue;}
            if(top && !FollowSupportSoldier(deployed.objects[i],top))return false;
        }
        if(!deployed.remote) {
            auto* hull=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[0].obj));
            // The plane's passes began at BoardAirborne (JetFerry); its stick is handed the point here.
            const bool handed=plane ? TransportParadrop(hull,plan.target) : TransportDeliver(hull,tops,squadCount,plan.target);
            if(!handed)Log("SUPPORT deployment %llu: its transport not handed over (it flies its call)",static_cast<unsigned long long>(deployed.id));
            else for(unsigned i=2;i<plan.count;++i)deployed.carried[i]=true;   // the squads are the player's now
            deployed.delivered=true;
        }
        deployed.assigned=true;
        Status(plane ? EDF_TR(L"运输机已入场，将在目标上空空降") : EDF_TR(L"运输直升机已入场，将在目标附近降落放下小队"));
        return true;
    }
    if(SupportVehicleKind kind{};AirdropCatalog(plan.catalogId,kind)) {
        // The helicopter flies to the point carrying the container (airdrop.cpp), hovers, lets it go there and leaves. Every
        // machine makes the container under its copy (online bound by the identity derived from the helicopter's); the
        // host (offline this machine) flies it and lets go. No container made on any machine: the whole transaction is
        // rolled back by the caller (Destroy / ReportSupportFailure: the helicopter and its pilot deleted, nothing left holding the support bar), never a helicopter
        // sent off empty (it was reaped at once at the map's edge: heli.cpp kGoneFar, 1 km from the player).
        auto* hull=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[0].obj));
        if(!AirdropBegin(hull,kind,plan.target,!deployed.remote)) {
            Log("SUPPORT deployment %llu: no container made under its helicopter: rolled back",static_cast<unsigned long long>(deployed.id));
            return false;
        }
        if(!deployed.remote){Status(EDF_TR(L"运输直升机已入场，将在目标上空投下载具"));deployed.delivered=true;}
        deployed.assigned=true;
        return true;
    }
    deployed.assigned=true;
    if(!IsRescue(plan.catalogId))Status(EDF_TR(L"全员已确认，支援正在入场"));   // the rescue's line is its own (RescueNote)
    return true;
}
void Configure() noexcept {
    if(configured)return;
    InstallMissionParticipantGate(&SupportMissionPlayerAllowed,&NoteSupportMissionPlayerCreated);
    ConfigureSupportNet({Plan,Validate,Spawn,Destroy,
        [](std::uint32_t ordinal,unsigned char* out) noexcept {
            return OnlineHostOnly() && DeriveSupportSoldierNetId(PlayerHuman(),ordinal,out);
        },&ReadMissionParticipants,&MissionParticipantGateReady,&MissionParticipantCreationsMatch,&RequestNotice,&SupportVariantHello,
        [](std::uint32_t catalog) noexcept {return IsRescue(catalog);},&PlanForRequester,&AirSupportGround});
    InstallMissionCrewSupport();configured=true;
}
}
// transport.cpp's WITHDRAW: a support vehicle of a deployment this machine made leaves the field. A helicopter or a plane
// flies off (StartLeave / JetWithdrawNow; Retire deletes it out there with its crew still aboard), a ground vehicle drives
// back to its entry (WithdrawGround). False: not a support vehicle of this machine's.
namespace {
// The deployment whose support vehicle (a hull or an aircraft, not a soldier) `vehicle` is, live, of this machine's; its
// unit's index in `*unit`. The rescue's heli is the rescue's (heli.cpp flies it to the swimmer and on): no map order sends
// it off, so it is none.
Deployment* WithdrawableDeployment(const void* vehicle,unsigned* unit) noexcept {
    for(auto& deployed:deployments) {
        if(!deployed.used || deployed.remote)continue;
        for(unsigned i=0;i<deployed.plan.count;++i) {
            const auto resource=deployed.plan.units[i].resourceId;
            if(deployed.plan.units[i].role || resource<kAircraft || !deployed.objects[i].Is(vehicle) || !Alive(deployed.objects[i]))continue;
            if(IsRescue(deployed.plan.catalogId))return nullptr;
            *unit=i;return &deployed;
        }
    }
    return nullptr;
}
}  // namespace
bool SupportWithdrawable(const void* vehicle) noexcept {
    __try {unsigned unit=0;return vehicle && WithdrawableDeployment(vehicle,&unit);} __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool SupportWithdrawVehicle(const void* vehicle) noexcept {
    __try {
        unsigned unit=0;
        Deployment* const deployed=vehicle ? WithdrawableDeployment(vehicle,&unit) : nullptr;
        if(!deployed)return false;
        if(deployed->plan.units[unit].resourceId>=kVehicle) {
            deployed->withdrawing=true;deployed->delivered=true;deployed->retiredFrame[0]=0;deployed->navigation.initialized=false;
            deployed->exitChosen=false;deployed->withdrawSince=GameMs();
            Log("SUPPORT deployment %llu: its vehicle withdrawn by order: back to its entry",static_cast<unsigned long long>(deployed->id));
            Status(EDF_TR(L"支援车辆撤离中：返回入场点后离开战场"));
            return true;
        }
        // A marked 506 can be a helicopter, gunship or transport plane.
        // Use the same controller as AirArrival, including transportPlane
        // (neither a jet catalog row nor a helicopter row).
        SupportAircraft spec{};
        if(!AircraftSpecOf(deployed->plan.catalogId,&spec))return false;
        Status(EDF_TR(L"支援飞机撤离中：飞离战场"));
        return spec.heli>=0 ? HeliStartLeaving(vehicle) : JetWithdrawNow(vehicle,"withdrawn by a map order");
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool SupportCatalogReachOf(int index,SupportCatalogReach& out) noexcept {
    out=SupportCatalogReach{};
    if(index<0 || index>=SupportCallCount())return false;
    const auto id=static_cast<std::uint32_t>(index);
    SupportVehicleKind kind{};SupportCrewMode mode{};bool platoon=false,plane=false;int strike=0;
    out.sub=SupportSubCatalog(index);   // the carrier, its laser (with CarrierLaser) and the gun drones it launches
    out.aircraft=AircraftSpecOf(id,&out.spec);
    if(TransportCatalog(id,platoon,plane)){out.chute=plane;out.rope=!plane;}
    if(AirdropCatalog(id,kind))out.airdrop=out.hulls=true;
    if(GroundCatalog(id,kind,mode))out.hulls=true;
    out.drill=InfantryCatalog(id);
    out.ultimate=StrikeCatalog(id,strike) && SupportStrikeUltimate(strike);   // the ultimate's rounds and circles (not the black hole's: stock rounds)
    return true;
}
int SupportCallCount() noexcept {
    return AirCount()+2+kSupportVehicleCount*2+kTransportEntries+kAirdropEntries+SupportStrikeCount()+1;
}
int SupportMenuCount() noexcept {return SupportCallCount()-1;}   // the rescue (last) is no map call
const wchar_t* SupportCallForbidden(int index) noexcept {
    if(index<0 || index>=SupportCallCount() || IsRescue(static_cast<std::uint32_t>(index)))return nullptr;
    const auto policy=SupportMissionPolicy();
    // Submarine plans surface from verified water, so only underground policy excludes this entry.
    const bool allowed=SupportSubCatalog(index) ? !policy.underground : support::Allowed(policy,CapabilityOf(static_cast<std::uint32_t>(index)));
    if(allowed)return nullptr;
    if(policy.underground)return EDF_TR(L"地下只能呼叫步兵支援（由钻地坦克运送）；钻地战车请用空袭兵的载具请求呼叫");
    if(policy.environment==support::Environment::unknown)return EDF_TR(L"无法读取本关的支援限制：只能呼叫步兵或民用轻卡");
    return EDF_TR(L"本关限制外部支援：只能呼叫步兵或民用轻卡");
}
int SupportRescueCatalog() noexcept {return static_cast<int>(RescueCatalog());}
const wchar_t* SupportCallKey(int index) noexcept {
    if(index<0)return nullptr;
    if(index<AirCount())return SupportAirCallKey(index);
    static const wchar_t* keys[]={L"SQUAD",L"PLATOON",L"TANK_CREWED",L"TANK_DELIVERY",L"TRANSPORT_CREWED",L"TRANSPORT_DELIVERY",
                                  L"TRUCK_CREWED",L"TRUCK_DELIVERY",L"SQUAD_HELI",L"PLATOON_HELI",L"SQUAD_AIRDROP",L"PLATOON_AIRDROP",
                                  L"TANK_AIRDROP",L"TRANSPORT_AIRDROP",L"TRUCK_AIRDROP"};
    static_assert(sizeof(keys)/sizeof(keys[0])==2+kSupportVehicleCount*2+kTransportEntries+kAirdropEntries,
                  "one key per infantry, ground, transport and airdrop entry");
    if(index==SupportRescueCatalog())return L"RESCUE";
    if(int strike=0;StrikeCatalog(static_cast<std::uint32_t>(index),strike))return SupportStrikeKey(strike);
    const int rest=index-AirCount();
    return rest<static_cast<int>(sizeof(keys)/sizeof(keys[0])) ? keys[rest] : nullptr;
}
const wchar_t* SupportCallName(int index) noexcept {
    if(index<AirCount())return SupportAirCallName(index);
    if(index==AirCount())return EDF_TR(L"步兵小队（4人）");
    if(index==AirCount()+1)return EDF_TR(L"步兵大队（12人）");
    // Returned static strings can safely be copied into draw-thread snapshots.
    static const wchar_t* labels[]={N_(L"坦克·有人"),N_(L"坦克·空车交付"),N_(L"装甲运兵车·有人"),N_(L"装甲运兵车·空车交付"),N_(L"民用轻卡·有人"),N_(L"民用轻卡·空车交付")};
    if(index==SupportRescueCatalog())return EDF_TR(L"Brute 410 海上救援型");
    if(int strike=0;index>=0 && StrikeCatalog(static_cast<std::uint32_t>(index),strike))return SupportStrikeName(strike);
    const int ground=index-GroundStart();
    if(ground>=0 && ground<6)return i18n::Tr(labels[ground]);
    static const wchar_t* transports[kTransportEntries]={N_(L"Brute 410 运输型·小队（4人）"),N_(L"Brute 410 运输型·大队（12人）"),
                                                         N_(L"C-130 运输机·小队（4人）"),N_(L"C-130 运输机·大队（12人）")};
    const int t=index-TransportStart();
    if(t>=0 && t<kTransportEntries)return i18n::Tr(transports[t]);
    // Grouped by aircraft name, with a chip for each type of vehicle it carries.
    static const wchar_t* airdrops[kAirdropEntries]={N_(L"Brute 410 吊运型·坦克"),N_(L"Brute 410 吊运型·装甲运兵车"),N_(L"Brute 410 吊运型·民用轻卡")};
    const int a=index-AirdropStart();return a>=0 && a<kAirdropEntries ? i18n::Tr(airdrops[a]) : EDF_TR(L"支援");
}
int SupportCallSeats(int index) noexcept {
    if(index<0 || index>=SupportCallCount())return 0;
    const auto id=static_cast<std::uint32_t>(index);
    if(InfantryCatalog(id))return kSupportLoadoutMost;
    if(bool platoon=false,plane=false;TransportCatalog(id,platoon,plane))return static_cast<int>(kTransportSeats);
    SupportVehicleKind kind{};SupportCrewMode mode{};
    if(!GroundCatalog(id,kind,mode) || mode!=SupportCrewMode::soldiers || kind==SupportVehicleKind::tank)return 0;
    return static_cast<int>(SupportVehicleInfo(kind)->seats)-1;   // every stock row but the driver's
}
bool SupportCallPreset(int index,SupportLoadout* out) noexcept {
    if(!out)return false;
    *out=SupportLoadout{};
    const int room=SupportCallSeats(index);
    if(room<=0)return false;
    // What the entry brings uncomposed (InfantryResource's configured weapons): a squad of four, or a platoon of twelve.
    const auto id=static_cast<std::uint32_t>(index);
    bool platoon=false,plane=false;
    if(InfantryCatalog(id))platoon=index!=AirCount();
    else TransportCatalog(id,platoon,plane);
    const auto& c=SupportCfg();
    // The out-of-game preset (SupportPreset_<key>, validated against these seats when the ini was read), when there is one.
    if(index<kSupportConfigUnits && c.preset[index].count>0 && c.preset[index].count<=room) {
        *out=PresetLoadout(c.preset[index]);
        return true;
    }
    const int own=platoon ? 12 : 4;
    out->count=own<room ? own : room;
    for(int i=0;i<out->count;++i)out->soldier[i]=i%4==0 ? c.leader : platoon ? c.platoon[(i/4)%3] : c.squad;
    return true;
}
namespace {
// What the entries that are no call of tools/calls.py cost on the map (pt at SupportPtScale 1; the user, 2026-10-26:
// 「所有插件支援改成m里面消耗pt召唤」), by SupportCallKey order from the infantry. A delivered vehicle as the stock request
// of its kind charges at 0 stars (Blacker E1 / Grape 10800); crewed a fifth more; the infantry and the truck as the
// cheap end of the calls (an interceptor guard's 1800); a transport's flight on top of its riders'.
constexpr std::uint32_t kGroundPt[]={3000,7500,          // SQUAD, PLATOON
                                     13000,10800,         // TANK_CREWED, TANK_DELIVERY
                                     9000,7200,           // TRANSPORT_CREWED, TRANSPORT_DELIVERY
                                     3000,2000,           // TRUCK_CREWED, TRUCK_DELIVERY
                                     4500,9000,4000,8000, // SQUAD_HELI, PLATOON_HELI, SQUAD_AIRDROP, PLATOON_AIRDROP
                                     10800,7200,2000};    // TANK_AIRDROP, TRANSPORT_AIRDROP, TRUCK_AIRDROP
static_assert(sizeof(kGroundPt)/sizeof(kGroundPt[0])==2+kSupportVehicleCount*2+kTransportEntries+kAirdropEntries,
              "a price per infantry, ground, transport and airdrop entry");
// The offline call's price while it is planned (given back when its plan is refused or not made).
std::int32_t offlineCharge=0;
// A request of entry `index` (the map's bar, or the autopilot's test call): local offline planning or the registered
// online host transaction; a strike started here (it is never planned). `price`: its pt, taken once it is accepted (0:
// a test's call). Not enough pt: refused before anything is asked.
bool Request(int index,const float* target,const SupportLoadout* load,std::int32_t price,wchar_t* note,
             std::size_t capacity,const float* strikeHeading=nullptr,const sortie::RunSpec& run=sortie::RunSpec()) noexcept {
    if(!note || !capacity)return false;
    // Its price, held before anything is asked (support_points.h SupportPointsHold): once the call is taken, paying for it
    // cannot fail; a call not taken puts it back as it was (on every way out of here).
    struct HeldPrice {
        bool on=false;
        bool Take(std::int32_t p) noexcept { on=p>0 && SupportPointsHold(p); return p<=0 || on; }
        void Keep() noexcept { if(on){on=false;SupportPointsKeepHeld();} }
        void Owe(std::uint32_t request) noexcept { if(on){on=false;SupportPointsOweHeld(request);} }
        ~HeldPrice() { if(on)SupportPointsDropHeld(); }
    } held;
    // A call made as it is (a second wave) brings the entry's out-of-game preset, as the bar's panel does.
    SupportLoadout preset;
    if((!load || load->count<=0) && index>=0 && index<kSupportConfigUnits && SupportCfg().preset[index].count>0 &&
       SupportCallPreset(index,&preset))load=&preset;
    const std::uint64_t loadout=load && load->count>0 ? PackSupportLoadout(*load) : 0;
    // This attempt's own line is shown (status), not the previous request's notice; the online request still open keeps
    // being followed (its later notices show again, RequestNotice) until a new online request replaces it below.
    localRequest.shown=false;note[0]=0;
    Configure();bool accepted=false;
    if(!Cfg().enabled || !target || index<0 || index>=SupportCallCount() || !sortie::RunValid(run) ||
       (run.half>0.0f && !SupportGroundRun(index)) || (sortie::HasHeading(run) && !SupportCatalogFlown(index)))Status(EDF_TR(L"支援请求不可用"));
    else if(load && load->count>0 && (!loadout || load->count>SupportCallSeats(index)))Status(hudtext::Tr(hudtext::Tx::supportLoadoutTooMany));
    else if(!SupportCfg().Enabled(index)) {
        // Known before any request leaves this machine: the host would refuse it with no detail.
        Refuse(static_cast<std::uint32_t>(index),"disabled by SupportDisabled in EDF6VehicleCrew.ini",
               EDF_TR(L"该支援单位已在配置中停用（EDF6VehicleCrew.ini SupportDisabled / 安装器菜单 7）"));
    }
    else if(const wchar_t* why=SupportCallForbidden(index)) {
        // The mission's rules, known here before anything is planned or sent (the host's Plan / Validate ask them too).
        Refuse(static_cast<std::uint32_t>(index),"the mission's support rules (support_policy.h Allowed)",why);
    }
    else if(price>0 && SupportPoints()<price) {
        _snwprintf_s(status,_countof(status),_TRUNCATE,hudtext::Tr(hudtext::Tx::supportPtShort),price,SupportPoints());
        Log("SUPPORT request catalog=%d: %d pt asked, %d held",index,price,SupportPoints());
    }
    else if(!held.Take(price)) {
        // A guest whose earlier pt changes the host has not confirmed yet (support_points_net.h kChangesMost): not asked.
        Status(EDF_TR(L"本机之前的支援 pt 变动尚未得到开房者确认，本次呼叫未发出"));
        Log("SUPPORT request catalog=%d: its %d pt not held (earlier changes unconfirmed by the host): not asked",index,price);
    }
    else if(int strike=0;StrikeCatalog(static_cast<std::uint32_t>(index),strike)) {
        // A strike: started here at once and told to the others by its own channel (airstrike.cpp SupportStrikeAt).
        accepted=SupportStrikeAt(strike,target,status,_countof(status),strikeHeading);
        if(accepted)held.Keep();
    }
    else if(InSession()) {
        // Cleared even when Submit refuses before allocating a request id: that attempt must not retain the previous
        // request's successful/failed notice.
        localRequest={};localRequest.acceptNotices=true;
        const auto catalog=static_cast<std::uint32_t>(index);
        const auto payload=JetRequest(catalog) ? JetRequestLoad(catalog) : loadout;
        StreamWorldHoldLocal(target,kStreamHoldRadius,kStreamHoldMs);
        accepted=SubmitSupportRequest(index,target,note,capacity,payload,run);
        // Paid once the host has it: its accepted notice came inside the submit (support_protocol.cpp Session::Submit), so
        // its id is known and its outcome settles the pt (RequestNotice); one refused at once costs nothing (the held
        // price put back).
        if(accepted && price>0) {
            using support_net::RequestStatus;
            if(localRequest.hasNotice && localRequest.state==RequestStatus::accepted && localRequest.id)held.Owe(localRequest.id);
            else if(!localRequest.hasNotice || localRequest.state==RequestStatus::active)held.Keep();
        }
        if(!accepted || !localRequest.hasNotice) {
            localRequest.shown=true;localRequest.acceptNotices=accepted;localRequest.hasNotice=false;
            _snwprintf_s(localRequest.text,_countof(localRequest.text),_TRUNCATE,L"%ls",
                note[0] ? note : accepted ? EDF_TR(L"本机支援请求已排队，等待开房者确认") : EDF_TR(L"本机支援请求未受理"));
        }
        _snwprintf_s(note,capacity,_TRUNCATE,L"%ls",localRequest.text);
        return accepted;
    }
    else if(offlinePending)Status(EDF_TR(L"上一项支援仍在核实入场路线"));
    else {
        StreamWorldHoldLocal(target,kStreamHoldRadius,kStreamHoldMs);
        Renew(planning);planning.active=true;planning.catalog=static_cast<unsigned>(index);std::memcpy(planning.target,target,12);
        planning.loadout=loadout;planning.run=run;
        offlinePending=true;offlinePlanned=false;offlineSince=GameMs() ? GameMs() : 1;accepted=true;Status(EDF_TR(L"正在安排支援入口及路线"));
        offlineCharge=held.on ? price : 0;held.Keep();
        Log("SUPPORT request catalog=%d accepted offline, load %llX, %d pt",index,static_cast<unsigned long long>(loadout),price);
    }
    if(SupportCfg().problems[0] && !configNoticeShown) {
        // An invalid setting is said once a mission (the default it fell back to is used; the log has it too).
        configNoticeShown=true;
        const std::size_t used=std::wcslen(status);
        _snwprintf_s(status+used,_countof(status)-used,_TRUNCATE,EDF_TR(L"（支援配置有误：%ls）"),SupportCfg().problems);
    }
    _snwprintf_s(note,capacity,_TRUNCATE,L"%ls",status);return accepted;
}
}  // namespace
bool SupportCallAt(int index,const float* target,wchar_t* note,std::size_t capacity) noexcept {
    return SupportCallComposedAt(index,target,nullptr,note,capacity);
}
bool SupportCallUnpaidAt(int index,const float* target,wchar_t* note,std::size_t capacity,const sortie::RunSpec& run) noexcept {
    if(!note || !capacity || index==SupportRescueCatalog())return false;
    return Request(index,target,nullptr,0,note,capacity,nullptr,run);
}
std::uint32_t SupportCallPt(int index) noexcept {
    if(index<0 || index>=SupportCallCount() || index==SupportRescueCatalog())return 0;
    if(index<AirCount())return SupportAirCallPt(index);
    if(int strike=0;StrikeCatalog(static_cast<std::uint32_t>(index),strike))return SupportStrikePt(strike);
    const int k=index-AirCount();
    return k>=0 && k<static_cast<int>(sizeof(kGroundPt)/sizeof(kGroundPt[0])) ? kGroundPt[k] : 0;
}
std::int32_t SupportCallPrice(int index) noexcept { return SupportPointsPrice(SupportCallPt(index)); }
int SupportCatalogStrike(int index) noexcept {
    int strike=-1;
    return index>=0 && StrikeCatalog(static_cast<std::uint32_t>(index),strike) ? strike : -1;
}
bool SupportCatalogAir(int index) noexcept { return index>=0 && index<AirCount() && !SupportSubCatalog(index); }
bool SupportCatalogFlown(int index) noexcept {
    SupportAircraft spec;
    return index>=0 && index<SupportCallCount() && AircraftSpecOf(static_cast<std::uint32_t>(index),&spec);
}
bool SupportPreviewEntry(int index,const float* target,float* from,const float* heading) noexcept {
    SupportAircraft spec;
    if(!from || !target || !SupportCatalogAir(index) || !PreviewAircraftSpec(index,&spec) || !player.at || !PlayAreaMeasured())return false;
    support::Route route{};
    if(PreviewAirRoute(spec,target,player.pos,&route,heading)!=support::Refusal::none)return false;
    std::memcpy(from,route.from,12);
    return true;
}
namespace {
bool BuildCarrierDronePlan(const ObjRef& parent,const float* from,const float* heading,const float* anchor,
                           SupportDroneKind kind,unsigned slot,bool ordered,SupportPlan* out) noexcept {
    if(!out || !from || !heading || !anchor || !CarrierSupportDroneReady(parent,kind,slot) ||
       !CarrierSupportSlotAvailable(parent,slot))return false;
    const auto key=SupportSourceKey(parent);
    if(!key)return false;
    SupportPlan plan{};
    bool catalog=false;
    for(int i=0;i<SupportCallCount();++i)if(SupportSubCatalog(i)){plan.catalogId=static_cast<unsigned>(i);catalog=true;break;}
    if(!catalog)return false;
    for(const auto& deployed:deployments)if(deployed.used)for(unsigned i=0;i<deployed.plan.count;++i)
        if(deployed.objects[i].obj==parent.obj && deployed.objects[i].ctrl==parent.ctrl)
            std::memcpy(plan.requester,deployed.plan.requester,sizeof(plan.requester));
    std::memcpy(plan.target,anchor,sizeof(plan.target));
    if(!PvpMakeInheritedSupportPlan(parent,&plan) || !AddUnit(plan,CarrierDroneResource(static_cast<unsigned>(kind),slot,ordered),0,from,heading))return false;
    plan.units[0].variant=key;
    if(!Validate(plan))return false;
    *out=plan;return true;
}
std::uint64_t CommitCarrierDronePlan(const ObjRef& parent,const float* from,const float* heading,const float* anchor,
                                    SupportDroneKind kind,unsigned slot,bool ordered) noexcept {
    SupportPlan plan{};
    if(!BuildCarrierDronePlan(parent,from,heading,anchor,kind,slot,ordered,&plan))return 0;
    const auto token=SubmitPreparedSupportPlan(plan);
    if(token && !ReserveCarrierSupportDrone(parent,slot,token)){ReportSupportFailure(token);return 0;}
    return token;
}
bool AuthenticatedCarrierDriver(std::uint32_t peer,const char* authenticatedPuid,const unsigned char parentId[32],ObjRef* parent) noexcept {
    if(!authenticatedPuid || !parentId || !parent || !InSession() || !OnlineHostOnly())return false;
    MarkIdentities source{};
    if(!ResolveMarkIdentities(nullptr,parentId,&source) || !source.target)return false;
    unsigned char full[32]{};
    if(!ReadNativeObjectId(static_cast<const unsigned char*>(source.target.obj),full) || std::memcmp(full,parentId,32) ||
       !SupportSourceKey(source.target))return false;
    ObjRef requester{},driver{};unsigned char requesterId[32]{};MarkIdentities identity{};
    if(!SupportAuthenticatedRequester(peer,&requester) || !PvpNativeSupportDriver(source.target,&driver) ||
       requester.obj!=driver.obj || requester.ctrl!=driver.ctrl ||
       !PlayerRequesterOf(requester,requesterId) ||
       !ResolveMarkIdentities(requesterId,nullptr,&identity) || identity.player.obj!=requester.obj ||
       identity.player.ctrl!=requester.ctrl || !SupportCommandRequesterMatches(identity.puid,authenticatedPuid))return false;
    *parent=source.target;return true;
}
}
std::uint64_t SubmitCarrierSupportDrone(const ObjRef& parent,const float* from,const float* heading,const float* anchor,
                                      SupportDroneKind kind,unsigned slot) noexcept {
    if(!InSession() || !IsOnlineAuthority(parent.obj) || !CarrierSupportDroneReady(parent,kind,slot))return 0;
    if(!OnlineHostOnly()) {
        unsigned char id[32]{};
        return ReadNativeObjectId(static_cast<const unsigned char*>(parent.obj),id) &&
            SubmitCarrierDroneNetworkRequest(id,static_cast<unsigned>(kind),slot,anchor) ? kCarrierDroneRequestQueued : 0;
    }
    ObjRef driver{};const bool ordered=PvpNativeSupportDriver(parent,&driver);
    return CommitCarrierDronePlan(parent,from,heading,anchor,kind,slot,ordered);
}
bool SubmitCarrierSupportRecall(const ObjRef& parent) noexcept {
    if(!InSession() || !IsOnlineAuthority(parent.obj))return false;
    if(OnlineHostOnly())return ApplyCarrierSupportRecall(parent)>=0;
    unsigned char id[32]{};const float zero[3]{};
    return ReadNativeObjectId(static_cast<const unsigned char*>(parent.obj),id) &&
        SubmitCarrierDroneNetworkRequest(id,carrier_drone_net::kRecall,0,zero);
}
bool HandleCarrierDroneNetworkRequest(std::uint32_t peer,const char* authenticatedPuid,const unsigned char parentId[32],
                                     unsigned kind,unsigned slot,const float anchor[3]) noexcept {
    ObjRef parent{};
    if(!AuthenticatedCarrierDriver(peer,authenticatedPuid,parentId,&parent))return false;
    if(kind==carrier_drone_net::kRecall)return slot==0 && anchor && anchor[0]==0 && anchor[1]==0 && anchor[2]==0 &&
        ApplyCarrierSupportRecall(parent)>=0;
    if(kind>2 || slot>=6 || !anchor)return false;
    __try {
        const auto* object=static_cast<const unsigned char*>(parent.obj);
        if(!Readable(object,kMatrix+64))return false;
        const auto* matrix=reinterpret_cast<const float*>(object+kMatrix);
        const float from[3]={matrix[12],matrix[13]-25.0f,matrix[14]};
        float heading[3]={matrix[8],0.0f,matrix[10]};
        const float length=std::hypot(heading[0],heading[2]);
        if(!std::isfinite(length) || length<0.001f)return false;
        heading[0]/=length;heading[2]/=length;
        return CommitCarrierDronePlan(parent,from,heading,anchor,static_cast<SupportDroneKind>(kind),slot,true)!=0;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool SubmitSubmarineDrone(const ObjRef& parent,const float* from,const float* heading,const float* anchor,
                          const unsigned char requester[32]) noexcept {
    if(!InSession() || !OnlineHostOnly() || !from || !heading || !anchor || !requester || !SupportDroneReady())return false;
    const auto key=SubmarineSupportKey(parent);
    if(!key)return false;
    SupportPlan plan{};
    for(int i=0;i<SupportCallCount();++i)if(SupportSubCatalog(i)){plan.catalogId=static_cast<unsigned>(i);break;}
    std::memcpy(plan.target,anchor,sizeof(plan.target));std::memcpy(plan.requester,requester,sizeof(plan.requester));
    if(!PvpRefreshSupportOwner(&plan) || !AddUnit(plan,kSupportSubDroneResource,0,from,heading))return false;
    plan.units[0].variant=key;
    return Validate(plan) && SubmitPreparedSupportPlan(plan)!=0;
}
bool DeployPreparedSquad(SupportPlan& plan) noexcept {
    if(!OnlineHostOnly())return false;
    if(!PvpRefreshSupportOwner(&plan)){Log("SUPPORT prepared squad catalog=%u: no owner team for it",plan.catalogId);return false;}
    if(!Validate(plan)){Log("SUPPORT prepared squad catalog=%u (%u units) refused by validation",plan.catalogId,plan.count);return false;}
    if(LocalAuthority())return SpawnDeployment(nextOffline++,plan,false,false);
    if(!SubmitPreparedSupportPlan(plan)){Log("SUPPORT prepared squad catalog=%u: the room's transaction refused it",plan.catalogId);return false;}
    return true;
}
bool SupportCallComposedAt(int index,const float* target,const SupportLoadout* load,wchar_t* note,std::size_t capacity,
                           const float* strikeHeading,const sortie::RunSpec& run) noexcept {
    if(note && capacity && index==SupportRescueCatalog()) {
        // Only the rescue's own trigger asks for it (a swimmer to pick up and a carrier to ferry them to).
        Status(EDF_TR(L"海上救援只在玩家落海时自动呼叫"));_snwprintf_s(note,capacity,_TRUNCATE,L"%ls",status);return false;
    }
    // A flown call may bring a sortie's second wave (airstrike.cpp), queued once this one is out.
    return Request(index,target,load,SupportCallPrice(index),note,capacity,strikeHeading,run);
}
namespace {
// Offline rescue is planned and made at once (an air plan never waits), with no queue,
// no cooldown and no map request in planning touched (2026-10-10, the user: 「不用受限制吧」).
bool RescueHere(const float* target) noexcept {
    SupportPlan plan;
    const auto planned=Plan(RescueCatalog(),target,0,&plan);
    // Pending: only the play area not measured yet (the first seconds of a mission); nothing waits here, heli.cpp asks
    // again. Refused: Refuse wrote why (rescueNote).
    if(planned==support_net::PlanResult::pending)RescueNote(hudtext::Tr(hudtext::Tx::rescueAreaPending));
    if(planned!=support_net::PlanResult::ready)return false;
    // Its crew carries the swimmer's weapons, one tier below (the maintainer, 2026-11-10: 海上救援机组 "改成拿玩家武器";
    // docs/plans/feature-npc-weapon-tier.md 2.4). Their kind is this player's own, queued with the mission's preload
    // (PreloadNpcArms): ready at once. Not loaded yet: heli.cpp asks again after its retry wait, the load going on.
    GiveLocalArms(&plan);
    if(const auto loaded=NpcArmsLoaded(plan);loaded!=support_net::PlanResult::ready) {
        RescueNote(loaded==support_net::PlanResult::pending ? EDF_TR(L"救援机组的武器正在载入，稍后自动重试") : EDF_TR(L"救援机组的武器无法载入"));
        return false;
    }
    if(!SpawnDeployment(nextOffline++,plan,false,false)){RescueNote(EDF_TR(L"救援直升机、真实机组或席位分配失败"));return false;}
    return true;
}
// The rescue's request: the same switches and the same planner and transaction as a map call, never the map's queue,
// cooldown, status or request notice. A guest's goes to the host as any request (its id kept: RequestNotice).
bool RescueRequest(const float* target,wchar_t* note,std::size_t capacity) noexcept {
    Configure();rescueNote[0]=0;
    const auto index=RescueCatalog();
    bool accepted=false;
    if(!Cfg().enabled || !target)RescueNote(EDF_TR(L"支援请求不可用"));
    else if(!SupportCfg().Enabled(static_cast<int>(index)))
        Refuse(index,"disabled by SupportDisabled in EDF6VehicleCrew.ini",EDF_TR(L"海上救援已在配置中停用（EDF6VehicleCrew.ini SupportDisabled / 安装器菜单 7）"));
    else if(InSession() && !LocalAuthority()) {
        rescueSubmitting=true;
        accepted=SubmitSupportRequest(static_cast<int>(index),target,rescueNote,_countof(rescueNote));
        rescueSubmitting=false;
        if(!accepted)rescueEnded=true;
    }
    else accepted=RescueHere(target);
    _snwprintf_s(note,capacity,_TRUNCATE,L"%ls",rescueNote);
    return accepted;
}
}  // namespace
bool SupportRescueAt(const float* target,wchar_t* note,std::size_t capacity) noexcept {
    if(!note || !capacity)return false;
    const bool accepted=RescueRequest(target,note,capacity);
    Log("SUPPORT rescue request at (%.0f,%.1f,%.0f): %s",target ? target[0] : 0.0f,target ? target[1] : 0.0f,target ? target[2] : 0.0f,
        accepted ? "accepted" : "not accepted");
    return accepted;
}
bool PlannedAircraftSpec(std::uint32_t catalog,std::uint64_t variant,SupportAircraft* out) noexcept {
    return out && AircraftSpecOf(catalog,out) && ResolvePass(catalog,variant,*out);
}
bool PreviewAircraftSpec(int catalog,SupportAircraft* out) noexcept {
    return out && SupportAircraftSpec(catalog,out) && ResolvePass(catalog,PreviewVariant(catalog),*out);
}
bool SupportGroundRun(int catalog) noexcept {
    SupportAircraft spec;
    return PreviewAircraftSpec(catalog,&spec) && IsRun(spec);
}
int SupportHullCatalog(int index) noexcept { return HullOf(index); }
float SupportRunLeast(int index) noexcept {
    if(index<0 || index>=AirCount())return 0.0f;
    const auto catalog=static_cast<std::uint32_t>(index);
    return RunLeastOf(catalog,PreviewVariant(catalog));
}
float SupportRunHalfWidth(int index) noexcept {
    SupportAircraft spec;
    const auto catalog=static_cast<std::uint32_t>(index);
    if(index<0 || index>=AirCount() || !SupportGroundRun(index) || !AircraftSpecOf(catalog,&spec))return 0.0f;
    return spread::RunHalfWidth(AircraftCount(catalog,spec,1+AirCrew(catalog,spec)));
}
SupportIcon SupportCallIcon(int index) noexcept {
    SupportAircraft spec;
    if(index==SupportRescueCatalog())return SupportIcon::heli;
    if(index<AirCount()) {
        if(!SupportAircraftSpec(index,&spec))return SupportIcon::sub;
        if(spec.heli>=0)return SupportIcon::heli;
        const auto role=static_cast<JetRole>(spec.jet);
        if(role==JetRole::gunship)return SupportIcon::gunship;
        return role==JetRole::carrier || role==JetRole::blastCarrier || role==JetRole::dollCarrier || role==JetRole::arsenalCarrier ?
            SupportIcon::carrier : SupportIcon::jet;
    }
    if(InfantryCatalog(static_cast<std::uint32_t>(index)))return index==AirCount() ? SupportIcon::squad : SupportIcon::platoon;
    if(bool platoon=false,plane=false;TransportCatalog(static_cast<std::uint32_t>(index),platoon,plane))return plane ? SupportIcon::jet : SupportIcon::heli;
    if(SupportVehicleKind dropped{};AirdropCatalog(static_cast<std::uint32_t>(index),dropped))return SupportIcon::heli;   // the carrier
    if(int strike=0;index>=0 && StrikeCatalog(static_cast<std::uint32_t>(index),strike))
        return SupportStrikeBarrage(strike)>=0 ? SupportIcon::barrage : SupportIcon::satellite;
    SupportVehicleKind kind{};SupportCrewMode mode{};
    if(!GroundCatalog(static_cast<std::uint32_t>(index),kind,mode))return SupportIcon::squad;
    return kind==SupportVehicleKind::tank ? SupportIcon::tank : kind==SupportVehicleKind::transport ? SupportIcon::apc : SupportIcon::truck;
}
SupportTab SupportCallTab(int index) noexcept {
    if(index>=0 && index<AirCount())return SupportTab::sortie;   // every flown call (support_call.h SupportTab)
    if(int strike=0;index>=0 && StrikeCatalog(static_cast<std::uint32_t>(index),strike))return SupportTab::strike;
    return SupportTab::ground;
}
SupportVariant SupportCallVariant(int index) noexcept {
    SupportAircraft spec;
    if(index<AirCount())
        return !SupportAircraftSpec(index,&spec) ? SupportVariant::none : spec.sortie ? SupportVariant::sortie :
               spec.follow ? SupportVariant::follow : SupportVariant::guard;
    if(bool platoon=false,plane=false;TransportCatalog(static_cast<std::uint32_t>(index),platoon,plane))
        return platoon ? SupportVariant::platoon : SupportVariant::squad;
    if(SupportVehicleKind dropped{};AirdropCatalog(static_cast<std::uint32_t>(index),dropped))
        return dropped==SupportVehicleKind::tank ? SupportVariant::tank : dropped==SupportVehicleKind::transport ? SupportVariant::apc :
               SupportVariant::truck;
    SupportVehicleKind kind{};SupportCrewMode mode{};
    if(!GroundCatalog(static_cast<std::uint32_t>(index),kind,mode))return SupportVariant::none;
    return mode==SupportCrewMode::unmanned ? SupportVariant::empty : SupportVariant::crewed;
}
SupportReadiness SupportCallReadiness() noexcept {
    // Online requests use Session admission and readiness; only offline calls use the local pending plan.
    if(!Cfg().enabled)return {SupportReady::off,0};
    if(InSession() && !LocalAuthority())return {SupportReady::ready,0};
    if(offlinePending)return {SupportReady::planning,0};
    return {SupportReady::ready,0};
}
void SupportCallStatus(wchar_t* out,std::size_t capacity) noexcept {
    if(!out || !capacity)return;
    _snwprintf_s(out,capacity,_TRUNCATE,L"%ls",localRequest.shown ? localRequest.text : status);
    // A preset's colours or pylons that came stock (DecideVariant): said beside it too, until the next request or mission.
    if(variantNote[0]) {
        const std::size_t used=std::wcslen(out);
        _snwprintf_s(out+used,capacity-used,_TRUNCATE,EDF_TR(L"（%ls）"),variantNote);
    }
}
// AirdropTest (tests only, tests/autopilot): once a mission, kAirdropTestMs after the play area is measured, the airdrop
// entry asked as the map's support bar asks it, kAirdropTestAhead m from the player towards the play area's middle (a
// point by the map's edge is hovered short of: airdrop_logic.h ReleaseNow).
constexpr ULONGLONG kAirdropTestMs=8000;
constexpr float kAirdropTestAhead=40.0f;
ULONGLONG airdropTestSince=0;bool airdropTestAsked=false;
void AirdropTestCall() noexcept {
    if(!Cfg().airdropTest || airdropTestAsked || !PlayAreaMeasured() || !player.at)return;
    const ULONGLONG now=GameMs();
    if(!airdropTestSince){airdropTestSince=now;return;}
    if(now-airdropTestSince<kAirdropTestMs)return;
    airdropTestAsked=true;
    const auto area=MapPlayArea();
    float dx=(area.lo[0]+area.hi[0])*0.5f-player.pos[0],dz=(area.lo[1]+area.hi[1])*0.5f-player.pos[2];
    const float len=std::sqrt(dx*dx+dz*dz);
    if(len>1.0f){dx/=len;dz/=len;}else{dx=1.0f;dz=0.0f;}
    const float target[3]={player.pos[0]+kAirdropTestAhead*dx,player.pos[1],player.pos[2]+kAirdropTestAhead*dz};
    const int index=AirdropStart()+Cfg().airdropTest-1;
    wchar_t note[128]{};
    const bool asked=SupportCallUnpaidAt(index,target,note,_countof(note));   // a test's call: no pt
    // The key, not the name: the log is narrow and %ls of Chinese text fails its whole line (the note is the HUD's).
    Log("SUPPORT AirdropTest: %ls asked at (%.0f,%.0f,%.0f), %.0f m from the player: %s",SupportCallKey(index),target[0],
        target[1],target[2],kAirdropTestAhead,asked ? "accepted" : "refused");
}

// ArrivalTest (tests only, tests/autopilot; ini ArrivalTest): once a mission, kAirdropTestMs after the play area is
// measured, at a fixed point kArrivalTestAhead m from the player towards the play area's middle, one arrival to watch:
//  1: a tank called (soldiers aboard) as the map's bar calls it: paradropped there under open sky (support_arrival.h);
//  2: a drill transport made there bare (offline only: no transaction), bored up out of the ground, kArrivalTestHoldMs
//     later bored back down and deleted (no crew: the boring alone);
//  3: the Eros helicopter called (HELI_F) to the point, sent away (HeliStartLeaving) kArrivalTestHoldMs after it came.
constexpr float kArrivalTestAhead=60.0f;
constexpr ULONGLONG kArrivalTestHoldMs=60000;
struct ArrivalTestState { ULONGLONG since=0,madeAt=0;bool asked=false,sent=false;ObjRef hull{};std::uint64_t id=0; };
ArrivalTestState arrivalTest{};
int CallIndexOf(const wchar_t* key) noexcept {
    for(int i=0;i<SupportCallCount();++i)if(const wchar_t* k=SupportCallKey(i);k && !std::wcscmp(k,key))return i;
    return -1;
}
void ArrivalTestCall() noexcept {
    auto& t=arrivalTest;
    if(!Cfg().arrivalTest || !PlayAreaMeasured() || !player.at)return;
    const ULONGLONG now=GameMs();
    if(!t.asked) {
        if(!t.since){t.since=now;return;}
        if(now-t.since<kAirdropTestMs)return;
        t.asked=true;
        const auto area=MapPlayArea();
        float dx=(area.lo[0]+area.hi[0])*0.5f-player.pos[0],dz=(area.lo[1]+area.hi[1])*0.5f-player.pos[2];
        const float len=std::sqrt(dx*dx+dz*dz);
        if(len>1.0f){dx/=len;dz/=len;}else{dx=1.0f;dz=0.0f;}
        float at[3]={player.pos[0]+kArrivalTestAhead*dx,player.pos[1],player.pos[2]+kArrivalTestAhead*dz};
        groundsnap::Find(at[0],at[2],player.pos[1],groundsnap::kStandHeight,1.0f,&MapGroundNear,&SeaAt,&MapRay,&at[1]);
        wchar_t note[128]{};
        if(Cfg().arrivalTest==2) {
            if(InSession()){Log("SUPPORT ArrivalTest 2: offline only (a bare hull, no transaction)");return;}
            const float heading[3]={dx,0.0f,dz};
            unsigned char* v=SpawnSupportDrillTransport(at,heading,nullptr);
            if(!v){Log("SUPPORT ArrivalTest 2: the drill transport not made (not preloaded?)");return;}
            t.hull=ObjRef::Of(v);t.madeAt=now;
            ArrivalEmergeBegin(v);
            Log("SUPPORT ArrivalTest 2: a drill transport boring out at (%.0f,%.0f,%.0f)",at[0],at[1],at[2]);
            return;
        }
        const int index=Cfg().arrivalTest==1 ? GroundStart()+static_cast<int>(SupportVehicleKind::tank)*2 : CallIndexOf(L"HELI_F");
        const bool asked=index>=0 && SupportCallUnpaidAt(index,at,note,_countof(note));   // a test's call: no pt
        Log("SUPPORT ArrivalTest %d: %ls asked at (%.0f,%.0f,%.0f): %s",Cfg().arrivalTest,index>=0 ? SupportCallKey(index) : L"?",
            at[0],at[1],at[2],asked ? "accepted" : "refused");
        return;
    }
    if(t.sent)return;
    if(Cfg().arrivalTest==2) {
        unsigned char* v=objref::Exists(t.hull) ? static_cast<unsigned char*>(const_cast<void*>(t.hull.obj)) : nullptr;
        if(!v){t.sent=true;return;}
        if(!ArrivalSinking(v)) {
            if(now-t.madeAt<kArrivalTestHoldMs)return;
            if(ArrivalSinkBegin(v)){Log("SUPPORT ArrivalTest 2: boring back down");return;}
            t.sent=true;
            Log("SUPPORT ArrivalTest 2: its sink refused: %s",DeleteSupportVehicle(v) ? "deleted" : "not deleted (occupied)");
            return;
        }
        if(!ArrivalSunk(v))return;
        const bool gone=DeleteSupportVehicle(v);
        t.sent=true;
        Log("SUPPORT ArrivalTest 2: sunk, %s",gone ? "deleted" : "not deleted (occupied)");
        return;
    }
    if(Cfg().arrivalTest!=3)return;
    // The helicopter: its deployment's hull once it set off; sent away kArrivalTestHoldMs after.
    for(const auto& deployed:deployments) {
        if(!deployed.used || !deployed.started || deployed.plan.catalogId!=static_cast<std::uint32_t>(CallIndexOf(L"HELI_F")))continue;
        if(!t.madeAt){t.madeAt=now;t.hull=deployed.objects[0];}
        break;
    }
    if(t.madeAt && now-t.madeAt>=kArrivalTestHoldMs) {
        t.sent=true;
        const bool leaving=objref::Exists(t.hull) && HeliStartLeaving(t.hull.obj);
        Log("SUPPORT ArrivalTest 3: the helicopter sent away: %s",leaving ? "leaving" : "not found / not leaving");
    }
}

void SupportActorFrame(const void* actor) noexcept {
    if(!actor)return;
    SeeFrame(actor);
    static ULONGLONG actorFrame=~0ull;
    const ULONGLONG f=GameFrame();
    if(actorFrame==f)return;
    actorFrame=f;
    PlayAreaTick();
    SupportDispatchTick();
}
const void* campaign::AirActivated(std::uint64_t tx) noexcept {
    for(auto& d:deployments)if(d.used && d.id==tx && !d.remote && d.plan.count &&
        (!d.networked || SupportTransactionActive(tx)) && objref::Alive(d.objects[0]))return d.objects[0].obj;
    return nullptr;
}
campaign::Launch campaign::Flight(const char* key,const float* at) noexcept {
    if(offlinePending)return {nullptr,0,true};
    const wchar_t* call=!std::strcmp(key,"FIGHTER")?L"FIGHTER":!std::strcmp(key,"MULTIROLE")?L"MULTIROLE":L"HELI";
    for(int i=0;i<AirCount();++i){
        const auto* name=SupportCallKey(i);
        if(!name || std::wcscmp(name,call))continue;
        SupportPlan p{};
        auto result=Plan(unsigned(i),at,0,&p);
        if(result!=support_net::PlanResult::ready)return {nullptr,0,result==support_net::PlanResult::pending};
        SupportAircraft spec{};
        if(!AircraftSpecOf(unsigned(i),&spec))return {};
        const unsigned group=1+AirCrew(unsigned(i),spec);
        if(p.count<group)return {};
        p.count=group;
        GiveLocalArms(&p);
        result=NpcArmsLoaded(p);
        if(result!=support_net::PlanResult::ready)return {nullptr,0,result==support_net::PlanResult::pending};
        if(InSession()){
            const auto tx=SubmitCampaignPlan(p);
            return {nullptr,tx,!tx};
        }
        const auto id=nextOffline++;
        if(!SpawnDeployment(id,p,false,false))return {};
        return {AirActivated(id)};
    }
    return {};
}
void SupportDispatchTick() noexcept {
    if(dispatchFrame==GameFrame())return;
    dispatchFrame=GameFrame();
    Configure();SupportNetTick();
    ArrivalTick();            // the arrivals as they are seen: the paradrops' fall and canopies, the drill transport's boring
    ZwVehicleTick();          // the Vehicler's vehicles: made hulls activated with their transactions
    MissionCrewQuietTick();   // the mission AI vehicles' crews: quiet while aboard (every machine, its own copies)
    AirdropTestCall();
    ArrivalTestCall();
    if(offlinePending && !LocalAuthority()) {
        offlinePending=false;offlinePlanned=false;planning.active=false;Status(EDF_TR(L"已取消离线请求，请通过开房者重新调度"));
        SupportPointsRefund(offlineCharge);offlineCharge=0;
    }
    if(offlinePending && support_offline::Expired(offlineSince,GameMs())) {
        // Never planned / its soldiers' weapons never loaded in the time an online planning gets (support_offline_logic.h):
        // called off and its pt back, so the bar is free again (before: pending for the rest of the mission, every later
        // call answered 「上一项支援仍在核实入场路线」).
        Log("SUPPORT offline request catalog=%u: %s after %llu s: called off, %d pt back",planning.catalog,
            offlinePlanned ? "its soldiers' weapons not loaded" : "not planned",static_cast<unsigned long long>(support_offline::kPlanLimitMs/1000),offlineCharge);
        offlinePending=false;offlinePlanned=false;planning.active=false;
        SupportPointsRefund(offlineCharge);offlineCharge=0;
        Status(EDF_TR(L"支援安排超时，已取消并退还支援点数"));
    }
    if(offlinePending) {
        SupportPlan& plan=offlinePlan;
        auto result=support_net::PlanResult::ready;
        if(!offlinePlanned) {
            plan=SupportPlan{};plan.run=planning.run;
            result=Plan(planning.catalog,planning.target,planning.loadout,&plan);
            if(result==support_net::PlanResult::ready) {
                // This player's soldier weapons, as a request carries them online (support_net.cpp SubmitSupportRequest,
                // support_protocol.cpp): each soldier the one of its kind.
                GiveLocalArms(&plan);
                offlinePlanned=true;
            }
        }
        if(offlinePlanned) {
            result=NpcArmsLoaded(plan);
            if(result==support_net::PlanResult::ready)result=AirSupportGround(plan);
        }
        if(result!=support_net::PlanResult::pending) {
            offlinePending=false;offlinePlanned=false;
            bool made=false;
            if(result==support_net::PlanResult::ready) {
                made=SpawnDeployment(nextOffline++,plan,false,false);
                if(!made)Status(EDF_TR(L"支援资源、真实机组或席位分配失败"));
            }
            if(!made)SupportPointsRefund(offlineCharge);   // its plan refused or not made: its pt back
            offlineCharge=0;
        }
    }
    for(auto& deployed:deployments) {
        if(!deployed.used)continue;
        bool anyLive=false;
        for(unsigned i=0;i<deployed.plan.count;++i)anyLive=anyLive || Alive(deployed.objects[i]);
        if(!anyLive) {
            const bool carrierChild=deployed.plan.count==1 &&
                (deployed.plan.units[0].resourceId==kSupportSubDroneResource || IsCarrierDroneResource(deployed.plan.units[0].resourceId));
            if(carrierChild) {
                // The dead native identity still owns a Session token, slot and prepared weak ledger.
                // Only the authority retires it globally; peers retain metadata until that Destroy arrives.
                if(!deployed.networked || !deployed.remote) {
                    const auto id=deployed.id;if(deployed.networked)ReportSupportFailure(id);else Destroy(id);
                }
            } else {Log("SUPPORT deployment %llu: none of its units left",static_cast<unsigned long long>(deployed.id));Renew(deployed);}
            continue;
        }
        if(SupportSubCatalog(static_cast<int>(deployed.plan.catalogId))) {
            if(!deployed.assigned && (!deployed.networked || SupportTransactionActive(deployed.id)) && !Assign(deployed)) {
                const auto id=deployed.id;if(deployed.networked)ReportSupportFailure(id);else Destroy(id);
            }
            if(deployed.used && deployed.assigned && !deployed.remote && deployed.plan.count==1 &&
               SupportDroneLeft(deployed.objects[0])) {
                const auto id=deployed.id;if(deployed.networked)ReportSupportFailure(id);else Destroy(id);
            }
            continue; // the ship and drones own movement; never apply ground/aircraft route or reap policy
        }
        if(!deployed.remote)Trace(deployed);
        if(!deployed.remote)Retire(deployed);
        if(!deployed.assigned) {
            if(deployed.networked && !SupportTransactionActive(deployed.id))continue;
            if(!Assign(deployed)) {
                Log("SUPPORT deployment %llu: its crew could not be released / boarded (Assign): rolled back",static_cast<unsigned long long>(deployed.id));
                const auto id=deployed.id;if(deployed.networked)ReportSupportFailure(id);else Destroy(id);continue;
            }
        }
        if(deployed.withdrawing && !deployed.remote){WithdrawGround(deployed);continue;}
        if(deployed.remote || deployed.delivered)continue;
        bool alive=true,boarded=true;
        for(unsigned i=0;i<deployed.plan.count;++i) {
            alive=alive && Alive(deployed.objects[i]);
            const auto parent=deployed.plan.units[i].role;if(!parent || !alive)continue;
            auto* vehicle=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[parent-1].obj));
            bool seated=false;
            for(unsigned seat=0;seat<SeatCount(vehicle);++seat)
                seated=seated || At<const void*>(SeatAt(vehicle,seat),kSeatRider)==deployed.objects[i].obj;
            boarded=boarded && seated;
        }
        SupportVehicleKind kind{};SupportCrewMode mode{};
        const bool drill=DrillPlan(deployed.plan);
        const bool ground=GroundCatalog(deployed.plan.catalogId,kind,mode) || drill,
                   infantry=InfantryCatalog(deployed.plan.catalogId) && !drill;
        // A vehicle that carries soldiers to the point (a crewed APC / truck, the drill transport): a passenger lost on the
        // way does not end the delivery while its hull and driver live (the survivors still get off at the point; before,
        // they rode on in it for the rest of the mission, and it never went back).
        const bool carrier=drill || (ground && mode==SupportCrewMode::soldiers && kind!=SupportVehicleKind::tank);
        if(!alive && deployed.started && infantry) {
            // An individual loss is not an arrival. Keep updating all
            // surviving squads, including their blocked-waypoint watchdog.
            if(!deployed.lost) {
                deployed.lost=true;
                Log("SUPPORT deployment %llu: walking casualties, continue surviving routes",static_cast<unsigned long long>(deployed.id));
                Status(EDF_TR(L"支援途中遭受损失，存活单位继续执行任务"));
            }
        } else if(!alive && deployed.started && carrier && Alive(deployed.objects[0]) && deployed.plan.count>1 && Alive(deployed.objects[1])) {
            if(!deployed.lost) {
                Log("SUPPORT deployment %llu: a passenger lost on the way: the vehicle carries the rest on",static_cast<unsigned long long>(deployed.id));
                deployed.lost=true;Status(EDF_TR(L"支援途中遭受损失，存活单位继续执行任务"));
            }
        } else if(!alive && deployed.started) {
            // Once in the field, losses are gameplay. Never despawn the surviving deployed units.
            if(ground) {
                Log("SUPPORT deployment %llu: a unit lost on the way: the survivors carry on (delivered)",static_cast<unsigned long long>(deployed.id));
                deployed.delivered=true;Status(EDF_TR(L"支援途中遭受损失，存活单位继续执行任务"));continue;
            }
            // The surviving aircraft are still under the guard that brought them in: each is let go on its own arrival
            // (AirArrival), else a follow call's survivors would guard the call point for the rest of the mission.
            if(!deployed.lost) {
                Log("SUPPORT deployment %llu: a unit lost on the way: the surviving aircraft fly on in",static_cast<unsigned long long>(deployed.id));
                deployed.lost=true;Status(EDF_TR(L"支援途中遭受损失，存活单位继续执行任务"));
            }
        } else if(!alive || (!deployed.started && GameMs()-deployed.born>kBoardLimit)) {
            Log("SUPPORT deployment %llu: rolled back before it set off (%s; boarded %d)",static_cast<unsigned long long>(deployed.id),
                alive ? "boarding took past kBoardLimit" : "a unit lost before it set off",boarded);
            const auto id=deployed.id;if(deployed.networked)ReportSupportFailure(id);else Destroy(id);continue;
        }
        // A paradropped hull sets off once down, the drill transport once out of the ground (support_arrival.h).
        if(!deployed.started && boarded && !ArrivalSettled(deployed.objects[0].obj))continue;
        // A crewed tank belongs to the player from the first accepted
        // drive order. End the entry route *before* its next waypoint
        // can replace that order. Leave passenger and empty deliveries
        // alone: their dismount and return are still owed.
        if(ground && !drill && kind==SupportVehicleKind::tank && mode==SupportCrewMode::soldiers &&
           (deployed.started || boarded) && NpcVehicleHasMapPost(deployed.objects[0].obj)) {
            deployed.started=deployed.delivered=true;
            Log("SUPPORT deployment %llu: crewed tank handed over to its map route",static_cast<unsigned long long>(deployed.id));
            continue;
        }
        if(!deployed.started && boarded) {
            bool started=true;
            for(unsigned i=0;i<deployed.plan.count;++i) {
                const auto resource=deployed.plan.units[i].resourceId;
                auto* object=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[i].obj));
                if(resource>=kAircraft && resource<kVehicle) {
                    SupportAircraft spec;   // an older host's runway hull
                    started=PlannedAircraftSpec(deployed.plan.catalogId,deployed.plan.units[i].variant,&spec) && ActivateSupportAircraft(object,spec,deployed.plan.target,false,deployed.plan.run,
                                                                                    AircraftPlace(deployed.plan,i)) && started;
                } else if(resource>=kVehicle)started=NpcPrepareVehicleRoutePost(object,
                    reinterpret_cast<const float*>(object+kPosition),kVehicleDriverHold) && started;
                // A walking squad's leader its quiet route from where it stands; one aboard a hull (role 1: a crewed APC's
                // composed load, the drill transport's) rides: a route held at the entry would pull its squad back there.
                else if(IsSupportLeaderResource(resource) && !deployed.plan.units[i].role)started=NpcPrepareSquadRoute(object,
                    reinterpret_cast<const float*>(object+kPosition),kInfantryRouteStop) && started;
            }
            if(started){deployed.started=true;Status(EDF_TR(L"支援已出发，正在沿路线入场"));}
        }
        if(!deployed.started)continue;
        // Ground hull follows verified route waypoints, not a line through walls. Arrival releases real
        // drivers only for empty delivery; the same objects remain in the mission and can return on foot.
        if(ground) {
            auto* vehicle=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[0].obj));
            const float* position=reinterpret_cast<const float*>(vehicle+kPosition);float waypoint[3];
            const auto profile=VehicleRouteProfile(drill ? kSupportDrillTransport : *SupportVehicleInfo(kind));
            const ULONGLONG now=GameMs();
            float speed=1e9f;
            if(deployed.vehicleSampleAt && now>=deployed.vehicleSampleAt) {
                const float dt=now>deployed.vehicleSampleAt ? std::fmin(static_cast<float>(now-deployed.vehicleSampleAt)*0.001f,1.0f/60.0f) : 1.0f/60.0f;
                const float dx=position[0]-deployed.vehicleSample[0],dy=position[1]-deployed.vehicleSample[1],dz=position[2]-deployed.vehicleSample[2];
                speed=std::sqrt(dx*dx+dy*dy+dz*dz)/dt;
            }
            std::memcpy(deployed.vehicleSample,position,12);deployed.vehicleSampleAt=now;
            const auto path=GroundNavigate(deployed.navigation,position,deployed.plan.target,kVehicleArrival,now,waypoint,profile);
            // Making no way (no route found, a route it cannot drive): past kStuckMs it delivers where it stands.
            bool stuck=false;
            if(path!=npc::navigation::Result::arrived) {
                if(!deployed.stuckSince || support::FlatDistance(position,deployed.stuckAt)>kStuckMove) {
                    deployed.stuckSince=now;std::memcpy(deployed.stuckAt,position,12);
                } else stuck=now-deployed.stuckSince>kStuckMs;
            }
            if(stuck)Log("SUPPORT deployment %llu: its vehicle made no way for %llu s (route %d): delivers where it stands, %.0f m short",
                         static_cast<unsigned long long>(deployed.id),static_cast<unsigned long long>(kStuckMs/1000),static_cast<int>(path),
                         support::FlatDistance(position,deployed.plan.target));
            if(path==npc::navigation::Result::moving && !stuck)NpcPrepareVehicleRoutePost(vehicle,waypoint,kVehicleDriverHold);
            else if(path==npc::navigation::Result::arrived || stuck) {
                if(!NpcPrepareVehicleRoutePost(vehicle,position,kVehicleDriverHold) || !(speed<=0.5f || stuck))continue;
                if(mode==SupportCrewMode::unmanned && !NpcReleaseVehicleCrew(vehicle))continue;
                if(mode==SupportCrewMode::unmanned) {
                    const auto playerRef=ObjRef::Of(PlayerHuman());
                    for(unsigned i=0;i<deployed.plan.count;++i)if(deployed.plan.units[i].role==1)
                        FollowSupportSoldier(deployed.objects[i],playerRef);
                } else if(carrier) {
                    // A crewed APC / truck, the drill transport: the soldiers in its passenger seats are squads; they get
                    // off here (stuck: where it stands, then walk on) and guard the point, and it goes back with its driver
                    // (the user, 2026-10-10: "载具送过来以后就会直接回去"; transport.cpp TransportDeliver ->
                    // SupportWithdrawVehicle). An APC's four are one squad: its leader the passenger made as one
                    // (IsSupportLeaderResource), else the first (the seats need not be in the plan's order, and a leader
                    // following one of its own members inverts the squad). The drill transport's twelve are up to three:
                    // in the plan's order a leader every four (as planned), each member following the leader before it
                    // (that leader lost: the first of the rest leads).
                    const auto passenger=[&](unsigned i) noexcept {
                        return deployed.plan.units[i].role==1 && Alive(deployed.objects[i]) && SeatCount(vehicle)>0 &&
                               At<const void*>(SeatAt(vehicle,0),kSeatRider)!=deployed.objects[i].obj && Seated(vehicle,deployed.objects[i]);
                    };
                    const void* tops[3]{};int squadCount=0;ObjRef top;
                    if(!drill) {
                        for(unsigned i=0;i<deployed.plan.count && !top;++i)
                            if(passenger(i) && IsSupportLeaderResource(deployed.plan.units[i].resourceId))top=deployed.objects[i];
                        for(unsigned i=0;i<deployed.plan.count && !top;++i)if(passenger(i))top=deployed.objects[i];
                        if(top)tops[squadCount++]=top.obj;
                    }
                    unsigned squadOf=~0u;   // the drill transport: the planned squad (of four) `top` leads
                    for(unsigned i=0;i<deployed.plan.count;++i)if(passenger(i)) {
                        deployed.carried[i]=true;   // the player's now: never deleted with the vehicle (ClearSeated)
                        if(drill && i>=2 && (i-2)/4!=squadOf && squadCount<3) {
                            squadOf=(i-2)/4;top=deployed.objects[i];tops[squadCount++]=top.obj;continue;
                        }
                        if(deployed.objects[i].obj!=top.obj)FollowSupportSoldier(deployed.objects[i],top);
                    }
                    if(squadCount && !TransportDeliver(vehicle,tops,squadCount,deployed.plan.target,stuck)) {
                        // No trip: put them off here anyway (they walk to the point) and send it back.
                        Log("SUPPORT deployment %llu: its passengers not handed to their transport: off here",static_cast<unsigned long long>(deployed.id));
                        for(unsigned i=0;i<deployed.plan.count;++i)if(passenger(i))Unseat(deployed.objects[i]);
                        for(int k=0;k<squadCount;++k)HoldSupportPoint(tops[k],deployed.plan.target);
                        SupportWithdrawVehicle(vehicle);
                    }
                }
                deployed.delivered=true;
                Status(mode==SupportCrewMode::unmanned ? EDF_TR(L"空车已到达交付点，司机已下车") :
                       stuck ? EDF_TR(L"支援车辆无法继续前进：乘员就地下车步行前往") :
                       drill ? EDF_TR(L"钻地运兵车已抵达：步兵下车守点，钻地坦克返回入口") : EDF_TR(L"支援车辆已抵达目的地"));
            } else NpcPrepareVehicleRoutePost(vehicle,position,kVehicleDriverHold); // wait for a verified route; never drive through the obstacle
        } else if(infantry) {
            int leader=0;bool complete=true,released=false;
            for(unsigned i=0;i<deployed.plan.count;++i)if(IsSupportLeaderResource(deployed.plan.units[i].resourceId) && leader<3) {
                auto& route=deployed.infantry[leader++];
                unsigned top=i;
                if(!route.done && !Alive(deployed.objects[i])) {
                    // Never dereference a dead leader. Try only members of this
                    // walk-in squad. npcai accepts a living autonomous leader,
                    // never a player follower or a squad with a map order.
                    if(route.acting && Alive(deployed.objects[route.acting-1]))top=route.acting-1;
                    else {
                        bool survivors=false;
                        for(unsigned j=i+1;j<deployed.plan.count && j<i+4;++j) {
                            if(IsSupportLeaderResource(deployed.plan.units[j].resourceId))break;
                            if(!Alive(deployed.objects[j]))continue;
                            survivors=true;
                            auto* candidate=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[j].obj));
                            if(NpcPrepareSquadRoute(candidate,reinterpret_cast<const float*>(candidate+kPosition),kInfantryRouteStop)) {
                                top=j;break;
                            }
                        }
                        if(top==i) {
                            // The follower table and the squad registry need
                            // not switch owners on the casualty's frame.
                            const auto now=GameMs();
                            if(!route.seekingSince)route.seekingSince=now;
                            if(survivors && now-route.seekingSince<kStuckMs){complete=false;continue;}
                            route.done=route.released=true;
                        } else {
                            route=InfantryRoute{};route.acting=top+1;route.given=true;
                            deployed.infantryStuck[leader-1]=0;
                        }
                    }
                }
                if(!route.done) {
                    auto* object=static_cast<unsigned char*>(const_cast<void*>(deployed.objects[top].obj));
                    const auto* position=reinterpret_cast<const float*>(object+kPosition);float waypoint[3];
                    const auto path=GroundNavigate(route.navigation,position,deployed.plan.target,kInfantryArrival,GameMs(),waypoint,InfantryRouteProfile());
                    const int k=leader-1;
                    const ULONGLONG ms=GameMs();
                    bool stuck=false;
                    if(path!=npc::navigation::Result::arrived) {
                        if(!deployed.infantryStuck[k] || support::FlatDistance(position,deployed.infantryAt[k])>kStuckMove) {
                            deployed.infantryStuck[k]=ms;std::memcpy(deployed.infantryAt[k],position,12);
                        } else stuck=ms-deployed.infantryStuck[k]>kStuckMs;
                    }
                    if(stuck) {
                        // Its route held it where it stood: let the squad go, with the point as its own guard order (its
                        // own AI walks / fights there; it can be ordered like any squad).
                        HoldSupportPoint(object,deployed.plan.target);
                        route.done=route.released=true;
                        Log("SUPPORT deployment %llu: squad %d made no way for %llu s (route %d): let go toward the point",
                            static_cast<unsigned long long>(deployed.id),k,static_cast<unsigned long long>(kStuckMs/1000),static_cast<int>(path));
                    } else if(path==npc::navigation::Result::arrived) {
                        route.done=NpcFinishSquadRoute(object,deployed.plan.target);
                    } else {
                        // Pending/blocked requests hold only quiet movement; combat and native follower
                        // links stay owned by npcai. Never issue a far ordinary guard or reset AI per frame.
                        const bool accepted=NpcPrepareSquadRoute(object,path==npc::navigation::Result::moving ? waypoint : position,kInfantryRouteStop);
                        if(accepted)route.given=true;
                        else if(route.given){route.done=route.released=true;}
                    }
                }
                complete=complete && route.done;released=released || route.released;
            }
            if(complete && leader>0) {
                deployed.delivered=true;
                Status(hudtext::Tr(released ? hudtext::Tx::supportInfantryTransferred : hudtext::Tx::supportInfantryArrived));
            }
        } else if(AirArrival(deployed)) {
            deployed.delivered=true;
            SupportAircraft spec;
            if(!deployed.lost)Status(AircraftSpecOf(deployed.plan.catalogId,&spec) && spec.sortie ? EDF_TR(L"空中支援出击完成，正在撤离")
                                                                                               : EDF_TR(L"支援已抵达并进入任务区域"));
        }
    }
}
void ResetSupportDispatch() noexcept {
    airdropTestSince=0;airdropTestAsked=false;arrivalTest=ArrivalTestState{};
    // Mission reset invalidates the old objects; do not delete through last mission's borrowed pointers.
    ResetArrivals();
    Renew(planning);for(auto& row:deployments)Renew(row);offlinePending=false;offlinePlanned=false;offlineCharge=0;offlineSince=0;nextOffline=1;status[0]=0;configNoticeShown=false;
    rescueNote[0]=0;rescueSubmitting=false;rescueEnded=false;rescueRequest=0;
    variantNote[0]=0;
    localRequest={};
    dispatchFrame=~ULONGLONG{0};
    ResetMissionCrewSupport();
    ResetZwVehicles();
    ResetSupportNet();
    // MissionStart runs during preload, before native players are created. Installing lazily on the
    // first player frame would miss the creation callback and discard its admission observation.
    Configure();
}
std::uint64_t SupportCrewVariant(std::uint32_t catalog,std::uint32_t resource) noexcept {
    // Only a crew (support_loadout.h HasCrew): an infantry squad's soldiers wear their preset's colours.
    const bool mission=catalog==support_net::kMissionCrewCatalog;
    if(!IsSupportSoldierResource(resource) || (!mission && !HasCrew(SupportCallKey(static_cast<int>(catalog)))))return 0;
    const SupportLook look=mission ? SupportCfg().MissionCrewLook() :
                           catalog<static_cast<unsigned>(kSupportConfigUnits) ? PlanCfg().CrewLook(static_cast<int>(catalog)) :
                           SupportLook{};
    if(!look.On())return 0;
    wchar_t file[96];
    if(!SupportLookFile(SupportSoldierWeapon(resource),IsSupportLeaderResource(resource),look,file,_countof(file)))return 0;
    return DecideVariant(catalog,file,LookVariant(look));
}
const wchar_t* SupportSoldierLookPath(std::uint32_t resource,std::uint64_t variant,bool remote,wchar_t* path,
                                      std::size_t capacity) noexcept {
    SupportLook look;wchar_t file[96];
    if(!variant || !path || !IsSupportSoldierResource(resource) || !LookOfVariant(variant,&look))return nullptr;
    const SupportWeapon kind=SupportSoldierWeapon(resource);const bool leader=IsSupportLeaderResource(resource);
    if(!SupportLookFile(kind,leader,look,file,_countof(file)) || !SupportLookFile(kind,leader,look,path,capacity,true))return nullptr;
    if(!SupportVariantReady(file)){NoteMissingVariant(file,remote ? "the host's preset" : "this machine's own preset");return nullptr;}
    return variant&kVariantApplied ? path : nullptr;
}
} // namespace crew
