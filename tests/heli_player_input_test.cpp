// Production AimFly and PlayerAttitudeHook against a stand-in vehicle and recording stock attitude function.
// The NPC/rescue dependencies below are unavailable stubs: reaching any of them aborts this player-input fixture.
#define EDF6_TEST_AIRCRAFT_CLASS
#include "../src/heli.cpp"
#include "aircraft_dispatch_fixture.h"
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <initializer_list>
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
// firstperson.cpp: the rounds the shot entry told the first person (after the stock shot, never for a refused one).
int shotCalls=0;int firstPersonShots=0;const unsigned char* firstPersonShotWeapon=nullptr;int shotCallsAtFirstPersonShot=-1;
int gunShakeShots=0;
void GunShakeShot(const unsigned char*) noexcept { ++gunShakeShots; }   // gun_shake.cpp (its own test)
void FirstPersonShot(const unsigned char* weapon) noexcept { ++firstPersonShots;firstPersonShotWeapon=weapon;shotCallsAtFirstPersonShot=shotCalls; }
// ...and the aim's turn of each round (before the stock shot) and its rows put back (after it).
int aimShots=0,aimRestores=0,shotCallsAtAim=-1,shotCallsAtRestore=-1;bool aimReplay=false;unsigned aimMuzzle=0;
const unsigned char* aimWeapon=nullptr;
float* aimRowsGiven=nullptr;const float* aimRowsRestored=nullptr;   // the rows a turn reports, the rows put back
bool FirstPersonAimShot(unsigned char* weapon,unsigned muzzle,bool replay,FpShotAim* out) noexcept {
    ++aimShots;shotCallsAtAim=shotCalls;aimReplay=replay;aimMuzzle=muzzle;aimWeapon=weapon;out->rows=aimRowsGiven;
    return aimRowsGiven!=nullptr;
}
void FirstPersonAimRestore(const FpShotAim& aim) noexcept {
    ++aimRestores;shotCallsAtRestore=shotCalls;aimRowsRestored=aim.rows;
}
// scope_spread.cpp: each round's cone by the scope (before the stock shot) and put back (after it), replay passed on.
int scopeShots=0,scopeRestores=0,shotCallsAtScope=-1,shotCallsAtScopeRestore=-1;bool scopeReplay=false;
const unsigned char* scopeWeapon=nullptr;
void ScopeSpreadShot(unsigned char* weapon,bool replay,ScopeShot* out) noexcept {
    ++scopeShots;shotCallsAtScope=shotCalls;scopeReplay=replay;scopeWeapon=weapon;*out=ScopeShot{};
}
void ScopeSpreadRestore(const ScopeShot&) noexcept { ++scopeRestores;shotCallsAtScopeRestore=shotCalls; }
namespace insects {
bool FlameShot(unsigned char*,unsigned,bool,const float*) noexcept { return false; }
}
namespace gpufx {   // gpufx.cpp: the War Thunder layers (gpufx_sim_test); no stock muzzle effect to hold back here
int shotAborts=0;
void ShotBegin(unsigned char*,unsigned muzzle,PendingShot& shot) noexcept { shot.reserved=true;shot.emitter=muzzle; }
void ShotEnd(unsigned char*,const PendingShot& shot,bool completed) noexcept {
    if(!completed && shot.reserved && shot.emitter==3)++shotAborts;
}
}
bool InSession() noexcept { return false; }
const void* remoteJet=nullptr;
bool OnlineRunsHere(const void* v) noexcept { return !remoteJet || v!=remoteJet; }
bool WastedFire(const void*,const void*) noexcept { return false; }   // wastedfire.cpp: no fire wasted here
void WatchTarget(const void*) noexcept {}                           // wastedfire.cpp: nothing watched here
bool WastedOnEveryShooter(const void*) noexcept { return false; }   // wastedfire.cpp: none left out of the picks
bool HoldFire(const void*,const void*,const float*,float,float,float*) noexcept { return false; }
online::CopyOwner SetSpawnOwner(online::CopyOwner owner) noexcept { return owner; }
Config inputConfig{};
ULONGLONG inputTime=10000;
bool testView=false;
const wchar_t* shotFile=L"EDF6VC_MEDIC_GUN.SGO";
std::size_t shotFileLength=std::wcslen(shotFile);
int fileQueries=0,obsoleteWarnings=0;
const wchar_t* WeaponFile(const unsigned char*,std::size_t* length) noexcept {
    ++fileQueries;*length=shotFileLength;return shotFile;
}
float inputVP[16]{};
const Config& Cfg() noexcept { return inputConfig; }
ULONGLONG GameMs() noexcept { return inputTime; }
bool MapHoldsKeys() noexcept { return false; }
bool MapPadState(std::uint16_t*,std::uint8_t*,std::uint8_t*) noexcept { return false; }
bool KnownVehicle(const void*) noexcept { return false; }
void Log(const char* format,...) noexcept {
    if(std::strstr(format,"obsolete EDF6VC_COAX_MG.SGO"))++obsoleteWarnings;
}
bool LastViewProj(float* out) noexcept {
    if(testView)std::memcpy(out,inputVP,sizeof(inputVP));
    return testView;
}
bool CameraRay(float* eye,float* dir) noexcept {
    eye[0]=eye[1]=eye[2]=0.0f;
    dir[0]=0.0f;dir[1]=-0.5f;dir[2]=std::sqrt(0.75f);
    return testView;
}
PlayerFix player{};
ULONGLONG GameFrame() noexcept { return inputTime/16; }
SceneStep SceneStepNow() noexcept { return {}; }   // unreadable: NearestEnemyThisStep walks live
void MissingDependency() noexcept { void(*volatile stop)()=std::abort;stop(); }
void SuppressBump(bool) noexcept { MissingDependency(); }
void SetObjectTeam(unsigned char*,std::int32_t) noexcept { MissingDependency(); }
// The plugin's jets: reached only by CheckDroneFrame's HeliFrame (testJets), unavailable elsewhere.
bool testJets=false,testFliesItself=false;
int jetFrames=0,propellerFrames=0,discards=0;
bool SteelTideActive() noexcept { return false; }   // combined_arms.cpp: no Steel Tide here
bool IsJet(const void*) noexcept { if(!testJets)MissingDependency();return testJets; }
bool JetFliesItself(const void*) noexcept { if(!testJets)MissingDependency();return testFliesItself; }
bool JetInLine(const float*,const float*,const void*) noexcept { MissingDependency();return false; }
void JetFrame(unsigned char*) noexcept { if(!testJets)MissingDependency();++jetFrames; }
void JetPilotOff(unsigned char*) noexcept { if(!testJets)MissingDependency();++discards; }
void JetPropellers(unsigned char*) noexcept { if(!testJets)MissingDependency();++propellerFrames; }
bool SupportRescueAt(const float*,wchar_t*,std::size_t) noexcept { MissingDependency();return false; }
PluginBody inputBody=PluginBody::none;
PluginBody BodyOf(const void*) noexcept { return inputBody; }
bool IsSub(const void*) noexcept { MissingDependency();return false; }
bool SubDeck(const float*,float*) noexcept { MissingDependency();return false; }
bool SupportAircraftOwned(const void*) noexcept { return false; }   // no support deployment in this test
float SubHullGap(const float*) noexcept { MissingDependency();return 0.0f; }
bool IsPlayerJet(const void*) noexcept { MissingDependency();return false; }
bool InstallNpcGunnerAim() noexcept { MissingDependency();return false; }
bool NpcGunnerAimReady() noexcept { return true; }
bool AiGunner(const unsigned char*,const unsigned char*) noexcept { MissingDependency();return false; }
bool IsSazabi(const void*) noexcept { return false; }
bool IsDreadnought(const void*) noexcept { return false; }
namespace jet { int LockersOf(const void*,float (*)[3],int) noexcept { MissingDependency();return 0; } }
int MissilesHomingAt(const float*,float,float (*)[3],int) noexcept { MissingDependency();return 0; }
unsigned char* PlayerHuman() noexcept { MissingDependency();return nullptr; }
bool FuelGauge(const void*,FuelReading*) noexcept { MissingDependency();return false; }
PlayArea MapPlayArea() noexcept { MissingDependency();return PlayArea{}; }
bool MoveAreaBox(float*,float*) noexcept { MissingDependency();return false; }
bool CommandVehicleLive(const ObjRef&) noexcept { MissingDependency();return false; }
bool ReadCommandUnit(const ObjRef&,const char*,const mapcmd::Command&,bool,CommandUnit*) noexcept { MissingDependency();return false; }
float GroundClearance(const float*) noexcept { MissingDependency();return 0.0f; }
float CeilingY() noexcept { MissingDependency();return 0.0f; }
float GameStep(ULONGLONG) noexcept { MissingDependency();return 1.0f/60.0f; }
float ClosureIn(const float*,const float*,float,float,float,float,bool*) noexcept { MissingDependency();return 0.0f; }
Gpws GpwsOf(float,bool) noexcept { MissingDependency();return Gpws::none; }
// stores.cpp: the stand-in helicopters carry no external stores.
int ReadStores(unsigned char*,Store*,int) noexcept { return 0; }
float inputCrewKg=0.0f;
Burden BurdenOver(float dryKg,const Store*,int,float crewKg) noexcept {
    return Burden{1.0f+crewKg/dryKg,0.0f};
}
float SeatedCrewMass(const unsigned char*) noexcept { return inputCrewKg; }
}

