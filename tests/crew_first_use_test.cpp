// Run the production auto-crew and boarding-entrance paths against native-layout seats.
#define EDF6_TEST_AIRCRAFT_CLASS
#include "../src/crew.cpp"
#include "aircraft_dispatch_fixture.h"
#include "../src/modules.cpp"   // the passes crew.cpp's frame tick runs (module.h); /Gw drops the load's tables it never runs
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
namespace crew {
namespace worm { bool Carries(const void*) noexcept { return false; } } // no worm in the seat fixture
VehicleLookInput::VehicleLookInput(unsigned char*) noexcept {}
VehicleLookInput::~VehicleLookInput() noexcept {}
DriveGearInput::DriveGearInput(unsigned char*) noexcept {}
void TestDriveInput(unsigned char*) noexcept {}
DriveGearInput::~DriveGearInput() noexcept {}
void MissionCrewVehicleFrame(unsigned char*) noexcept {}
bool BoardingRequest(unsigned char*) noexcept { return false; }   // TestBoardVehicle (off here)
bool BoardingUnderway() noexcept { return false; }
bool BoardButtonBlocked(const unsigned char*) noexcept { return false; }
bool HumanOnFoot(const unsigned char*) noexcept { return true; }
void SupportDispatchTick() noexcept {}
void TickFortressAA() noexcept {}
void TickAntBurrow() noexcept {}
void AmmoBallisticsTick() noexcept {}
void TickContinuousLaser() noexcept {}   // module_table.h includes the effect pass, not linked in this crew fixture
void VehiclerStartTick() noexcept {}   // the Vehicler's start seat (vehicler_start.cpp, not linked here)
void ZwVehicleGearTick() noexcept {}   // the Vehicler's V4..V9 gear (zw_vehicle_gear.cpp, not linked here)
void TerrainDestructTick() noexcept {}   // terrain destruction (terrain_destruct.cpp, not linked here)
void StreamWorldShiftTick() noexcept {}   // the origin shift probe (streamworld_shift.cpp, not linked here)
void StreamWorldTick() noexcept {}   // the streamed world's blocks (streamworld.cpp, not linked here)
bool StreamWorldRouteReady(const float*,bool*) noexcept { return true; }   // no streamed ground here: as off a streamed map
void StreamWorldPropsTick() noexcept {}   // its site props (streamworld_props.cpp, not linked here)
namespace voxel {void VoxelBuildingsTick() noexcept {}}   // the damaged buildings (voxel_runtime.cpp, not linked here)
void StreamWorldObjectsTick() noexcept {}   // the map objects probe (streamworld_objects.cpp, not linked here)
namespace mappacks { void Tick() noexcept {} }   // the extra map packs' closes (map_packs.cpp, not linked here)
void FlushLog() noexcept {}
namespace modules {   // the reset pass is modules_load.cpp's (not linked here): a module taken off has nothing to reset
ResetRun ResetModule(Id) noexcept { return {}; }
}  // namespace modules
// map.cpp's wheel for the magnified sight: SceneOver lets it go (the scene-end case).
int scopeWheelHeld=-1;
int TakeScopeWheel(bool hold) noexcept { scopeWheelHeld=hold ? 1 : 0;return 0; }
namespace perfprobe {   // the measurement probes (src/perf_probe.cpp): no frame hook here
Frames TakeFrames() noexcept { return {}; }
void Report(unsigned) noexcept {}
}  // namespace perfprobe
namespace perfcensus {   // the object census (src/perf_census.cpp, not linked here)
void Tick() noexcept {}
void Report() noexcept {}
}  // namespace perfcensus
void NpcParallelReport(unsigned) noexcept {}   // npcai.cpp's PERF NPCMT line (not linked here)
void ResetMissionCrew() noexcept {}
bool InstallMissionCrewHooks(const unsigned*,std::size_t) noexcept { return true; }
int yieldAsks=0;   // PromptHook got past its object gate to the seats (the prompt cases)
bool NpcCanYieldSeat(const unsigned char*) noexcept { ++yieldAsks;return false; }
bool NpcMoveSeat(unsigned char*,unsigned,int) noexcept { return false; }
// The fixture seats Dummies only (no soldier class here): npcai.cpp's NpcInSeat / NpcDriver as they read a Dummy.
bool NpcInSeat(const unsigned char* seat) noexcept { return seat && SeatRider(seat)==Rider::dummy; }
bool NpcDriver(const unsigned char* v) noexcept { return v && SeatCount(v)>0 && NpcInSeat(SeatAt(const_cast<unsigned char*>(v),0)); }
unsigned char* image=nullptr;PlayerFix player{};
// Offline (online_authority.h): an NPC rider may be seated, through the vehicle's own RideAi (the fixture's vtable).
bool OnlineMaySeatNpc(const void*) noexcept { return true; }
bool SeatNpcRider(unsigned char* v,bool spawned) noexcept {
    reinterpret_cast<void(__fastcall* const*)(void*,bool)>(At<void* const*>(v,0))[kSlotRideAi](v,spawned);
    return true;
}
namespace {
Config testConfig{};
unsigned char testVehicle[0x2000]{},testSeats[2*kSeatStride]{},testHuman[0x1600]{},testDummy[0x400]{},testCtrl[16]{};
void* testVtable[80]{};
int calls=0,failures=0,checks=0;
bool testJet=false;
bool testDrone=false;   // JetFliesItself: one of the plugin's launched drones
float testDoor[3]={30.3f,0.0f,1.8f};
bool testHail=false,testComing=false;float testHailAt[3]={500.0f,150.0f,0.0f};   // PlayerJetHailHint
float testFloor=groundsnap::kNoFloor,warpedTo[3]{};int warpCount=0;   // ExitGroundTick's world
float testLower=groundsnap::kNoFloor;
void Check(bool value,const char* why){++checks;if(!value){++failures;std::printf("FAIL %s\n",why);}}
void __fastcall Ride(void*,bool){++calls;}
int wingInputs=0,wingSeats=0;
int wingAudioStops=0,wingSightResets=0,wingEngineStops=0;
void __fastcall WingInput(void* v,std::uintptr_t active,void* a3,void* a4) {
    Check(v==testVehicle && active==0x123456789ULL && a3==testHuman && a4==testCtrl,"native input receives all four arguments intact");
    ++wingInputs;
}
unsigned char* __fastcall WingSeat(void* v,void* human) {
    Check(v==testVehicle && human==testHuman,"native seat receives the player and aircraft");
    ++wingSeats;return testSeats;
}
void Time(unsigned ms){clock.game=3600000+ms;clock.wall=GetTickCount64();player.at=clock.game;}
void Occupy(unsigned seat,unsigned char* rider){Put<void*>(testSeats+seat*kSeatStride,kSeatRider,rider);Put<void*>(testSeats+seat*kSeatStride,kSeatRiderCtrl,rider ? testCtrl : nullptr);}
void Setup(){
    ResetCrew();exitWatch=ExitWatch{};std::memset(testVehicle,0,sizeof(testVehicle));std::memset(testSeats,0,sizeof(testSeats));
    std::memset(testHuman,0,sizeof(testHuman));std::memset(testDummy,0,sizeof(testDummy));
    calls=0;testJet=false;testDrone=false;testConfig=Config{};testConfig.debug=false;pauseOk=false;
    testVtable[kSlotRideAi]=reinterpret_cast<void*>(&Ride);
    Put<void*>(testVehicle,0,testVtable);Put<void*>(testVehicle,kSelfCtrl,testCtrl);
    Put<void*>(testVehicle,kSeats,testSeats);Put<std::uint64_t>(testVehicle,kSeatCount,2);
    Put<std::int32_t>(testVehicle,kTeam,kTeamVehicle);Put<int>(testCtrl,8,1);
    testHuman[kHumanPlayer]=1;Put<void*>(testHuman,kHumanPad,testHuman);Put<unsigned>(testHuman,0x31C,1);
    for(unsigned i=0;i<2;++i){Put<unsigned>(testSeats+i*kSeatStride,0x30,1);Put<unsigned>(testSeats+i*kSeatStride,0x34,1);}
    Put<void*>(testDummy,0,image+kDummyRiderVtable);player=PlayerFix{};Time(100);
}
}
const Config& Cfg() noexcept{return testConfig;}
void Log(const char*,...) noexcept{}
void SeePlayer(const float* p,std::int32_t team) noexcept{std::memcpy(player.pos,p,12);player.team=team;player.at=GameMs();}
bool IsPlayerJet(const void*) noexcept{return false;}
bool IsSazabi(const void*) noexcept{return false;}
bool IsDreadnought(const void*) noexcept{return false;}
void SazabiFrame(unsigned char*) noexcept{}
void DreadnoughtFrame(unsigned char*) noexcept{}
void MechJumpFrame(unsigned char*) noexcept{}
void VehicleShieldFrame(unsigned char*) noexcept{}
void DreadnoughtInput(unsigned char*) noexcept{}
void EmplacementInput(unsigned char*) noexcept{}
bool DreadnoughtHangarBoard(unsigned char*,unsigned char*) noexcept{return false;}
bool PlayerJetHolds(const void*) noexcept{return false;}
bool SidecarHoldsPlayer(const void*) noexcept{return false;}
bool IsPrimerVehicle(const void*) noexcept{return false;}
bool IsHelicopter(const void*) noexcept{return false;}
int trafficCalls=0;
void NoteAirTraffic(const unsigned char* v,bool npcHeli) noexcept {
    Check(v==testVehicle && !npcHeli,"a dedicated wing only reports traffic for separation");
    ++trafficCalls;
}
bool HeliCrewed(const void*) noexcept{return false;}
// The body tests as body506.cpp / jet.cpp / subcarrier.cpp answer them: BodyMark reads the mark (+0x162C) of a 506
// vtable alone, 0 (no body) for any other; IsJet is BodyOf's jet range, IsSub its sub mark. testJet: the boarding
// cases' jet, whatever its vtable. markAsks: how often the mark was asked (PromptHook asks it of a 506 alone).
int markAsks=0;bool testBoardable=false;
float TestMark(const void* o) noexcept{
    ++markAsks;
    return Readable(o,8) && At<const void*>(o,0)==image+kVt506 && Readable(o,0x1630) ? At<float>(o,0x162C) : 0.0f;
}
bool IsJet(const void* o) noexcept{if(testJet)return true;const float k=TestMark(o);return k>=7001.0f && k<=7099.0f;}
bool Heli506Vtable(const void* vt) noexcept{return testJet || vt==image+kVt506;}
bool JetFliesItself(const void*) noexcept{return testDrone;}
int boardChecks=0;
bool PlayerJetBoardable(const void*) noexcept{++boardChecks;return testJet || testBoardable;}
unsigned char* PlayerHuman() noexcept{return testHuman;}
bool SeatPoint(const unsigned char*,unsigned,float* point,float* reach) noexcept{std::memcpy(point,testDoor,12);*reach=2.3f;return true;}
bool InstallNpcAi() noexcept{return false;}
bool PlayerJetHailHint(const float*,float* at,float* distance,bool* coming) noexcept{
    if(!testHail)return false;
    std::memcpy(at,testHailAt,12);*distance=520.0f;*coming=testComing;return true;}
bool MapGroundNear(float,float,float,float* h,bool) noexcept{if(testFloor==groundsnap::kNoFloor)return false;*h=testFloor;return true;}
float MapGroundRay(const float* a,const float* b,float* hit) noexcept {
    float y=groundsnap::kNoFloor;
    for(float h:{testFloor,testLower})if(h<=a[1] && h>=b[1] && h>y)y=h;
    if(y==groundsnap::kNoFloor)return -1.0f;
    hit[0]=a[0];hit[1]=y;hit[2]=a[2];return a[1]-y;
}
bool WarpHuman(unsigned char* h,const float* p) noexcept{std::memcpy(warpedTo,p,12);std::memcpy(h+kPosition,p,12);++warpCount;return true;}
bool RecoverHuman(unsigned char* h,const float* p) noexcept{return WarpHuman(h,p);}
PlayArea MapPlayArea() noexcept{return PlayArea{{-2000.0f,-2000.0f},{2000.0f,2000.0f},false,0.0f,false};}
void NpcPostInput(unsigned char*) noexcept{}
void NpcGunnersInput(unsigned char*) noexcept{}
// Unrelated production hooks are linked but must never run in this fixture.
void (*volatile unexpectedHook)()=&std::abort;
int pvpFrameTicks=0,thermalFrameTicks=0,enemyFrameTicks=0,enemyNetworkTicks=0;
void NoopGlobalTick() {}
void __fastcall NoPrompt(void*,void*) {}
bool BumpSuppressed(void) noexcept{unexpectedHook();return {};}
void ViewDiagTick(void) noexcept{unexpectedHook();return;}
void PvpFrame(void) noexcept{unexpectedHook();++pvpFrameTicks;return;}
void EnemyControlFrame() noexcept{unexpectedHook();++enemyFrameTicks;}
void EnemyControlNetworkFrame() noexcept{unexpectedHook();++enemyNetworkTicks;}
namespace thermal { void Tick(bool,unsigned) noexcept{unexpectedHook();++thermalFrameTicks;return;} }
namespace gpufx { void Tick() noexcept {} }
namespace loadtime { void Frame() noexcept {} }   // the load time probe's frame (loadtime.cpp, not linked here)
void BigWorldProbe(void) noexcept{unexpectedHook();return;}
void JetSound(unsigned char *) noexcept{unexpectedHook();return;}
void JetSoundTick(void) noexcept{unexpectedHook();if(!Cfg().enabled)++wingEngineStops;}
void WindTick() noexcept{unexpectedHook();}
void GunPunchBenchInput(unsigned char*) noexcept{unexpectedHook();}
void GunPunchBenchTick() noexcept{unexpectedHook();}
void BenchViewTick() noexcept{unexpectedHook();}
void JetLeverFrame(unsigned char *) noexcept{unexpectedHook();return;}
void LockSound(unsigned char *) noexcept{unexpectedHook();return;}
void VehicleSoundAt(unsigned char* v,ULONGLONG) noexcept{unexpectedHook();if(v==testVehicle && !Cfg().enabled)++wingAudioStops;}
void TraceVehicleSound(unsigned char *,ULONGLONG) noexcept{unexpectedHook();return;}
void TraceEnd() noexcept{}
void TraceReset() noexcept{}
void ReloadConfigIfChanged(void) noexcept{unexpectedHook();return;}
void JetReap(void const *) noexcept{unexpectedHook();return;}
void ShieldVehicle(unsigned char *) noexcept{unexpectedHook();return;}
enum crew::PluginBody BodyOf(void const *) noexcept{unexpectedHook();return {};}
void VehicleRamFrame(unsigned char *) noexcept{unexpectedHook();return;}
void DrillInput(unsigned char *) noexcept{unexpectedHook();return;}
void DrillFrame(unsigned char *) noexcept{unexpectedHook();return;}
void EmcInput(unsigned char *) noexcept{unexpectedHook();return;}
void GroundDriveInput(unsigned char *) noexcept{unexpectedHook();return;}
void EmcFrame(unsigned char *) noexcept{unexpectedHook();return;}
void EmcTick(void) noexcept{unexpectedHook();return;}
void SazabiSoundTick(void) noexcept{unexpectedHook();return;}
void BlastSoundTick(void) noexcept{unexpectedHook();return;}
void SidecarFrame(unsigned char *) noexcept{unexpectedHook();return;}
void AuraVehicleFrame(unsigned char *) noexcept{unexpectedHook();return;}
bool SidecarBoard(unsigned char *,unsigned char *) noexcept{unexpectedHook();return {};}
void HighCamFrame(unsigned char *) noexcept{unexpectedHook();return;}
void SightZoomStock(unsigned char* v) noexcept{unexpectedHook();if(v==testVehicle && !Cfg().enabled)++wingSightResets;}
void TurretCamFrame(unsigned char *) noexcept{unexpectedHook();return;}
void StabFrame(unsigned char *) noexcept{unexpectedHook();return;}
bool IsSub(void const * o) noexcept{return TestMark(o)==7101.0f;}
void SubFrame(unsigned char *) noexcept{unexpectedHook();return;}
void CarrierLaserFrame(unsigned char const *) noexcept{unexpectedHook();return;}
bool GunshipCrewSeats(void const *) noexcept{unexpectedHook();return {};}
unsigned int GunshipBoardSeat(void) noexcept{unexpectedHook();return {};}
void BoardingTick(void) noexcept{unexpectedHook();return;}
void DebugSpawnFrame(unsigned char *) noexcept{}
void Edf41Mother401DevTick() noexcept{}   // crew.cpp's DebugSpawnTick calls it (edf41mother401.cpp, not linked here)
// SharedFrameTick dependencies outside this first-use fixture.
namespace nanwatch { void Tick() noexcept{} }
namespace insects { void Tick() noexcept{} }
void BlastWaveTick() noexcept{}
void BlastEffectsTick() noexcept{}
void BlastPresentTick() noexcept{}
void UltimateTick() noexcept{}   // crew.cpp's SharedFrameTick plays the ultimate's show (ultimate.cpp, not linked here)
void BlackholeTick() noexcept{}   // ...and the black hole's (blackhole.cpp, not linked here)
void BarrageTick() noexcept{}   // ...and the barrages' rounds (barrage.cpp, not linked here)
void AndryushaTick() noexcept{}   // ...and the Andryusha's carriers (andryusha.cpp, not linked here)
void SupportPointsTick() noexcept{}    // ...the map's support pt (support_points.cpp, not linked here)
void SupportWarningTick() noexcept{}   // ...the supports' warnings (support_warning.cpp, not linked here)
namespace gravity { void Frame() noexcept{} bool VehicleBox(const void*,float*,float*,const char**) noexcept{return false;} bool RecoverVehicle(const void*,const float*,const char**) noexcept{return false;} namespace net { void Frame() noexcept{} } }   // crew.cpp's GravityTick calls these (gravity.cpp, gravitygun.cpp, floatgun.cpp, not linked here)
void GravityGunTick() noexcept{}
void MapCommandQueueTick() noexcept{}   // crew.cpp's SharedFrameTick advances the map's queues (mapcmd.cpp, not linked here)
void AuraTick() noexcept{}   // crew.cpp's SharedFrameTick applies the aura trucks (aura.cpp, not linked here)
void FloatGunTick() noexcept{}
void CombinedArmsTick() noexcept{}
void KeyConfigTick() noexcept{}   // crew.cpp's FrameTick follows the game's key config (keyconfig.cpp, not linked here)
void const * BoardingOnly(void) noexcept{unexpectedHook();return {};}
void JetVehicle(unsigned char *) noexcept{unexpectedHook();}
void PlayerJetFrame(unsigned char *) noexcept{unexpectedHook();return;}
void LauncherFrame(unsigned char *) noexcept{unexpectedHook();return;}
void AndryushaFrame(unsigned char *) noexcept{unexpectedHook();return;}
bool PlayerJetOwnSight(void const *) noexcept{unexpectedHook();return {};}
bool PlayerHeliOwnSight(void const *) noexcept{unexpectedHook();return {};}
void HeliSightFrame(unsigned char *) noexcept{unexpectedHook();return;}
void NetProbe(unsigned char *) noexcept{unexpectedHook();return;}
void PlayerEjectTick(void) noexcept{unexpectedHook();return;}
bool IsGroundRobo(void const *) noexcept{unexpectedHook();return {};}
void GroundFrame(unsigned char *) noexcept{unexpectedHook();return;}
void HeliCueStep(unsigned char *) noexcept{unexpectedHook();return;}
void HeliFrame(unsigned char *) noexcept{unexpectedHook();return;}
float MapRay(float const *,float const *,float *) noexcept{unexpectedHook();return -1.0f;}
void HeliReap(void const *) noexcept{unexpectedHook();return;}
void RescueTick(void) noexcept{unexpectedHook();return;}
void HudSee(unsigned char *) noexcept{unexpectedHook();return;}
void HudPublish(void) noexcept{unexpectedHook();return;}
namespace closecombat {
WalkerInput::WalkerInput(unsigned char*) noexcept {}
void WalkerInput::Restore(unsigned char*) noexcept {}
void WalkerFrame(unsigned char*) noexcept {}
void ResetWalkers() noexcept {}
}
void ClearBoardingMotion() noexcept{}
bool HudReady() noexcept{return true;}
void UseTextLanguage() noexcept{}   // crew.cpp's SharedFrameTick sets the words' language (hud.cpp, not linked here)
int ownSightAsks=0;
bool PlayerStockOwnSight(void const *) noexcept{unexpectedHook();++ownSightAsks;return {};}
void StockHudFrame(unsigned char *) noexcept{unexpectedHook();return;}
void BargaAimFrame(unsigned char *) noexcept{unexpectedHook();return;}
void PlayAreaTick(void) noexcept{unexpectedHook();return;}
void PayloadFrame(unsigned char *) noexcept{unexpectedHook();return;}
void TwinBarrelFrame(unsigned char *) noexcept{unexpectedHook();return;}
void SeatTurretsFrame(unsigned char *) noexcept{unexpectedHook();return;}
void SeatTurretsInput(unsigned char *) noexcept{unexpectedHook();return;}
void SeatSwitchFrame(unsigned char *) noexcept{unexpectedHook();return;}
void ProteusFrame(unsigned char *) noexcept{unexpectedHook();return;}
float GroundClearance(float const *) noexcept{unexpectedHook();return {};}
void WarnTick(void) noexcept{unexpectedHook();return;}
}
namespace {
void CheckWalkProbe() {
    using namespace crew;
    int visited=0;
    const auto visit=[&]() noexcept { ++visited;return true; };
    perfprobe::work::gameThread=true;
    Check(perfprobe::work::MeasureWalk(false,visit) && perfprobe::work::gameWalks.calls==0,"disabled walk probes forward without counting");
    Check(perfprobe::work::MeasureWalk(true,[&]() noexcept { return perfprobe::work::MeasureWalk(true,visit); }) &&
          perfprobe::work::gameWalks.calls==1 && visited==2,"nested visitors are timed once and invoked in place");
    __try {
        perfprobe::work::MeasureWalk(true,[]() noexcept { RaiseException(0xE0000001,0,0,nullptr);return false; });
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    Check(!perfprobe::work::insideWalk && perfprobe::work::gameWalks.calls==2,"faulting visitors release the timing scope");
    perfprobe::work::gameThread=false;
    Check(!perfprobe::work::MeasureWalk(true,[]() noexcept { return false; }) && perfprobe::work::TakeWorkerWalks().calls==1 &&
          perfprobe::work::TakeWorkerWalks().calls==0,"worker walks retain their return and drain separately");
    perfprobe::work::gameWalks={};
}
}  // namespace
int main(){
    CheckWalkProbe();
    using namespace crew;
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x2200000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    if(!image)return 2;
    {
        Setup();
        static unsigned char vehicles[385][0x400]{};
        State* initial=nullptr;
        for(int i=0;i<385;++i) {
            Put<void*>(vehicles[i],kSelfCtrl,testCtrl);
            auto* tracked=StateFor(vehicles[i],5000);
            if(!tracked){Check(false,"all simultaneous vehicles are tracked");return 1;}
            if(!i)initial=tracked;
            tracked->ownTeam=i+1;
        }
        bool matched=initial==FindState(vehicles[0]);
        for(int i=0;i<385;++i) {
            auto* tracked=FindState(vehicles[i]);
            matched=matched && tracked && tracked->ownTeam==i+1;
        }
        Check(matched,"multiple pages preserve every live seat and pointer");
        Put<void*>(vehicles[200],kSelfCtrl,testHuman);
        Check(!FindState(vehicles[200]) && StateFor(vehicles[200],5001)->ownTeam==0,
              "recycled vehicle address does not inherit its old team");
        ResetCrew();
        Check(!FindState(vehicles[384]) && !FindState(vehicles[0]),"new mission clears every state page");
    }
    unsigned char modelBones[0x110]{};
    Put<void*>(testVehicle+0xEE0,0x10,modelBones);Put<int>(testVehicle+0xEE0,0x20,1);
    Put<const wchar_t*>(modelBones,0,L"bomber501");
    int heliClass=0;while(std::strcmp(kClasses[heliClass].name,"506_Helicopter")!=0)++heliClass;
    Check(TestBoardMatches(testVehicle,heliClass,"506_Helicopter@bomber501"),"background boarding can target a fighter's model bone");
    Put<const wchar_t*>(modelBones,0,L"body");
    Check(!TestBoardMatches(testVehicle,heliClass,"506_Helicopter@bomber501"),"another model sharing the helicopter class is excluded");
    Check(TestBoardMatches(testVehicle,heliClass,"506_Helicopter"),"the existing class-only boarding filter stays compatible");
    {
        Setup();
        Put<const void*>(testVehicle,0,aircraft::fixtureTable);
        Check(KnownVehicleVtable(aircraft::fixtureTable) && KnownVehicle(testVehicle),"wing accepted as a real vehicle");
        Check(VehicleClassOf(testVehicle)!=heliClass && VehicleClassOf(testVehicle)>=0 &&
              !std::strcmp(VehicleClassName(testVehicle),"EDF6VC_FixedWing"),"wing has its own class and label");
        Check(TestBoardMatches(testVehicle,heliClass,"EDF6VC_FixedWing") &&
              !TestBoardMatches(testVehicle,heliClass,"506_Helicopter"),"inherited input dispatches on the wing class");
        Check(StockPadReads(testVehicle,0)==0,"wing has no ground-vehicle button claims");
        frame::HeliVehicle(testVehicle);
        Check(trafficCalls==1,"the rotor pilot is bypassed without losing air traffic");
        Put<const void*>(testVehicle,0,image+kVt506);
        for(float mark:{7201.f,7202.f}) {
            Put<float>(testVehicle,0x162C,mark);
            Check(VehicleClassOf(testVehicle)==kFixedWingClass &&
                  TestBoardMatches(testVehicle,heliClass,"EDF6VC_FixedWing") &&
                  TestBoardMatches(testVehicle,heliClass,"506_Helicopter"),"older fighter and strike files retain both test selectors");
        }
        for(float mark:{0.f,7001.f,7101.f,7203.f,7401.f,7601.f}) {
            Put<float>(testVehicle,0x162C,mark);
            Check(VehicleClassOf(testVehicle)==heliClass && !TestBoardMatches(testVehicle,heliClass,"EDF6VC_FixedWing"),
                  "stock, NPC and unrelated 506s keep their original dispatch");
        }
    }
    Setup();Crew(testVehicle,0);Time(10000);Crew(testVehicle,0);
    Check(calls==0,"unused parked ground vehicle stays empty after crew delay");
    Occupy(1,testHuman);Time(11000);Crew(testVehicle,0);Occupy(1,nullptr);Time(20000);Crew(testVehicle,0);
    Check(calls==0,"only visiting a passenger seat does not authorize an NPC driver");
    Occupy(0,testHuman);Time(21000);Crew(testVehicle,0);
    Check(FindState(testVehicle)->playerAt!=0,"driving seat records first use");
    Occupy(0,nullptr);Time(22000);Crew(testVehicle,0);Time(24000);Crew(testVehicle,0);
    Check(calls==0,"a used vehicle waits out its empty delay");
    Time(26000);Crew(testVehicle,0);Check(calls==1,"NPC may take over after the player drove and left");
    // The same use as above, a launched drone this time: no one is ever recruited for it (the plugin flies it empty).
    Setup();testDrone=true;Occupy(0,testHuman);Time(21000);Crew(testVehicle,0);Occupy(0,nullptr);
    Time(22000);Crew(testVehicle,0);Time(26000);Crew(testVehicle,0);Time(40000);Crew(testVehicle,0);
    Check(calls==0,"a launched drone left by the player is never given an NPC crew");
    Setup();Occupy(0,testDummy);Time(20000);Crew(testVehicle,0);
    Check(calls==0 && SeatRider(SeatAt(testVehicle,0))==Rider::dummy,"mission NPC is retained untouched");
    Setup();BoardingEntrance entry{};
    std::memcpy(testHuman+kPosition,testDoor,12);
    SampleDoor(testVehicle,testHuman);
    Check(PlayerBoardingEntrance(&entry) && entry.inReach,"ordinary uncrewed vehicle uses actual seat locator");
    nearby={};Put<unsigned>(testSeats,0x30,0);
    Put<std::uint64_t>(testSeats+kSeatStride,kSeatWeaponCount,1);
    SampleDoor(testVehicle,testHuman);
    Check(PlayerBoardingEntrance(&entry) && entry.seat==1 && entry.gun,"closed driver entry skipped for gun seat");
    nearby={};Put<int>(testVehicle,kTeam,7);
    SampleDoor(testVehicle,testHuman);
    Check(!PlayerBoardingEntrance(&entry),"enemy seats do not publish an entry");
    Setup();Crew(testVehicle,0);testJet=true;
    Check(PlayerBoardingEntrance(&entry) && entry.distance>30.0f && !entry.inReach,"large aircraft entrance appears before stock prompt reach");
    Check(entry.at[0]==testDoor[0] && entry.at[2]==testDoor[2],"entrance uses native locator instead of hull origin");
    Put<float>(testHuman,kPosition,30.3f);Put<float>(testHuman,kPosition+8,1.8f);
    Check(PlayerBoardingEntrance(&entry) && entry.inReach,"reaching the actual native door enables ready cue");
    Put<void*>(testHuman,kHumanVehicleCtrl,testCtrl);
    Check(!PlayerBoardingEntrance(&entry),"entrance cue disappears when riding");
    Put<void*>(testHuman,kHumanVehicleCtrl,nullptr);testHuman[kDead]=1;
    Check(!PlayerBoardingEntrance(&entry),"dead player gets no boarding cue");testHuman[kDead]=0;
    Put<unsigned>(testHuman,0x31C,2);Check(!PlayerBoardingEntrance(&entry),"incompatible soldier class cannot receive a false entrance");
    Put<unsigned>(testHuman,0x31C,1);Time(5000);
    Check(!PlayerBoardingEntrance(&entry),"stale vehicle entry is not dereferenced for a cue");
    // Nothing to board near them, one of ours up in the air: the hail hint on it (the carrier held 150 m up).
    testHail=true;
    Check(PlayerBoardingEntrance(&entry) && entry.hail && !entry.coming && !entry.inReach && entry.at[1]==150.0f,
          "no boardable aircraft near: the hail key's aircraft is marked");
    testComing=true;
    Check(PlayerBoardingEntrance(&entry) && entry.hail && entry.coming,"a called aircraft is marked as coming down");
    testComing=false;Time(100);Crew(testVehicle,0);
    Check(PlayerBoardingEntrance(&entry) && !entry.hail,"a boardable entrance near them comes before the hail hint");
    Put<void*>(testHuman,kHumanVehicleCtrl,testCtrl);
    Check(!PlayerBoardingEntrance(&entry),"riding: no hail hint either");
    Put<void*>(testHuman,kHumanVehicleCtrl,nullptr);testHail=false;
    // Off a vehicle, in the floor (ground_snap.h Correct): put on it, inside the watch only, and only after a ride.
    auto exitCase=[&](float y,float floor,unsigned after,bool rode) {
        Setup();testFloor=floor;warpCount=0;
        if(rode){Put<void*>(testHuman,kHumanVehicleCtrl,testCtrl);ExitGroundTick();}
        Put<void*>(testHuman,kHumanVehicleCtrl,nullptr);Put<float>(testHuman,kPosition+4,y);ExitGroundTick();
        Time(100+after);ExitGroundTick();
        testFloor=groundsnap::kNoFloor;
        return warpCount;
    };
    Check(exitCase(-1.0f,0.0f,0,true)==1 && warpedTo[1]==groundsnap::kLift,"a soldier put down a metre in the floor is put on it");
    Check(exitCase(0.0f,0.05f,0,true)==0,"feet a few cm in a slope are left standing");
    Check(exitCase(-1.0f,0.0f,0,false)==0,"no ride, no exit: a soldier walking is not touched");
    Check(exitCase(-12.0f,0.0f,0,true)==0,"a floor 12 m over them (a deck, a roof) is not theirs");
    testLower=0.0f;
    Check(exitCase(3.5f,6.0f,0,true)==0,"a legal bridge-under exit remains below the nearer deck");
    Check(exitCase(6.5f,6.0f,0,true)==0,"an exit above a bridge stays above it");
    testLower=groundsnap::kNoFloor;
    {
        Setup();testFloor=0.0f;warpCount=0;
        Put<void*>(testHuman,kHumanVehicleCtrl,testCtrl);ExitGroundTick();
        ResetCrew(); // the next mission may reuse the exact same Human allocation
        Put<void*>(testHuman,kHumanVehicleCtrl,nullptr);Put<float>(testHuman,kPosition+4,-1.0f);ExitGroundTick();
        Check(warpCount==0,"a mission reset cancels the old ride even when the Human address is reused");
        testFloor=groundsnap::kNoFloor;
    }
    {
        Setup();testFloor=0.0f;warpCount=0;
        Put<void*>(testHuman,kHumanVehicleCtrl,testCtrl);ExitGroundTick();
        testHuman[kDead]=1;ExitGroundTick();testHuman[kDead]=0;
        Put<void*>(testHuman,kHumanVehicleCtrl,nullptr);Put<float>(testHuman,kPosition+4,-1.0f);ExitGroundTick();
        Check(warpCount==0,"revival cannot inherit a pre-death exit watch");
        testFloor=groundsnap::kNoFloor;
    }
    {
        Setup();testFloor=0.0f;warpCount=0;
        Put<void*>(testHuman,kHumanVehicleCtrl,testCtrl);ExitGroundTick();testConfig.enabled=false;
        Put<void*>(testHuman,kHumanVehicleCtrl,nullptr);Put<float>(testHuman,kPosition+4,-1.0f);ExitGroundTick();
        Check(warpCount==0,"disabling the plugin cancels the exit correction");
        testFloor=groundsnap::kNoFloor;
    }
    {   // in the floor only after the watch: not touched
        Setup();testFloor=0.0f;warpCount=0;
        Put<void*>(testHuman,kHumanVehicleCtrl,testCtrl);ExitGroundTick();
        Put<void*>(testHuman,kHumanVehicleCtrl,nullptr);ExitGroundTick();
        Time(100+kExitWatchMs+500);Put<float>(testHuman,kPosition+4,-1.0f);ExitGroundTick();
        testFloor=groundsnap::kNoFloor;
        Check(warpCount==0,"past the exit watch the soldier is the game's again");
    }
    {   // What the line is to be is settled before the holder's pages are touched: the player's seat asks for his own sight
        // once a pass, line or none; a stand-in's never.
        Setup();Crew(testVehicle,0);Occupy(0,testHuman);
        unsigned char weapon[0x2000]{},holder[0x100]{};
        unsigned char* holders[]={holder};
        Put<void*>(holder,kHolderWeapon,weapon);
        Put<void*>(testSeats,kSeatWeapons,holders);Put<std::uint64_t>(testSeats,kSeatWeaponCount,1);
        const int asked=ownSightAsks;
        unexpectedHook=&NoopGlobalTick;
        AimLines(testVehicle);
        unexpectedHook=&std::abort;
        Check(ownSightAsks==asked+1,"the player's own sight is asked for once a pass");
        unsigned char line[0x200]{};
        Put<void*>(line,0,image+kAimLineVtable);Put<int>(line,kAimLineSegments,6);
        Put<void*>(weapon,kWeaponAimLine,line);Occupy(0,testDummy);AimLines(testVehicle);
        Check(At<int>(line,kAimLineSegments)==0,"new line on the same holder is seen on the next pass");
    }
    {   // Several live holders can change lines between input passes.
        Setup();Crew(testVehicle,0);Occupy(0,testDummy);
        unsigned char weapons[4][0x1800]{},holders[4][0x40]{},lines[4][0x200]{};
        unsigned char* refs[6]{};
        float points[4][8*4]{};
        for(int i=0;i<4;++i) {
            Put<void*>(holders[i],kHolderWeapon,weapons[i]);refs[i]=holders[i];
            Put<void*>(weapons[i],kWeaponAimLine,lines[i]);Put<void*>(lines[i],0,image+kAimLineVtable);
            Put<int>(lines[i],kAimLineSegments,i+2);Put<void*>(lines[i],kAimLinePoints+8,points[i]);
            Put<std::uint64_t>(lines[i],kAimLinePoints+0x10,8);
        }
        refs[5]=refs[0]; // shared native line and a vacant slot
        Put<void*>(testSeats,kSeatWeapons,refs);Put<std::uint64_t>(testSeats,kSeatWeaponCount,6);
        Put<void*>(weapons[1],kWeaponAimLine,nullptr);
        Put<void*>(lines[2],0,nullptr);
        AimLines(testVehicle);
        Check(!At<int>(lines[0],kAimLineSegments) && !At<int>(lines[3],kAimLineSegments),
              "batched aim hides the first and last live line");
        Check(At<int>(lines[1],kAimLineSegments)==3 && At<int>(lines[2],kAimLineSegments)==4,
              "batched aim rejects absent and foreign lines");
        // Prefetching a vtable page alone must never authorize the segment write.
        auto* const pages=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x3000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        Check(pages!=nullptr,"allocate protected aim lines");
        if(pages) {
            auto* const split=pages+0x1FF8;
            Put<void*>(pages,0,image+kAimLineVtable);Put<int>(pages,kAimLineSegments,7);
            Put<void*>(split,0,image+kAimLineVtable);Put<int>(split,kAimLineSegments,7);
            DWORD previous=0;
            const bool protectedLines=VirtualProtect(pages,0x1000,PAGE_READONLY,&previous) &&
                                      VirtualProtect(pages+0x2000,0x1000,PAGE_NOACCESS,&previous);
            Check(protectedLines,"protect one complete line and the last page of another");
            if(protectedLines) {
                Put<void*>(weapons[1],kWeaponAimLine,pages);Put<void*>(weapons[2],kWeaponAimLine,split);
                AimLines(testVehicle);
                Check(At<int>(pages,kAimLineSegments)==7 && !HiddenOf(*FindState(testVehicle),pages) &&
                      !HiddenOf(*FindState(testVehicle),split),"batched aim rejects read-only and partly inaccessible lines");
            }
            Put<void*>(weapons[2],kWeaponAimLine,lines[2]);
            VirtualFree(pages,0,MEM_RELEASE);
        }
        Put<void*>(weapons[1],kWeaponAimLine,lines[1]);Put<void*>(lines[2],0,image+kAimLineVtable);
        AimLines(testVehicle);
        Check(!At<int>(lines[1],kAimLineSegments) && !At<int>(lines[2],kAimLineSegments),
              "a new weapon line and a newly owned line are read on the next input");
        testConfig.enabled=false;AimLines(testVehicle);
        for(int i=0;i<4;++i)Check(At<int>(lines[i],kAimLineSegments)==i+2 &&
            !HiddenOf(*FindState(testVehicle),lines[i]),"each owned count is restored once, including a repeated holder");
    }
    {   // A denied middle holder or weapon must not prevent hiding its two valid neighbours.
        auto* const pages=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x9000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        Check(pages!=nullptr,"allocate mixed seat group");
        if(pages) {
            unsigned char* splitHolders[]={pages+0xF00,pages+0xFF0,pages+0x2000};
            unsigned char* splitWeapons[]={pages+0x3000,pages+0x49C4,pages+0x7000};
            unsigned char holders[3][0x48]{},weapons[3][0x1800]{},lines[3][0x200]{};
            for(int i=0;i<3;++i) {
                Put<void*>(splitHolders[i],kHolderWeapon,weapons[i]);
                Put<void*>(splitWeapons[i],kWeaponAimLine,lines[i]);
                Put<void*>(holders[i],kHolderWeapon,splitWeapons[i]);
                Put<void*>(weapons[i],kWeaponAimLine,lines[i]);
                Put<void*>(lines[i],0,image+kAimLineVtable);
            }
            DWORD was=0;
            const bool guarded=VirtualProtect(pages+0x1000,0x1000,PAGE_NOACCESS,&was) &&
                               VirtualProtect(pages+0x6000,0x1000,PAGE_NOACCESS,&was);
            Check(guarded,"protect the end of the middle holder and weapon");
            // The allocator may return the preceding test's just-freed
            // range. Let that test's cached page permissions expire.
            const auto previousTick=GetTickCount64();
            while(GetTickCount64()==previousTick)Sleep(1);
            if(guarded)for(int mode=0;mode<2;++mode) {
                Setup();Crew(testVehicle,0);Occupy(0,testDummy);
                unsigned char* refs[3];
                for(int i=0;i<3;++i) {
                    refs[i]=mode ? holders[i] : splitHolders[i];
                    Put<int>(lines[i],kAimLineSegments,5);
                }
                Put<void*>(testSeats,kSeatWeapons,refs);Put<std::uint64_t>(testSeats,kSeatWeaponCount,3);
                AimLines(testVehicle);
                Check(!At<int>(lines[0],kAimLineSegments) && At<int>(lines[1],kAimLineSegments)==5 &&
                      !At<int>(lines[2],kAimLineSegments),"failed group check falls back per holder and weapon");
                for(int i=0;i<3;++i) {
                    refs[i]=holders[i];
                    Put<void*>(holders[i],kHolderWeapon,weapons[i]);
                }
                AimLines(testVehicle);
                Check(!At<int>(lines[1],kAimLineSegments),"replaced holder and weapon are checked again on the next pass");
                for(int i=0;i<3;++i)Put<void*>(holders[i],kHolderWeapon,splitWeapons[i]);
            }
            VirtualFree(pages,0,MEM_RELEASE);
        }
    }
    {   // Turning off the plugin must give back its own line counts even in empty seats.
        Setup();Crew(testVehicle,0);
        unsigned char line[0x200]{}, weapon[0x2000]{}, holder[0x100]{};
        unsigned char* holders[9]{};float points[8*4]{};
        Put<void*>(line,0,image+kAimLineVtable);
        Put<int>(line,kAimLineSegments,8);
        Put<void*>(line,kAimLinePoints+8,points);
        Put<std::uint64_t>(line,kAimLinePoints+0x10,8);
        Put<void*>(weapon,kWeaponAimLine,line);Put<void*>(holder,kHolderWeapon,weapon);
        holders[8]=holder;
        Put<void*>(testSeats,kSeatWeapons,holders);Put<std::uint64_t>(testSeats,kSeatWeaponCount,9);
        SetLine(*FindState(testVehicle),line,LineWant::hide,reinterpret_cast<float*>(testVehicle+kPosition));
        Check(At<int>(line,kAimLineSegments)==0,"production hide owns the native count");
        testConfig.enabled=false;AimLines(testVehicle);
        Check(At<int>(line,kAimLineSegments)==8,"disabled restores empty-seat ninth-holder line without querying custom HUD");
        Check(HiddenOf(*FindState(testVehicle),line)==nullptr,"restoration releases ownership");
        Put<int>(line,kAimLineSegments,5);AimLines(testVehicle);
        Check(At<int>(line,kAimLineSegments)==5,"disabled does not replace another owner's native count");
    }
    {
        unsigned char system[0xD00]{};int scene=0;
        Put<void*>(image,kSystem,system);Put<void*>(system,0,image+kSystemVtable);
        Put<void*>(system,0x68,&scene);Put<std::uint32_t>(system,0xCE0,123);
        frameClockOk=true;frameClock.Reset();SeeFrame(testVehicle);
        const auto first=GameFrame();
        for(unsigned i=0;i<1024;++i)SeeFrame(reinterpret_cast<void*>(std::uintptr_t{0x10000}+i*16));
        Check(GameFrame()==first,"1024 different vehicles in one native scene step advance no extra frame");
        Put<std::uint32_t>(system,0xCE0,124);SeeFrame(testHuman);
        Check(GameFrame()==first+1,"entire previous population replaced still advances on native step");
        Put<std::uint32_t>(system,0xCE0,0);SeeFrame(testVehicle);
        Check(GameFrame()==first+2,"native scene reset in same allocation stays monotonic");
        frameClock.native=0xffffffffu;Put<std::uint32_t>(system,0xCE0,0);SeeFrame(testVehicle);
        Check(GameFrame()==first+3,"native counter wrap advances one frame");
        // The handoff step (step_fresh.h) wired through SeeFrame: the traversal count, not +CE0. Under the pause menu +CE0
        // runs on (System::update increments it before the pause test), so the first traversal after a pause of 600
        // skipped ones is one step; a traversal seen with the pause bits set is none.
        {
            const auto step0=stepfresh::Now();
            const auto stamp=stepfresh::Now();
            pauseOk=true;
            Put<std::uint32_t>(system,kPauseWhy,1);Put<std::uint32_t>(system,kPauseCounts,1);
            Put<std::uint32_t>(system,0xCE0,At<std::uint32_t>(system,0xCE0)+600);SeeFrame(testVehicle);
            Check(GamePaused(),"fixture pause bits read as paused");
            Check(stepfresh::Now()==step0,"+CE0 run on 600 under the pause menu: no step");
            Put<std::uint32_t>(system,kPauseWhy,0);Put<std::uint32_t>(system,kPauseCounts,0);
            Put<std::uint32_t>(system,0xCE0,At<std::uint32_t>(system,0xCE0)+1);SeeFrame(testVehicle);
            Check(stepfresh::Now()==step0+1,"the first traversal after the pause: one step");
            Check(stepfresh::Fresh(stamp,stepfresh::kEveryStep),"a stamp from just before the pause is fresh after it");
            Put<std::uint32_t>(system,0xCE0,At<std::uint32_t>(system,0xCE0)+600);SeeFrame(testVehicle);
            Check(stepfresh::Now()==step0+2,"an unpaused jump of 600 on +CE0: one step");
            pauseOk=false;
            // The scene's end (mission.cpp ReleaseGroupHook, group 2): the count stands still in the menus, so SceneOver
            // makes every stamp stale and lets the sight's wheel go.
            const auto last=stepfresh::Now();scopeWheelHeld=-1;
            SceneOver();
            Check(!stepfresh::Fresh(last,stepfresh::kEveryStep) && !stepfresh::Fresh(last,stepfresh::kFromDraw),
                  "scene end: the last step's stamps stale");
            Check(scopeWheelHeld==0,"scene end: the magnified sight's wheel released");
            SeeFrame(testVehicle);SeeFrame(testVehicle);
            Check(!stepfresh::Fresh(last,stepfresh::kEveryStep),"scene end: still stale with no traversal running");
        }
        const auto before=GameFrame();tickFrame=before;ResetCrew();
        Check(GameFrame()>before && tickFrame==0,"mission reset invalidates frame consumers and native baseline");
        frameClockOk=false;Put<void*>(image,kSystem,nullptr);
    }
    {
        // Invoke the production shared scene anchor directly; no vehicle InputHook runs in this fixture.
        Setup();frameClockOk=false;frameClock.Reset();tickFrame=0;
        unexpectedHook=&NoopGlobalTick;pvpFrameTicks=thermalFrameTicks=enemyFrameTicks=enemyNetworkTicks=0;
        FrameTick();
        Check(pvpFrameTicks==1 && thermalFrameTicks==1 && enemyFrameTicks==1 && enemyNetworkTicks==1,"local-player shared anchor updates PVP/thermal/enemy control with zero vehicle inputs");
        FrameTick();
        Check(pvpFrameTicks==1 && thermalFrameTicks==1 && enemyFrameTicks==1 && enemyNetworkTicks==1,"several actors in one scene step do not duplicate PVP/thermal/enemy control");
        frameClock.Observe(testHuman,testHuman,1);FrameTick();
        Check(pvpFrameTicks==2 && thermalFrameTicks==2 && enemyFrameTicks==2 && enemyNetworkTicks==2,"next native scene step continues the shared tick without a vehicle");
        std::memset(testVehicle,0,sizeof(testVehicle)); // every former vehicle is gone; the player still supplies native steps
        frameClock.Observe(testHuman,testHuman,2);FrameTick();
        Check(pvpFrameTicks==3 && thermalFrameTicks==3 && enemyFrameTicks==3 && enemyNetworkTicks==3,"destroying the last vehicle does not stop PVP, thermal or enemy-control cleanup");
        unexpectedHook=&std::abort;
    }
    {
        // The on-foot ride prompt's object gate, the production PromptHook: the vtable it read (ClassOfVtable, and the
        // jet / sub tests asked of a 506 alone) passes or stops each object as the old gate did (ClassOf asking
        // Readable, IsJet and IsSub asked of every object) -- a 506 with each body mark, another known class and an
        // unknown one carrying a jet's or the sub's mark bytes -- and no mark is asked of a non-506.
        Setup();inputsHooked=1;unexpectedHook=&NoopGlobalTick;originalPrompt=&NoPrompt;
        unsigned char functor[0x18]{};Put<void*>(functor,kFunctorHuman,testHuman);
        const void* const v506=image+kVt506;
        const void* const tank=image+kClasses[0].vtable;   // a stock ground class
        struct Case { const void* vt; float mark; bool boardable; };
        const Case cases[]={{v506,0,false},{v506,7001,false},{v506,7001,true},{v506,7099,false},{v506,7101,false},
                            {v506,7201,false},{v506,7401,false},{tank,0,false},{tank,7001,false},{tank,7101,false},
                            {testVtable,0,false},{testVtable,7101,false}};
        int compared=0;
        for(const Case& c:cases) {
            Put<const void*>(testVehicle,0,c.vt);Put<float>(testVehicle,0x162C,c.mark);testBoardable=c.boardable;
            const bool oldPass=!(ClassOf(testVehicle)<0 || (IsJet(testVehicle) && !PlayerJetBoardable(testVehicle)) || IsSub(testVehicle));
            yieldAsks=0;markAsks=0;functor[kFunctorResult]=0;
            PromptHook(functor,testVehicle);
            char what[160];
            std::snprintf(what,sizeof what,"prompt gate (vtable %s, mark %.0f, boardable %d): as the old gate",
                          c.vt==v506 ? "506" : c.vt==tank ? "known class" : "unknown",static_cast<double>(c.mark),c.boardable);
            Check((yieldAsks>0)==oldPass,what);
            if(c.vt!=v506)Check(markAsks==0,"prompt gate: a non-506 is not asked its body mark");
            ++compared;
        }
        Check(compared==12,"prompt gate: every case run");
        testConfig.debug=true;testBoardable=true;boardChecks=0;functor[kFunctorResult]=0;
        Put<const void*>(testVehicle,0,v506);Put<float>(testVehicle,0x162C,7001.f);
        PromptHook(functor,testVehicle);
        Check(boardChecks==1,"door diagnostics and bump gate use one current boarding check");
        testConfig.debug=false;
        testBoardable=false;originalPrompt=nullptr;inputsHooked=0;unexpectedHook=&std::abort;
    }
    {
        Setup();
        Put<const void*>(testVehicle,0,aircraft::fixtureTable);
        // Only a single native destination is needed for each fallback. Rebase
        // its RVA to a local function, without running code in the fake image.
        auto* const mem=image;
        unexpectedHook=&NoopGlobalTick;inputsHooked=1;
        unsigned char line[0x200]{},weapon[0x2000]{},holder[0x100]{};
        unsigned char* holders[]={holder};float points[8*4]{};
        Put<void*>(line,0,image+kAimLineVtable);Put<int>(line,kAimLineSegments,8);
        Put<void*>(line,kAimLinePoints+8,points);Put<std::uint64_t>(line,kAimLinePoints+0x10,8);
        Put<void*>(weapon,kWeaponAimLine,line);Put<void*>(holder,kHolderWeapon,weapon);
        Put<void*>(testSeats,kSeatWeapons,holders);Put<std::uint64_t>(testSeats,kSeatWeaponCount,1);
        for(int mode=0;mode!=3;++mode) {
            nextInput[kFixedWingClass]=mode ? &WingInput : nullptr;
            testConfig.enabled=mode!=1;
            testConfig.bump=false;
            image=reinterpret_cast<unsigned char*>(reinterpret_cast<std::uintptr_t>(&WingSeat)-kFindSeat);
            Check(aircraft::FixedWingSeat(testVehicle,testHuman)==testSeats,"wing uses the native seat with or without crew");
            image=mode ? mem : reinterpret_cast<unsigned char*>(reinterpret_cast<std::uintptr_t>(&WingInput)-kWingInput);
            aircraft::FixedWingInput(testVehicle,0x123456789ULL,testHuman,testCtrl);
            image=mem;
            Check(wingInputs==mode+1 && wingSeats==mode+1,"wing input and board run exactly once without a 506 hook");
        }
        Check(trafficCalls==2 && !calls,"active wing input runs the flight pass once without an automatic pilot");
        Check(At<int>(line,kAimLineSegments)==0 && HiddenOf(*FindState(testVehicle),line),"wing input hides an unused line while enabled");
        wingAudioStops=wingSightResets=wingEngineStops=0;
        // Switched off between two frames, as in the game: the sound step is once a frame (module_table.h kOffOnce).
        frameClock.Observe(testHuman,testHuman,frameClock.native+1);
        testConfig.enabled=false;
        aircraft::FixedWingInput(testVehicle,0x123456789ULL,testHuman,testCtrl);
        Check(wingInputs==4 && trafficCalls==2 && !calls,"disabled wing still forwards exactly one input without flight or pilot updates");
        Check(At<int>(line,kAimLineSegments)==8 && !HiddenOf(*FindState(testVehicle),line),"disabled wing gives back its own native line");
        Check(wingAudioStops==1 && wingEngineStops==1 && wingSightResets==1,"disabled wing dispatches sound and zoom cleanup once");
        testConfig.enabled=true;
        aircraft::FixedWingInput(testVehicle,0x123456789ULL,testHuman,testCtrl);
        Check(wingInputs==5 && trafficCalls==3 && At<int>(line,kAimLineSegments)==0,"same wing resumes the flight pass and sight after re-enabling");
        inputsHooked=0;unexpectedHook=&std::abort;nextInput[kFixedWingClass]=nullptr;
    }
    std::printf("crew_first_use_test: %d checks, %d failed\n",checks,failures);
    VirtualFree(image,0,MEM_RELEASE);return failures ? 1 : 0;
}
