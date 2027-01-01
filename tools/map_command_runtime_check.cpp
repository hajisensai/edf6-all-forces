// Exercise the production command frame and snapshot publication, with stand-in units and keyboard state.
// Link edf6common and user32. No game process or installed game files are used.
#include <Windows.h>
namespace inputstub {
bool keys[256]{};
SHORT Down(int key) noexcept { return key>=0 && key<256 && keys[key] ? static_cast<SHORT>(0x8000) : 0; }
}
#include "../src/mapcmd.cpp"
#include "../src/map_stock_hud.h"
#include <cstdio>

namespace crew {
// Enemy control is absent in this synthetic world; keep the production UI's
// core calls linked without admitting a native target or fabricating a lease.
bool EnemyControlDescribe(const ObjRef& requester,const ObjRef&,enemy_control::Snapshot* out) noexcept {
    if(out){*out={};out->ownerHumanKey=reinterpret_cast<std::uintptr_t>(requester.obj);out->reason=enemy_control::Reason::unsupportedFamily;}
    return false;
}
bool EnemyControlReadSnapshot(const ObjRef&,enemy_control::Snapshot* out) noexcept {if(out)*out={};return false;}
bool EnemyControlPickable(const void*) noexcept {return false;}
unsigned EnemyControlAbilities(const enemy_control::Snapshot&,unsigned,enemy_control::Ability*,unsigned) noexcept {return 0;}
bool EnemyControlRequest(const enemy_control::Snapshot&) noexcept {return false;}
bool EnemyControlSelectAbility(const enemy_control::Snapshot&,std::uint32_t) noexcept {return false;}
bool EnemyControlSetAbilityHeld(const enemy_control::Snapshot&,bool) noexcept {return false;}
bool EnemyControlHoldAbility(const enemy_control::Snapshot&,std::uint32_t) noexcept {return false;}
bool EnemyControlExit(const enemy_control::Snapshot&) noexcept {return false;}
void SupportCallStatus(wchar_t* out,std::size_t capacity) noexcept {if(out && capacity)out[0]=0;}
int SupportCallCount() noexcept { return 3; }
// The map's cues (mapcmd.cpp PlayCue; jetaudio.cpp, jetsound.cpp: not linked here): counted, never heard.
int cuesPlayed=0;
namespace audio {
bool ClipsReady() noexcept { return true; }
void Beat(float) noexcept {}
void PlayOnce(int,const Heard&) noexcept { ++cuesPlayed; }
}
float GameEffectVolume() noexcept { return 1.0f; }
// The loadout panel's world (support_dispatch.cpp, support_config.cpp, loadout_store.cpp, support_variants.cpp,
// support_net.cpp: not linked here): entry 0's hull its own, an interceptor's; the ini a SupportConfig saved into.
int SupportHullCatalog(int index) noexcept { return index==0 ? 0 : -1; }
const wchar_t* SupportCallKey(int index) noexcept { return index==0 ? L"INTERCEPTOR" : nullptr; }
SupportConfig loadoutCfg{};int loadoutSaves=0;std::wstring loadoutSavedKey,loadoutSavedValue,loadoutReadyFile;
const SupportConfig& SupportCfg() noexcept { return loadoutCfg; }
bool SaveSupportLoadout(LoadoutField field,const wchar_t* unit,const wchar_t* value,wchar_t* why,std::size_t capacity) noexcept {
    ++loadoutSaves;loadoutSavedKey=unit;loadoutSavedValue=value;
    VehicleLoadout l{};
    if(field!=LoadoutField::vehicle || (*value && !ParseVehicleLoadout(value,VehicleBody::interceptor,&l,why,capacity)))return false;
    loadoutCfg.vehicle[0]=l;return true;
}
bool SupportVariantReady(const wchar_t* file) noexcept { return file && loadoutReadyFile==file; }
bool SupportPeersHaveVariantFile(std::uint64_t) noexcept { return true; }
int SupportMenuCount() noexcept { return 3; }
const wchar_t* SupportCallName(int) noexcept { return L"Support"; }
SupportIcon SupportCallIcon(int) noexcept { return SupportIcon::jet; }
SupportVariant SupportCallVariant(int) noexcept { return SupportVariant::none; }
SupportReadiness SupportCallReadiness() noexcept { return {SupportReady::ready,0}; }
// The map's support pt and the armed support's preview (support_points.cpp, support_warning.cpp: not linked here).
std::int32_t SupportCallPrice(int) noexcept { return 1800; }
std::int32_t SupportPoints() noexcept { return 6000; }
std::int32_t SupportPointsMost() noexcept { return 30000; }
void WarnPreview(int,const float*,const float*,const float*) noexcept {}
int SupportCatalogStrike(int) noexcept {return -1;}
bool SupportGroundRun(int) noexcept {return false;}
float SupportRunLeast(int) noexcept {return 0.0f;}
bool SupportCatalogFlown(int) noexcept {return false;}
void SupportStrikeHeading(const float*,float* out) noexcept {out[0]=0.0f;out[1]=0.0f;out[2]=1.0f;}
int SupportStrikeBarrage(int) noexcept {return -1;}
SupportTab SupportCallTab(int) noexcept { return SupportTab::sortie; }
int forbiddenEntry=-1;   // the entry the stub mission forbids (underground: an aircraft), -1 none
const wchar_t* SupportCallForbidden(int index) noexcept { return index==forbiddenEntry ? L"underground: soldiers only" : nullptr; }
int supportCalls=0,supportChosen=-1;float supportTarget[3]{};SupportLoadout supportLoad{};
bool SupportCallComposedAt(int index,const float* target,const SupportLoadout* load,wchar_t* note,std::size_t capacity,const float*,const sortie::RunSpec&) noexcept {
    ++supportCalls;supportChosen=index;std::memcpy(supportTarget,target,12);supportLoad=load ? *load : SupportLoadout{};
    _snwprintf_s(note,capacity,_TRUNCATE,L"support received");return true;
}
// The stub catalog's entry 1 carries soldiers (its composition panel): eight seats (two squads), one squad to start (a
// sniper leader, three rifles: the ini's).
int SupportCallSeats(int index) noexcept { return index==1 ? 8 : 0; }
bool SupportCallPreset(int index,SupportLoadout* out) noexcept {
    *out=SupportLoadout{};
    if(index!=1)return false;
    out->count=4;out->soldier[0]=SupportWeapon::sniper;return true;
}
int payloadRequests=0,payloadSeat=-1,payloadEntry=-1;std::uint64_t payloadToken=0;
bool RequestPayloadSelection(std::uint64_t token,int seat,int entry) noexcept {
    ++payloadRequests;payloadToken=token;payloadSeat=seat;payloadEntry=entry;return true;
}
PvpStatus pvpStateStub{};unsigned pvpUiRequests=0;int pvpUiCode=-1;
bool PvpUiMatches(std::uint64_t epoch,std::uint32_t revision,const char* puid) noexcept {
    return puid && pvpStateStub.ready && !pvpStateStub.pending && pvpStateStub.epoch==epoch &&
        pvpStateStub.revision==revision && !std::strcmp(pvpStateStub.localPuid,puid);
}
bool SetPvpEnabledAt(bool enabled,std::uint64_t epoch,std::uint32_t revision,const char* puid) noexcept {
    if(!pvpStateStub.host || !PvpUiMatches(epoch,revision,puid))return false;
    ++pvpUiRequests;pvpUiCode=enabled ? 10 : 11;return true;
}
// A faction pick is recorded as its M map row (kPvpFaction0 + faction), a preset as 20 + preset.
bool SetPvpLocalPickAt(const pvp_match::Pick& pick,std::uint64_t epoch,std::uint32_t revision,const char* puid) noexcept {
    if(!pvp_match::PickValid(pick) || !PvpUiMatches(epoch,revision,puid))return false;
    ++pvpUiRequests;pvpUiCode=kPvpFaction0+pick.faction;return true;
}
bool SetPvpPresetAt(int preset,std::uint64_t epoch,std::uint32_t revision,const char* puid) noexcept {
    if(!pvpStateStub.host || !PvpUiMatches(epoch,revision,puid))return false;
    ++pvpUiRequests;pvpUiCode=20+preset;return true;
}
pvp_match::Pick PvpPickForFaction(int faction,const pvp_protocol::Entry&) noexcept {
    return {static_cast<std::uint8_t>(faction),static_cast<std::uint8_t>(pvp_match::DefaultRole(faction)),
            pvp_match::DefaultRole(faction)==static_cast<int>(pvp_match::Role::unit) ? std::uint16_t{0} : pvp_match::kNoUnit};
}
unsigned char* PlayerHuman() noexcept {return nullptr;}
const void* remoteAuthority=nullptr;bool allRemote=false,mapOnline=false;
bool IsOnlineAuthority(const void* object) noexcept {return !allRemote && object!=remoteAuthority;}
CommandNetworkResult networkReply{};unsigned networkSubmits=0,networkUnits=0,networkTotal=0;bool networkQueuedFlag=false;
std::uint32_t networkSlots[kCommandNetUnits]{};ObjRef networkIdentities[kCommandNetUnits]{};Command networkCommand{};
std::uint32_t SubmitMapCommand(const ObjRef&,const ObjRef* ids,unsigned count,const mapcmd::Command& command,const ObjRef&,
    wchar_t* note,std::size_t size,const std::uint32_t* slots,std::uint32_t total,bool queued) noexcept {
    ++networkSubmits;networkUnits=count;networkTotal=total;networkCommand=command;networkQueuedFlag=queued;
    for(unsigned i=0;i<count && i<kCommandNetUnits;++i){networkIdentities[i]=ids[i];networkSlots[i]=slots ? slots[i] : 0;}
    networkReply={};networkReply.request=91;networkReply.state=CommandNetworkState::pending;networkReply.count=count;
    _snwprintf_s(note,size,_TRUNCATE,L"queued");return 91;
}
bool ReadMapCommandNetworkResult(CommandNetworkResult* out) noexcept {*out=networkReply;return out->request!=0;}
bool MapCommandNetworkReady() noexcept {return true;}
// Kind::ways (command_net.cpp): what the host shares, what the client's host published for a unit.
unsigned waysSyncs=0,waysShared=0;MapCommandWays waysLast{};
void SyncMapCommandWays(const MapCommandWays* list,unsigned count) noexcept {
    ++waysSyncs;waysShared=count;if(count)waysLast=list[0];
}
// Kind::goal (command_net.cpp): what the host shares, the host's goal of a unit.
unsigned goalSyncs=0,goalsShared=0;MapCommandGoal goalLast{};
void SyncMapCommandGoals(const MapCommandGoal* list,unsigned count) noexcept {++goalSyncs;goalsShared=count;if(count)goalLast=list[0];}
const void* hostGoalUnit=nullptr;std::uint8_t hostGoalKind=0;bool hostGoalDrives=false;float hostGoalAt[3]{};
bool ReadMapCommandGoal(const ObjRef& unit,std::uint8_t* kind,bool* drives,float* at) noexcept {
    if(!hostGoalUnit || unit.obj!=hostGoalUnit)return false;
    *kind=hostGoalKind;*drives=hostGoalDrives;for(unsigned c=0;c<3;++c)at[c]=hostGoalAt[c];
    return true;
}
const void* hostWaysUnit=nullptr;unsigned hostWaysN=0;float hostWaysAt[8][3]{};Command hostWaysNow{};
unsigned ReadMapCommandWays(const ObjRef& unit,Command* current,float (*at)[3],unsigned most) noexcept {
    if(!hostWaysUnit || unit.obj!=hostWaysUnit)return 0;
    *current=hostWaysNow;
    const unsigned n=hostWaysN<most ? hostWaysN : most;
    for(unsigned i=0;i<n;++i)for(unsigned c=0;c<3;++c)at[i][c]=hostWaysAt[i][c];
    return n;
}
// Kind::ping (command_net.cpp, F1-F4): what this machine sent.
unsigned pingsSent=0,pingKind=99;float pingAt[3]{};
bool SendMapPing(const ObjRef&,const float* at,unsigned kind) noexcept {
    ++pingsSent;pingKind=kind;for(int c=0;c<3;++c)pingAt[c]=at[c];return true;
}
// support_dispatch.cpp: WITHDRAW of an aircraft a call brought.
const void* withdrawn=nullptr;
bool SupportWithdrawVehicle(const void* v) noexcept { withdrawn=v;return true; }


ObjRef NpcMarkedIdentity() noexcept {return {};}
extern const void* guardLeader;extern int guardCalls,marchCalls,guardSet,marchSet;
NpcCommandResult NpcSquadCommandForRequester(const ObjRef& id,const mapcmd::Command& command,const ObjRef&,const ObjRef&) noexcept {
    // The formation order (npcai.cpp): the squad at `guardLeader` guards (its defence cycled to 10, or set), the others
    // follow (the march set).
    if(command.order==Order::formation) {
        if(id.obj==guardLeader) {
            const int shape=mapcmd::FormationCycles(command.param) ? 10 : mapcmd::FormationGuardShape(command.param);
            if(shape<0)return {NpcCommandReason::unsupported,0};
            ++guardCalls;guardSet=shape;return {NpcCommandReason::none,1};
        }
        const int shape=mapcmd::FormationMarchShape(command.param);
        if(shape<0)return {NpcCommandReason::unsupported,0};
        ++marchCalls;marchSet=shape;return {NpcCommandReason::none,1};
    }
    return SquadCommand(id.obj,command) ? NpcCommandResult{NpcCommandReason::none,1} : NpcCommandResult{NpcCommandReason::failed,0};
}
unsigned char* image=nullptr;
bool JetFliesItself(const void*) noexcept { return false; }   // no plugin jet in this world
bool NpcDriver(const unsigned char* v) noexcept {
    if(!v || !SeatCount(v))return false;
    auto* seat=SeatAt(const_cast<unsigned char*>(v),0);const auto who=SeatRider(seat);
    if(who==Rider::dummy)return true;
    const auto* human=At<const unsigned char*>(seat,kSeatRider);
    return who==Rider::other && !AnyPlayerIn(seat) && human && At<const void*>(human,0)==image+0x17CDF28;
}

void Log(const char*,...) noexcept {}
bool InSession() noexcept { return mapOnline; }
// The test range's 「摆放」 (debug_spawn.cpp): on in the stub's range mission, each row's state, a row made at a point.
bool placeOnStub=false;debugspawn::RowState placeStateStub=debugspawn::RowState::ready;
int placeCalls=0,placeRowStub=-1;float placeAtStub[3]{};
bool RangePlaceOn() noexcept { return placeOnStub; }
debugspawn::RowState SpawnRowState(int row) noexcept {
    return mapOnline && (row<0 || row>=debugspawn::kEntryCount || debugspawn::kEntries[row].how!=debugspawn::How::enemy) ?
        debugspawn::RowState::online : placeStateStub;
}
int PlaceRow(int row,const float* ground,wchar_t* note,std::size_t size) noexcept {
    ++placeCalls;placeRowStub=row;std::memcpy(placeAtStub,ground,12);
    if(note && size)note[0]=0;
    return kDebugSpawnDone;
}
float MapRay(const float*,const float*,float*) noexcept { return -1.0f; }
float MapFloorRay(const float*,const float*,float*) noexcept { return -1.0f; }
bool groundReady=false;
bool MapGroundNear(float,float,float level,float* out,bool) noexcept {*out=level;return groundReady;}
int HeliCommandUnits(CommandUnit*,int) noexcept { return 0; }
const void* stubJetUnit=nullptr;   // a fighter the jets list (BoardCarriers)
int JetCommandUnits(CommandUnit* out,int max) noexcept {
    if(!stubJetUnit || max<1)return 0;
    out[0]=CommandUnit{stubJetUnit,"jet",{},false,{}};return 1;
}
int GroundCommandUnits(CommandUnit*,int) noexcept { return 0; }
bool HeliCommand(const void*,const Command&,const ObjRef&) noexcept { return false; }
bool JetCommand(const void*,const Command&,const ObjRef&,const ObjRef&) noexcept { return false; }
bool GroundCommand(const void*,const Command&) noexcept { return false; }
bool HeliSharesPost() noexcept { return true; }
// One stand-in squad (when `squadOn`), its last order; the enemies the lock registry would list; the mark npcai.cpp keeps.
unsigned char squadObj[0x400]{},squadCtrl[0x10]{};   // past kDead (0x2E8): its liveness is read (mapcmd.cpp TopNow)
bool squadOn=false,squadLocked=false,squadRiding=false;
Command squadGot{};int squadOrders=0;
// A second stand-in squad (the RTS groups' cases), where each one is, and the order each reports now (its last one,
// as npcai.cpp reports a squad's q.cmd) when `squadReports`.
unsigned char squad2Obj[0x400]{},squad2Ctrl[0x10]{};
bool squad2On=false,squadReports=false;
Command squad2Got{};int squad2Orders=0;
float squadPos[3]{},squad2Pos[3]{};
const char* squad2Name="squad x3";   // RosterAndCards: another kind
ULONGLONG stubFrame=1;
ULONGLONG GameFrame() noexcept {return stubFrame;}
ULONGLONG GameMs() noexcept {return stubFrame*16;}   // the paced march's clock (mapcmd.cpp Pace)
int TransportLinks(TransportLink*,int) noexcept { return 0; }
const void* TransportRiderOf(const void*) noexcept { return nullptr; }
// A transport's trip (transport.cpp TransportTripTo): `tripVehicle` carrying `tripRider` (a squad's top) to `tripAt`.
const void* tripVehicle=nullptr;const void* tripRider=nullptr;float tripAt[3]{};
const void* TransportTripTo(const void* unit,const float* at,float within) noexcept {
    if(!tripVehicle || !unit || (unit!=tripVehicle && unit!=tripRider))return nullptr;
    return std::hypot(tripAt[0]-at[0],tripAt[2]-at[2])<=within ? tripVehicle : nullptr;
}
int SquadCommandUnits(CommandUnit* out,int most) noexcept {
    int n=0;
    if(squadOn && n<most) {
        out[n]=CommandUnit{squadObj,"squad x4",squadReports ? squadGot : Command{},false,{squadPos[0],squadPos[1],squadPos[2]}};
        out[n].locked=squadLocked;out[n].riding=squadRiding;++n;
    }
    if(squad2On && n<most)out[n++]=CommandUnit{squad2Obj,squad2Name,squadReports ? squad2Got : Command{},false,{squad2Pos[0],squad2Pos[1],squad2Pos[2]}};
    return n;
}
const void* stubTankUnit=nullptr;  // a tank the tanks list (BoardCarriers)
int TankCommandUnits(CommandUnit* out,int max) noexcept {
    if(!stubTankUnit || max<1)return 0;
    out[0]=CommandUnit{stubTankUnit,"tank",{},false,{}};return 1;
}
int SquadRows(SquadRow*,int,SquadTally* tally) noexcept {if(tally)*tally=SquadTally{};return 0;}
bool SquadCommand(const void* leader,const Command& c) noexcept {
    if(leader==squad2Obj){squad2Got=c;++squad2Orders;return true;}
    if(leader!=squadObj)return false;
    squadGot=c;++squadOrders;
    return true;
}
const void* tankFocus=nullptr;
bool TankCommand(const void*,const Command& c,const ObjRef& focus,const ObjRef&) noexcept {tankFocus=focus.obj;return c.order==Order::focus;}
NpcCommandResult NpcMapCommandForRequester(const ObjRef& ref,const Command& c,const ObjRef&,const ObjRef& focus) noexcept {
    const bool accepted=TankCommand(ref.obj,c,focus);
    return {accepted ? NpcCommandReason::none : NpcCommandReason::failed,accepted ? 1u : 0u};
}
// The formations (npcai.cpp): a squad at `guardLeader` guards, the others follow; the calls counted.
const void* guardLeader=nullptr;
int guardCalls=0,marchCalls=0;
int CycleGuardFormation(const void* leader) noexcept { ++guardCalls;return leader==guardLeader ? 10 : -1; }
int CycleMarchFormation() noexcept { ++marchCalls;return 3; }
// The formation menu (npcai.cpp): the shapes set, the guarding squad's defence.
int guardSet=-1,marchSet=-1;
int SetGuardFormation(const void* leader,int shape) noexcept { if(leader!=guardLeader)return -1;guardSet=shape;return shape; }
int NpcGuardShape(const void* leader) noexcept { return leader==guardLeader ? 10 : -1; }
int SetMarchFormation(int shape) noexcept { marchSet=shape;return shape; }
ObjRef successorOld{},successorNew{};
bool NpcSquadSuccessor(const ObjRef& old,ObjRef* now) noexcept {
    if(!successorOld.obj || old.obj!=successorOld.obj || old.ctrl!=successorOld.ctrl)return false;
    *now=successorNew;return true;
}
// The squads' members (npcai.cpp NpcSquadMembers / NpcSquadTopOf): the first stand-in squad has one soldier besides its
// top, `memberObj`, whose squad's top now is `memberTop` (nullptr: that soldier is dead). A guest sees no hand-over
// (NpcSquadSuccessor above is the host's record): only the replicated follow tree.
unsigned char memberObj[0x400]{},memberCtrl[0x10]{};
const void* memberTop=nullptr;
int NpcSquadMembers(const void* top,ObjRef* out,int most) noexcept {
    if(top!=squadObj || most<1 || !memberTop)return 0;
    out[0]=ObjRef::Of(memberObj);return 1;
}
bool NpcSquadTopOf(const ObjRef& member,ObjRef* top) noexcept {
    if(member.obj!=memberObj || !memberTop)return false;
    *top=ObjRef::Of(memberTop);return true;
}
int sweepCalls=0,healthCalls=0;bool sweepState=false,healthState=false;
bool NpcSweepToggle(const void* const*,int) noexcept { ++sweepCalls;sweepState=!sweepState;return sweepState; }
bool NpcSweepOn() noexcept { return sweepState; }
bool NpcPickupHealthToggle() noexcept { ++healthCalls;healthState=!healthState;return healthState; }
bool NpcPickupHealthOn() noexcept { return healthState; }
int NpcMarchShape() noexcept { return 0; }
const wchar_t* FormationText(int,bool) noexcept { return L"SHAPE"; }
struct StubEnemy { const void* object; float aim[3]; };
StubEnemy stubEnemies[2]{};int stubEnemyCount=0;
bool VisitEnemiesOf(std::int32_t,EnemyVisitor visit,void* ctx) noexcept {
    for(int i=0;i<stubEnemyCount;++i)visit(ctx,stubEnemies[i].object,stubEnemies[i].aim);
    return true;
}
const void* marked=nullptr;int markCalls=0;
bool NpcMarked() noexcept {return marked!=nullptr;}
int stubBoardRoom=4;   // npcai.cpp NpcBoardRoom: the seats a squad could take (the card's BOARD)
int NpcBoardRoom(const void*,const void*) noexcept {return stubBoardRoom;}
const void* stubJet=nullptr;   // npcai.cpp NpcBoardable: every unit but this one (a fighter) is a vehicle squads get into
void NpcSeatRoster(const void*,std::uint8_t (&counts)[5]) noexcept { for(auto& n:counts)n=0; }
bool NpcBoardable(const void* v) noexcept {return v!=stubJet;}
bool stubBoardingOn=true;      // npcai.cpp NpcBoardingOn: NpcBoarding=1 and the native ride as read
bool NpcBoardingOn() noexcept {return stubBoardingOn;}
bool NpcMarkEnemy(const void* object,const float*,bool toggle) noexcept {
    ++markCalls;
    if(toggle && marked==object){marked=nullptr;return false;}
    marked=object;
    return true;
}
PlayerFix player{};
Config config{};
const Config& Cfg() noexcept { return config; }   // NpcMarkKey 'Q'
// The damage statistics' page (damagestats.cpp): its one click target (statsTarget, its code), shown or not, its clicks.
bool statsShown=false;float statsTarget[4]{};int statsTargetCode=0,statsClicks=0,statsLastCode=0;
int DamageStatsUiAt(float x,float y) noexcept {
    return statsTargetCode && x>=statsTarget[0] && x<statsTarget[2] && y>=statsTarget[1] && y<statsTarget[3] ? statsTargetCode : 0;
}
void DamageStatsClick(int code) noexcept { ++statsClicks;statsLastCode=code; }
bool DamageStatsShown() noexcept { return statsShown; }
bool DamageStatsTab(float*) noexcept { return false; }
namespace {
// A map command state is large (its groups' and selection's UnitRefs): the tests' own are static, reset from this one
// (no copy of it on the stack).
const Game kNewGame{};
int failures=0,cases=0;
void Check(bool ok,const char* what) noexcept {
    ++cases;
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}
// A stale address must not be read in Publish. Catch faults here just as the map's outer frame hook does, then check
// the actual production lock with TryAcquire, so a regression fails instead of hanging the test process.
bool PublishGuarded(const Game& state) noexcept {
    const float point[3]{};
    __try { Publish(state,true,true,point,true);return true; }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
void UnitLifetime() noexcept {
    auto* vehicle=static_cast<unsigned char*>(VirtualAlloc(nullptr,4096,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
    if(!vehicle){Check(false,"allocate stand-in vehicle");return;}
    unsigned char seat[edf::kSeatStride]{},rider[0x400]{},ctrl[0x10]{};
    Put<void*>(vehicle,kSelfCtrl,ctrl);Put<void*>(vehicle,kSeats,seat);Put<std::uint64_t>(vehicle,kSeatCount,1);
    Put<void*>(seat,kSeatRider,rider);Put<void*>(seat,kSeatRiderCtrl,ctrl);Put<int>(ctrl,edf::kCtrlUses,1);
    Put<const void*>(rider,0,image+edf::kDummyRiderVtable);
    const float pos[3]={12.0f,34.0f,56.0f};std::memcpy(vehicle+kPosition,pos,12);
    const ObjRef ref=ObjRef::Of(vehicle);
    CommandUnit unit{};
    Check(ReadCommandUnit(ref,"test",Command{},false,&unit),"live NPC unit sampled with production seat checks");
    vehicle[kDead]=1;
    Check(!ReadCommandUnit(ref,"test",Command{},false,&unit),"dead unit rejected inside freshness window");
    vehicle[kDead]=0;Put<void*>(vehicle,kSelfCtrl,vehicle);
    Check(!ReadCommandUnit(ref,"test",Command{},false,&unit),"reused address with another identity rejected");
    Put<void*>(vehicle,kSelfCtrl,ctrl);Put<void*>(rider,0,nullptr);
    Put<unsigned char>(rider,edf::kHumanPlayer,1);Put<void*>(rider,edf::kHumanPad,rider);
    Check(!ReadCommandUnit(ref,"test",Command{},false,&unit),"player takeover rejected before next NPC input");
    Put<const void*>(rider,0,image+edf::kDummyRiderVtable);
    Check(ReadCommandUnit(ref,"test",Command{},false,&unit),"NPC unit sampled again");
    Put<const void*>(rider,0,image+0x17CDF28);Put<unsigned char>(rider,edf::kHumanPlayer,0);Put<void*>(rider,edf::kHumanPad,nullptr);
    Check(ReadCommandUnit(ref,"real NPC",Command{},false,&unit),"vehicle with a real soldier driver stays visible and commandable after dummy removal");
    DWORD old=0;
    const bool protectedPage=VirtualProtect(vehicle,4096,PAGE_NOACCESS,&old)!=FALSE;
    Check(protectedPage,"make formerly live unit inaccessible");
    if(protectedPage) {
        CommandUnit gone{};
        Check(!ReadCommandUnit(ref,"test",Command{},false,&gone),"unmapped or newly protected unit rejected even with cached Readable");
        static Game snap;snap=kNewGame;snap.count=1;snap.list[0]=Entry{unit,Owner::ground};
        Check(PublishGuarded(snap),"publication uses sampled coordinates after object becomes inaccessible");
        const bool unlocked=TryAcquireSRWLockShared(&lock)!=FALSE;
        Check(unlocked,"publication leaves HUD lock available");
        if(unlocked) {
            ReleaseSRWLockShared(&lock);
            MapCommandReadout r{};
            Check(PlayerMapCommands(&r) && r.count==1 && r.unit[0].pos[0]==12.0f && r.unit[0].pos[2]==56.0f,
                  "published snapshot readable and preserves sampled position");
        }
        VirtualProtect(vehicle,4096,old,&old);
    }
    VirtualFree(vehicle,0,MEM_RELEASE);
}
void PointerAndInput() noexcept {
    ResetMapCommands();view=View{};
    MapCmdInput in{};in.front=true;in.usingPad=true;in.eye[1]=100.0f;
    float centre[3]{};
    MapCommandFrame(in,centre);
    Check(!game.pointer.placed,"opening without a rendered viewport defers pointer placement");
    const float vp[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    MapCommandView(vp,1280,720);
    MapCommandFrame(in,centre);
    Check(game.pointer.placed && game.pointer.x==640.0f && game.pointer.y==360.0f,"first 720p view centres the pointer");
    in.mouse=true;in.dx=18.0f;
    MapCommandFrame(in,centre);
    MapCommandReadout r{};
    Check(!in.usingPad && PlayerMapCommands(&r) && r.pointer && r.px==652.0f,"mouse motion after gamepad open reveals and moves pointer");
    in.mouse=false;in.dx=0.0f;in.pad=true;in.buttons=XINPUT_GAMEPAD_Y;
    MapCommandFrame(in,centre);
    Check(in.usingPad && PlayerMapCommands(&r) && !r.pointer,"gamepad command changes source without stick movement");
    in.buttons=0;inputstub::keys['Z']=true;   // G (an alias of Z) went on 2026-10-19
    MapCommandFrame(in,centre);
    Check(!in.usingPad && PlayerMapCommands(&r) && r.pointer,"keyboard command restores pointer input without map movement");
    inputstub::keys['G']=false;
    MapCommandView(vp,3840,2160);MapCommandFrame(in,centre);
    Check(game.pointer.x==1956.0f && game.pointer.y==1080.0f,"viewport resize preserves normalized pointer position");
    stepfresh::See(stepfresh::Now()+stepfresh::kEveryStep+1);view.at=0;   // the map shut for a while: its frame stale
    MapCommandFrame(in,centre);
    Check(!game.pointer.placed,"reopened map awaits its new view");
    MapCommandView(vp,800,600);MapCommandFrame(in,centre);
    Check(game.pointer.x==400.0f && game.pointer.y==300.0f,"reopened small viewport starts inside at centre");
}
// The damage statistics' page over the map: a click on one of its targets goes to it (not to a map button drawn under it),
// and while it is shown no order key reaches the units (Y, the sweep's key, does nothing); shut, Y sweeps again.
void StatsPage() noexcept {
    ResetMapCommands();view=View{};
    MapCmdInput in{};in.front=true;in.mouse=true;in.eye[1]=100.0f;
    float centre[3]{};
    const float vp[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    MapCommandView(vp,1280,720);
    MapCommandFrame(in,centre);   // the pointer at the centre (640, 360)
    const float rects[4]={600,340,680,380};
    const int ids[1]={static_cast<int>(mapbtn::Id::sweep)};
    MapCommandButtons(rects,ids,1);
    statsTarget[0]=560;statsTarget[1]=300;statsTarget[2]=720;statsTarget[3]=420;statsTargetCode=0x30005;
    statsShown=true;statsClicks=statsLastCode=0;sweepCalls=0;sweepState=false;
    const auto click=[&]{inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);};
    click();
    Check(statsClicks==1 && statsLastCode==0x30005 && sweepCalls==0,"a click on the stats page's target goes to it, not the button under it");
    inputstub::keys['T']=true;MapCommandFrame(in,centre);inputstub::keys['T']=false;MapCommandFrame(in,centre);
    Check(game.armedSupport<0,"the stats page shown: no order key reaches the map (T arms no fire mission)");
    statsShown=false;statsTargetCode=0;
    inputstub::keys['T']=true;MapCommandFrame(in,centre);inputstub::keys['T']=false;MapCommandFrame(in,centre);
    Check(game.armedSupport==game.supportPick,"the page shut: T arms the fire mission again");
    click();
    Check(sweepCalls==1,"...and the sweep's button takes its click once more");
    MapCommandButtons(nullptr,nullptr,0);
}
// The card's formation menu (T is FIRE MISSION since Broken Arrow's keys): a defence row goes to the selected squad that
// guards, a march row to the following ones as one order (the march set once); online the order itself is requested.
void FormationKey() noexcept {
    static unsigned char a[0x400]{},b[0x400]{},c[0x400]{},d[0x400]{};
    static Game g;g=kNewGame;
    g.count=4;
    const void* who[4]={a,b,c,d};
    for(int i=0;i<4;++i){g.list[i]=Entry{CommandUnit{who[i],"squad",Command{}},Owner::squad};}
    g.sel.Add(a);g.sel.Add(b);g.sel.Add(c);   // d not selected
    Put<void*>(a,kSelfCtrl,a);
    g.list[0].id=ObjRef::Of(a);
    const Command route{Order::move,{90.0f,0.0f,0.0f}};
    g.list[0].u.now=route;
    UnitQueue* path=QueueFor(Key(g.list[0].id),true);
    path->w.active=true;path->w.issued=route;path->w.n=1;
    path->w.next[0]={Order::attackMove,{120.0f,0.0f,0.0f}};
    guardLeader=a;guardCalls=marchCalls=0;marchSet=-1;
    // One formation order (Order::formation, through Dispatch as every order).
    const int next=static_cast<int>(npc::formation::Next(npc::formation::FromInt(NpcMarchShape()),false));
    PickFormation(g,mapbtn::MenuEntry(false,next));
    Check(guardCalls==0 && marchCalls==2 && marchSet==next,"a march row: the two following squads given one march, the guard's kept");
    guardCalls=marchCalls=0;marchSet=-1;
    PickFormation(g,mapbtn::MenuEntry(true,5));
    Check(guardCalls==1 && guardSet==5 && marchCalls==0,"a defence row: the guard squad's defence set, the march untouched");
    Check(path->w.active && path->w.n==1 && path->w.next[0].order==Order::attackMove && g.list[0].u.now.order==Order::move,
          "setting either formation preserves the current move and queued waypoints, even when a squad refuses one");
    path->w={};
    guardCalls=marchCalls=0;
    config.enabled=false;
    PickFormation(g,mapbtn::MenuEntry(false,next));
    Check(guardCalls==0 && marchCalls==0,"the formation menu with the plugin off: nothing given");
    config.enabled=true;
    g.sel.Clear();g.sel.Add(a);guardCalls=marchCalls=0;
    PickFormation(g,mapbtn::MenuEntry(true,5));
    Check(guardCalls==1 && marchCalls==0,"a defence row on a guarding squad alone: the march untouched");
    // Online (the user: 「所有功能都要支持联机」): another machine's squad is asked of its authority as the formation order
    // itself (command protocol v7), its parameter with it -- not refused as offline-only any more.
    mapOnline=true;remoteAuthority=b;networkSubmits=0;networkCommand=Command{};
    for(int i=0;i<4;++i)Put<void*>(const_cast<void*>(who[i]),kSelfCtrl,const_cast<void*>(who[i]));
    g.sel.Clear();g.sel.Add(b);guardCalls=marchCalls=0;marchSet=-1;
    PickFormation(g,mapbtn::MenuEntry(false,next));
    Check(networkSubmits==1 && networkCommand.order==Order::formation && !mapcmd::FormationCycles(networkCommand.param) &&
          mapcmd::FormationMarchShape(networkCommand.param)==next && !guardCalls && !marchCalls && marchSet==next,
          "a march row online on another machine's squad: the formation order requested of its authority, this machine's march kept with it");
    mapOnline=false;remoteAuthority=nullptr;networkSubmits=0;
}
// The map's buttons (hud.cpp draws them and hands their rectangles over): a click on the sweep's button runs it and
// selects nothing; with nothing selected ATTACK-MOVE is not available (map_buttons.h StateOf: hidden): its click arms
// nothing and is refused (the note, map_refuse); the health boxes' switch is a row of FORMATION's menu now (the card
// trimmed, 2026-11-27), its pick turns it, the menu kept open (Y and O went with Broken Arrow's keys).
void ButtonClicks() noexcept {
    ResetMapCommands();view=View{};
    MapCmdInput in{};in.front=true;in.mouse=true;in.eye[1]=100.0f;
    float centre[3]{};
    const float vp[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    MapCommandView(vp,1280,720);
    MapCommandFrame(in,centre);   // the pointer placed at the centre (640, 360)
    const float rects[8]={600,340,680,380, 700,340,780,380};
    const int ids[2]={static_cast<int>(mapbtn::Id::sweep),static_cast<int>(mapbtn::Id::attackMove)};
    MapCommandButtons(rects,ids,2);
    sweepCalls=healthCalls=0;sweepState=healthState=false;
    const auto click=[&]{inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);};
    click();
    Check(sweepCalls==1 && sweepState && game.sel.n==0,"a click on the sweep's button runs it, nothing selected by it");
    // The pointer onto ATTACK-MOVE (100 px right), nothing selected: refused, nothing armed.
    in.dx=100.0f/kPointerGain/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=0.0f;
    const int cuesBefore=cuesPlayed;game.note[0]=0;
    click();
    Check(!game.armedOrder && cuesPlayed==cuesBefore+1 && game.note[0],"nothing selected: ATTACK-MOVE's click refused (said, map_refuse), nothing armed");
    inputstub::keys['Y']=true;inputstub::keys['O']=true;MapCommandFrame(in,centre);
    inputstub::keys['Y']=inputstub::keys['O']=false;MapCommandFrame(in,centre);
    Check(sweepCalls==1 && healthCalls==0,"Y and O are no map keys any more");
    in.dx=-100.0f/kPointerGain/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=0.0f;
    click();
    Check(sweepCalls==2 && !sweepState,"the sweep's button again: called back");
    game.formationMenu=true;
    PickFormation(game,mapbtn::kMenuHealth);
    Check(healthCalls==1 && healthState && game.formationMenu,"FORMATION's health-box row flips its switch, the menu kept open");
    MapCommandFrame(in,centre);
    MapCommandReadout r{};
    Check(PlayerMapCommands(&r) && r.healthOn && !r.sweepOn,"the readout carries the switches for the menu's rows");
    game.formationMenu=false;MapCommandButtons(nullptr,nullptr,0);
}

// The mark key and H with the pointer on an enemy (the user, 2026-10-07: "应该在地图里面也能按q标记"); the mark key on
// foot with no enemy near the centre sends the selection there (MapCommandGuardAt).
void FocusButtonPreservesMark() noexcept {
    ResetMapCommands();view=View{};config=Config{};
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));
    unsigned char foe[0x400]{},control[0x10]{};static int earlier;
    Put<void*>(foe,kSelfCtrl,control);Put<long>(control,8,1);Put<long>(control,0xC,1);
    stubEnemies[0]=StubEnemy{foe,{0,0,0.5f}};stubEnemyCount=1;marked=&earlier;markCalls=0;
    squadOn=true;squadOrders=0;groundReady=true;Put<void*>(squadObj,kSelfCtrl,squadCtrl);
    MapCmdInput in{};in.front=true;in.mouse=true;in.eye[1]=100.0f;float centre[3]{};
    const float vp[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    MapCommandView(vp,1280,720);MapCommandFrame(in,centre);
    game.sel.Add(squadObj);game.selected[0]=ObjRef::Of(squadObj);
    const float rect[4]={600,340,680,380};const int id=static_cast<int>(mapbtn::Id::hold);   // FOCUS's button gone (the card trimmed): HOLD acts at once
    MapCommandButtons(rect,&id,1);
    inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);
    inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);
    Check(squadOrders==1 && squadGot.order==Order::hold && marked==&earlier && markCalls==0,
          "a button's click acts on its own, never on (or marking) the map enemy behind its HUD rectangle");
    Check(!game.hover && At<long>(control,0xC)==1,"HUD buttons release and occlude enemy hover identities");
    game.armedOrder=true;game.armed=Order::move;SuspendMapCommands();
    Check(!game.armedOrder && !view.buttons && game.sel.Has(squadObj),"closing clears armed buttons and their stale rectangles but keeps selection");
    ResetMapCommands();view=View{};squadOn=false;stubEnemyCount=0;marked=nullptr;groundReady=false;
}

void MarkFromMap() noexcept {
    ResetMapCommands();view=View{};marked=nullptr;markCalls=0;squadOn=false;squadOrders=0;
    const float vp[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};   // world (x, y) in [-1, 1] across the screen
    unsigned char foe[0x400]{},foeCtrl[0x10]{};
    Put<void*>(foe,kSelfCtrl,foeCtrl);Put<long>(foeCtrl,8,1);Put<long>(foeCtrl,0xC,1);
    stubEnemies[0]=StubEnemy{foe,{0.0f,0.0f,0.5f}};stubEnemyCount=1;   // under the centred pointer
    MapCmdInput in{};in.front=true;in.eye[1]=100.0f;
    float centre[3]{};
    MapCommandView(vp,1280,720);
    MapCommandFrame(in,centre);   // opened: the pointer at the centre, on the enemy
    MapCommandReadout r{};
    Check(PlayerMapCommands(&r) && r.hover,"an enemy under the pointer is shown as such");
    Check(At<long>(foeCtrl,0xC)==2,"hover pins the enemy's control block without keeping the enemy alive");
    // Q is Broken Arrow's ATTACK-MOVE (map_keys.h): the map has no mark key any more (the right button's focus marks,
    // below). On an enemy with nothing selected it marks nothing and arms nothing.
    inputstub::keys['Q']=true;MapCommandFrame(in,centre);
    Check(At<long>(foeCtrl,0xC)==2,"Q on an enemy takes no identity token of its own (the hover's only)");
    Check(marked==nullptr && markCalls==0 && !game.armedOrder,"Q on an enemy with nothing selected: nothing marked, nothing armed");
    inputstub::keys['Q']=false;MapCommandFrame(in,centre);
    // The pointer off the enemy: none under it.
    in.mouse=true;in.dx=300.0f;MapCommandFrame(in,centre);in.mouse=false;in.dx=0.0f;
    Check(PlayerMapCommands(&r) && !r.hover,"the pointer off the enemy: no enemy under it");
    // H with no mark and nothing under the pointer: refused, nothing marked.
    Put<void*>(squadObj,kSelfCtrl,squadCtrl);squadOn=true;
    game.sel.Clear();game.sel.Add(squadObj);game.selected[0]=ObjRef::Of(squadObj);
    // H is HOLD FIRE (Broken Arrow's): a switch given at once (param 1: hold), no point asked, nothing marked.
    inputstub::keys['H']=true;MapCommandFrame(in,centre);inputstub::keys['H']=false;MapCommandFrame(in,centre);
    Check(squadOrders==1 && squadGot.order==Order::holdFire && squadGot.param==1 && marked==nullptr,
          "H (HOLD FIRE): the squad told to hold its fire, nothing marked");
    // The right button on the enemy: marked and the squad focuses on it in one press.
    in.mouse=true;in.dx=-300.0f;MapCommandFrame(in,centre);in.mouse=false;in.dx=0.0f;
    inputstub::keys[VK_RBUTTON]=true;MapCommandFrame(in,centre);inputstub::keys[VK_RBUTTON]=false;MapCommandFrame(in,centre);
    Check(marked==foe && squadOrders==2 && squadGot.order==Order::focus,"the right button on an enemy marks it and the squad focuses on it");
    // On foot: the point goes to the selection kept from the map.
    const float at[3]={50.0f,2.0f,-80.0f};groundReady=true;
    Check(MapCommandGuardAt(at)==1 && squadOrders==3 && squadGot.order==Order::guard && squadGot.at[0]==50.0f &&
          squadGot.at[2]==-80.0f,"the mark key's point: the selected squad guards it");
    game.sel.Clear();
    Check(MapCommandGuardAt(at)==-1 && squadOrders==3,"the mark key's point with nothing selected: no order");
    squadOn=false;stubEnemyCount=0;groundReady=false;ResetMapCommands();
    Check(At<long>(foeCtrl,0xC)==1,"map reset balances both hover and press weak references");
}

void MarkLifetimeAndConfig() noexcept {
    auto* foe=static_cast<unsigned char*>(VirtualAlloc(nullptr,4096,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
    Check(foe!=nullptr,"allocate a hover target");
    if(!foe)return;
    unsigned char control[0x10]{},replacement[0x10]{};
    const float vp[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    MapCmdInput in{};in.front=true;in.eye[1]=100.0f;
    float centre[3]{};
    for(int scenario=0;scenario<8;++scenario) {
        ResetMapCommands();view=View{};config=Config{};marked=nullptr;markCalls=0;
        std::memset(inputstub::keys,0,sizeof(inputstub::keys));
        std::memset(foe,0,4096);Put<void*>(foe,kSelfCtrl,control);Put<long>(control,8,1);Put<long>(replacement,8,1);
        Put<long>(control,0xC,1);Put<long>(replacement,0xC,1);
        stubEnemies[0]=StubEnemy{foe,{0,0,0.5f}};stubEnemyCount=1;
        MapCommandView(vp,1280,720);MapCommandFrame(in,centre);
        // The captured pointer predates the next update. Removal, identity reuse and toggling settings all fit in one frame.
        DWORD protect=0;
        if(scenario==0)Put<void*>(foe,kSelfCtrl,replacement);
        if(scenario==1)foe[kDead]=1;
        if(scenario==2)foe[0x18]=4;
        if(scenario==3)Put<long>(control,8,0);
        if(scenario==4)Check(VirtualProtect(foe,4096,PAGE_NOACCESS,&protect)!=FALSE,"protect a removed hover target");
        if(scenario==5)config.npcMarkKey=0;   // the Q mark off (it no longer hangs on the custom NPC AI: qmark.h)
        if(scenario==6)config.enabled=false;
        if(scenario==7) {
            game.sel.Add(squadObj);
            SuspendMapCommands();
            Check(game.sel.Has(squadObj),"closing the map preserves the selected units");
            MapCommandReadout read{};
            Check(!PlayerMapCommands(&read) && !view.at,"closing discards its readout and previous view immediately");
        }
        stubEnemyCount=0;
        inputstub::keys[VK_RBUTTON]=true;MapCommandFrame(in,centre);inputstub::keys[VK_RBUTTON]=false;
        Check(!game.hover,"invalid or disabled hover is dropped before the press");
        MapCommandFrame(in,centre);
        Check(markCalls==0 && !marked,"invalid or disabled hover cannot mark a replacement or removed enemy");
        Check(At<long>(control,0xC)==1,"discarded hover releases its original control block");
        if(scenario==4){DWORD ignored=0;VirtualProtect(foe,4096,protect,&ignored);}
    }
    // Revalidate after the press was latched too: the target can disappear before dispatch in this frame.
    ResetMapCommands();view=View{};config=Config{};marked=nullptr;markCalls=0;
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));
    Put<void*>(foe,kSelfCtrl,control);Put<long>(control,8,1);Put<long>(control,0xC,1);
    stubEnemies[0]=StubEnemy{foe,{0,0,0.5f}};stubEnemyCount=1;
    MapCommandView(vp,1280,720);MapCommandFrame(in,centre);
    squadOn=true;Put<void*>(squadObj,kSelfCtrl,squadCtrl);MapCommandFrame(in,centre);
    game.sel.Add(squadObj);game.selected[0]=ObjRef::Of(squadObj);
    inputstub::keys[VK_RBUTTON]=true;MapCommandFrame(in,centre);
    Check(game.rpressing,"live target press is latched");
    Put<void*>(foe,kSelfCtrl,replacement);stubEnemyCount=0;
    inputstub::keys[VK_RBUTTON]=false;MapCommandFrame(in,centre);
    squadOn=false;
    Check(!markCalls,"replacement after latching is not marked");

    // With the Q mark off (the plugin off, or NpcMarkKey=0), even a current registry entry must not be offered as Q/H's
    // target. (The custom NPC AI off no longer turns it off: the Q mark replaces the stock spot, qmark.h.)
    for(bool keyOff:{false,true}) {
        ResetMapCommands();view=View{};config=Config{};marked=nullptr;markCalls=0;
        std::memset(inputstub::keys,0,sizeof(inputstub::keys));
        config.customNpcAi=false;config.enabled=keyOff;config.npcMarkKey=keyOff ? 0 : 0x51;
        stubEnemyCount=1;
        MapCommandView(vp,1280,720);MapCommandFrame(in,centre);
        inputstub::keys[VK_RBUTTON]=true;MapCommandFrame(in,centre);
        Check(!game.hover,"disabled NPC marking offers no enemy to the right button");
        inputstub::keys[VK_RBUTTON]=false;MapCommandFrame(in,centre);
        MapCommandReadout read{};
        Check(PlayerMapCommands(&read) && !read.hover && !markCalls,"disabled marking exposes no target or action");
    }
    config=Config{};std::memset(inputstub::keys,0,sizeof(inputstub::keys));stubEnemyCount=0;ResetMapCommands();
    VirtualFree(foe,0,MEM_RELEASE);
}
void CameraIsolation() noexcept {
    maphud::Record r{};int first=0,second=0;unsigned char shown=1;
    maphud::Step(r,&first,1,true,&shown);
    Check(maphud::Hides(r,&first,1),"owning camera follower gauge hidden");
    Check(!maphud::Hides(r,&second,1),"other split-screen camera follower gauge preserved");
    Check(!maphud::Hides(r,&first,2),"old mission hold cannot hide new mission gauge");
    maphud::Step(r,&first,1,false,&shown);
    Check(!maphud::Hides(r,&first,1),"closing map restores owning camera follower gauge");
}
// The pad among the map's buttons: X held takes the focus there, the D-pad goes by where they stand, A presses the one in
// focus and no other, B and Esc leave it alone; an armed point hands A back to the map.
void PadButtons() noexcept {
    ResetMapCommands();view=View{};config=Config{};supportCalls=0;
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));
    const float vp[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    MapCommandView(vp,1280,720);
    MapCmdInput in{};in.front=true;in.usingPad=true;in.pad=true;in.eye[1]=100.0f;in.look[0]=80;in.look[2]=120;
    float centre[3]{};
    const float rects[8]={10,100,110,140, 10,150,110,190};const int entries[2]={1,0};
    const auto frame=[&](WORD b){in.buttons=b;MapCommandView(vp,1280,720);MapCommandFrame(in,centre);};
    const auto pad=[&](WORD b){frame(b);frame(0);};
    frame(0);frame(0);
    MapCommandSupportButtons(rects,entries,2);
    frame(XINPUT_GAMEPAD_X);
    Check(!game.padUi,"X just down: the map still has the pad");
    game.padX.since-=700;frame(XINPUT_GAMEPAD_X);frame(0);
    MapCommandReadout r{};
    Check(game.padUi && MapPadOnButtons() && MapPlaceHoldsPad() && PlayerMapCommands(&r) && r.padUi && r.pointer,"X held: the focus among the buttons");
    const float first=r.focus[1];
    pad(first<120.0f ? XINPUT_GAMEPAD_DPAD_DOWN : XINPUT_GAMEPAD_DPAD_UP);
    Check(PlayerMapCommands(&r) && r.padUi && r.focus[1]!=first && !supportCalls && game.armedSupport<0,"the D-pad moves it, nothing pressed");
    if(r.focus[1]<120.0f)pad(XINPUT_GAMEPAD_DPAD_DOWN);
    pad(XINPUT_GAMEPAD_DPAD_DOWN);
    Check(PlayerMapCommands(&r) && r.focus[1]==150.0f,"down at the lowest button: it stays there");
    pad(XINPUT_GAMEPAD_A);
    Check(game.armedSupport==0 && !supportCalls && !MapPadOnButtons() && MapPadArmed(),"A presses that button alone: its support armed, the pad back on the map");
    pad(XINPUT_GAMEPAD_B);
    Check(game.armedSupport<0 && !supportCalls,"B leaves the arming");
    frame(XINPUT_GAMEPAD_X);game.padX.since-=700;frame(XINPUT_GAMEPAD_X);frame(0);
    Check(game.padUi,"X held again: among the buttons");
    pad(XINPUT_GAMEPAD_B);
    Check(!game.padUi && !MapPlaceHoldsPad(),"B leaves them");
    frame(XINPUT_GAMEPAD_X);game.padX.since-=700;frame(XINPUT_GAMEPAD_X);frame(0);
    Check(MapCommandEscape() && !MapCommandEscape(),"Esc leaves them once, then it is the map's");
    // X held is the way out as well as in, once a hold; tapped among the buttons it chooses no unit and leaves nothing.
    const auto hold=[&]{frame(XINPUT_GAMEPAD_X);game.padX.since-=700;frame(XINPUT_GAMEPAD_X);const bool on=game.padUi;frame(XINPUT_GAMEPAD_X);
        Check(game.padUi==on,"X still held: it does not turn back");frame(0);Check(game.padUi==on,"let go: as the hold left it");};
    hold();Check(game.padUi,"X held: in");
    const int picked=game.supportPick;
    pad(XINPUT_GAMEPAD_X);Check(game.padUi && game.supportPick==picked,"X tapped among the buttons: nothing");
    hold();Check(!game.padUi && !MapPlaceHoldsPad(),"X held again: out, the pad the map's");
    // A on a support arms it; still down, let go, and the frames after place nothing: only a new press does.
    hold();
    frame(XINPUT_GAMEPAD_A);
    Check(game.armedSupport>=0 && !game.padUi && !supportCalls,"A down: armed, not placed");
    for(int i=0;i<5;++i)frame(XINPUT_GAMEPAD_A);
    Check(!supportCalls && game.armedSupport>=0,"A still down: not placed");
    frame(0);frame(0);
    Check(!supportCalls && game.armedSupport>=0,"A let go: not placed");
    pad(XINPUT_GAMEPAD_A);
    Check(supportCalls==1 && game.armedSupport<0,"A pressed again: placed, once");
    supportCalls=0;
    // One layer a press, by B and by Esc: the menu, the armed point, the focus, then the map's own.
    for(const bool esc:{false,true}) {
        const auto back=[&]{ if(esc)return MapCommandEscape();pad(XINPUT_GAMEPAD_B);return true; };
        hold();
        game.dismountMenu=true;frame(0);
        Check(back() && !game.dismountMenu && game.padUi,"the menu first, the focus stays");
        Check(back() && !game.padUi,"then the focus");
        hold();pad(XINPUT_GAMEPAD_A);
        Check(game.armedSupport>=0,"armed");
        Check(back() && game.armedSupport<0 && !game.padUi && !supportCalls,"the armed point, nothing placed");
        if(esc)Check(!MapCommandEscape(),"then Esc is the map's");
        else Check(!MapPlaceHoldsPad() && !MapPadOnButtons(),"then B is the map's");
    }
    MapCommandSupportButtons(nullptr,nullptr,0);ResetMapCommands();
}
void SupportInput() noexcept {
    ResetMapCommands();view=View{};config=Config{};supportCalls=0;supportChosen=-1;
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));
    MapCmdInput in{};in.front=true;in.usingPad=true;in.eye[1]=100.0f;in.look[0]=80;in.look[2]=120;
    float centre[3]{};MapCommandFrame(in,centre);
    inputstub::keys[VK_OEM_6]=true;MapCommandFrame(in,centre);
    Check(game.supportPick==1 && !supportCalls,"catalog choice does not dispatch a unit");
    MapCommandFrame(in,centre);Check(game.supportPick==1,"holding next advances once");
    inputstub::keys[VK_OEM_6]=false;inputstub::keys['T']=true;MapCommandFrame(in,centre);
    Check(game.armedSupport==1 && !supportCalls,"T (FIRE MISSION) arms the chosen support, nothing called yet");
    MapCommandFrame(in,centre);Check(game.armedSupport==1,"T held: armed once, not toggled every frame");
    inputstub::keys['T']=false;MapCommandFrame(in,centre);
    // Its point's click: the left button with the mouse, the pad's A at the screen's centre (no view here: the pad's).
    Check(MapPlaceHoldsPad(),"T armed: the pad's A / B are the arming's (the map's centring and shutting wait)");
    in.pad=true;
    const auto pad=[&](WORD b){in.buttons=b;MapCommandFrame(in,centre);in.buttons=0;MapCommandFrame(in,centre);};
    pad(XINPUT_GAMEPAD_A);
    Check(supportCalls==1 && supportChosen==1 && std::fabs(supportTarget[0]-80)<0.01f && std::fabs(supportTarget[2]-120)<0.01f,
          "armed, the pad's A dispatches it to the map ground at the screen's centre without selected units");
    MapCommandFrame(in,centre);Check(supportCalls==1 && game.armedSupport<0 && !MapPlaceHoldsPad(),"called once, disarmed, A the map's again");
    inputstub::keys['T']=true;MapCommandFrame(in,centre);inputstub::keys['T']=false;MapCommandFrame(in,centre);
    pad(XINPUT_GAMEPAD_B);
    Check(supportCalls==1 && game.armedSupport<0,"the pad's B: the arming left, nothing called");
    in.pad=false;
    MapCommandReadout read{};
    Check(PlayerMapCommands(&read) && read.supports==3 && read.support[1].name[0] && read.supportPick==1 && read.noteFresh,
          "the catalog, its pick and the support result published for the HUD's bar");
    game.armedSupport=2;SuspendMapCommands();Check(game.armedSupport<0,"closing map cancels pending support placement");
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));ResetMapCommands();
}
void UiCaptureAndSnapshots() noexcept {
    ResetMapCommands();view=View{};config=Config{};
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));squadOn=true;payloadRequests=0;
    Put<void*>(squadObj,kSelfCtrl,squadCtrl);
    MapCmdInput in{};in.front=true;in.mouse=true;in.eye[1]=100;float centre[3]{};
    const float vp[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    MapCommandView(vp,1280,720);MapCommandFrame(in,centre);
    const float panel[4]={500,300,900,500},row[4]={600,340,680,380};
    MapCommandUiPanels(panel,1);ObjRef identity=ObjRef::Of(squadObj);MapCommandSquadButtons(row,&identity,1);
    inputstub::keys[VK_CONTROL]=true;inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);
    Check(MapCommandPointerCaptured() && !MapCommandBoxing(),"Ctrl-left begun on a squad row captures UI instead of drawing a map box");
    inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);
    Check(game.sel.Has(squadObj) && !MapCommandPointerCaptured(),"click selects the published squad identity and releases capture");
    inputstub::keys[VK_CONTROL]=false;game.sel.Clear();RememberSelection(game);
    inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);
    unsigned char replacement[0x10]{};Put<void*>(squadObj,kSelfCtrl,replacement);
    inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);
    Check(!game.sel.n,"a rendered row cannot select a replacement at a recycled address");
    Put<void*>(squadObj,kSelfCtrl,squadCtrl);MapCommandSquadButtons(nullptr,nullptr,0);
    const int entry=3;MapCommandPayloadButtons(row,77,2,&entry,1);
    inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);
    Check(payloadRequests==1 && payloadToken==77 && payloadSeat==2 && payloadEntry==3 && !game.sel.n,
        "payload click submits the exact rendered token/seat/entry and never selects a world object");
    inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);
    MapCommandPayloadButtons(row,78,2,&entry,1);inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);
    Check(payloadRequests==1,"payload topology changing during a click cancels the old hitbox action");
    inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);in.front=false;MapCommandFrame(in,centre);
    Check(payloadRequests==1 && !game.uiLeft,"losing foreground cancels UI press instead of treating it as a click release");
    in.front=true;MapCommandFrame(in,centre);
    Check(MapCommandPointerCaptured(),"restored foreground suppresses the old held gesture until release");
    inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);
    Check(payloadRequests==1,"foreground restoration cannot replay a cancelled press");
    inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);view.at=0;MapCommandFrame(in,centre);
    MapCommandView(vp,1280,720);MapCommandFrame(in,centre);
    inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);
    Check(payloadRequests==1,"stale rendered view cancels an in-progress click even when the same token returns");
    MapCommandView(vp,1920,1080);
    Check(!view.buttons && !view.squads && !view.payloads && !view.panels,"viewport resize invalidates every old-layout hitbox before new panels are published");
    MapCommandView(vp,1280,720);MapCommandUiPanels(panel,1);MapCommandPayloadButtons(row,78,2,&entry,1);
    inputstub::keys[VK_RBUTTON]=true;MapCommandFrame(in,centre);
    Check(MapCommandPointerCaptured(),"right press on panel captures camera turning");
    in.dx=700;MapCommandFrame(in,centre);in.dx=0;
    Check(MapCommandPointerCaptured() && game.pointer.x>900,"UI capture keeps a free pointer and stays captured outside the panel");
    inputstub::keys[VK_RBUTTON]=false;MapCommandFrame(in,centre);
    Check(!MapCommandPointerCaptured(),"right release ends its capture");
    in.dx=(550-game.pointer.x)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=0;
    game.armedOrder=true;game.armed=Order::guard;inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);
    inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);
    Check(game.armedOrder && !game.armedClick,"inert panel background does not consume the armed world's guard destination");
    inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);SuspendMapCommands();
    Check(!MapCommandPointerCaptured() && !view.squads && !view.payloads && !view.panels,"closing map drops captures and all stale UI snapshots");
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));squadOn=false;ResetMapCommands();
}
// The test range's 「摆放」 panel (range_place.h) through the production frame: keys, the mouse on its rows and the map, a
// pad, online, and a mission without it.
void PlacePanel() noexcept {
    using debugspawn::Category;using debugspawn::RowOf;
    ResetMapCommands();view=View{};config=Config{};placeCalls=0;placeRowStub=-1;mapOnline=false;
    placeStateStub=debugspawn::RowState::ready;supportCalls=0;
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));
    MapCmdInput in{};in.front=true;in.usingPad=true;in.eye[1]=100.0f;in.look[0]=80;in.look[2]=120;float centre[3]{};
    const auto tap=[&](int key){inputstub::keys[key]=true;MapCommandFrame(in,centre);inputstub::keys[key]=false;MapCommandFrame(in,centre);};
    // Not the range's mission: none of it, the map's keys and the pad's A / B as they were.
    placeOnStub=false;
    MapCommandFrame(in,centre);tap(VK_OEM_PERIOD);tap(VK_RETURN);
    MapCommandReadout r{};
    Check(PlayerMapCommands(&r) && !r.placeOn && !game.place.open && !placeCalls && !MapPlaceHoldsPad(),"another mission: no place panel at all");
    tap(VK_OEM_COMMA);tap(VK_OEM_2);tap(VK_BACK);
    Check(in.usingPad,"another mission: , . / Enter Backspace are not read (the pad stays the input)");
    // The range: , . / open and move it, Enter places the picked row at the point (the screen's centre here: no view).
    placeOnStub=true;
    tap(VK_OEM_PERIOD);
    Check(game.place.open && game.place.pick[0]==0 && PlayerMapCommands(&r) && r.placeOn && r.placeOpen,"the first key opens it, moving nothing");
    tap(VK_OEM_PERIOD);tap(VK_OEM_PERIOD);
    Check(game.place.pick[0]==2,"then . moves down the rows");
    tap(VK_OEM_2);
    Check(game.place.category==1 && PlayerMapCommands(&r) && r.placeCategory==1,"/ the next category");
    tap(VK_RETURN);
    Check(placeCalls==1 && placeRowStub==RowOf(Category::ours,0) && std::fabs(placeAtStub[0]-80)<0.01f && std::fabs(placeAtStub[2]-120)<0.01f,
          "Enter: the picked row at the map's point");
    MapCommandFrame(in,centre);
    Check(placeCalls==1,"holding nothing: one placed");
    // Online: inputs still navigate the same range panel; only rows without a reliable spawn transaction refuse.
    mapOnline=true;in.usingPad=true;tap(VK_RETURN);tap(VK_OEM_PERIOD);
    Check(placeCalls==1 && PlayerMapCommands(&r) && r.placeOnline && !in.usingPad && game.place.pick[1]==1,
          "online: unsupported vehicle row refuses while keyboard navigation remains available");
    mapOnline=false;in.usingPad=false;
    // A row that is not installed: said so, not made.
    placeStateStub=debugspawn::RowState::missing;tap(VK_RETURN);
    Check(placeCalls==1 && std::wcsstr(game.note,hudtext::Tr(hudtext::Tx::placeMissing)),"a row not installed: said so, not made");
    // A row not loaded this mission (or loading): placing it goes on to PlaceRow, which queues its load and makes it there
    // once loaded (debug_spawn.cpp RequestLoad / LoadTick), instead of refusing with 「未预载」.
    placeStateStub=debugspawn::RowState::notPreloaded;tap(VK_RETURN);
    Check(placeCalls==2,"a row not loaded yet is still placed: its load is queued");
    placeStateStub=debugspawn::RowState::loading;tap(VK_RETURN);
    Check(placeCalls==3,"a row loading takes the newer point");
    placeCalls=1;
    placeStateStub=debugspawn::RowState::ready;
    tap(VK_BACK);
    Check(!game.place.open,"Backspace shuts it");
    // The mouse: a row's click arms it (the support armed before is not), each left click on the map places it, the right
    // button disarms it.
    in.usingPad=false;in.mouse=true;groundReady=true;
    const float vp[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    MapCommandView(vp,1280,720);MapCommandFrame(in,centre);
    const int row=RowOf(Category::enemy41,2);
    const float rect[4]={1000,300,1260,324};
    MapCommandPlaceButtons(rect,&row,1,8);
    game.armedSupport=1;
    in.dx=(1100.0f-game.pointer.x)/(720.0f/1080.0f);in.dy=(312.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=in.dy=0.0f;
    const auto left=[&]{inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);};
    const auto right=[&]{inputstub::keys[VK_RBUTTON]=true;MapCommandFrame(in,centre);inputstub::keys[VK_RBUTTON]=false;MapCommandFrame(in,centre);};
    left();
    Check(game.place.armed==row && game.place.open && game.place.category==static_cast<int>(Category::enemy41) && game.armedSupport<0 &&
          PlayerMapCommands(&r) && r.placeArmed==row && placeCalls==1,"a row's click arms it, the support disarmed, nothing made yet");
    // The wheel over the list scrolls it (map.cpp asks before it zooms); a notch three rows, a fine wheel's parts kept.
    Check(game.place.window==8,"a page is the rows the HUD drew");
    const bool wheeled=MapCommandWheel(-WHEEL_DELTA);MapCommandFrame(in,centre);
    Check(wheeled && game.place.top[game.place.category]==3 && game.place.pick[game.place.category]==3 &&
          PlayerMapCommands(&r) && r.placeTop==3,"a notch toward the user scrolls the list down three rows, the pick kept in view");
    Check(MapCommandWheel(WHEEL_DELTA/2) && game.place.top[game.place.category]==3,"half a notch: taken, not scrolled yet");
    Check(MapCommandWheel(WHEEL_DELTA/2) && game.place.top[game.place.category]==0,"the other half: back up three rows");
    in.dx=(300.0f-game.pointer.x)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=0.0f;
    Check(!MapCommandWheel(-WHEEL_DELTA) && game.place.top[game.place.category]==0,"off the list the wheel is the map's zoom");
    // The legend's title and the PVP title fold by a click (never by the pointer passing over them).
    const float legend[4]={1000,600,1260,628};
    MapCommandLegendButton(legend);
    const bool legendWas=MapLegendOpen();
    in.dx=(1100.0f-game.pointer.x)/(720.0f/1080.0f);in.dy=(614.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=in.dy=0.0f;
    Check(MapLegendOpen()==legendWas,"the pointer over the legend's title does not open it");
    left();
    Check(MapLegendOpen()!=legendWas && placeCalls==1,"a click on it does, and places nothing");
    left();
    Check(MapLegendOpen()==legendWas,"another click folds it");
    MapCommandLegendButton(nullptr);
    in.dx=(1100.0f-game.pointer.x)/(720.0f/1080.0f);in.dy=(312.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=in.dy=0.0f;
    MapCommandPlaceButtons(nullptr,nullptr,0,0);
    in.dx=(500.0f-game.pointer.x)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=0.0f;
    left();left();
    Check(placeCalls==3 && placeRowStub==row && game.place.armed==row && !supportCalls,"armed: each left click on the map places one, still armed");
    right();
    Check(game.place.armed<0 && placeCalls==3,"the right button disarms it, makes nothing");
    left();
    Check(placeCalls==3,"disarmed: a left click on the map is the map's");
    // A pad: the D-pad opens and moves it, A places at the centre, B shuts it; the map's A / B wait until both are let go.
    in.usingPad=true;in.mouse=false;in.pad=true;
    game.place.open=false;MapCommandFrame(in,centre);
    const auto pad=[&](WORD b){in.buttons=b;MapCommandFrame(in,centre);in.buttons=0;MapCommandFrame(in,centre);};
    pad(XINPUT_GAMEPAD_DPAD_DOWN);
    Check(game.place.open && MapPlaceHoldsPad(),"the D-pad opens it; the pad's A / B are the panel's");
    pad(XINPUT_GAMEPAD_DPAD_RIGHT);
    Check(game.place.category==static_cast<int>(Category::enemy41)+1,"right: the next category");
    pad(XINPUT_GAMEPAD_A);
    Check(placeCalls==4 && std::fabs(placeAtStub[0]-80)<0.01f,"A places the picked row at the screen's centre");
    in.buttons=XINPUT_GAMEPAD_B;MapCommandFrame(in,centre);
    Check(!game.place.open && MapPlaceHoldsPad(),"B shuts it; while B is still held the map's B waits (it would close the map)");
    in.buttons=0;MapCommandFrame(in,centre);
    Check(!MapPlaceHoldsPad(),"let go: the pad's A / B are the map's again");
    pad(XINPUT_GAMEPAD_A);
    Check(placeCalls==4,"shut: A is the map's (centre on the player), nothing placed");
    mapOnline=true;game.place.open=true;game.place.category=static_cast<int>(Category::enemy);game.place.pick[game.place.category]=0;
    pad(XINPUT_GAMEPAD_A);
    Check(placeCalls==5 && debugspawn::kEntries[placeRowStub].how==debugspawn::How::enemy,
        "online A places a preloaded enemy through the same range request boundary");
    game.place.category=static_cast<int>(Category::vehicle);game.place.pick[game.place.category]=0;
    pad(XINPUT_GAMEPAD_A);
    Check(placeCalls==5 && std::wcsstr(game.note,hudtext::Tr(hudtext::Tx::placeOnline)),
        "online unsupported vehicle keeps a concrete refusal without invoking local creation");
    mapOnline=false;
    game.place.armed=row;SuspendMapCommands();
    Check(game.place.armed<0 && !MapPlaceHoldsPad(),"closing the map disarms it");
    in.pad=false;placeOnStub=false;groundReady=false;
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));ResetMapCommands();
}
// Only the units that take orders are picked (the user, 2026-10-09: "总有一些我不能指挥的"; "坦克上的…框选的时候应该去重"):
// Ctrl+A passes over a script's squad and a riding one; a script's squad is not selectable at all (the user, 2026-11-27:
// 「干脆让脚本控制的不能选中得了」): its mark takes no click, its row (one drawn before it turned scripted) picks nothing and
// says nothing, a selected squad a script takes over leaves the selection; a riding squad's row still picks it (for its
// dismount), and the log of a refused order counts why per unit.
void PickOnlyCommandable() noexcept {
    ResetMapCommands();view=View{};config=Config{};
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));squadOn=true;squadLocked=true;squadRiding=false;
    Put<void*>(squadObj,kSelfCtrl,squadCtrl);
    MapCmdInput in{};in.front=true;in.mouse=true;in.eye[1]=100.0f;float centre[3]{};
    const float vp[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    MapCommandView(vp,1280,720);MapCommandFrame(in,centre);
    // Ctrl+A (Tab is Broken Arrow's sub-selection now: the kinds within the selection, never a unit outside it).
    const auto tab=[&]{inputstub::keys[VK_CONTROL]=inputstub::keys['A']=true;MapCommandFrame(in,centre);
                       inputstub::keys[VK_CONTROL]=inputstub::keys['A']=false;MapCommandFrame(in,centre);};
    tab();
    MapCommandReadout r{};
    Check(!game.sel.n && PlayerMapCommands(&r) && r.count==1 && r.pickable==0,"Ctrl+A passes over a script's squad (shown, not picked)");
    const float panel[4]={500,300,900,500},row[4]={600,340,680,380};
    MapCommandUiPanels(panel,1);ObjRef identity=ObjRef::Of(squadObj);MapCommandSquadButtons(row,&identity,1);
    inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);
    Check(!game.sel.n && std::wcscmp(game.note,CommandFailureText(NpcCommandReason::scripted))!=0,
          "a script's squad's row: not selected, no takeover note");
    {
        mapcmd::Mark marks[kCmdUnits];const int n=Marks(game,view,marks);
        Check(n==1 && !marks[0].on && !marks[0].pick,"a script's squad has no mark to click");
    }
    squadLocked=false;squadRiding=true;
    inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);
    Check(game.sel.Has(squadObj),"a riding squad's row picks it (its dismount)");
    game.sel.Clear();RememberSelection(game);MapCommandSquadButtons(nullptr,nullptr,0);MapCommandUiPanels(nullptr,0);
    tab();
    Check(!game.sel.n,"Ctrl+A passes over a riding squad (its vehicle is the unit)");
    squadRiding=false;tab();
    Check(game.sel.Has(squadObj),"Ctrl+A picks a squad on foot that takes orders");
    squadLocked=true;MapCommandFrame(in,centre);
    Check(!game.sel.n,"a selected squad a script takes over leaves the selection");
    squadLocked=false;tab();
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));squadOn=false;ResetMapCommands();
}
// The formation button opens a menu of the shapes (the user, 2026-10-09: "这个编队应该点击以后展开选择里面的东西"; before,
// each click stepped to the next shape): a guarding squad selected, its defences offered with its own lit; a row's
// click sets that shape and closes the menu; the right button closes it with no order; T still steps through.
void FormationMenu() noexcept {
    ResetMapCommands();view=View{};config=Config{};
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));squadOn=true;squadLocked=squadRiding=false;
    Put<void*>(squadObj,kSelfCtrl,squadCtrl);guardLeader=squadObj;guardSet=marchSet=-1;squadOrders=0;guardCalls=marchCalls=0;
    MapCmdInput in{};in.front=true;in.mouse=true;in.eye[1]=100.0f;float centre[3]{};
    const float vp[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    MapCommandView(vp,1280,720);MapCommandFrame(in,centre);
    game.sel.Add(squadObj);game.selected[0]=ObjRef::Of(squadObj);
    const float button[4]={600,340,680,380};const int id=static_cast<int>(mapbtn::Id::formation);
    MapCommandButtons(button,&id,1);
    const auto click=[&]{inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);};
    click();
    MapCommandReadout r{};
    Check(PlayerMapCommands(&r) && r.formationMenu && r.formationGuard && !r.formationMarch && r.formationGuardShape==10 && guardCalls==0,
          "the formation button opens its menu: the guarding squad's defences, its own lit, nothing cycled");
    const float rows[8]={600,250,760,276, 600,280,760,306};const int entries[2]={mapbtn::MenuEntry(true,1),mapbtn::MenuEntry(true,5)};
    MapCommandFormationButtons(rows,entries,2);
    in.dy=(293.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dy=0.0f;
    click();
    Check(guardSet==5 && !game.formationMenu && game.sel.Has(squadObj) && squadOrders==0,"a menu row: that defence set, the menu closed, the selection kept");
    MapCommandFormationButtons(nullptr,nullptr,0);
    in.dy=(360.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dy=0.0f;
    click();
    Check(game.formationMenu,"opened again");
    inputstub::keys[VK_RBUTTON]=true;MapCommandFrame(in,centre);inputstub::keys[VK_RBUTTON]=false;MapCommandFrame(in,centre);
    Check(!game.formationMenu && squadOrders==0,"the right button closes the menu, no move given");
    click();
    game.sel.Clear();RememberSelection(game);MapCommandFrame(in,centre);
    Check(!game.formationMenu,"no squad selected: the menu closes");
    MapCommandButtons(nullptr,nullptr,0);
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));squadOn=false;guardLeader=nullptr;ResetMapCommands();
}
// RTS (the user, 2026-10-09): the right button let go on the map without a drag moves the selection there, on an enemy
// attacks it; a right drag (the map's turn) gives nothing; Z attack-moves; an armed move button takes the next left
// click, the right button cancels it; a support row arms its call for the next left click. A squad seated in a vehicle
// is offered no recruitment and takes no point order.
void RtsClicks() noexcept {
    ResetMapCommands();view=View{};config=Config{};groundReady=true;
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));
    squadOn=true;squadOrders=0;squadGot={};marked=nullptr;markCalls=0;stubEnemyCount=0;
    Put<void*>(squadObj,kSelfCtrl,squadCtrl);
    MapCmdInput in{};in.front=true;in.mouse=true;in.eye[1]=100.0f;float centre[3]{};
    const float vp[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    MapCommandView(vp,1280,720);MapCommandFrame(in,centre);
    game.sel.Add(squadObj);game.selected[0]=ObjRef::Of(squadObj);
    const auto right=[&]{inputstub::keys[VK_RBUTTON]=true;MapCommandFrame(in,centre);inputstub::keys[VK_RBUTTON]=false;MapCommandFrame(in,centre);};
    right();
    Check(squadOrders==1 && squadGot.order==Order::move,"right click on the ground: the selection moves there");
    inputstub::keys[VK_RBUTTON]=true;MapCommandFrame(in,centre);
    in.dx=40.0f;MapCommandFrame(in,centre);in.dx=0.0f;   // a right drag too short for a line (mapcmd_logic.h kLineDragLeast)
    inputstub::keys[VK_RBUTTON]=false;MapCommandFrame(in,centre);
    Check(squadOrders==1,"a right drag too short to lay a line, and no click: no order");
    unsigned char foe[0x400]{},foeCtrl[0x10]{};
    Put<void*>(foe,kSelfCtrl,foeCtrl);Put<long>(foeCtrl,8,1);Put<long>(foeCtrl,0xC,1);
    // The pointer is at x 1280/2 + 40 * (720/1080) px now: an enemy under it.
    const float px=(game.pointer.x-640.0f)/640.0f,py=(360.0f-game.pointer.y)/360.0f;
    stubEnemies[0]=StubEnemy{foe,{px,py,0.5f}};stubEnemyCount=1;
    MapCommandFrame(in,centre);
    right();
    Check(squadOrders==2 && squadGot.order==Order::focus && marked==foe,"right click on an enemy: marked and attacked");
    stubEnemyCount=0;MapCommandFrame(in,centre);npcmark::Assign(game.hover,{});
    const auto left=[&]{inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);};
    // Q (Broken Arrow's ATTACK-MOVE): armed, the next left click its point.
    inputstub::keys['Q']=true;MapCommandFrame(in,centre);inputstub::keys['Q']=false;MapCommandFrame(in,centre);
    Check(game.armedOrder && game.armed==Order::attackMove && squadOrders==2,"Q arms an attack-move, nothing given yet");
    left();
    Check(squadOrders==3 && squadGot.order==Order::attackMove && !game.armedOrder,"Q, then a left click: an attack-move there");
    // F (FAST MOVE) retired (2026-11-27: a move judges its own pace): F arms nothing and gives nothing (a left click
    // after it would be a plain one: the ground's, clearing the selection).
    inputstub::keys['F']=true;MapCommandFrame(in,centre);inputstub::keys['F']=false;MapCommandFrame(in,centre);
    Check(!game.armedOrder && squadOrders==3 && game.sel.Has(squadObj),"F arms nothing, gives nothing (FAST MOVE retired)");
    const float rect[4]={1100,600,1180,640};const int id=static_cast<int>(mapbtn::Id::move);
    MapCommandButtons(rect,&id,1);
    const float back=game.pointer.x;
    in.dx=(1140.0f-game.pointer.x)/(720.0f/1080.0f);in.dy=(620.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=in.dy=0.0f;
    left();
    Check(game.armedOrder && game.armed==Order::move && squadOrders==3,"the move button arms the next left click");
    right();
    Check(!game.armedOrder && squadOrders==3,"the right button cancels the armed move, gives no order");
    left();
    in.dx=(back-game.pointer.x)/(720.0f/1080.0f);in.dy=(300.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=in.dy=0.0f;
    left();
    Check(squadOrders==4 && squadGot.order==Order::move && !game.armedOrder && game.sel.Has(squadObj),
          "armed, a left click on the ground is the move's point; the selection kept");
    // The support bar: a row's click arms that call (published), the next left click on the map calls it there.
    supportCalls=0;supportChosen=-1;
    const float rows[8]={20,200,240,226, 20,230,240,256};const int entries[2]={0,2};
    MapCommandSupportButtons(rows,entries,2);
    in.dx=(100.0f-game.pointer.x)/(720.0f/1080.0f);in.dy=(243.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=in.dy=0.0f;
    left();
    MapCommandReadout r{};
    Check(game.armedSupport==2 && PlayerMapCommands(&r) && r.supportArmed==2 && !supportCalls,"a support row arms its call, nothing called yet");
    left();
    Check(game.armedSupport<0 && !supportCalls,"its row again: disarmed");
    left();
    in.dx=(640.0f-game.pointer.x)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=0.0f;
    left();
    Check(supportCalls==1 && supportChosen==2 && game.armedSupport<0 && game.sel.Has(squadObj),
          "armed, a left click on the map calls that support there, the selection kept");
    Check(supportLoad.count==0,"a support with no seats is called with no composed load");
    // One the mission forbids (the user, 2026-10-14: underground only soldiers): published dimmed, its click says why and
    // arms nothing, so no map click can call it.
    {
        forbiddenEntry=2;supportCalls=0;
        MapCommandSupportButtons(rows,entries,2);
        in.dx=(100.0f-game.pointer.x)/(720.0f/1080.0f);in.dy=(243.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);
        in.dx=in.dy=0.0f;
        left();
        MapCommandReadout rf{};
        Check(game.armedSupport<0 && PlayerMapCommands(&rf) && !rf.support[2].allowed && rf.support[0].allowed &&
              std::wcsstr(game.note,L"underground") && !supportCalls,"a support the mission forbids: dimmed, its click says why, not armed");
        forbiddenEntry=-1;
    }
    // The composition panel (the user, 2026-10-09: "支援栏是断剑那种，先点载具，然后选里面的人并且可以点多次，直到座位满"; a click a
    // whole squad): a support with seats (the stub's entry 1: eight) armed opens it from its preset (one squad); a kind's
    // click adds a squad, none past the seats; a squad's click takes it out; the left click on the map sends the load.
    {
        const float row1[4]={20,200,240,226};const int entry1=1;
        supportCalls=0;supportLoad=SupportLoadout{};
        MapCommandSupportButtons(row1,&entry1,1);
        in.dx=(100.0f-game.pointer.x)/(720.0f/1080.0f);in.dy=(213.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=in.dy=0.0f;
        left();
        MapCommandReadout rc{};
        Check(game.armedSupport==1 && game.composeEntry==1 && PlayerMapCommands(&rc) && rc.composeEntry==1 && rc.composeSeats==8 &&
              rc.compose.count==4 && rc.compose.soldier[0]==SupportWeapon::sniper,"armed, a support with seats opens its composition from its preset");
        // The panel as drawn: a squad place, a Fencer cannon kind.
        const float hits[8]={900,400,980,422, 900,460,950,482};
        const int codes[2]={mapbtn::ComposeSquadCode(0),static_cast<int>(SupportWeapon::fencerCannon)};
        MapCommandSupportButtons(row1,&entry1,1);MapCommandComposeButtons(hits,codes,2);
        in.dx=(925.0f-game.pointer.x)/(720.0f/1080.0f);in.dy=(471.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=in.dy=0.0f;
        left();
        Check(game.compose.count==8 && game.compose.soldier[4]==SupportWeapon::fencerCannon && game.armedSupport==1 && !supportCalls,
              "a kind's click adds a squad of it; still armed, nothing called");
        left();
        Check(game.compose.count==8,"no room for a third squad: unchanged");
        in.dx=(940.0f-game.pointer.x)/(720.0f/1080.0f);in.dy=(411.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=in.dy=0.0f;
        left();
        Check(game.compose.count==4 && game.compose.soldier[0]==SupportWeapon::fencerCannon,"a squad's click takes it out, the next moves up");
        supportCalls=0;
        in.dx=(640.0f-game.pointer.x)/(720.0f/1080.0f);in.dy=(560.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=in.dy=0.0f;
        left();
        Check(supportCalls==1 && supportChosen==1 && supportLoad.count==4 && supportLoad.soldier[3]==SupportWeapon::fencerCannon &&
              game.armedSupport<0 && game.composeEntry<0,"the left click on the map sends the composed load; the panel closes");
        MapCommandComposeButtons(nullptr,nullptr,0);
    }
    // The loadout panel (the user, 2026-11-27: 「包括m里面装配东西」): entry 0 (an interceptor hull) armed lists stock (set
    // now) and the interceptor variants the installer wrote (mod_file), their states; a row's click saves its value as
    // SupportVehicle_INTERCEPTOR (installer menu 8's key), lights it; disarmed, the panel closes.
    {
        static const wchar_t* const kValues[]={L"AAM_M:4,AAM_M:4,AAM_L:2",L"AGM:4,AGM:4,MK82:2"};
        wchar_t files[2][maploadout::kFileMost]{};VehicleLoadout l[2]{};wchar_t why[80]{};
        bool made=true;
        for(int i=0;i<2;++i)made=made && ParseVehicleLoadout(kValues[i],VehicleBody::interceptor,&l[i],why,80) &&
                                 VehicleVariantFile(l[i],files[i],maploadout::kFileMost);
        Check(made,"loadout: the variant files named");
        mod_file::dirs[0].files={L"EDF6VC_REALJET_SUPPORT_INTERCEPTOR.SGO",files[0],L"EDF6VC_LO_FIGHTER_0000000000000001.SGO",files[1]};
        loadoutReadyFile=files[0];loadoutCfg=SupportConfig{};loadoutSaves=0;supportCalls=0;
        const float row0[4]={20,160,240,186};const int entry0=0;
        MapCommandSupportButtons(row0,&entry0,1);
        in.dx=(100.0f-game.pointer.x)/(720.0f/1080.0f);in.dy=(173.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=in.dy=0.0f;
        left();
        MapCommandFrame(in,centre);
        MapCommandReadout rl{};
        Check(game.armedSupport==0 && PlayerMapCommands(&rl) && rl.loadout.entry==0 && rl.loadout.rows==3,"loadout: armed, the panel lists stock and the two interceptor variants");
        Check(rl.loadout.row[0].state==maploadout::State::stock && rl.loadout.row[0].current && !rl.loadout.row[1].current &&
              rl.loadout.row[1].state==maploadout::State::ready && rl.loadout.row[2].state==maploadout::State::next &&
              !std::wcscmp(rl.loadout.row[1].value,kValues[0]),"loadout: stock set now; one preloaded (ready), one the next mission's");
        const float hits[12]={900,300,1180,326, 900,330,1180,356, 900,360,1180,386};const int codes[3]={0,1,2};
        MapCommandSupportButtons(row0,&entry0,1);MapCommandLoadoutButtons(hits,codes,3);
        const int cuesBefore=cuesPlayed;
        in.dx=(1000.0f-game.pointer.x)/(720.0f/1080.0f);in.dy=(343.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=in.dy=0.0f;
        left();
        MapCommandFrame(in,centre);
        Check(loadoutSaves==1 && loadoutSavedKey==L"INTERCEPTOR" && loadoutSavedValue==kValues[0] && game.armedSupport==0 && !supportCalls,
              "loadout: a row's click saves SupportVehicle_INTERCEPTOR; still armed, nothing called");
        Check(PlayerMapCommands(&rl) && rl.loadout.rows==3 && rl.loadout.row[1].current && !rl.loadout.row[0].current &&
              std::wcsstr(game.note,kValues[0]) && cuesPlayed==cuesBefore+1,"loadout: the saved row lit, the note says it, the ack heard");
        MapCommandFrame(in,centre);
        left();   // the lit row again: nothing saved
        Check(loadoutSaves==1,"loadout: the row set now: no save");
        MapCommandLoadoutButtons(nullptr,nullptr,0);
        in.dx=(100.0f-game.pointer.x)/(720.0f/1080.0f);in.dy=(173.0f-game.pointer.y)/(720.0f/1080.0f);MapCommandFrame(in,centre);in.dx=in.dy=0.0f;
        left();   // the row again: disarmed
        MapCommandFrame(in,centre);
        Check(game.armedSupport<0 && PlayerMapCommands(&rl) && rl.loadout.entry<0 && rl.loadout.rows==0,"loadout: disarmed, the panel closes");
        mod_file::dirs[0].files.clear();
    }
    MapCommandSupportButtons(nullptr,nullptr,0);MapCommandButtons(nullptr,nullptr,0);
    // Nothing selected: the right button does nothing.
    game.sel.Clear();RememberSelection(game);right();
    Check(squadOrders==4,"nothing selected: a right click gives no order");
    // A squad seated in a vehicle: no RECRUIT offered, no point order taken; release still is.
    static Game g;g=kNewGame;g.count=1;
    CommandUnit riding{squadObj,"squad",Command{},false,{0,0,0}};riding.riding=true;riding.recruitable=false;
    g.list[0]=Entry{riding,Owner::squad};
    Check(!Takes(g.list[0],Order::recruit) && !Takes(g.list[0],Order::follow) && !Takes(g.list[0],Order::move) &&
          !Takes(g.list[0],Order::guard) && Takes(g.list[0],Order::dismount) && Takes(g.list[0],Order::none),
          "a riding squad: no recruit / follow / point order, dismount and release");
    Check(!Takes(g.list[0],Order::withdraw),"a squad with no transport: no WITHDRAW");
    // Its transport (transport.cpp; the user, 2026-10-09: "卡车之类的运输载具改成断剑那种操作方式"): aboard its own vehicle a
    // squad takes the point orders (it rides there and gets off short of the point) and WITHDRAW when that vehicle is one
    // that leaves (a support vehicle: `withdraws`); still no follow.
    g.list[0].u.transport=true;
    Check(Takes(g.list[0],Order::move) && Takes(g.list[0],Order::attackMove) && Takes(g.list[0],Order::guard) &&
          !Takes(g.list[0],Order::withdraw) && Takes(g.list[0],Order::dismount) && !Takes(g.list[0],Order::follow) &&
          !Takes(g.list[0],Order::recruit),"a riding squad paired with a vehicle no order sends off: point orders, no WITHDRAW");
    g.list[0].u.recruited=true;
    Check(Takes(g.list[0],Order::withdraw),"...recruited: WITHDRAW (its dismissal: the card's only way out of command)");
    g.list[0].u.recruited=false;g.list[0].u.withdraws=true;
    Check(Takes(g.list[0],Order::withdraw),"a squad paired with a support vehicle: WITHDRAW sends it off");
    CommandUnit free{squadObj,"squad",Command{},false,{0,0,0}};free.recruitable=true;g.list[0]=Entry{free,Owner::squad};
    Check(Takes(g.list[0],Order::recruit) && Takes(g.list[0],Order::move) && Takes(g.list[0],Order::attackMove),"a free squad on foot: all of them");
    CommandUnit tank{squadObj,"tank",Command{},false,{0,0,0}};g.list[0]=Entry{tank,Owner::tank};
    Check(Takes(g.list[0],Order::move) && Takes(g.list[0],Order::follow),"a tank can move its post or follow the requester");
    Check(!Takes(g.list[0],Order::withdraw),"WITHDRAW is a squad's order, not a vehicle's");
    Check(!Takes(g.list[0],Order::dismount) && !Takes(g.list[0],Order::dismountAll),"a vehicle carrying no squad: no dismount");
    {   // A vehicle carrying a squad that takes orders (List marks it): its DISMOUNT / ALL OUT are that squad's (the crew's squad
        // is not boxed with its vehicle, so the vehicle is where its crew is told off), given once.
        unsigned char hull[0x100]{};
        static Game v;v=kNewGame;v.count=2;
        CommandUnit crewSquad{squadObj,"crew",Command{},false,{0,0,0}};crewSquad.riding=true;crewSquad.vehicle=hull;
        CommandUnit carrier{hull,"tank",Command{},false,{0,0,0}};carrier.carries=true;
        v.list[0]=Entry{crewSquad,Owner::squad};v.list[1]=Entry{carrier,Owner::tank};
        Check(Takes(v.list[1],Order::dismount) && Takes(v.list[1],Order::dismountAll) && Takes(v.list[0],Order::dismountAll),
              "a vehicle carrying a squad takes DISMOUNT and ALL OUT, as its riding squad does");
        const int before=squadOrders;v.sel.Add(hull);
        Check(Give(v,v.list[1],Command{Order::dismountAll,{}}) && squadOrders==before+1 && squadGot.order==Order::dismountAll,
              "ALL OUT to the vehicle: its squad's");
        v.sel.Add(squadObj);
        Check(!Give(v,v.list[1],Command{Order::dismount,{}}) && squadOrders==before+1,
              "...once: a squad selected itself takes it from its own row, not again through its vehicle");
    }
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));squadOn=false;groundReady=false;marked=nullptr;ResetMapCommands();
}
void PvpUiActions() noexcept {
    ResetMapCommands();view=View{};placeOnStub=false;mapOnline=true;pvpUiRequests=0;
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));
    pvpStateStub={};pvpStateStub.ready=pvpStateStub.host=true;pvpStateStub.epoch=101;pvpStateStub.revision=7;
    strcpy_s(pvpStateStub.localPuid,"host");
    const float vp[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    MapCmdInput input{};input.front=true;input.mouse=true;input.eye[1]=100;float centre[3]{};
    MapCommandView(vp,1280,720);MapCommandFrame(input,centre);
    const float rect[4]={600,340,680,380};const int code=kPvpFaction0;
    MapCommandUiPanels(rect,1);MapCommandPvpButtons(rect,&code,1,&pvpStateStub);
    game.armedOrder=true;game.armed=Order::guard;
    inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(input,centre);
    Check(MapCommandPointerCaptured(),"PVP press captures the map pointer and armed world order");
    inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(input,centre);
    Check(pvpUiRequests==1 && pvpUiCode==kPvpFaction0 && game.armedOrder && !game.armedClick,
        "PVP click uses the rendered native-world/revision/member snapshot without leaking onto ground");
    inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(input,centre);
    ++pvpStateStub.revision;MapCommandPvpButtons(rect,&code,1,&pvpStateStub);
    inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(input,centre);
    Check(pvpUiRequests==1,"revision replacement between press/release cancels the old PVP button");
    ++pvpStateStub.epoch; // The game changed before another HUD pass: queued API must still reject the old rectangle.
    inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(input,centre);
    inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(input,centre);
    Check(pvpUiRequests==1,"a still-rendered old world cannot enqueue a PVP action after native state changed");
    MapCommandPvpButtons(nullptr,nullptr,0,&pvpStateStub);input.mouse=false;input.pad=true;input.usingPad=true;
    input.buttons=XINPUT_GAMEPAD_RIGHT_THUMB;MapCommandFrame(input,centre);
    Check(MapPvpPadSelection()==kPvpFaction0 && MapPlaceHoldsPad(),"R3 focuses a collapsed PVP panel with no invisible click boxes");
    input.buttons=0;MapCommandFrame(input,centre);input.buttons=XINPUT_GAMEPAD_DPAD_DOWN;MapCommandFrame(input,centre);
    Check(MapPvpPadSelection()==kPvpFaction0+1 && !game.place.open,"PVP D-pad selects the next faction and never opens range placement");
    input.buttons=0;MapCommandFrame(input,centre);input.buttons=XINPUT_GAMEPAD_A;MapCommandFrame(input,centre);
    Check(pvpUiRequests==2 && pvpUiCode==kPvpFaction0+1 && MapPlaceHoldsPad(),"PVP A confirms the selected faction while map centring stays held");
    input.buttons=XINPUT_GAMEPAD_A|XINPUT_GAMEPAD_B;MapCommandFrame(input,centre);
    Check(MapPvpPadSelection()<0 && MapPlaceHoldsPad(),"PVP B returns but held A/B cannot close or centre the map");
    input.buttons=0;MapCommandFrame(input,centre);Check(!MapPlaceHoldsPad(),"both pad buttons released ends PVP capture");
    SuspendMapCommands();Check(!view.pvpVisible && !view.pvps,"map close invalidates PVP rectangles and their snapshot");
    mapOnline=false;ResetMapCommands();
}
void RemoteCommandResults() noexcept {
    ResetMapCommands();mapOnline=true;groundReady=true;networkSubmits=0;squadOrders=0;squadOn=true;
    unsigned char remote[0x100]{},remoteCtrl[0x10]{};Put<void*>(squadObj,kSelfCtrl,squadCtrl);Put<void*>(remote,kSelfCtrl,remoteCtrl);
    remoteAuthority=remote;
    static Game mixed;mixed=kNewGame;mixed.count=2;
    mixed.list[0]={CommandUnit{squadObj,"local",{},false,{}},Owner::squad};
    mixed.list[1]={CommandUnit{remote,"remote",{},false,{}},Owner::squad};
    mixed.sel.Add(squadObj);mixed.sel.Add(remote);int skipped=0;
    Check(Dispatch(mixed,Command{Order::guard,{10,2,20}},&skipped,{})==1 && !skipped && mixed.networkQueued==1,
        "mixed selection executes only local authority immediately and queues its remote squad");
    Check(networkSubmits==1 && networkUnits==1 && networkSlots[0]==1 && networkTotal==2 &&
          networkCommand.at[0]==10 && networkCommand.at[2]==20 && networkIdentities[0].ctrl==remoteCtrl,
        "remote guard carries original global formation slot/total and unshifted target identity");
    float expected[3];mapcmd::Formation(0,2,networkCommand.at,mapcmd::kFormationSpacing,expected);
    Check(squadOrders==1 && squadGot.at[0]==expected[0] && squadGot.at[2]==expected[2] && mixed.list[1].u.now.order==Order::none,
        "local guard uses matching global slot while remote snapshot is not fabricated as executed");
    networkReply.state=CommandNetworkState::completed;networkReply.units[0]={NpcCommandReason::none,3};
    CommandNetworkReply(mixed);
    Check(!mixed.networkRequest && mixed.noteAt && squadOrders==1,"authority result updates feedback without executing another local command");
    mixed.networkRequest=92;networkReply.request=92;networkReply.units[0]={NpcCommandReason::notOwner,0};CommandNetworkReply(mixed);
    Check(std::wcscmp(mixed.note,CommandFailureText(NpcCommandReason::notOwner))==0,"remote ownership refusal displays the actual reason");
    mixed.networkRequest=94;networkReply.request=93;CommandNetworkReply(mixed);
    Check(mixed.networkRequest==94,"late result cannot replace another pending request");
    networkReply.request=94;networkReply.state=CommandNetworkState::timedOut;CommandNetworkReply(mixed);
    Check(!mixed.networkRequest && std::wcscmp(mixed.note,hudtext::Tr(hudtext::Tx::cmdNpcNetworkTimeout))==0,"timeout ends waiting with a concrete message");
    unsigned char many[17][0x100]{},controls[17][0x10]{};static Game over;over=kNewGame;over.count=17;allRemote=true;
    for(int i=0;i<17;++i){Put<void*>(many[i],kSelfCtrl,controls[i]);over.list[i]={CommandUnit{many[i],"remote",{},false,{}},Owner::squad};over.sel.Add(many[i]);}
    Check(Dispatch(over,Command{Order::engage,{}},&skipped,{})==0 && skipped==17 && networkSubmits==1,
        "more than sixteen remote squads are rejected before any partial submission");
    allRemote=false;remoteAuthority=remote;networkSubmits=0;
    static Game remoteVehicle;remoteVehicle=kNewGame;remoteVehicle.count=1;remoteVehicle.list[0]={CommandUnit{remote,"vehicle",{},false,{}},Owner::tank};
    remoteVehicle.sel.Add(remote);
    Check(Dispatch(remoteVehicle,Command{Order::focus,{}},&skipped,{})==0 && !skipped && remoteVehicle.networkQueued==1 && networkSubmits==1,
          "client ground vehicle commands go to the authenticated authority RPC instead of failing locally");
    // Shift online (B1, command protocol v7): another machine's units get the point as a queued one -- the flag goes with
    // the request (their authority keeps it after the points they are on their way to), never an immediate move here.
    networkSubmits=0;networkQueuedFlag=false;
    static Game queued;queued=kNewGame;queued.count=1;queued.list[0]={CommandUnit{remote,"remote",{},false,{}},Owner::squad};queued.sel.Add(remote);
    Check(Dispatch(queued,Command{Order::move,{30,0,40}},&skipped,{true})==0 && networkSubmits==1 && networkQueuedFlag &&
          networkCommand.order==Order::move,"Shift on another machine's squad: requested with the queued flag");
    networkSubmits=0;networkQueuedFlag=true;
    Check(Dispatch(queued,Command{Order::move,{30,0,40}},&skipped,{})==0 && networkSubmits==1 && !networkQueuedFlag,
          "without Shift: requested as a plain order");
    allRemote=false;remoteAuthority=nullptr;mapOnline=false;groundReady=false;squadOn=false;ResetMapCommands();
}
void SelectionCapabilityMask() noexcept {
    static Game selection;selection=kNewGame;selection.count=1;selection.list[0]={CommandUnit{squadObj,"tank",{},false,{}},Owner::tank};selection.sel.Add(squadObj);
    const float point[3]{};Publish(selection,true,true,point,true);MapCommandReadout r{};PlayerMapCommands(&r);
    Check(r.allowedOrders==((1u<<static_cast<unsigned>(Order::guard))|(1u<<static_cast<unsigned>(Order::move))|
                            (1u<<static_cast<unsigned>(Order::attackMove))|(1u<<static_cast<unsigned>(Order::hold))|
                            (1u<<static_cast<unsigned>(Order::follow))|
                            (1u<<static_cast<unsigned>(Order::reverseMove))|(1u<<static_cast<unsigned>(Order::holdFire))|1u) &&
          !r.selectedSquads,
        "tank selection enables following, point orders (reverse too), hold fire and release");
    Check(r.card.units==1 && r.card.vehicles==1 && !r.card.squads && r.card.takes==r.allowedOrders &&
          mapbtn::Shown(mapbtn::Id::reverseMove,r.card) && !mapbtn::Shown(mapbtn::Id::board,r.card) &&
          !mapbtn::Shown(mapbtn::Id::sweep,r.card) && mapbtn::StateOf(mapbtn::Id::dismount,r.card)==mapbtn::Why::noneRiding,
          "the tank's card: REVERSE, no BOARD or SWEEP, DISMOUNT greyed with no rider");
    selection.list[0].owner=Owner::squad;selection.list[0].u.locked=true;Publish(selection,true,true,point,true);PlayerMapCommands(&r);
    Check(!r.allowedOrders && !r.selectedSquads,"script locked squad exposes no executable buttons");
    // The card shows no order that would only be refused (the user, 2026-10-09: "解散解除交战集火是不是重叠了").
    const auto has=[&](Order o){return (r.allowedOrders&(1u<<static_cast<unsigned>(o)))!=0;};
    selection.list[0].u.locked=false;selection.list[0].u.recruitable=true;marked=nullptr;
    Publish(selection,true,true,point,true);PlayerMapCommands(&r);
    Check(has(Order::recruit) && !has(Order::dismiss) && has(Order::board) && !has(Order::dismount) && !has(Order::focus) && has(Order::none),
          "a free squad on foot: recruit, no dismiss; board, no dismount; no focus with nothing marked; clear order");
    // Its card (map_buttons.h StateOf; the user, 2026-11-27: 「车上都是满人怎么上车」): BOARD lit with a seat free, greyed
    // with none; FOLLOW lit by its recruit; DISMOUNT greyed (it rides nothing).
    Check(r.card.squads==1 && r.card.onFoot==1 && r.card.boardRoom==stubBoardRoom && mapbtn::Available(mapbtn::Id::board,r.card) &&
          mapbtn::Available(mapbtn::Id::follow,r.card) && mapbtn::StateOf(mapbtn::Id::dismount,r.card)==mapbtn::Why::noneRiding,
          "a free squad's card: BOARD with a seat free, FOLLOW (its recruit), DISMOUNT greyed");
    stubBoardRoom=0;Publish(selection,true,true,point,true);PlayerMapCommands(&r);
    Check(r.card.boardRoom==0 && mapbtn::StateOf(mapbtn::Id::board,r.card)==mapbtn::Why::noRoom,"every vehicle full: BOARD greyed, no room");
    stubBoardRoom=4;
    selection.list[0].u.recruitable=false;selection.list[0].u.recruited=true;
    static int foe=0;marked=&foe;
    Publish(selection,true,true,point,true);PlayerMapCommands(&r);
    Check(!has(Order::recruit) && has(Order::dismiss) && has(Order::focus),"the player's squad: dismiss, not recruit; focus with an enemy marked");
    selection.list[0].u.riding=true;
    Publish(selection,true,true,point,true);PlayerMapCommands(&r);
    Check(has(Order::dismount) && !has(Order::board) && !has(Order::move),"a riding squad: dismount, not board, no point order");
    selection.list[0].owner=Owner::tank;selection.list[0].u.riding=false;
    Publish(selection,true,true,point,true);PlayerMapCommands(&r);
    Check(has(Order::focus) && has(Order::move) && has(Order::none),"crewed ground vehicle exposes focus and point orders");
    selection.focus={&foe,nullptr};
    Check(Give(selection,selection.list[0],Command{Order::focus,{}}) && tankFocus==&foe,
          "map ground-vehicle dispatch forwards the selected focus identity");
    marked=nullptr;
}
// The RTS model (the user, 2026-10-19: 「合并分组经常无效，分开也是，感觉你这个分组是不是和rts不太一样」): a plain left
// drag boxes, Ctrl+N keeps a group that N selects again (twice: the map centres on it), a double click takes the
// clicked unit's kind, a group follows a squad through its leader's death, Shift + right click queues the moves that
// go on frame by frame with the map shut, the HOLD button holds each unit where it stands, the right button on the
// player follows, H holds their fire.
// BOARD's vehicles (review 2026-11-27): a jet boxed with a squad is no vehicle to board -- BOARD neither greys as "that
// vehicle full" nor names it, the nearest with room decides; a remote squad gets no seat in it either; boarding off says so.
void BoardCarriers() noexcept {
    ResetMapCommands();stubBoardRoom=4;stubBoardingOn=true;
    static unsigned char jet[0x400]{},jetCtrl[0x10]{},tank[0x400]{},tankCtrl[0x10]{};
    Put<void*>(jet,kSelfCtrl,jetCtrl);Put<void*>(tank,kSelfCtrl,tankCtrl);Put<void*>(squadObj,kSelfCtrl,squadCtrl);
    const auto boards=[](const void* v){
        static Entry listed[kCmdUnits];const int n=ListUnits(listed);
        for(int i=0;i<n;++i)if(listed[i].u.v==v)return listed[i].u.boards;
        return false;
    };
    stubJetUnit=jet;stubTankUnit=tank;stubJet=nullptr;
    Check(!boards(jet) && boards(tank),"ListUnits: a jet is never BOARD's vehicle, a tank is");
    stubJet=tank;Check(!boards(tank),"ListUnits: a vehicle no squad gets into (NpcBoardable) is none either");
    stubJet=nullptr;stubJetUnit=stubTankUnit=nullptr;
    static Game g;g=kNewGame;g.count=2;
    g.list[0]=Entry{CommandUnit{squadObj,"squad",{},false,{}},Owner::squad,ObjRef::Of(squadObj)};
    g.list[1]=Entry{CommandUnit{jet,"jet",{},false,{}},Owner::jet,ObjRef::Of(jet)};
    g.sel.Add(squadObj);g.sel.Add(jet);
    mapbtn::CardSelection c=CardOf(g);
    Check(c.vehicles==1 && !c.carriers && c.boardRoom==4 && mapbtn::StateOf(mapbtn::Id::board,c)==mapbtn::Why::none &&
          !BoardFocus(g,g.list[0]).obj,"squad + jet: BOARD lit by the nearest vehicle's seats and names none");
    stubBoardRoom=0;c=CardOf(g);
    Check(mapbtn::StateOf(mapbtn::Id::board,c)==mapbtn::Why::noRoom,"squad + jet, every vehicle full: no room (not the jet full)");
    g.count=3;g.list[2]=Entry{CommandUnit{tank,"tank",{},false,{}},Owner::tank,ObjRef::Of(tank)};g.list[2].u.boards=true;g.sel.Add(tank);
    c=CardOf(g);
    Check(c.carriers==1 && mapbtn::StateOf(mapbtn::Id::board,c)==mapbtn::Why::noRoomSelected && BoardFocus(g,g.list[0]).obj==tank,
          "squad + jet + full tank: the tank is BOARD's (greyed, that vehicle full; it is named, not the jet)");
    stubBoardRoom=4;c=CardOf(g);
    Check(c.boardRoom==4 && BoardFocus(g,g.list[0]).obj==tank,"squad + jet + tank with seats: BOARD into the tank");
    remoteAuthority=squadObj;
    Check(SquadBoardRoom(g.list[0],&g.list[1])==0 && SquadBoardRoom(g.list[0],&g.list[2])==1 && SquadBoardRoom(g.list[0],nullptr)==1,
          "a remote squad: no seat in a jet, its authority judges a carrier and the nearest");
    g.count=2;g.sel.Clear();g.sel.Add(squadObj);g.sel.Add(jet);c=CardOf(g);
    Check(c.boardRoom==1 && !c.carriers && !BoardFocus(g,g.list[0]).obj,"a remote squad + jet: lit, sent to the nearest");
    stubBoardingOn=false;c=CardOf(g);
    Check(!c.boardOff,"boarding off here says nothing of another machine's squad");
    remoteAuthority=nullptr;stubBoardRoom=0;c=CardOf(g);
    Check(c.boardOff && mapbtn::StateOf(mapbtn::Id::board,c)==mapbtn::Why::boardOff &&
          mapbtn::OrderState(Order::board,c)==mapbtn::Why::boardOff,"NpcBoarding=0: BOARD greyed with boarding off as why");
    stubBoardingOn=true;stubBoardRoom=4;ResetMapCommands();
}
void RtsGroups() noexcept {
    ResetMapCommands();view=View{};config=Config{};groundReady=true;
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));
    squadOn=squad2On=true;squadLocked=squadRiding=false;squadReports=true;squadOrders=squad2Orders=0;squadGot=squad2Got={};
    Put<void*>(squadObj,kSelfCtrl,squadCtrl);Put<void*>(squad2Obj,kSelfCtrl,squad2Ctrl);
    // A view 100 m across: screen (640 + 6.4 x, 360 - 3.6 (y + 1.2)) for a unit on foot (its mark 1.2 m up).
    const float p1[3]={-50.0f,0.0f,0.0f},p2[3]={50.0f,0.0f,0.0f};
    std::memcpy(squadPos,p1,12);std::memcpy(squad2Pos,p2,12);
    MapCmdInput in{};in.front=true;in.mouse=true;in.eye[1]=100.0f;float centre[3]{};
    const float vp[16]={0.01f,0,0,0, 0,0.01f,0,0, 0,0,1,0, 0,0,0,1};
    const float k=1080.0f/720.0f;   // mouse units a pixel of the 720-line view
    MapCommandView(vp,1280,720);MapCommandFrame(in,centre);
    const auto move=[&](float x,float y){in.dx=(x-game.pointer.x)*k;in.dy=(y-game.pointer.y)*k;MapCommandFrame(in,centre);in.dx=in.dy=0.0f;};
    const auto press=[&](int key){inputstub::keys[key]=true;MapCommandFrame(in,centre);inputstub::keys[key]=false;MapCommandFrame(in,centre);};
    // A plain left drag over both: a box (no Ctrl), the map not panned meanwhile.
    move(200.0f,200.0f);
    inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);
    move(1100.0f,500.0f);
    Check(MapCommandBoxing(),"a plain left drag over the map is the box, not the pan");
    inputstub::keys[VK_LBUTTON]=false;MapCommandFrame(in,centre);
    Check(game.sel.Has(squadObj) && game.sel.Has(squad2Obj),"the box takes both squads without Ctrl");
    // Ctrl+1 keeps them; a click on empty ground clears; 1 selects both again; 1 twice centres on them.
    inputstub::keys[VK_CONTROL]=true;press('1');inputstub::keys[VK_CONTROL]=false;
    Check(game.groupN[0]==2,"Ctrl+1: group 1 is the selection");
    MapCommandReadout r{};
    Check(PlayerMapCommands(&r) && r.unit[0].groups==1u && r.unit[1].groups==1u,"each unit's mark carries its group");
    move(640.0f,650.0f);press(VK_LBUTTON);
    Check(!game.sel.n,"a click on empty ground clears the selection");
    game.tap=mapcmd::Tap{};
    inputstub::keys['1']=true;MapCommandFrame(in,centre);
    Check(game.sel.Has(squadObj) && game.sel.Has(squad2Obj),"1: group 1 selected");
    inputstub::keys['1']=false;MapCommandFrame(in,centre);
    inputstub::keys['1']=true;const bool centred=MapCommandFrame(in,centre);inputstub::keys['1']=false;MapCommandFrame(in,centre);
    Check(centred && std::fabs(centre[0])<1e-4f,"1 twice: the map centres on group 1");
    // An empty group says how to fill it and leaves the selection.
    press('2');
    Check(game.sel.n==2 && std::wcsstr(game.note,L"2")!=nullptr,"an empty group: the selection kept, the note says so");
    // Ctrl+Shift+2 adds the selection to group 2, Shift+2 adds group 2 to the selection.
    game.sel.Clear();game.sel.Add(squadObj);RememberSelection(game);
    inputstub::keys[VK_CONTROL]=inputstub::keys[VK_SHIFT]=true;press('2');inputstub::keys[VK_CONTROL]=inputstub::keys[VK_SHIFT]=false;
    game.sel.Clear();game.sel.Add(squad2Obj);RememberSelection(game);
    inputstub::keys[VK_SHIFT]=true;press('2');inputstub::keys[VK_SHIFT]=false;
    Check(game.groupN[1]==1 && game.sel.Has(squadObj) && game.sel.Has(squad2Obj),"Ctrl+Shift+N adds to a group, Shift+N adds a group");
    // A double click on a unit: every unit of its kind on the screen (both are squads).
    game.sel.Clear();RememberSelection(game);
    move(320.0f,360.0f);press(VK_LBUTTON);
    Check(game.sel.n==1 && game.sel.Has(squadObj),"a click: that unit");
    press(VK_LBUTTON);
    Check(game.sel.n==2,"clicked again at once: every unit of its kind");
    // A squad's leader died: the group (and the selection) go on with the squad it handed over to.
    successorOld=ObjRef::Of(squadObj);successorNew=ObjRef::Of(squad2Obj);
    game.groupN[2]=1;game.group[2][0]=mapcmd::UnitRef{};game.group[2][0].top={squadObj,squadCtrl};
    squadOn=false;game.sel.Clear();RememberSelection(game);
    press('3');
    Check(game.sel.n==1 && game.sel.Has(squad2Obj) && game.group[2][0].top.obj==squad2Obj,"group 3 follows its squad to its new leader");
    successorOld=successorNew=ObjRef{};squadOn=true;
    // B2 (a guest: no hand-over recorded here): the group holds every member's identity when it is set; its top dead,
    // a member still alive now follows another top (the replicated follow tree): the group goes on under that one.
    memberTop=squadObj;Put<void*>(memberObj,kSelfCtrl,memberCtrl);
    game.sel.Clear();game.sel.Add(squadObj);RememberSelection(game);
    inputstub::keys[VK_CONTROL]=true;press('4');inputstub::keys[VK_CONTROL]=false;
    Check(game.groupN[3]==1 && game.group[3][0].n==1 && game.group[3][0].member[0].obj==memberObj,"Ctrl+4: the squad kept with its member");
    memberTop=squad2Obj;squadOn=false;game.sel.Clear();RememberSelection(game);
    press('4');
    Check(game.sel.n==1 && game.sel.Has(squad2Obj) && game.group[3][0].top.obj==squad2Obj,
          "group 4 found again through its living member's top (no hand-over record, as on a guest)");
    // The member dead too and nothing listed of the squad (its top's address another object's now): dropped from the
    // group, not kept for ever.
    static unsigned char otherCtrl[0x10]{};
    memberTop=nullptr;memberObj[kDead]=1;squad2On=false;Put<void*>(squad2Obj,kSelfCtrl,otherCtrl);
    press('4');
    Check(game.groupN[3]==0,"nothing of the squad alive: dropped from its group");
    Put<void*>(squad2Obj,kSelfCtrl,squad2Ctrl);memberObj[kDead]=0;squadOn=squad2On=true;memberTop=nullptr;
    // The Shift queue: a move, then Shift + right click twice: queued; the squad there, the next given (the map shut).
    // (This view has no eye: the point is the ground under the camera's look, set for each click.)
    const auto look=[&](float x,float z){in.eye[0]=in.look[0]=x;in.eye[2]=in.look[2]=z;in.eye[1]=100.0f;in.look[1]=0.0f;};
    game.sel.Clear();game.sel.Add(squadObj);RememberSelection(game);
    look(100.0f,0.0f);move(900.0f,360.0f);press(VK_RBUTTON);
    const float firstAt=squadGot.at[0];
    Check(squadOrders==1 && squadGot.order==Order::move,"a right click: the move");
    inputstub::keys[VK_SHIFT]=true;
    look(200.0f,50.0f);move(1000.0f,200.0f);press(VK_RBUTTON);
    look(300.0f,100.0f);move(1250.0f,200.0f);press(VK_RBUTTON);
    look(0.0f,0.0f);
    inputstub::keys[VK_SHIFT]=false;
    Check(squadOrders==1 && PlayerMapCommands(&r) && r.unit[0].ways==2,"Shift + right click: two points queued after the move, none given yet");
    SuspendMapCommands();
    ++stubFrame;MapCommandQueueTick();
    Check(squadOrders==1,"not there yet: the queue waits");
    squadPos[0]=firstAt;squadPos[2]=squadGot.at[2];
    ++stubFrame;MapCommandQueueTick();
    Check(squadOrders==2 && squadGot.order==Order::move && squadGot.at[0]==200.0f && squadGot.at[2]==50.0f,"there: the next point given, the map shut");
    MapCommandQueueTick();
    Check(squadOrders==2,"once a frame");
    // Another order without Shift drops what was queued (the map open again: its view drawn).
    MapCommandView(vp,1280,720);MapCommandFrame(in,centre);
    press('E');
    squadPos[0]=squadGot.at[0];squadPos[2]=squadGot.at[2];
    ++stubFrame;MapCommandQueueTick();
    Check(squadOrders==3 && squadGot.order==Order::none,"E: stopped, its queue gone (no point given after it)");
    // The card's HOLD: each unit guards its own spot (H is HOLD FIRE now).
    std::memcpy(squadPos,p1,12);
    game.sel.Clear();game.sel.Add(squadObj);RememberSelection(game);
    {
        const float holdRect[4]={1100,600,1180,640};const int holdId=static_cast<int>(mapbtn::Id::hold);
        MapCommandButtons(holdRect,&holdId,1);
        move(1140.0f,620.0f);press(VK_LBUTTON);
        MapCommandButtons(nullptr,nullptr,0);
    }
    Check(squadOrders==4 && squadGot.order==Order::hold && squadGot.at[0]==p1[0] && squadGot.at[2]==p1[2],"the HOLD button: HOLD where it stands");
    // The right button on the player's own mark: FOLLOW.
    static unsigned char me[0x400]{},meCtrl[0x10]{};
    Put<void*>(me,kSelfCtrl,meCtrl);const float mine[3]={0.0f,0.0f,0.0f};std::memcpy(me+kPosition,mine,12);
    in.requester=ObjRef::Of(me);
    move(640.0f,360.0f);press(VK_RBUTTON);
    Check(squadOrders==5 && squadGot.order==Order::follow,"the right button on the player: FOLLOW");
    in.requester=ObjRef{};
    // H: HOLD FIRE, at once, on (none of the selection holds yet).
    press('H');
    Check(squadOrders==6 && squadGot.order==Order::holdFire && squadGot.param==1,"H: hold fire on, given at once");
    // Ctrl+A: every unit.
    game.sel.Clear();RememberSelection(game);
    inputstub::keys[VK_CONTROL]=true;press('A');inputstub::keys[VK_CONTROL]=false;
    Check(game.sel.n==2,"Ctrl+A: every unit");
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));
    squadOn=squad2On=squadReports=false;groundReady=false;std::memset(squadPos,0,12);std::memset(squad2Pos,0,12);ResetMapCommands();
}
// The roster's headers (the user, 2026-11-27: 「左上角的小队也可以重新设计吧」): the body selects every squad of its class
// that may be selected (Shift adds), the arrow folds the group (published for the draw). The selection's cards
// (「这个兵牌没办法点怎么，没意义了」): a click keeps the card's kind of the selection, Shift+click drops it, a double
// click centres the map on them; a card of a unit no longer selected does nothing.
void RosterAndCards() noexcept {
    ResetMapCommands();view=View{};config=Config{};groundReady=true;
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));
    squadOn=squad2On=true;squadLocked=squadRiding=false;squadReports=false;squad2Name="RANGER x3";
    Put<void*>(squadObj,kSelfCtrl,squadCtrl);Put<void*>(squad2Obj,kSelfCtrl,squad2Ctrl);
    const float p1[3]={-50.0f,0.0f,0.0f},p2[3]={50.0f,0.0f,20.0f};
    std::memcpy(squadPos,p1,12);std::memcpy(squad2Pos,p2,12);
    MapCmdInput in{};in.front=true;in.mouse=true;in.eye[1]=100.0f;float centre[3]{};
    const float vp[16]={0.01f,0,0,0, 0,0.01f,0,0, 0,0,1,0, 0,0,0,1};
    const float k=1080.0f/720.0f;
    MapCommandView(vp,1280,720);MapCommandFrame(in,centre);
    const auto move=[&](float x,float y){in.dx=(x-game.pointer.x)*k;in.dy=(y-game.pointer.y)*k;MapCommandFrame(in,centre);in.dx=in.dy=0.0f;};
    bool centred=false;
    const auto click=[&](float x,float y,bool shift){
        move(x,y);inputstub::keys[VK_SHIFT]=shift;
        inputstub::keys[VK_LBUTTON]=true;MapCommandFrame(in,centre);inputstub::keys[VK_LBUTTON]=false;centred=MapCommandFrame(in,centre);
        inputstub::keys[VK_SHIFT]=false;
    };
    const auto pick=[&](bool one,bool two){
        game.sel.Clear();if(one)game.sel.Add(squadObj);if(two)game.sel.Add(squad2Obj);RememberSelection(game);
    };
    const float panel[4]={0,0,400,700};
    MapCommandUiPanels(panel,1);
    // The rangers' header (squad2 "RANGER x3": class 0): its arrow at the left, its body the rest.
    const float heads[8]={10,100,30,120, 30,100,390,120};
    const int codes[2]={mapcmd::RosterCode(0,true),mapcmd::RosterCode(0,false)};
    MapCommandRosterButtons(heads,codes,2);
    click(200.0f,110.0f,false);
    Check(game.sel.n==1 && game.sel.Has(squad2Obj),"a roster header selects its class's squads (the rangers, not the other)");
    pick(true,true);
    click(200.0f,110.0f,false);
    Check(game.sel.n==1 && game.sel.Has(squad2Obj),"a header click without Shift: only its class");
    pick(true,false);
    click(200.0f,110.0f,true);
    Check(game.sel.n==2,"Shift + a header: its class added");
    MapCommandReadout r{};
    click(20.0f,110.0f,false);
    Check(!(game.rosterOpen&1u) && game.sel.n==2 && PlayerMapCommands(&r) && !(r.rosterOpen&1u) && (r.rosterOpen&2u),
          "the arrow folds its group (published), the selection as it was");
    click(20.0f,110.0f,false);
    Check((game.rosterOpen&1u)!=0,"clicked again: unfolded");
    squad2Name="squad x3";pick(false,false);
    click(200.0f,110.0f,false);   // both of class 4 now: none of them a ranger
    Check(!game.sel.n,"a header passes over the other classes");
    squadLocked=true;
    const int otherCodes[2]={mapcmd::RosterCode(mapcmd::kRosterGroups-1,true),mapcmd::RosterCode(mapcmd::kRosterGroups-1,false)};
    MapCommandRosterButtons(heads,otherCodes,2);
    click(200.0f,110.0f,false);
    Check(game.sel.n==1 && game.sel.Has(squad2Obj),"a header passes over a script's squad of its class");
    squadLocked=false;squad2Name="RANGER x3";
    MapCommandRosterButtons(nullptr,nullptr,0);MapCommandUiPanels(nullptr,0);
    // The cards: one a kind, by its first unit's identity (CmdMark::of).
    MapCommandFrame(in,centre);
    std::uint64_t of1=0,of2=0;
    for(int i=0;i<game.count;++i) {
        if(game.list[i].u.v==squadObj)of1=reinterpret_cast<std::uintptr_t>(game.list[i].id.obj);
        if(game.list[i].u.v==squad2Obj)of2=reinterpret_cast<std::uintptr_t>(game.list[i].id.obj);
    }
    Check(of1 && of2 && of1!=of2,"the squads' identities as the cards carry them");
    const float band[4]={0,560,1280,720};
    const float cards[8]={20,600,200,660, 210,600,390,660};
    const std::uint64_t of[2]={of1,of2};
    const auto both=[&]{pick(true,true);game.cardClickOf=0;};
    MapCommandUiPanels(band,1);MapCommandCardButtons(cards,of,2);
    both();click(100.0f,630.0f,false);
    Check(game.sel.n==1 && game.sel.Has(squadObj) && !centred,"a card's click keeps its kind only");
    both();click(100.0f,630.0f,true);
    Check(game.sel.n==1 && game.sel.Has(squad2Obj),"Shift + a card: its kind dropped");
    both();game.cardClickOf=0;click(300.0f,630.0f,false);
    Check(game.sel.n==1 && game.sel.Has(squad2Obj) && !centred,"the first click of a double click: kept, not centred");
    click(300.0f,630.0f,false);
    Check(game.sel.n==1 && centred && std::fabs(centre[0]-50.0f)<0.01f && std::fabs(centre[2]-20.0f)<0.01f,
          "the second click within the double-click time centres the map on them");
    pick(false,true);game.cardClickOf=0;
    click(100.0f,630.0f,false);   // the first card's unit is no longer selected
    Check(game.sel.n==1 && game.sel.Has(squad2Obj) && !centred,"a card of a unit no longer selected: nothing");
    {
        Game::UiHit a;a.kind=Game::UiKind::card;a.token=of1;Game::UiHit b=a;b.token=of2;
        Check(!SameUi(a,b) && SameUi(a,a),"a card pressed and another let go: no click");
    }
    MapCommandCardButtons(nullptr,nullptr,0);MapCommandUiPanels(nullptr,0);
    std::memset(inputstub::keys,0,sizeof(inputstub::keys));squadOn=squad2On=false;squad2Name="squad x3";ResetMapCommands();
}
// B1 / B3: a client's Shift reaches the host as a queued point (command protocol v7, command_net.cpp Execute ->
// MapCommandAuthority): the host keeps it after the point its unit is on its way to, and the scene's tick gives it once
// the unit is there -- with no map open anywhere. A plain order through the same entry drops the queue; a queued point
// for a unit not listed is refused, never given at once.
NpcCommandResult NetGive(const ObjRef& unit,const mapcmd::Command& c,const ObjRef& requester,const ObjRef& focus) noexcept {
    return NpcSquadCommandForRequester(unit,c,requester,focus);
}
void AuthorityQueue() noexcept {
    ResetMapCommands();view=View{};config=Config{};groundReady=true;
    squadOn=true;squad2On=false;squadLocked=squadRiding=false;squadReports=true;squadOrders=0;
    Put<void*>(squadObj,kSelfCtrl,squadCtrl);
    squadGot=Command{Order::move,{100.0f,0.0f,0.0f}};std::memset(squadPos,0,12);
    const ObjRef unit=ObjRef::Of(squadObj);
    auto r=MapCommandAuthority(unit,Command{Order::move,{300.0f,0.0f,0.0f}},ObjRef{},ObjRef{},true,&NetGive);
    Check(r.Accepted() && squadOrders==0,"a network Shift: kept by the authority, nothing given yet");
    r=MapCommandAuthority(unit,Command{Order::attackMove,{500.0f,0.0f,0.0f}},ObjRef{},ObjRef{},true,&NetGive);
    Check(r.Accepted() && squadOrders==0,"a second one after it");
    // The host shares the queue for the clients' maps (Kind::ways), from the scene's tick.
    waysSyncs=waysShared=0;++stubFrame;MapCommandQueueTick();
    Check(waysSyncs==1 && waysShared==1 && waysLast.obj==squadObj && waysLast.n==2 && waysLast.at[0][0]==300.0f &&
          waysLast.at[1][0]==500.0f,"the tick shares the unit's two queued points");
    Check(waysLast.current.order==Order::move && waysLast.current.at[0]==100.0f,
          "...and the order it carries out now, its point first (the client's line has no gap)");
    ++stubFrame;MapCommandQueueTick();
    Check(waysSyncs==2,"once a frame");
    ++stubFrame;MapCommandQueueTick();
    Check(squadOrders==0,"on its way: the tick waits");
    squadPos[0]=100.0f;
    ++stubFrame;MapCommandQueueTick();
    Check(squadOrders==1 && squadGot.order==Order::move && squadGot.at[0]==300.0f,"there: the scene's tick gives the next (no map open)");
    squadPos[0]=300.0f;
    ++stubFrame;MapCommandQueueTick();
    Check(squadOrders==2 && squadGot.order==Order::attackMove && squadGot.at[0]==500.0f,"and the one after it");
    squadPos[0]=500.0f;
    ++stubFrame;MapCommandQueueTick();
    Check(squadOrders==2,"the last reached: nothing more");
    Check(!waysShared,"none queued any more: nothing shared (the clients' maps cleared)");
    // A queue, then a plain order through the same entry: the queue gone (no point given after it).
    squadGot=Command{Order::move,{100.0f,0.0f,0.0f}};squadPos[0]=0.0f;
    MapCommandAuthority(unit,Command{Order::move,{300.0f,0.0f,0.0f}},ObjRef{},ObjRef{},true,&NetGive);
    r=MapCommandAuthority(unit,Command{Order::none,{0.0f,0.0f,0.0f}},ObjRef{},ObjRef{},false,&NetGive);
    Check(r.Accepted() && squadOrders==3 && squadGot.order==Order::none,"a plain order: given");
    squadPos[0]=100.0f;++stubFrame;MapCommandQueueTick();
    Check(squadOrders==3,"...and the queue it replaced is gone");
    // The unit out of the list a while (its soldiers out of this machine's update): its queue kept, given once back.
    squadGot=Command{Order::move,{100.0f,0.0f,0.0f}};squadPos[0]=0.0f;
    MapCommandAuthority(unit,Command{Order::move,{300.0f,0.0f,0.0f}},ObjRef{},ObjRef{},true,&NetGive);
    squadOn=false;++stubFrame;MapCommandQueueTick();squadPos[0]=100.0f;++stubFrame;MapCommandQueueTick();
    Check(squadOrders==3,"out of the list: nothing given meanwhile");
    squadOn=true;++stubFrame;MapCommandQueueTick();
    Check(squadOrders==4 && squadGot.at[0]==300.0f,"back in the list: its queue goes on (not dropped when it left it)");
    // A queued point for a unit this machine does not list: refused, not given at once.
    static unsigned char stranger[0x400]{},strangerCtrl[0x10]{};Put<void*>(stranger,kSelfCtrl,strangerCtrl);
    r=MapCommandAuthority(ObjRef::Of(stranger),Command{Order::move,{1.0f,0.0f,1.0f}},ObjRef{},ObjRef{},true,&NetGive);
    Check(!r.Accepted() && r.reason==NpcCommandReason::stale && squadOrders==4,"a queued point for a unit not listed: refused (stale)");
    // A client's map: another machine's squad (no queue here) is drawn with the points its host published.
    {
        ResetMapCommands();mapOnline=true;remoteAuthority=squadObj;squadGot=Command{};
        hostWaysUnit=squadObj;hostWaysN=2;hostWaysAt[0][0]=10.0f;hostWaysAt[1][0]=20.0f;hostWaysAt[1][2]=5.0f;
        hostWaysNow=Command{Order::attackMove,{4.0f,0.0f,3.0f}};
        MapCmdInput in{};in.front=true;float centre[3]{};
        const float vp[16]={0.01f,0,0,0, 0,0.01f,0,0, 0,0,1,0, 0,0,0,1};
        MapCommandView(vp,1280,720);MapCommandFrame(in,centre);
        MapCommandReadout drawn{};
        Check(PlayerMapCommands(&drawn) && drawn.count>=1 && drawn.unit[0].ways==2 && drawn.unit[0].way[0][0]==10.0f &&
              drawn.unit[0].way[1][2]==5.0f,"a client's map draws the host's queue of the host's squad");
        Check(drawn.unit[0].now.order==Order::attackMove && drawn.unit[0].now.at[0]==4.0f && drawn.unit[0].now.at[2]==3.0f,
              "...from the unit through its current point (the host's order now), then the queued ones");
        hostWaysN=0;MapCommandFrame(in,centre);PlayerMapCommands(&drawn);
        Check(drawn.unit[0].ways==0,"its queue cleared on the host: nothing drawn");
        hostWaysUnit=nullptr;mapOnline=false;remoteAuthority=nullptr;SuspendMapCommands();
    }
    // B4: a new mission drops every queue (ResetMapCommands from map.cpp ResetMap at MissionStart).
    squadGot=Command{Order::move,{100.0f,0.0f,0.0f}};squadPos[0]=0.0f;
    MapCommandAuthority(unit,Command{Order::move,{300.0f,0.0f,0.0f}},ObjRef{},ObjRef{},true,&NetGive);
    game.groupN[0]=1;game.group[0][0].top={squadObj,squadCtrl};
    ResetMapCommands();
    squadPos[0]=100.0f;++stubFrame;MapCommandQueueTick();
    Check(squadOrders==4 && !game.groupN[0],"a new mission: its queues and groups gone");
    squadOn=squadReports=false;groundReady=false;std::memset(squadPos,0,12);ResetMapCommands();
}