namespace {
using namespace crew;
alignas(16) unsigned char inputVehicle[0x2100]{},inputSeat[0x340]{},inputHuman[0x400]{},inputCtrl[0x10]{};
float recordedInput[5]{};
const float* recordedPointer=nullptr;
const unsigned char* recordedContact=nullptr;
void* recordedBody=nullptr;
int checks=0,calls=0;
alignas(16) unsigned char medicWeapon[0xC00]{};
int shotCounter=7;
bool shotReplay=false;
unsigned char shotPermission=0;

void Check(bool condition,const char* what) {
    ++checks;
    if(!condition){std::fprintf(stderr,"FAIL: %s\n",what);std::exit(1);}
}
void __fastcall StockAttitude(unsigned char* attitude,void* body,const float* input,const unsigned char* contact) {
    Check(attitude==inputVehicle+kHeadRight,"stock attitude receives the same attitude object");
    recordedBody=body;recordedContact=contact;recordedPointer=input;
    std::memcpy(recordedInput,input,sizeof(recordedInput));++calls;
}

void CheckPassThrough(const char* what) {
    float input[5]={0.2f,0.4f,0.7f,1.0f,-0.3f};
    const unsigned char contact=2;
    PlayerAttitudeHook(inputVehicle+kHeadRight,inputVehicle,input,&contact);
    Check(recordedPointer==input && std::memcmp(recordedInput,input,sizeof(input))==0,what);
    Check(recordedBody==inputVehicle && recordedContact==&contact,"stock body/contact arguments are preserved");
}

void __fastcall StockMedicShot(unsigned char* weapon,unsigned muzzle,void* overrideParam,int* counter,bool replay) {
    Check(weapon==medicWeapon && muzzle==3 && overrideParam==(replay ? inputSeat : nullptr) && counter==&shotCounter,
          "shot forwards all register arguments unchanged");
    ++shotCalls;shotReplay=replay;shotPermission=weapon[kWeaponFriendlyDamage];
    Put<int>(weapon,0xBD4,1); // Native fire's recoil marker, reached only if the hook permits the shot.
}

int shotSends=0,aimShotsAtSend=-1;
void __fastcall StockShotSend(unsigned char* weapon,unsigned muzzle,unsigned shots,unsigned seed) {
    Check(weapon==medicWeapon && muzzle==3 && shots==2 && seed==7,"the send gets the local fire's arguments unchanged");
    ++shotSends;aimShotsAtSend=aimShots;
}

// The local fire 0x690CC0 sends its shot rows (0x690D3B) before its shot entry 0x696FD0 (0x690D54): the first person's
// turn is made before the send and the shot entry takes it, not a second turn; any other entry turns its own round.
void __fastcall ThrowShot(unsigned char*,unsigned,void*,int*,bool) {
    RaiseException(0xE1322AAFu,0,0,nullptr);
}
void CheckShotAborted() {
    const auto prior=BeginLaserShot(inputSeat,7);
    const int aims=aimRestores,scopes=scopeRestores,kicks=firstPersonShots;
    medicShotNext=&ThrowShot;
    bool caught=false;
    __try { MedicShotHook(medicWeapon,3,nullptr,&shotCounter,false); }
    __except(GetExceptionCode()==0xE1322AAFu ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) { caught=true; }
    Check(caught && gpufx::shotAborts==1 && firstPersonShots==kicks,"an aborted shot propagates and cancels its emission");
    Check(laserShot.weapon==inputSeat && laserShot.muzzle==7 && aimRestores==aims+1 && scopeRestores==scopes+1,
          "an aborted shot restores the outer laser source, scope and aim");
    EndLaserShot(prior);
    medicShotNext=&StockMedicShot;
}
void CheckShotSend() {
    const int32_t rel=static_cast<int32_t>(kShotSend-(kShotSendCall+5));
    image[kShotSendCall]=0xE8;std::memcpy(image+kShotSendCall+1,&rel,4);
    Check(InstallShotSend() && shotSendNext==reinterpret_cast<ShotSendFn>(image+kShotSend),"the send's call is redirected");
    int32_t now=0;std::memcpy(&now,image+kShotSendCall+1,4);
    Check(image[kShotSendCall]==0xE8 && now!=rel,"the call at 0x690D3B no longer goes straight to 0x694910");
    shotSendNext=&StockShotSend;medicShotNext=&StockMedicShot;
    float rows[12]{};aimRowsGiven=rows;
    const int aims=aimShots,restores=aimRestores,shotsBefore=shotCalls;
    ShotSendHook(medicWeapon,3,2,7);
    Check(shotSends==1 && aimShotsAtSend==aims+1 && aimMuzzle==3 && !aimReplay,"the round is turned before its rows are sent");
    aimRowsGiven=nullptr;
    MedicShotHook(medicWeapon,3,nullptr,&shotCounter,false);
    Check(shotCalls==shotsBefore+1 && aimShots==aims+1,"the shot entry right after the send takes that turn, no second one");
    Check(aimRestores==restores+1 && aimRowsRestored==rows && shotCallsAtRestore==shotsBefore+1,
          "the sent turn's rows are put back after the stock shot");
    MedicShotHook(medicWeapon,3,nullptr,&shotCounter,false);
    Check(aimShots==aims+2 && aimRowsRestored==nullptr,"another entry (no send before it) turns its own round");
    ShotSendHook(medicWeapon,3,2,7);
    MedicShotHook(medicWeapon,3,inputSeat,&shotCounter,true);
    Check(aimShots==aims+4 && aimReplay,"a replayed round never takes a sent turn");
    shotSendNext=nullptr;
}

void CheckMedicPermission() {
    Check(!InstallShotEntry() && !medicShotNext,"unknown shot signature leaves hook off");
    std::memcpy(image+kMedicShot,kMedicShotSig,sizeof(kMedicShotSig));
    // The first person installs the entry on its own check, before or without the heli profile (medicOn false).
    Check(!medicOn && InstallShotEntry() && InstallMedicPermission(),"matching shot installs once, without the heli profile");
    auto* trampoline=reinterpret_cast<unsigned char*>(medicShotNext);
    Check(std::memcmp(trampoline,kMedicShotSig,sizeof(kMedicShotSig))==0,"trampoline copies complete 15-byte prologue");
    Check(At<const void*>(trampoline,sizeof(kMedicShotSig)+6)==image+kMedicShot+sizeof(kMedicShotSig),"trampoline resumes at instruction boundary");
    medicShotNext=&StockMedicShot;
    Put<const void*>(medicWeapon,0x120,inputVehicle);Put<const void*>(inputVehicle,0,image+kVt410);
    Put<float>(medicWeapon,kWeaponDamage,-150.0f);
    inputConfig.enabled=false;inputConfig.medicGunnerAim=false;
    medicWeapon[kWeaponFriendlyDamage]=0;
    reinterpret_cast<MedicShotFn>(image+kMedicShot)(medicWeapon,3,nullptr,&shotCounter,false);
    Check(shotCalls==1 && shotPermission==0 && firstPersonShots==1,
          "without the heli profile the entry still tells the first person, its medic work off");
    shotCalls=0;firstPersonShots=0;gunShakeShots=0;aimShots=0;aimRestores=0;scopeShots=0;scopeRestores=0;medicOn=true;
    // Invoke the installed entry, including the fifth (stack) replay argument.
    for(bool replay:{false,true}) {
        medicWeapon[kWeaponFriendlyDamage]=0; // RideAi or subsequent mission script cleared it.
        reinterpret_cast<MedicShotFn>(image+kMedicShot)(medicWeapon,3,replay ? inputSeat : nullptr,&shotCounter,replay);
        Check(shotReplay==replay,"shot replay stack argument is preserved");
        Check(shotPermission==1,"permission restored before local or replay parameter consumption");
    }
    Check(shotCalls==2,"native shot called exactly once per invocation");
    Check(gunShakeShots==2,"the picture's shake hears each round of the shot entry once");
    Check(firstPersonShots==2 && firstPersonShotWeapon==medicWeapon && shotCallsAtFirstPersonShot==2,
          "the first person is told of each round after the stock shot");
    Check(aimShots==2 && aimRestores==2 && shotCallsAtAim==1 && shotCallsAtRestore==2 && aimMuzzle==3 && aimReplay &&
          aimWeapon==medicWeapon,"the first person's aim turns each round before the stock shot and puts it back after");
    Check(scopeShots==2 && scopeRestores==2 && shotCallsAtScope==1 && shotCallsAtScopeRestore==2 && scopeReplay &&
          scopeWeapon==medicWeapon,"the scope's cone is set before each stock shot and put back after it");
    const int before=shotCalls;
    for(const wchar_t* file:{L"EDF6VC_COAX_MG.SGO",L"edf6vc_coax_mg.sgo"})for(bool replay:{false,true}) {
        shotFile=file;shotFileLength=std::wcslen(file);Put<int>(medicWeapon,0xBD4,0);
        reinterpret_cast<MedicShotFn>(image+kMedicShot)(medicWeapon,3,replay ? inputSeat : nullptr,&shotCounter,replay);
        Check(shotCalls==before && At<int>(medicWeapon,0xBD4)==0,"retired local/replay shot cannot reach native recoil marker");
    }
    Check(firstPersonShots==2,"a refused round tells the first person nothing");
    Check(aimShots==2 && aimRestores==2,"a refused round is not turned by the first person's aim");
    Check(scopeShots==2 && scopeRestores==2,"a refused round's cone is not touched by the scope");
    Check(obsoleteWarnings==1,"old data prompts one installer-regeneration diagnostic");
    for(const wchar_t* file:{L"V_403TANK_MACHINEGUN.SGO",L"EDF6VC_COAX_MG.SGO.NEW",L"OTHER_COAX_MG.SGO"}) {
        shotFile=file;shotFileLength=std::wcslen(file);
        for(bool replay:{false,true}) {
            const int oldCalls=shotCalls;Put<int>(medicWeapon,0xBD4,0);
            reinterpret_cast<MedicShotFn>(image+kMedicShot)(medicWeapon,3,replay ? inputSeat : nullptr,&shotCounter,replay);
            Check(shotCalls==oldCalls+1 && At<int>(medicWeapon,0xBD4)==1,"stock and other custom machine guns retain local/replay fire");
        }
    }
    shotFile=L"EDF6VC_COAX_MG.SGO";shotFileLength=std::wcslen(shotFile)-1;
    Check(!RetiredLoadout(medicWeapon),"a truncated resource name is not the retired file");
    shotFile=L"EDF6VC_MEDIC_GUN.SGO";shotFileLength=std::wcslen(shotFile);
    Check(fileQueries>0,"shot guard consults the actual resource-file adapter");
    for(float damage:{150.0f,0.0f,std::numeric_limits<float>::quiet_NaN(),-std::numeric_limits<float>::infinity()}) {
        Put<float>(medicWeapon,kWeaponDamage,damage);medicWeapon[kWeaponFriendlyDamage]=0;
        MedicShotHook(medicWeapon,3,nullptr,&shotCounter,false);
        Check(shotPermission==0,"damage/zero/nonfinite gun keeps native no-friendly-fire");
    }
    Put<float>(medicWeapon,kWeaponDamage,-150.0f);Put<const void*>(inputVehicle,0,image+kVt506);
    RestoreMedicPermission(medicWeapon);
    Check(medicWeapon[kWeaponFriendlyDamage]==0,"non-410 healing weapon is unchanged");
    Put<const void*>(medicWeapon,0x120,nullptr);RestoreMedicPermission(medicWeapon);
    Check(medicWeapon[kWeaponFriendlyDamage]==0,"missing owner is unchanged");
    RestoreMedicPermission(nullptr);
    CheckShotSend();
    CheckShotAborted();
    inputConfig.enabled=true;inputConfig.medicGunnerAim=true;
    VirtualFree(trampoline,0,MEM_RELEASE);medicShotNext=nullptr;medicOn=false;
}
#include "../src/jet_dispatch.inc"

// Production JetPilotStep with one of the plugin's jets whose seats are all empty: a launched drone (JetFliesItself) is
// flown (JetFrame), as an NPC-piloted jet is; a crewed one with no pilot is not (it waits for its real crew).
void CheckDroneFrame() {
    alignas(16) static unsigned char drone[0x2100]{},seats[0x340]{};
    Put<void*>(drone,kSeats,seats);Put<std::uint64_t>(drone,kSeatCount,1);
    Check(SeatRider(SeatAt(drone,0))==Rider::none && !NpcDriver(drone),"the drone's pilot seat is empty");
    const bool wasProfile=profileOk;
    profileOk=false;testJets=true;inputConfig.jetPilot=true;
    testFliesItself=true;jetFrames=0;JetPilotStep(drone);
    profileOk=true;HeliFrame(drone);
    Check(jetFrames==1 && propellerFrames==1,"only the fixed-wing step flies a launched drone with empty seats");
    remoteJet=drone;
    JetPilotStep(drone);HeliFrame(drone);
    Check(jetFrames==1 && propellerFrames==2 && discards==1,"a replica updates visuals without a second NPC flight step");
    remoteJet=nullptr;JetPilotStep(drone);
    Check(jetFrames==2 && propellerFrames==3,"returning authority resumes a single fixed-wing update");
    inputConfig.jetPilot=false;jetFrames=0;JetPilotStep(drone);
    Check(jetFrames==0 && discards==2,"JetPilot=0 drops the previous drone motion command");
    inputConfig.jetPilot=true;testFliesItself=false;jetFrames=0;JetPilotStep(drone);
    Check(jetFrames==0 && discards==3,"a crewed jet with an empty pilot seat drops its NPC command");
    alignas(16) unsigned char pilot[edf::kHumanPlayer+1]{},ctrl[16]{};
    Put<void*>(pilot,0,image+edf::kDummyRiderVtable);Put<int>(ctrl,8,1);
    Put<void*>(seats,kSeatRider,pilot);Put<void*>(seats,kSeatRiderCtrl,ctrl);
    Check(NpcDriver(drone),"the crewed aircraft fixture has an NPC at the controls");
    remoteJet=drone;JetPilotStep(drone);
    Check(jetFrames==0,"an NPC seat does not grant local flight authority over a replica");
    remoteJet=nullptr;JetPilotStep(drone);HeliFrame(drone);
    Check(jetFrames==1,"a local NPC pilot flies once across both dispatchers");
    Put<void*>(seats,kSeatRider,nullptr);Put<void*>(seats,kSeatRiderCtrl,nullptr);
    profileOk=wasProfile;testJets=false;testFliesItself=false;
}
}  // namespace

