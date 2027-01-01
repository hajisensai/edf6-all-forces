// The production selection and dispatch adapter with synthetic units. No game, window or input manipulation.
#include "../src/mapcmd.cpp"
#include <cstdlib>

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
unsigned enemyBeginCalls=0,enemyExitCalls=0;enemy_control::Snapshot enemyLastRequest{};
bool EnemyControlRequest(const enemy_control::Snapshot& snapshot) noexcept {++enemyBeginCalls;enemyLastRequest=snapshot;return false;}
bool EnemyControlSelectAbility(const enemy_control::Snapshot&,std::uint32_t) noexcept {return false;}
bool EnemyControlSetAbilityHeld(const enemy_control::Snapshot&,bool) noexcept {return false;}
bool EnemyControlHoldAbility(const enemy_control::Snapshot&,std::uint32_t) noexcept {return false;}
bool EnemyControlExit(const enemy_control::Snapshot& snapshot) noexcept {++enemyExitCalls;enemyLastRequest=snapshot;return false;}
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
// The loadout panel's world: no call has a vehicle loadout here (map_command_runtime_check covers the panel).
int SupportHullCatalog(int) noexcept { return -1; }
const wchar_t* SupportCallKey(int) noexcept { return nullptr; }
const SupportConfig& SupportCfg() noexcept { static const SupportConfig c{}; return c; }
bool SaveSupportLoadout(LoadoutField,const wchar_t*,const wchar_t*,wchar_t*,std::size_t) noexcept { return false; }
bool SupportVariantReady(const wchar_t*) noexcept { return false; }
bool SupportPeersHaveVariantFile(std::uint64_t) noexcept { return true; }
int SupportMenuCount() noexcept { return 3; }
const wchar_t* SupportCallName(int) noexcept { return L"Support"; }
SupportIcon SupportCallIcon(int) noexcept { return SupportIcon::jet; }
SupportVariant SupportCallVariant(int) noexcept { return SupportVariant::none; }
const wchar_t* SupportCallForbidden(int) noexcept { return nullptr; }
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
bool SetPvpEnabledAt(bool,std::uint64_t,std::uint32_t,const char*) noexcept {return false;}
bool SetPvpLocalPickAt(const pvp_match::Pick&,std::uint64_t,std::uint32_t,const char*) noexcept {return false;}
bool SetPvpPresetAt(int,std::uint64_t,std::uint32_t,const char*) noexcept {return false;}
pvp_match::Pick PvpPickForFaction(int faction,const pvp_protocol::Entry&) noexcept {return {static_cast<std::uint8_t>(faction),0,pvp_match::kNoUnit};}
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
void SyncMapCommandWays(const MapCommandWays*,unsigned) noexcept {}
unsigned ReadMapCommandWays(const ObjRef&,Command*,float (*)[3],unsigned) noexcept {return 0;}
void SyncMapCommandGoals(const MapCommandGoal*,unsigned) noexcept {}
bool ReadMapCommandGoal(const ObjRef&,std::uint8_t*,bool*,float*) noexcept {return false;}
std::uint32_t ReadMapCommandSquadNumber(const ObjRef&) noexcept {return 0;}
bool SendMapPing(const ObjRef&,const float*,unsigned) noexcept {return false;}
bool SupportWithdrawVehicle(const void*) noexcept {return false;}

ObjRef NpcMarkedIdentity() noexcept {return {};}
NpcCommandResult NpcSquadCommandForRequester(const ObjRef& id,const mapcmd::Command& command,const ObjRef&,const ObjRef&) noexcept {
    return SquadCommand(id.obj,command) ? NpcCommandResult{NpcCommandReason::none,1} : NpcCommandResult{NpcCommandReason::failed,0};
}
unsigned char* image=nullptr;
bool JetFliesItself(const void*) noexcept { return false; }   // no plugin jet in this world (command_unit.cpp)
bool NpcDriver(const unsigned char* v) noexcept {
    if(!v || !SeatCount(v))return false;
    auto* seat=SeatAt(const_cast<unsigned char*>(v),0);const auto who=SeatRider(seat);
    if(who==Rider::dummy)return true;
    const auto* human=At<const unsigned char*>(seat,kSeatRider);
    return who==Rider::other && !AnyPlayerIn(seat) && human && At<const void*>(human,0)==image+0x17CDF28;
}