// The paced march (march_pace.h; the user, 2026-10-23: "支持全体一块战术移动，可选择全速移动或者以最慢单位为基准"): two squads
// given one move with the pace on; the one ahead waits for the other, never with the pace off; one stuck is not waited
// for; at its point a unit leaves the march.
void PacedMarch() {
    ResetMapCommands();
    Put<void*>(squadObj,kSelfCtrl,squadCtrl);Put<void*>(squad2Obj,kSelfCtrl,squad2Ctrl);
    squadOn=squad2On=squadReports=true;groundReady=true;
    std::memset(squadPos,0,12);std::memset(squad2Pos,0,12);
    static Game g{};
    g=Game{};List(g);g.sel.Add(squadObj);g.sel.Add(squad2Obj);RememberSelection(g);
    int skipped=0;
    Check(Dispatch(g,Command{Order::move,{400.0f,0.0f,0.0f}},&skipped,{false,true})==2 && !skipped,"a paced move: both squads take it");
    ++stubFrame;MapCommandQueueTick();
    Check(MapPaceScale(squadObj)==1.0f && MapPaceScale(squad2Obj)==1.0f,"side by side: both at full speed");
    squad2Pos[0]=200.0f;++stubFrame;MapCommandQueueTick();
    Check(MapPaceScale(squadObj)==1.0f && MapPaceScale(squad2Obj)==0.0f,"half way ahead of the slowest: held for it");
    squadPos[0]=190.0f;++stubFrame;MapCommandQueueTick();
    Check(MapPaceScale(squad2Obj)>0.0f,"the slowest caught up: on again");
    // The slowest stuck (no 2 m gained for 8 s): the other goes on.
    squad2Pos[0]=300.0f;stubFrame+=600;MapCommandQueueTick();
    Check(MapPaceScale(squad2Obj)==1.0f,"the slowest stuck: not waited for");
    // At its point: out of the march (a squad's order turned into a guard of it there).
    squad2Pos[0]=squad2Got.at[0];squad2Pos[2]=squad2Got.at[2];squad2Got.order=Order::guard;++stubFrame;MapCommandQueueTick();
    Check(MapPaceScale(squad2Obj)==1.0f && MapPaceScale(squadObj)==1.0f,"one there: nobody left to wait for");
    // The pace off: no march at all.
    std::memset(squadPos,0,12);squad2Pos[0]=200.0f;squad2Pos[2]=0.0f;
    List(g);Check(Dispatch(g,Command{Order::move,{400.0f,0.0f,0.0f}},&skipped,{false,false})==2,"a move at full speed");
    ++stubFrame;MapCommandQueueTick();
    Check(MapPaceScale(squad2Obj)==1.0f,"full speed: the one ahead goes on");
    // Paced again, then any other order to a unit takes it out of its march.
    List(g);Dispatch(g,Command{Order::move,{400.0f,0.0f,0.0f}},&skipped,{false,true});
    squad2Pos[0]=300.0f;++stubFrame;MapCommandQueueTick();
    Check(MapPaceScale(squad2Obj)==0.0f,"paced: held");
    List(g);Dispatch(g,Command{Order::none,{}},&skipped,{});
    ++stubFrame;MapCommandQueueTick();
    Check(MapPaceScale(squad2Obj)==1.0f,"stopped (X): out of the march");
    // Held for the slowest (review of PR #241): however long it waits, it is not "stuck" -- the time it was told to stand
    // is not time it failed to get on. The slowest on its way: the one ahead still held after 30 s.
    std::memset(squadPos,0,12);std::memset(squad2Pos,0,12);
    List(g);Dispatch(g,Command{Order::move,{400.0f,0.0f,0.0f}},&skipped,{false,true});
    squad2Pos[0]=300.0f;++stubFrame;MapCommandQueueTick();
    for(int s=0;s<30;++s){squadPos[0]+=3.0f;stubFrame+=63;MapCommandQueueTick();}
    Check(MapPaceScale(squad2Obj)==0.0f,"held 30 s for a slowest getting on: still held, never stuck");
    // A unit gone from the listing (dead, another machine's) leaves the march at once: the one it held goes on, and its
    // row is free (no frozen "slowest" left behind holding the rest).
    squadOn=false;++stubFrame;MapCommandQueueTick();
    Check(MapPaceScale(squad2Obj)==1.0f && MapPaceScale(squadObj)==1.0f,"the slowest gone: the other goes on at once");
    squadOn=true;++stubFrame;MapCommandQueueTick();
    Check(MapPaceScale(squad2Obj)==1.0f,"back in the listing: not in the march it left");
    // Carried by its transport (transport.cpp: the squad's own order held until it is off): still in the march, its
    // vehicle -- the one driven -- given its share; the trip over (no trip, its order not the point), out of it.
    std::memset(squadPos,0,12);squad2Pos[0]=0.0f;
    List(g);Dispatch(g,Command{Order::move,{400.0f,0.0f,0.0f}},&skipped,{false,true});
    static unsigned char truckObj[0x400]{},truckCtrl[0x10]{};Put<void*>(truckObj,kSelfCtrl,truckCtrl);
    tripVehicle=truckObj;tripRider=squad2Obj;std::memcpy(tripAt,squad2Got.at,12);
    squad2Got.order=Order::guard;squad2Got.at[0]=0.0f;squad2Got.at[2]=0.0f;   // held where it boarded
    squad2Pos[0]=300.0f;++stubFrame;MapCommandQueueTick();
    Check(MapPaceScale(squad2Obj)==0.0f && MapPaceScale(truckObj)==0.0f,"on its transport's trip: in the march, the truck held");
    tripVehicle=tripRider=nullptr;++stubFrame;MapCommandQueueTick();
    Check(MapPaceScale(squad2Obj)==1.0f && MapPaceScale(truckObj)==1.0f,"the trip over: out of the march");
    // The pace key toggles the mode the map's orders go with.
    ResetMapCommands();
    Check(MapPaceScale(squad2Obj)==1.0f,"a new mission: no march");
    squadOn=squad2On=squadReports=false;groundReady=false;std::memset(squadPos,0,12);std::memset(squad2Pos,0,12);
}
}  // namespace
}  // namespace crew
int main() {
    stepfresh::See(1);   // the scene's first step (crew.cpp SeeFrame): 0 is "never published"
    edf::SetInputSource(&inputstub::Down,nullptr);   // the plugin's key source (edf/input_source.h)
    crew::UnitLifetime();crew::PointerAndInput();crew::CameraIsolation();crew::FormationKey();crew::ButtonClicks();crew::StatsPage();
    crew::FocusButtonPreservesMark();crew::MarkFromMap();crew::MarkLifetimeAndConfig();
    crew::SupportInput();
    crew::PadButtons();
    crew::UiCaptureAndSnapshots();crew::RtsClicks();crew::PickOnlyCommandable();crew::FormationMenu();
    crew::RemoteCommandResults();crew::SelectionCapabilityMask();crew::BoardCarriers();crew::PlacePanel();crew::PvpUiActions();
    crew::RtsGroups();crew::RosterAndCards();crew::AuthorityQueue();crew::PacedMarch();
    std::printf("map_command_runtime_check: %d checks, %d failed\n",crew::cases,crew::failures);
    return crew::failures ? 1 : 0;
}