int main() {
    using namespace crew;
    // The copied prologue ends on an instruction boundary before LEA RBP; a mismatch never patches a foreign body.
    constexpr std::size_t imageSize=0x1800000;
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,imageSize,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));
    Check(image!=nullptr,"stand-in image allocated");
    Put<const void*>(inputVehicle,0,aircraft::fixtureTable);
    Check(!IsHelicopter(inputVehicle),"dedicated wing never enters rotor classification");
    Put<const void*>(inputVehicle,0,image+kVt506);
    for(float mark:{7201.f,7202.f}) {
        Put<float>(inputVehicle,0x162C,mark);
        Check(!IsHelicopter(inputVehicle) && !TypeOf(inputVehicle),"legacy player wing also bypasses rotor tuning");
    }
    for(auto body:{PluginBody::jet,PluginBody::sub,PluginBody::sazabi,PluginBody::dreadnought}) {
        inputBody=body;
        Put<float>(inputVehicle,0x162C,body==PluginBody::jet ? 7001.f : body==PluginBody::sub ? 7101.f :
                                       body==PluginBody::sazabi ? 7401.f : 7601.f);
        Check(IsHelicopter(inputVehicle),"the native 506 layout remains available to weapons and replication");
        Check(!UsesHelicopterPilot(inputVehicle) && !HeliCrewed(inputVehicle),
              "a marked 506 never becomes the rescue helicopter or gets a rotor pilot");
    }
    inputBody=PluginBody::none;
    Put<float>(inputVehicle,0x162C,0.f);
    for(unsigned vt:{kVt409,kVt410,kVt506}) {
        Put<const void*>(inputVehicle,0,image+vt);
        Check(UsesHelicopterPilot(inputVehicle),"stock helicopter keeps its rotor and rescue controller");
    }
    {
        alignas(16) unsigned char rotor[0x2100]{},first[16]{},replacement[16]{};
        Put<void*>(rotor,0,image+kVt410);Put<void*>(rotor,kSelfCtrl,first);
        Put<int>(first,8,1);Put<int>(first,12,1);Put<int>(replacement,8,1);Put<int>(replacement,12,1);
        WeakRef cached=ObjRef::Of(rotor);
        Check(LivePilotHelicopter(cached) && At<int>(first,12)==2,"the rescue reference retains the accepted generation");
        Put<void*>(rotor,kSelfCtrl,replacement);
        Check(!LivePilotHelicopter(cached),"another live helicopter at the same address cannot inherit rescue orders");
        cached=ObjRef::Of(rotor);
        Check(At<int>(first,12)==1 && LivePilotHelicopter(cached),"a new search can bind the new helicopter independently");
        rotor[kDead]=1;
        Check(!LivePilotHelicopter(cached),"a wreck cannot receive a ferry command or appear as a live rescue");
        rotor[kDead]=0;rotor[objref::kObjectFlags]=objref::kRemoved;
        Check(!LivePilotHelicopter(cached),"a removed scene vehicle is no longer the rescue helicopter");
        rotor[objref::kObjectFlags]=0;Put<void*>(rotor,0,image+kVt506);inputBody=PluginBody::jet;
        Check(!LivePilotHelicopter(cached),"a marked aircraft is excluded even while the reference is fresh");
        inputBody=PluginBody::none;Put<int>(replacement,8,0);
        Check(!LivePilotHelicopter(cached),"expired identity is rejected before reading the vehicle");
        cached.Reset();
        Check(!LivePilotHelicopter(cached) && At<int>(replacement,12)==1,"reset drops the final cached weak reference");
    }
    CheckMedicPermission();
    Check(!InstallPlayerAttitude() && !playerAttitudeNext,"unknown attitude entry leaves the hook off");
    std::memcpy(image+kPlayerAttitude,kPlayerAttitudeSig,sizeof(kPlayerAttitudeSig));
    Check(!InstallPlayerAttitude(),"unknown native yaw contract leaves mouse flight off");
    std::memcpy(image+kPlayerYawUpdate,kPlayerYawUpdateSig,sizeof(kPlayerYawUpdateSig));
    std::memcpy(image+kPlayerYawConvert,kPlayerYawConvertSig,sizeof(kPlayerYawConvertSig));
    Check(InstallPlayerAttitude() && playerAttitudeNext,"matching prologue installs the attitude trampoline");
    Check(image[kPlayerAttitude]==0xFF && image[kPlayerAttitude+1]==0x25,"absolute detour installed");
    auto trampoline=reinterpret_cast<void*>(playerAttitudeNext);
    playerAttitudeNext=&StockAttitude;

    Put<const void*>(inputVehicle,kSelfCtrl,inputCtrl);
    Put<const void*>(inputVehicle,kSeats,inputSeat);Put<std::uint64_t>(inputVehicle,kSeatCount,1);
    Put<const void*>(inputSeat,kSeatRider,inputHuman);Put<const void*>(inputSeat,kSeatRiderCtrl,inputCtrl);
    Put<int>(inputCtrl,8,1);Put<const void*>(inputHuman,kHumanPad,inputHuman);inputHuman[kHumanPlayer]=1;
    Put<float>(inputVehicle,kPlayerMaxTilt,0.6f);Put<float>(inputVehicle,kMaxYaw,1.0f);
    Put<float>(inputVehicle,0x1620,0.15f);Put<float>(inputVehicle,kYawSmooth,0.005f);
    Put<float>(inputVehicle,kSpeedGain,20.0f);Put<float>(inputVehicle,kBlend,1.0f);Put<float>(inputVehicle,kDamp,0.99f);
    Put<float>(inputVehicle,kRotor,0.424f);
    const float dryMass=HeliMass(inputVehicle);
    inputCrewKg=200.0f;
    Check(dryMass==1.0f && HeliMass(inputVehicle)>dryMass && FlightNow(inputVehicle).blend<1.0f,
          "two equipped crew make a stock helicopter heavier even without any weapon stores");
    inputCrewKg=4.0f*572.0f;   // the heaviest kit of the game, a Fencer's (soldier_mass_test)
    const float lift=At<float>(inputVehicle,kLiftPerRotor),liftMass=At<float>(inputVehicle,kLiftMass);
    Put<float>(inputVehicle,kLiftPerRotor,34.0f/60.0f);Put<float>(inputVehicle,kLiftMass,1.0f);
    Check(HeliMass(inputVehicle)<1.42f && aim::HoverRotor(FlightNow(inputVehicle).lift,At<float>(inputVehicle,kLiftMass))<0.65f,
          "four Fencers with the heaviest kit aboard: the rotor that holds it up stays well below full");
    Put<float>(inputVehicle,kLiftPerRotor,lift);Put<float>(inputVehicle,kLiftMass,liftMass);
    inputCrewKg=0.0f;
    Check(HeliMass(inputVehicle)==dryMass,"empty seats restore the clean mass");
    Pilot& pilot=pilots[0];pilot=Pilot{};pilot.ref=ObjRef::Of(inputVehicle);pilot.lastMs=inputTime;
    pilot.aim[2]=1.0f;pilot.hover=0.424f;
    const float pos[3]={0.0f,0.0f,0.0f},forward[3]={0.0f,0.0f,1.0f},right[3]={-1.0f,0.0f,0.0f};
    // Actual native angular pipeline: lagged angle +1604, then angle*spring*60 with the body's
    // angular blending. The previous test treated maxYaw as rad/s and missed the Brute's oscillation.
    for(float smoothing:{0.005f,0.03f})for(float sign:{1.0f,-1.0f}) {
        const float raw=sign*50.0f*kPi/180.0f,angularBlend=smoothing<0.01f ? 0.025f : 0.125f;
        Put<float>(inputVehicle,kMaxYaw,raw);Put<float>(inputVehicle,kYawSmooth,smoothing);
        Put<float>(inputVehicle,0x1604,0.0f);
        pilot.aim[0]=std::sin(0.4f);pilot.aim[1]=0.0f;pilot.aim[2]=std::cos(0.4f);
        pilot.yawRate=0.0f;
        float heading=0.0f,bodyRate=0.0f,lastError=0.0f,lastRate=0.0f;
        for(int frame=0;frame<1200;++frame) {
            const float nose[3]={std::sin(heading),0.0f,std::cos(heading)};
            const float side[3]={-std::cos(heading),0.0f,std::sin(heading)};
            AimFly(pilot,inputVehicle,inputSeat,pos,nose,side,false,100.0f,1.0f/60.0f,inputTime);
            float state=At<float>(inputVehicle,0x1604);
            state+=(raw*At<float>(inputVehicle,kInYaw)-state)*smoothing;
            Put<float>(inputVehicle,0x1604,state);
            bodyRate+=(state*0.15f*60.0f-bodyRate)*angularBlend;
            heading+=bodyRate/60.0f;pilot.yawRate+=(bodyRate-pilot.yawRate)*0.3f;
            if(frame>=600){lastError=std::fmax(lastError,std::fabs(heading-0.4f));lastRate=std::fmax(lastRate,std::fabs(bodyRate));}
        }
        Check(lastError<0.01f && lastRate<0.01f,"released mouse settles without repeated yaw reversals under real native lag/gain");
    }
    pilot.aim[0]=pilot.aim[1]=0.0f;pilot.aim[2]=1.0f;pilot.yawRate=0.0f;
    Put<float>(inputVehicle,kMaxYaw,1.0f);Put<float>(inputVehicle,kYawSmooth,0.005f);Put<float>(inputVehicle,0x1604,0.0f);
    // Actual Root.cpk Heron YG10E request parameters (AWEAPON371) and N9 Eros. Exercise the production
    // controller through full acceleration/braking, including the original high-damping failure. The War Thunder model
    // (heli_wt.h, 2026-11-30): W tilts the disk, the drags hold it at its prototype's top (heli_aero.h: the 506 lifting 34
    // flies as the MD 530F, 70 as the Mi-24V); let go in the hover mode it brakes.
    const float fullTilt=At<float>(inputVehicle,kPlayerMaxTilt);
    const auto pitchAim=[&](float el){pilot.aim[0]=pilot.aim[1]=0.0f;pilot.aim[2]=1.0f;Put<float>(inputSeat,kSeatLY,el/fullTilt);};
    // The stock actuators the player's frames quicken (PlayerMouseTune) and put back.
    Put<float>(inputVehicle,kRotorUp,0.001f);Put<float>(inputVehicle,kRotorDown,0.0007f);Put<float>(inputVehicle,kTiltSmooth,0.005f);
    Put<float>(inputVehicle,kLiftPerRotor,70.0f/60.0f);
    Check(&AirframeOf(inputVehicle)==&heliaero::kHind,"a 506-class heli lifting 70 (the Heron 602) flies as the Mi-24V");
    Put<float>(inputVehicle,kLiftPerRotor,34.0f/60.0f);Put<float>(inputVehicle,kVertDamp,0.95f);Put<float>(inputVehicle,kRotorIdle,0.13f);
    Check(TypeOf(inputVehicle)!=nullptr && &AirframeOf(inputVehicle)==&heliaero::kLittleBird,
          "a 506-class heli lifting 34 (the N9 Eros) flies as the MD 530F");
    Check(!pilot.mode.on,"flight is the default instead of hover");
    Check(pilot.mode.Step(true) && pilot.mode.on && !pilot.mode.Step(true),"hover toggles on the rising edge");
    Check(!pilot.mode.Step(false) && pilot.mode.Step(true) && !pilot.mode.on,"releasing and pressing returns to flight");
    for(float damp:{0.99f,0.999f}) {
        pilot.mode.on=true;
        const float gain=damp<0.995f ? 90.0f : 80.0f,blend=damp<0.995f ? 0.003f : 0.0003f;
        const float top=blend*gain/(1.0f-damp*(1.0f-blend));
        Put<float>(inputVehicle,kSpeedGain,gain);Put<float>(inputVehicle,kBlend,blend);Put<float>(inputVehicle,kDamp,damp);
        inputConfig.heliSpeed=65.0f;
        PlayerAssist(inputVehicle);
        Check(std::fabs(PlayerTop(inputVehicle)-65.0f)<0.01f,"the stock player helicopter reaches the configured top speed");
        inputConfig.heliSpeed=0.0f;
        PlayerAssist(inputVehicle,true);
        PlayerMouseTune(inputVehicle,true,true);
        Check(At<float>(inputVehicle,kRotorUp)==0.001f && At<float>(inputVehicle,kRotorDown)==0.0007f &&
              At<float>(inputVehicle,kTiltSmooth)==kPlayerTiltSmooth,"grounded mouse flight keeps stock rotor spin-up rates");
        PlayerMouseTune(inputVehicle,true,false);
        Check(At<float>(inputVehicle,kRotorUp)==aim::kPlayerRotorRate && At<float>(inputVehicle,kRotorDown)==aim::kPlayerRotorRate &&
              At<float>(inputVehicle,kTiltSmooth)==kPlayerTiltSmooth,"airborne mouse flight quickens the rotor and the tilt");
        Check(std::fabs(PlayerTop(inputVehicle)-top)<0.01f,"player assist preserves the request's actual top speed");
        // The mouse flight: the stock blend kept, the gain raised so a stick of at most 1 flies the model's step.
        PlayerAssist(inputVehicle,true,true);
        Check(At<float>(inputVehicle,kBlend)==blend &&
              At<float>(inputVehicle,kSpeedGain)*blend>=heliwt::Authority(damp,blend,AirframeOf(inputVehicle))-1e-3f,
              "mouse flight keeps the stock blend and gives the stock law the model's authority");
        const float modelTop=ModelTop(inputVehicle,atmo::kSeaLevel);
        Check(std::fabs(modelTop-heliaero::kLittleBird.published)<0.05f*heliaero::kLittleBird.published,
              "the clean Eros's model top is the MD 530F's published top speed");
        const auto fly=[&](int frames,float* peak) {
            for(int frame=0;frame<frames;++frame) {
                AimFly(pilot,inputVehicle,inputSeat,pos,forward,right,false,100.0f,1.0f/60.0f,inputTime);
                Check(std::fabs(At<float>(inputVehicle,kInForward))<=1.0f+1e-5f,"the model's step fits a full stick");
                const float desired=At<float>(inputVehicle,kSpeedGain)*At<float>(inputVehicle,kInForward);
                pilot.vel[2]=damp*pilot.vel[2]+At<float>(inputVehicle,kBlend)*(desired-damp*pilot.vel[2]);
                if(peak)*peak=std::fmax(*peak,std::fabs(pilot.vel[2]));
                if(frame==59 && peak)Check(pilot.vel[2]<0.5f*modelTop,"W has inertia: one second is far from the top speed");
            }
        };
        pilot.hold={};pilot.vel[0]=pilot.vel[1]=pilot.vel[2]=0.0f;pilot.tilt={};
        pitchAim(-fullTilt);
        float peak=0.0f;
        fly(3600,&peak);
        Check(std::fabs(pilot.hold.speed-modelTop)<0.5f && std::fabs(pilot.vel[2]-modelTop)<0.02f*modelTop && peak<1.02f*modelTop,
              "W held reaches the model's top speed (its prototype's) through the native velocity law");
        pitchAim(0.0f);
        fly(1200,nullptr);
        Check(pilot.hold.speed==0.0f && std::fabs(pilot.vel[2])<0.05f,"the hover mode's keys let go brake to hover without reversing");
        Put<float>(inputSeat,kSeatLY,1.0f);Put<float>(inputVehicle,kInThrottle,0.75f);
        pitchAim(-fullTilt);
        AimFly(pilot,inputVehicle,inputSeat,pos,forward,right,true,0.0f,1.0f/60.0f,inputTime);
        Check(pilot.hold.speed==0.0f && At<float>(inputVehicle,kInForward)==0.0f && At<float>(inputVehicle,kInThrottle)==0.75f,
              "grounded controller leaves the native takeoff throttle and clears forward motion");
        Put<float>(inputSeat,kSeatLY,-1.0f);
        AimFly(pilot,inputVehicle,inputSeat,pos,forward,right,true,0.0f,1.0f/60.0f,inputTime);
        Check(At<float>(inputVehicle,kInThrottle)==0.75f && pilot.pitchIn==0.0f,"W on the ground does not change collective or pitch the parked helicopter");
        Put<float>(inputSeat,kSeatAscend,1.0f);
        AimFly(pilot,inputVehicle,inputSeat,pos,forward,right,true,0.0f,1.0f/60.0f,inputTime);
        Check(At<float>(inputVehicle,kInThrottle)==1.0f && At<float>(inputVehicle,kInForward)==0.0f,"Space takes off vertically even while W is held");
        Put<float>(inputSeat,kSeatAscend,0.0f);
        Put<float>(inputSeat,kSeatLY,0.0f);pitchAim(0.0f);
        PlayerMouseTune(inputVehicle,false);
        Check(At<float>(inputVehicle,kRotorUp)==0.001f && At<float>(inputVehicle,kRotorDown)==0.0007f &&
              At<float>(inputVehicle,kTiltSmooth)==0.005f,"a pad puts the stock rotor and tilt back");
        PlayerMouseTune(inputVehicle,true);
        pilot.groundAt=0;AssistOff(inputVehicle);
        Check(At<float>(inputVehicle,kSpeedGain)==gain && At<float>(inputVehicle,kBlend)==blend,"leaving restores request parameters");
        Check(At<float>(inputVehicle,kRotorUp)==0.001f && At<float>(inputVehicle,kRotorDown)==0.0007f &&
              At<float>(inputVehicle,kTiltSmooth)==0.005f,"leaving restores the stock rotor and tilt");
        Heli npc{},replica{};
        inputConfig.heliSpeed=25.0f;inputConfig.heliAgility=4.0f;
        Tune(npc,inputVehicle);Tune(replica,inputVehicle);
        const float tuned=npc.params[1]*npc.params[0]/(1.0f-damp*(1.0f-npc.params[1]));
        Check(std::fabs(tuned-25.0f)<0.01f && npc.top==25.0f,"NPC speed tuning remains valid with high native damping");
        Check(std::memcmp(npc.params,replica.params,sizeof(npc.params))==0,"replica derives the same physics parameters as authority");
        inputConfig.heliSpeed=0.0f;Tune(npc,inputVehicle);
        Check(std::fabs(npc.top-top)<0.01f,"disabled NPC speed tuning reports actual stock speed rather than a fixed estimate");
    }
    inputConfig.heliSpeed=25.0f;
    Check(PilotOf(inputVehicle,forward,inputTime)==&pilot,"boarding again publishes a fresh pilot record");
    pilot.hold={};pilot.vel[0]=pilot.vel[1]=pilot.vel[2]=0.0f;
    Put<float>(inputVehicle,kSpeedGain,20.0f);Put<float>(inputVehicle,kBlend,1.0f);
    // Stock slot 55 has already copied W into movement input. Production AimFly replaces the movement setpoint with the
    // keyboard cyclic; W no longer changes the collective, and the attitude hook receives keyboard pitch.
    Put<float>(inputSeat,kSeatLY,-1.0f);
    const float throttleLevel=0.424f;Put<float>(inputVehicle,kRotor,throttleLevel);
    AimFly(pilot,inputVehicle,inputSeat,pos,forward,right,false,100.0f,1.0f/60.0f,inputTime);
    float* movement=reinterpret_cast<float*>(inputVehicle+kInLateral);
    unsigned char contact=0;
    PlayerAttitudeHook(inputVehicle+kHeadRight,inputVehicle,movement,&contact);
    Check(pilot.hold.speed>0.0f && movement[2]>0.0f && recordedInput[2]>0.0f && !pilot.hold.holding,
          "W pitches nose down in the default free flight without capturing a height");
    pilot.mode.on=true;
    AimFly(pilot,inputVehicle,inputSeat,pos,forward,right,false,100.0f,1.0f/60.0f,inputTime);
    Check(pilot.hold.holding,"switching to hover explicitly engages altitude hold");
    pilot.mode.on=false;
    PlayerAttitudeHook(inputVehicle+kHeadRight,inputVehicle,movement,&contact);
    Check(recordedInput[1]==movement[1] && recordedInput[3]==movement[3] && recordedInput[4]==movement[4],
          "throttle, w and yaw reach the attitude function unchanged");
    Put<float>(inputSeat,kSeatLY,1.0f);Put<float>(inputSeat,kSeatRY,1.0f);
    for(int frame=0;frame<3;++frame)AimFly(pilot,inputVehicle,inputSeat,pos,forward,right,false,100.0f,1.0f/60.0f,inputTime);
    PlayerAttitudeHook(inputVehicle+kHeadRight,inputVehicle,movement,&contact);
    Check(pilot.aim[1]<0.0f && recordedInput[2]<0.0f && pilot.hold.speed<0.0f && movement[2]<0.0f,
          "S raises the nose and backs off even when mouse aims down");
    Put<float>(inputSeat,kSeatLY,-1.0f);Put<float>(inputSeat,kSeatRY,-1.0f);
    for(int frame=0;frame<6;++frame)AimFly(pilot,inputVehicle,inputSeat,pos,forward,right,false,100.0f,1.0f/60.0f,inputTime);
    PlayerAttitudeHook(inputVehicle+kHeadRight,inputVehicle,movement,&contact);
    Check(pilot.aim[1]>0.0f && recordedInput[2]>0.0f && pilot.hold.speed>0.0f && movement[2]>0.0f,
          "W lowers the nose and flies forward even when mouse aims up");
    Put<float>(inputSeat,kSeatLY,0.0f);Put<float>(inputSeat,kSeatRY,0.0f);
    pitchAim(0.0f);
    for(const float rawLX : {-1.0f,1.0f}) {
        Put<float>(inputSeat,kSeatLX,rawLX);
        pilot.tilt={};
        for(int frame=0;frame<20;++frame)
            AimFly(pilot,inputVehicle,inputSeat,pos,forward,right,false,100.0f,1.0f/60.0f,inputTime);
        PlayerAttitudeHook(inputVehicle+kHeadRight,inputVehicle,movement,&contact);
        Check(movement[0]*rawLX<0.0f && recordedInput[0]*rawLX<0.0f,
              "A and D translate and bank along the same axis as the stock seat mapping");
    }
    Put<float>(inputSeat,kSeatLX,0.0f);
    Put<float>(inputSeat,kSeatLY,-1.0f);
    // A coordinated turn: flying forward with the nose turning toward row 0 (a slide's way), the roll the attitude gets is
    // the bank into the turn (the model's disk, heli_wt.h Wanted); the movement's lateral stays the velocity law's.
    Put<float>(inputSeat,kSeatRY,0.0f);
    pilot.vel[2]=15.0f;
    const float turned=0.2f;   // course wanted toward row 0 (right = (-1, 0, 0) here)
    pilot.aim[0]=-std::sin(turned)*std::cos(0.3f);pilot.aim[1]=-std::sin(0.3f);pilot.aim[2]=std::cos(turned)*std::cos(0.3f);
    for(int frame=0;frame<20;++frame) {
        AimFly(pilot,inputVehicle,inputSeat,pos,forward,right,false,100.0f,1.0f/60.0f,inputTime);
    }
    PlayerAttitudeHook(inputVehicle+kHeadRight,inputVehicle,movement,&contact);
    Check(recordedInput[0]>0.1f && recordedInput[0]==pilot.rollIn,"course wanted toward row 0 banks the way a slide there rolls it");
    pitchAim(-0.3f);pilot.yawRate=1.0f;
    AimFly(pilot,inputVehicle,inputSeat,pos,forward,right,false,100.0f,1.0f/60.0f,inputTime);
    PlayerAttitudeHook(inputVehicle+kHeadRight,inputVehicle,movement,&contact);
    Check(std::fabs(recordedInput[0])<1e-5f,"on course a measured yaw transient cannot feed its own bank");
    pilot.yawRate=0.0f;
    pilot.vel[2]=0.0f;
    pitchAim(0.0f);

    inputSeat[kSeatPad]=1;CheckPassThrough("pad control retains stock pitch");inputSeat[kSeatPad]=0;
    inputHuman[kHumanPlayer]=0;CheckPassThrough("NPC/non-player control retains stock pitch");inputHuman[kHumanPlayer]=1;
    inputHuman[0x128]=1;CheckPassThrough("remote player retains stock pitch");inputHuman[0x128]=0;
    pilot.flying=false;CheckPassThrough("inactive mouse flight retains stock pitch");pilot.flying=true;
    ++inputTime;CheckPassThrough("stale input from the previous frame is not applied");--inputTime;
    inputConfig.heliMouseAim=false;CheckPassThrough("disabled mouse mode retains stock pitch");inputConfig.heliMouseAim=true;
    inputConfig.enabled=false;CheckPassThrough("disabled plugin retains stock pitch");inputConfig.enabled=true;

    // A downward native Type-1 camera initializes once, then follows the world mouse direction without a screen tether.
    const float stockEye[3]={0.0f,10.0f,-10.0f},stockLook[3]={0.0f,5.0f,0.0f};
    float cameraEye[3],cameraLook[3];
    pilotCamera={};
    PublishPilotView({pilot.ref,inputSeat,inputTime,{pilot.aim[0],pilot.aim[1],pilot.aim[2]}});
    Check(PlayerHeliCamera(inputSeat,stockEye,stockLook,cameraEye,cameraLook),"local current-frame pilot owns the locator camera");
    Check(pilotCamera.dir[1]<0.0f && std::fabs(cameraEye[1]-10.0f)<1e-5f,"orbit starts from native camera elevation and distance");
    testView=true;std::memset(inputVP,0,sizeof(inputVP)); // Every aim is outside this projection.
    Put<float>(inputSeat,kSeatRX,1.0f);Put<float>(inputSeat,kSeatRY,-0.1f);
    for(int frame=0;frame<180;++frame)AimFly(pilot,inputVehicle,inputSeat,pos,forward,right,false,100.0f,1.0f/60.0f,inputTime);
    const float heldAim[3]={pilot.aim[0],pilot.aim[1],pilot.aim[2]};
    Check(std::fabs(heldAim[0])>0.1f,"mouse yaw moves freely despite an entirely off-screen aim");
    Check(At<float>(inputSeat,kSeatRX)==1.0f && At<float>(inputSeat,kSeatRY)==-0.1f,"flight preserves native seat mouse input");
    Check(PlayerHeliCamera(inputSeat,stockEye,stockLook,cameraEye,cameraLook),"camera follows the changed mouse heading and elevation");
    const float initialViewX=pilotCamera.dir[0];
    inputTime+=16;PublishPilotView({pilot.ref,inputSeat,inputTime,{heldAim[0],heldAim[1],heldAim[2]}});
    Check(PlayerHeliCamera(inputSeat,stockEye,stockLook,cameraEye,cameraLook) && pilotCamera.dir[0]!=initialViewX &&
          std::fabs(pilotCamera.dir[0]-heldAim[0])>0.001f,"camera eases toward mouse instead of jumping to it");
    const float once=pilotCamera.dir[0];
    PlayerHeliCamera(inputSeat,stockEye,stockLook,cameraEye,cameraLook);
    Check(pilotCamera.dir[0]==once,"multiple camera fetches in one game frame do not speed up easing");
    Put<float>(inputSeat,kSeatRX,0.0f);Put<float>(inputSeat,kSeatRY,0.0f);
    const float turnedNose[3]={1.0f,0.0f,0.0f},turnedRight[3]={0.0f,0.0f,1.0f};
    for(int frame=0;frame<180;++frame) {
        inputTime+=16;
        AimFly(pilot,inputVehicle,inputSeat,pos,turnedNose,turnedRight,false,100.0f,1.0f/60.0f,inputTime);
        Check(PlayerHeliCamera(inputSeat,stockEye,stockLook,cameraEye,cameraLook),"camera remains owned with released mouse");
    }
    for(int i=0;i<3;++i)Check(pilot.aim[i]==heldAim[i],"released mouse is not recentered by camera bounds or hull turning");
    for(int i=0;i<3;++i)Check(std::fabs(pilotCamera.dir[i]-heldAim[i])<1e-5f,"camera converges to released mouse direction without reversing");
    // One second of smoothing is independent of camera FPS, including a wrap across +/-pi.
    const float target[3]={-0.1f,0.0f,-std::sqrt(0.99f)};
    float lowFps[3]={0.1f,0.0f,-std::sqrt(0.99f)},highFps[3]={lowFps[0],lowFps[1],lowFps[2]};
    for(int i=0;i<30;++i)aim::EaseView(lowFps,target,1.0f/30.0f);
    for(int i=0;i<144;++i)aim::EaseView(highFps,target,1.0f/144.0f);
    Check(std::fabs(lowFps[0]-highFps[0])<1e-5f && lowFps[2]<-0.99f,"ease is frame independent and takes shortest yaw across pi");
    Put<float>(inputVehicle,kMatrix+12*4,20.0f);
    Check(PlayerHeliCamera(inputSeat,stockEye,stockLook,cameraEye,cameraLook) && cameraLook[0]==20.0f,"orbit translates with aircraft without changing view heading");
    pilotCamera.dir[0]=0.0f;pilotCamera.dir[1]=std::sin(1.0f);pilotCamera.dir[2]=std::cos(1.0f);
    Check(PlayerHeliCamera(inputSeat,stockEye,stockLook,cameraEye,cameraLook) && cameraEye[1]>=stockEye[1],
          "looking up keeps orbit eye above the aircraft at its native height");
    Check(std::fabs((cameraLook[1]-cameraEye[1])/pilotCamera.radius-pilotCamera.dir[1])<1e-5f,
          "height floor lifts both camera points without changing the viewing ray");
    // The cockpit's first person: the level airframe's eye frame turned onto the mouse view, elevation included, the eye kept.
    const float cockpit[16]={-1,0,0,0, 0,1,0,0, 0,0,1,0, 3,4,5,1};
    float fpFrame[16];std::memcpy(fpFrame,cockpit,64);
    Check(PlayerHeliFirstPersonFrame(inputVehicle,0,fpFrame) && std::fabs(fpFrame[9]-std::sin(1.0f))<1e-5f &&
          fpFrame[12]==3.0f && fpFrame[13]==4.0f && fpFrame[14]==5.0f,"first person looks up along the mouse view from the cockpit eye");
    const float down[3]={0.0f,-std::sin(0.5f),std::cos(0.5f)};
    for(int frame=0;frame<120;++frame) {
        inputTime+=16;PublishPilotView({pilot.ref,inputSeat,inputTime,{down[0],down[1],down[2]}});
        std::memcpy(fpFrame,cockpit,64);
        Check(PlayerHeliFirstPersonFrame(inputVehicle,0,fpFrame),"first person stays owned by the mouse pilot");
    }
    Check(std::fabs(fpFrame[9]-down[1])<1e-4f && std::fabs(fpFrame[10]-down[2])<1e-4f && std::fabs(fpFrame[5]-std::cos(0.5f))<1e-4f,
          "mouse down pitches the first-person view while the airframe stays level");
    // Split screen: the other local camera rides another vehicle's seat 0 in first person (and its Type-1 camera asks too).
    // Those asks are not the pilot's view: the pilot's ease keeps converging as if they never came.
    {
        alignas(16) static unsigned char tank[0x2100]{},tankSeat[0x340]{};
        Put<void*>(tank,kSeats,tankSeat);Put<std::uint64_t>(tank,kSeatCount,1);tankSeat[kSeatPad]=1;
        const float up[3]={0.0f,std::sin(0.4f),std::cos(0.4f)};
        float expected[3]={pilotCamera.dir[0],pilotCamera.dir[1],pilotCamera.dir[2]};
        bool untouched=true,followed=true;
        for(int frame=0;frame<6;++frame) {
            inputTime+=16;PublishPilotView({pilot.ref,inputSeat,inputTime,{up[0],up[1],up[2]}});
            float other[16];std::memcpy(other,cockpit,64);
            untouched=untouched && !PlayerHeliFirstPersonFrame(tank,0,other) && std::memcmp(other,cockpit,64)==0 &&
                      !PlayerHeliCamera(tankSeat,stockEye,stockLook,cameraEye,cameraLook);
            std::memcpy(fpFrame,cockpit,64);
            followed=followed && PlayerHeliFirstPersonFrame(inputVehicle,0,fpFrame);
            aim::EaseView(expected,up,0.016f);
            for(int i=0;i<3;++i)followed=followed && std::fabs(pilotCamera.dir[i]-expected[i])<1e-5f;
        }
        Check(untouched,"another local camera's seat 0 is not the mouse pilot's view");
        Check(followed,"another local camera's asks never restart the mouse pilot's ease");
    }
    std::memcpy(fpFrame,cockpit,64);
    Check(!PlayerHeliFirstPersonFrame(inputVehicle,1,fpFrame) && std::memcmp(fpFrame,cockpit,64)==0,"another seat keeps its cockpit frame");
    inputSeat[kSeatPad]=1;Check(!PlayerHeliFirstPersonFrame(inputVehicle,0,fpFrame) && std::memcmp(fpFrame,cockpit,64)==0,
                                "pad first person keeps the cockpit frame");inputSeat[kSeatPad]=0;
    PublishPilotView({pilot.ref,inputSeat,inputTime,{down[0],down[1],down[2]}});
    inputSeat[kSeatPad]=1;Check(!PlayerHeliCamera(inputSeat,stockEye,stockLook,cameraEye,cameraLook),"pad camera remains stock");inputSeat[kSeatPad]=0;
    inputHuman[0x128]=1;Check(!PlayerHeliCamera(inputSeat,stockEye,stockLook,cameraEye,cameraLook),"remote player's camera is untouched");inputHuman[0x128]=0;
    inputConfig.heliMouseAim=false;Check(!PlayerHeliCamera(inputSeat,stockEye,stockLook,cameraEye,cameraLook),"disabled flight releases camera");inputConfig.heliMouseAim=true;
    inputTime+=251;Check(!PlayerHeliCamera(inputSeat,stockEye,stockLook,cameraEye,cameraLook),"stale flight never owns camera");inputTime-=251;
    {
        const auto* oldTable=At<const void*>(inputVehicle,0);
        const float oldMark=At<float>(inputVehicle,0x162C);
        for(int installed=0;installed<2;++installed) {
            Put<const void*>(inputVehicle,0,installed ? static_cast<const void*>(aircraft::fixtureTable) : image+kVt506);
            Put<float>(inputVehicle,0x162C,7201.f);
            PublishPilotView({pilot.ref,inputSeat,inputTime,{down[0],down[1],down[2]}});
            std::memcpy(fpFrame,cockpit,64);
            Check(!PlayerHeliFirstPersonFrame(inputVehicle,0,fpFrame) && std::memcmp(fpFrame,cockpit,64)==0 &&
                  !PlayerHeliCamera(inputSeat,stockEye,stockLook,cameraEye,cameraLook),
                  "a stale rotor pilot cannot steer either camera on a dedicated or legacy wing");
        }
        Put<const void*>(inputVehicle,0,oldTable);Put<float>(inputVehicle,0x162C,oldMark);
    }
    {
        const aim::Rotor rotor{0.56f,0.95f,0.1f,0.05f,0.05f};
        const float hover=0.42f;
        Check(std::fabs(aim::ManualCollectiveThrottle(0.0f,hover,hover,rotor)-hover)<1e-5f,
              "free flight releases to neutral collective");
        const float drifting[3]={0.0f,8.0f,0.0f};
        aim::Hold hold{};hold.holding=true;
        float pitch=0.0f;
        const float level[3]={0.0f,0.0f,1.0f};
        const auto free=aim::Instructor(hold,level,level,pos,drifting,0.0f,0.0f,65.0f,8.0f,0.6f,
                                       false,false,100.0f,0.0f,&pitch,false);
        Check(!hold.holding && free.climb==0.0f,"releasing the throttle in flight never captures an altitude");
    }
    CheckDroneFrame();
    VirtualFree(trampoline,0,MEM_RELEASE);VirtualFree(image,0,MEM_RELEASE);
    std::printf("heli_player_input: %d production-path checks passed (%d attitude calls)\n",checks,calls);
    return 0;
}