void Log(const char*,...) noexcept {}
bool InSession() noexcept { return mapOnline; }
// The test range's place panel (debug_spawn.cpp): not this mission's.
bool RangePlaceOn() noexcept { return false; }
debugspawn::RowState SpawnRowState(int) noexcept { return debugspawn::RowState::unavailable; }
int PlaceRow(int,const float*,wchar_t*,std::size_t) noexcept { return kDebugSpawnFailed; }
bool NpcMarked() noexcept { return false; }
int NpcBoardRoom(const void*,const void*) noexcept { return 1; }
void NpcSeatRoster(const void*,std::uint8_t (&counts)[5]) noexcept { for(auto& n:counts)n=0; }
bool NpcBoardable(const void*) noexcept { return true; }
bool NpcBoardingOn() noexcept { return true; }
int CycleGuardFormation(const void*) noexcept {return -2;}
int CycleMarchFormation() noexcept {return 0;}
int SetGuardFormation(const void*,int) noexcept {return -2;}
int NpcGuardShape(const void*) noexcept {return -2;}
int SetMarchFormation(int) noexcept {return -2;}
ObjRef successorOld{},successorNew{};
ULONGLONG GameFrame() noexcept {return 1;}
ULONGLONG GameMs() noexcept {return 16;}   // the paced march's clock (mapcmd.cpp Pace)
bool NpcSquadSuccessor(const ObjRef& old,ObjRef* now) noexcept {
    if(!successorOld.obj || old.obj!=successorOld.obj || old.ctrl!=successorOld.ctrl)return false;
    *now=successorNew;return true;
}
int NpcSquadMembers(const void*,ObjRef*,int) noexcept {return 0;}
bool NpcSquadTopOf(const ObjRef&,ObjRef*) noexcept {return false;}
bool NpcSweepToggle(const void* const*,int) noexcept {return false;}
bool NpcSweepOn() noexcept {return false;}
bool NpcPickupHealthToggle() noexcept {return false;}
bool NpcPickupHealthOn() noexcept {return false;}
int NpcMarchShape() noexcept {return 0;}
const wchar_t* FormationText(int,bool) noexcept {return L"";}
bool NpcMarkEnemy(const void*,const float*,bool) noexcept { return false; }
bool VisitEnemiesOf(std::int32_t,EnemyVisitor,void*) noexcept { return true; }
PlayerFix player{};
const Config& Cfg() noexcept { static const Config c{};return c; }
// The damage statistics' page (damagestats.cpp): never shown here.
int DamageStatsUiAt(float,float) noexcept { return 0; }
void DamageStatsClick(int) noexcept {}
bool DamageStatsShown() noexcept { return false; }
bool DamageStatsTab(float*) noexcept { return false; }
float MapRay(const float*,const float*,float*) noexcept { return -1; }
float MapFloorRay(const float*,const float*,float*) noexcept { return -1; }
bool MapGroundNear(float,float,float,float*,bool) noexcept { return false; }
bool HeliSharesPost() noexcept { return false; }
int HeliCommandUnits(CommandUnit*,int) noexcept { return 0; }
int JetCommandUnits(CommandUnit*,int) noexcept { return 0; }
int GroundCommandUnits(CommandUnit*,int) noexcept { return 0; }
int TankCommandUnits(CommandUnit*,int) noexcept { return 0; }
int TransportLinks(TransportLink*,int) noexcept { return 0; }
const void* TransportRiderOf(const void*) noexcept { return nullptr; }
const void* TransportTripTo(const void*,const float*,float) noexcept { return nullptr; }
int SquadCommandUnits(CommandUnit*,int) noexcept { return 0; }
int SquadRows(SquadRow*,int,SquadTally* tally) noexcept { if(tally)*tally=SquadTally{};return 0; }
bool HeliCommand(const void*,const Command&,const ObjRef&) noexcept { return false; }
bool JetCommand(const void*,const Command&,const ObjRef&,const ObjRef&) noexcept { return false; }
bool GroundCommand(const void*,const Command&) noexcept { return false; }
bool TankCommand(const void*,const Command&,const ObjRef&,const ObjRef&) noexcept { return false; }
NpcCommandResult NpcMapCommandForRequester(const ObjRef&,const Command&,const ObjRef&,const ObjRef&) noexcept {return {};}
bool SquadCommand(const void*,const Command&) noexcept { return false; }
}
namespace {
int checks=0;
void Check(bool b,const char* why) { ++checks;if(!b){std::fprintf(stderr,"FAIL: %s\n",why);std::exit(1);} }
}
namespace crew { namespace { const Game kNewGame{}; } }   // the map state is large: tests keep theirs static
int main() {
    using namespace crew;
    unsigned char object[0x100]{},control[1]{},replacement[1]{};
    Put<const void*>(object,kSelfCtrl,control);
    static Game g;g=kNewGame;g.count=1;g.list[0]=Entry{CommandUnit{object,"NPC",{},false,{},false,nullptr},Owner::squad};
    const float legendRect[4]={100.f,100.f,400.f,130.f};
    MapCommandLegendButton(legendRect,250.f);
    const auto fold=UiAt(view,130.f,115.f),marks=UiAt(view,320.f,115.f);
    Check(!MapEnemyMarks() && !SameUi(fold,marks),"enemy marks off, two independent controls");
    UiClick(g,marks,false);
    Check(MapEnemyMarks() && !MapLegendOpen(),"enemy markers enabled without folding legend");
    UiClick(g,marks,false);
    Check(!MapEnemyMarks(),"enemy markers disabled again");
    MapCommandLegendButton(nullptr);
    const void* ids[]={object};g.sel.Add(object);RememberSelection(g);
    KeepSelection(g,ids);Check(g.sel.Has(object),"live selected identity retained");
    Put<const void*>(object,kSelfCtrl,replacement);
    KeepSelection(g,ids);Check(g.sel.n==0,"recycled address cannot inherit selection");
    g.sel.Add(object);RememberSelection(g);KeepSelection(g,ids);Check(g.sel.n==1,"replacement can be explicitly selected");
    int skipped=0;
    Check(Dispatch(g,Command{Order::follow,{}},&skipped,{})==0 && skipped==1,"runtime refusal counted as unable to command");
    g.count=0;KeepSelection(g,ids);Check(g.sel.n==0,"removed unit loses selection");
    static Game enemyGame;enemyGame=kNewGame;enemyGame.requester=ObjRef{object,control};
    Game::UiHit hit{};hit.kind=Game::UiKind::enemy;hit.entry=enemyui::kBegin;
    hit.enemy.ownerHumanKey=reinterpret_cast<std::uintptr_t>(replacement);
    UiClick(enemyGame,hit,false);
    Check(!enemyBeginCalls && enemyGame.noteAt,"another local owner's enemy card is rejected before the core seam");
    hit.enemy.ownerHumanKey=reinterpret_cast<std::uintptr_t>(object);hit.enemy.revision=17;
    UiClick(enemyGame,hit,false);
    Check(enemyBeginCalls==1 && enemyLastRequest.revision==17 &&
          std::wcscmp(enemyGame.note,hudtext::Tr(hudtext::Tx::enemyControlStale))==0,
          "same-owner begin passes the rendered snapshot and reports core refusal");
    const Game::UiHit drawn=hit;
    ++hit.enemy.revision;
    Check(!SameUi(drawn,hit),"enemy revision change cancels a click before release");
    hit=drawn;hit.enemy.target[0]=1;
    Check(!SameUi(drawn,hit),"replacement enemy identity cannot inherit a rendered click");
    hit=drawn;hit.entry=enemyui::kExit;hit.enemy.phase=enemy_control::Phase::pending;hit.enemy.lease=91;
    UiClick(enemyGame,hit,false);
    Check(enemyExitCalls==1 && enemyLastRequest.phase==enemy_control::Phase::pending && enemyLastRequest.lease==91,
          "pending cancellation reaches the core with its original lease rather than becoming another begin");
    hit.enemy.ownerHumanKey=reinterpret_cast<std::uintptr_t>(replacement);UiClick(enemyGame,hit,false);
    Check(enemyExitCalls==1,"another local owner cannot cancel the rendered enemy lease");
    std::printf("map_command_identity_test: %d checks passed\n",checks);
}
