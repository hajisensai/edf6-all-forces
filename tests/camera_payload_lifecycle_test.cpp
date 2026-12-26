// Real turret-camera acquisition + payload classification + stores.cpp resource-node/catalog parsing.
// Link payload.cpp, stores.cpp, rounds.cpp, launcher.cpp, edf6common and user32 (/Gy /OPT:REF).
#include "../src/ammo_ballistics.h"
#include "../src/turretcam.cpp"
#include "../src/stores.h"
#include "../src/store_table.h"
#include "../src/store_burden.h"
#include "../src/soldier_mass.h"
#include "../src/crew_mass.h"
#include <string>
#include "seat_net_fake.inc"
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <vector>
#include "../src/plugin_body.h"
#include "../src/hud.h"
#include "../src/netprobe.h"

namespace crew {
bool VehicleLookActive(const void*) noexcept { return false; }
bool VehicleLookOffered(const void*,unsigned,bool) noexcept { return true; }
unsigned char* image=nullptr;
void FrameRateCameraCut(const void*) noexcept {}   // the frame rate view (src/frame_rate_view.cpp) is not linked here
Config config{};
unsigned char* currentHuman=nullptr;
ULONGLONG clockMs=1000;
const Config& Cfg() noexcept { return config; }
ULONGLONG GameMs() noexcept { return clockMs; }
ULONGLONG GameFrame() noexcept { return clockMs/16; }   // the chase follower's clock (turretcam.cpp)
unsigned char* PlayerHuman() noexcept { return currentHuman; }
void Log(const char*,...) noexcept {}
bool MapHoldsKeys() noexcept { return false; }
bool MapPadState(std::uint16_t* b,std::uint8_t* lt,std::uint8_t* rt) noexcept { *b=0;*lt=*rt=0;return false; }   // no pad here
bool MapOwnsView() noexcept { return false; }
bool FirstPersonVehicleView(const void*,unsigned) noexcept { return false; }
PluginBody BodyOf(const void*) noexcept { return PluginBody::none; }
bool IsPlayerJet(const void*) noexcept { return false; }
bool PlayerRotorCraft(const void*) noexcept { return false; }
bool PlayerHeliCamera(const unsigned char*,const float*,const float*,float*,float*) noexcept {return false;}
bool GunshipGunnerCamera(const unsigned char*,const float*,const float*,float*,float*) noexcept {return false;}
bool DreadnoughtCamera(const unsigned char*,float*,float*) noexcept {return false;}
bool SeatTurretCamera(const unsigned char*,float*,float*) noexcept {return false;}
bool IsHelicopter(const void*) noexcept { return false; }
bool AiGunner(const unsigned char*,const unsigned char*) noexcept { return false; }
bool IsOnlineAuthority(const void*) noexcept { return true; }   // payload.cpp RunsUnmannedTurrets
bool IsFuelTank(const unsigned char*) noexcept { return false; }
void ClearWeaponLock(unsigned char*) noexcept {}
int WeaponLock(const unsigned char*,float*,float*) noexcept { return 0; }
const void* WeaponLockObject(const unsigned char*) noexcept { return nullptr; }   // no auto turrets on these fixtures
const void* WeaponLockingObject(const unsigned char*) noexcept { return nullptr; }
bool VisitEnemies(const unsigned char*,EnemyVisitor,void*) noexcept { return false; }
bool FriendInLine(const float*,const float*,const void*) noexcept { return false; }
bool GunnerAirTarget(const void*) noexcept { return false; }
namespace audio { void LockTone(int,float,const void*,const void*) noexcept {} }
void UnexpectedBoundary() noexcept { static volatile bool fail=true;if(fail)std::abort(); }
void PumpAircraftPayloadUi(unsigned char*) noexcept { UnexpectedBoundary(); }
int AutoTurretSteers(const void*,unsigned) noexcept { return 0; }
bool PlayerTurretLead(const void*,unsigned,const void*,float*) noexcept { return false; } // no EDF6AutoTurret: the view steers
bool AutoTurretReadout(edf::aimlink::TurretReadoutV1*) noexcept { return false; }
bool StabHeld(const void*,float*,float*,float*) noexcept { return false; }
float SightZoomNow(const void*) noexcept { return 1; }
bool SightZoomMounted(const void*) noexcept{return false;}
bool SightZoomCanMount(const void*,unsigned) noexcept{return false;}
bool SightZoomRaised(const void*) noexcept{return false;}
bool highMode=false;
bool HighCamOn(const void*) noexcept { return highMode; }
int cameraReads=0,loftCalls=0;
const void* loftOwner=nullptr;
bool loftAim=false;
bool CameraRay(float* eye,float* dir) noexcept {
    ++cameraReads;eye[0]=0;eye[1]=30;eye[2]=0;dir[0]=0;dir[1]=-0.6f;dir[2]=0.8f;return true;
}
float MapRay(const float* from,const float* to,float* hit) noexcept {
    if(from[1]<0 || to[1]>0 || from[1]==to[1])return -1;
    const float t=-from[1]/(to[1]-from[1]);
    for(int i=0;i<3;++i)hit[i]=from[i]+t*(to[i]-from[i]);
    return vec::Dist(from,hit);
}
PlayArea MapPlayArea() noexcept { return PlayArea{{-2400.0f,-2400.0f},{2400.0f,2400.0f},false,0.0f,false}; }
void SetLauncherLoft(const void* vehicle,bool aim,float) noexcept { ++loftCalls;loftOwner=vehicle;loftAim=aim; }
bool LauncherLoft(const void*,LoftReadout*) noexcept { return false; }
int AndryushaSeat(const unsigned char*,const unsigned char*,unsigned char*) noexcept { return 0; }   // andryusha.cpp: not an Andryusha
namespace blastfrag { Armour ClassifyTarget(const void*) noexcept { return Armour::none; } }
bool AmmoBallisticsActive() noexcept { return false; }
ammo::Profile AmmoProfileOfWeapon(const unsigned char*) noexcept { return {}; }
bool AmmoWeaponFuzeTag(const void*,bool,wchar_t*,std::size_t) noexcept { return false; }
bool AmmoCycleWeaponFuze(unsigned char*,unsigned,unsigned char*) noexcept { return false; }
bool AmmoCycleWeaponGroupFuze(unsigned char*,unsigned,unsigned char* const*,int) noexcept { return false; }
void AmmoVehicleNetTick(unsigned char*,unsigned,bool,unsigned char* const*,int) noexcept {}
int AmmoCountNearbyEnemies(const float[3],std::int32_t,float) noexcept { return 0; }
bool SazabiCamera(const unsigned char*,const float*,const float*,float*,float*) noexcept { UnexpectedBoundary();return false; }
bool IndirectFireSeat(const unsigned char*) noexcept { return true; }
void StabStep(void*,const float*,AimStepFn) noexcept { UnexpectedBoundary(); }
bool ProteusViewLift(const unsigned char*,float*,float*) noexcept { UnexpectedBoundary();return false; }

namespace {
int checks=0,failed=0;
void Check(bool ok,const char* description) { ++checks;if(!ok){++failed;std::printf("FAIL: %s\n",description);} }
void Identity(void* to,float x=0,float y=0,float z=0) {
    const float m[16]={1,0,0,0,0,1,0,0,0,0,1,0,x,y,z,1};std::memcpy(to,m,sizeof(m));
}
const float* __fastcall Gravity(void*) { static const float g[4]={0,-9.8f,0,0};return g; }
struct NativeWeapon {
    unsigned char data[0x1600]{},node[0x40]{},muzzle[edf::kMuzzleStride]{},bone[0x110]{};
    void Set(const wchar_t* key,float x,bool lofted=false) {
        // Real heap-string form of the resource node's MSVC wstring, consumed by stores.cpp FileOf.
        Put<void*>(data,8,node);Put<const wchar_t*>(node,0x20,key);
        const auto length=std::wcslen(key);
        Put<std::size_t>(node,0x30,length);Put<std::size_t>(node,0x38,length);
        Put<void*>(data,edf::kMuzzles,muzzle);Put<std::uint64_t>(data,edf::kMuzzleCount,1);
        Put<void*>(muzzle,0,bone);Put<int>(muzzle,edf::kMuzzleMode,1);
        Identity(data+edf::kWeaponMatrix);Identity(muzzle+edf::kMuzzleLocal);Identity(bone+edf::kBoneRows,x,8,10);
        Put<float>(data,edf::kWeaponAmmoSpeed,2);Put<float>(data,edf::kWeaponAmmoGravity,1);
        Put<int>(data,edf::kWeaponAmmoAlive,1200);Put<int>(data,kWeaponAmmo,10);
        Put<int>(data,0x248,20);Put<int>(data,0x20C,-1);
        Put<int>(data,edf::kWeaponMark,lofted ? edf::kMarkKatyusha : edf::kMarkGround);
        Put<float>(data,edf::kWeaponAccuracy,0.02f);Put<float>(data,edf::kWeaponAccuracyScale,1);
    }
};
struct VehicleFixture {
    unsigned char vehicle[0x1800]{},seats[edf::kSeatStride*2]{},human[0x500]{};
    unsigned char vehicleCtrl[16]{},humanCtrl[16]{},holders[3][kHolderStride]{},holderCtrl[3][16]{};
    unsigned char* seatList[2][3]{};
    NativeWeapon native,store,partner;
    VehicleFixture(unsigned vtable,const wchar_t* key,bool lofted=false) {
        Put<void*>(vehicle,0,image+vtable);Identity(vehicle+kMatrix);
        Put<void*>(vehicle,kSelfCtrl,vehicleCtrl);Put<int>(vehicleCtrl,8,1);
        Put<void*>(vehicle,kSeats,seats);Put<std::uint64_t>(vehicle,kSeatCount,2);
        Put<void*>(vehicle,kHolders,holders);Put<std::uint64_t>(vehicle,kHolderCount,3);
        Put<void*>(human,0,image+0x17CDF28);Put<void*>(human,kSelfCtrl,humanCtrl);Put<int>(humanCtrl,8,1);
        Put<void*>(human,kHumanPad,human);human[kHumanPlayer]=1;
        native.Set(key,-4,lofted);store.Set(L"WEAPON/EDF6VC_RKT_19.SGO",40);
        partner.Set(L"WEAPON/EDF6VC_PROTEUS_NATIVE_CANNON.SGO",4);
        unsigned char* weapons[]={native.data,partner.data,store.data};
        for(int i=0;i<3;++i){Put<void*>(holders[i],kHolderWeapon,weapons[i]);Put<void*>(holders[i],kHolderCtrl,holderCtrl[i]);Put<int>(holderCtrl[i],8,1);}
        for(unsigned s=0;s<2;++s) {
            auto seat=SeatAt(vehicle,s);seatList[s][0]=holders[0];seatList[s][1]=holders[2];
            Put<void*>(seat,kSeatWeapons,seatList[s]);Put<std::uint64_t>(seat,kSeatWeaponCount,2);
            Put<int>(seat,kSeatCamType,1);Put<unsigned char>(seat,kSeatPad,1);
            Put<float>(seat,kSeatAim+kAimAxes,-tcam::kPi);Put<float>(seat,kSeatAim+kAimAxes+4,tcam::kPi);
            Put<float>(seat,kSeatAim+kAimAxes+kAxisStride,-1.45f);Put<float>(seat,kSeatAim+kAimAxes+kAxisStride+4,0.1f);
        }
        Board(0);
    }
    void Board(unsigned s) { auto seat=SeatAt(vehicle,s);Put<void*>(seat,kSeatRider,human);Put<void*>(seat,kSeatRiderCtrl,humanCtrl); }
    void Leave(unsigned s) { auto seat=SeatAt(vehicle,s);Put<void*>(seat,kSeatRider,nullptr);Put<void*>(seat,kSeatRiderCtrl,nullptr); }
};
void Step(VehicleFixture& v) { ++clockMs;stepfresh::See(stepfresh::Now()+1);PayloadFrame(v.vehicle);TurretCamFrame(v.vehicle); }
void Reset(VehicleFixture& v) { ResetPayload();ResetTurretCam();ResetLauncher();lookOk=true;currentHuman=v.human;highMode=false; }
bool NativeOnly(VehicleFixture& v,unsigned seat=0) {
    unsigned char* selected[3]{};
    return PayloadSightWeapons(v.vehicle,seat,selected,3)==1 && selected[0]==v.native.data && PayloadSightPicked(v.vehicle,seat)==v.native.data;
}
bool LauncherAt(float x) {
    LauncherReadout r{};
    return PlayerLauncher(&r) && r.reach && std::fabs(r.impact[0]-x)<0.001f && std::fabs(r.impact[1])<0.001f && r.range>10 && r.flight>0 && r.rings>0;
}
void CheckFlightStores() {
    NativeWeapon first{},second{},invalid{};
    first.Set(L"WEAPON/EDF6VC_RKT_19.SGO",0);
    second.Set(L"WEAPON/EDF6VC_AAM_M_6.SGO",0);
    invalid.Set(L"WEAPON/V_FUEL01.SGO",0);
    Store result[kStoreHolderLimit]{};
    unsigned char* weapons[kStoreHolderLimit]{};
    weapons[0]=first.data;weapons[1]=invalid.data;weapons[2]=second.data;
    weapons[kStoreHolderLimit-1]=first.data;
    auto compare=[&](int count) {
        const int found=ReadFlightStores(weapons,count,result);
        int n=0;
        for(int i=0;i<count;++i) {
            Store one{};
            if(!weapons[i] || !ReadCheckedStore(weapons[i],one))continue;
            if(n>=found)return false;
            const Store& s=result[n++];
            if(s.weapon!=one.weapon || s.spec!=one.spec || s.ammo!=one.ammo || s.locked!=one.locked ||
               s.lockRange!=one.lockRange || s.rounds!=one.rounds)return false;
        }
        return n==found;
    };
    Check(compare(0) && compare(1) && compare(2),"small flight loadouts match individual reads");
    Check(compare(kStoreHolderLimit) && result[2].weapon==first.data,"full flight batch preserves holes, order and duplicates");
    Check(ReadFlightStores(weapons,kStoreHolderLimit+1,result)==0,"excess holder count is rejected before the scan");
    Put<int>(second.data,kWeaponAmmo,3);Put<std::uint64_t>(second.data,0xC68,2);Put<float>(second.data,0x6D0,555.f);
    Put<void*>(second.data,8,first.node);
    Check(compare(3) && result[1].ammo==3 && result[1].locked==2 && result[1].lockRange==555.f &&
          result[1].rounds==19,"a new node and current lock and ammunition data take effect immediately");
    Put<std::size_t>(first.node,0x30,261);
    Check(ReadFlightStores(weapons,3,result)==0,"overlong node key cannot be scanned");
    Put<std::size_t>(first.node,0x30,6);Put<std::size_t>(first.node,0x38,7);
    std::memcpy(first.node+0x20,L"XX.SGO",12);
    Check(compare(3),"inline key is read from its node");
    Put<void*>(first.data,8,nullptr);Put<const wchar_t*>(first.node,0x20,nullptr);Put<std::size_t>(first.node,0x38,32);
    Check(ReadFlightStores(weapons,3,result)==0,"missing node and missing external key are skipped");
}
void CheckNativeLifecycle(unsigned vt,const wchar_t* path,bool lofted,bool custom=true) {
    VehicleFixture v(vt,path,lofted);Reset(v);
    std::size_t size=0;const wchar_t* file=WeaponFile(v.native.data,&size);
    Check(file && size>7 && (custom ? _wcsnicmp(file,L"EDF6VC_",7)==0 : _wcsnicmp(file,L"V_407",5)==0),"real resource-node parser retains the native weapon filename");
    Check(IsLoadoutWeapon(v.native.data)==custom && !IsStoreWeapon(v.native.data) && !StoreOf(v.native.data),"EDF6VC native weapon is not a catalogued add-on store");
    Check(IsLoadoutWeapon(v.store.data) && IsStoreWeapon(v.store.data) && StoreOf(v.store.data),"RKT_19 resource matches actual catalogued Hydra store");
    Store list[kMostStores]{},one{};
    Check(!ReadCheckedStore(v.native.data,one),"checked non-store does not append an entry");
    Check(ReadStores(v.vehicle,list,kMostStores)==1 && ReadCheckedStore(v.store.data,one) &&
          one.weapon==v.store.data && one.weapon==list[0].weapon && one.spec==list[0].spec &&
          one.ammo==list[0].ammo && one.locked==list[0].locked && one.lockRange==list[0].lockRange &&
          one.rounds==19 && one.rounds==list[0].rounds,"single traversal matches the full seat scan");
    Check(NativeOnly(v),"real payload query finds native primary before any camera acquisition");
    Step(v);PayloadReadout payload{};
    Check(PlayerPayload(&payload) && payload.count==2 && payload.entry[0].fire==PayloadFire::primary && payload.entry[1].fire==PayloadFire::store,
          "real FireOf distinguishes native primary from catalogued store in same seat");
    const unsigned take=shared.take;
    Check(TurretCamServes(v.vehicle) && shared.v==v.vehicle && shared.seat==SeatAt(v.vehicle,0),"camera acquires native weapon on first frame");
    bool stable=true;
    for(int i=0;i<8;++i){Step(v);stable=stable && NativeOnly(v) && TurretCamServes(v.vehicle) && shared.take==take;}
    Check(stable,"successive real payload/camera frames retain owner without bind/drop/rebind flicker");
    highMode=true;Step(v);
    Check(shared.high && shared.focusValid && shared.focusHit && std::fabs(shared.focus[0]+4)<0.001f,"high camera follows native weapon's real round endpoint");
    if(lofted) {
        highMode=false;LauncherFrame(v.vehicle);
        Check(LauncherAt(-4) && loftOwner==v.vehicle && loftAim,"Katyusha real payload selection publishes actual launcher impact and spread");
        const int seen=cameraReads;highMode=true;LauncherFrame(v.vehicle);
        Check(LauncherAt(-4) && loftAim && cameraReads==seen,
              "Katyusha high mode retains real preview and lofts onto its axis' range, not a camera ray (2026-11-21)");
    }
    VehicleFixture p2(vt,path,lofted);
    const int reads=cameraReads,lofts=loftCalls;
    Step(p2);if(lofted)LauncherFrame(p2.vehicle);
    Check(shared.v==v.vehicle && shared.take==take && !PayloadSightPicked(p2.vehicle,0),"P2 callback cannot replace camera or supply current player's fire-control weapon");
    Check(cameraReads==reads && loftCalls==lofts,"P2 callback cannot consume owner camera or drive its own launcher");
    if(lofted)Check(LauncherAt(-4),"P2 callback preserves owner's real Katyusha preview");
    v.Leave(0);v.Board(1);Step(v);
    Check(NativeOnly(v,1) && !PayloadSightPicked(v.vehicle,0) && !TurretCamServes(v.vehicle),"moving to seat 1 moves payload ownership and releases seat-0 camera immediately");
    Step(p2);Check(!TurretCamServes(p2.vehicle),"P2 cannot acquire camera after current player moves seats");
    v.Leave(1);v.Board(0);Step(v);const unsigned rebound=shared.take;Step(v);
    Check(NativeOnly(v) && TurretCamServes(v.vehicle) && shared.take==rebound,"returning to seat 0 reacquires once and remains stable next frame");
    Check(!v.native.data[0x139] && !v.store.data[0x139],"classification and camera lifecycle never write firing latches");
}
void CheckCatalogue() {
    NativeWeapon w{};
    for(const auto& spec:kStores) {
        std::wstring path=L"WEAPON/";
        path+=spec.prefix;
        for(const wchar_t* tail:{L"0019.SGO",L"0.sgo",L"99999999999.SgO"}) {
            const auto file=path+tail;
            w.Set(file.c_str(),0);
            Check(StoreOf(w.data)==&spec,"all generated prefixes accept numeric counts and mixed extension case");
        }
        for(const wchar_t* tail:{L".SGO",L"-5.SGO",L"4.SG",L"6x.SGO",L"4.SGOX"}) {
            const auto file=path+tail;
            w.Set(file.c_str(),0);
            Check(StoreOf(w.data)==nullptr,"invalid suffix rejected after reuse of same weapon and node");
        }
    }
}

// A soldier aboard weighs what its body's mass in the physics says (soldier_mass.cpp puts its weapons in that mass:
// soldier_mass_test), converted by its class (crew_mass.h). The masses here: the game's own of each class (Root.cpk
// OBJECT) with a kit's kilograms in it. A reader that takes the collision mass for kilograms fails here.
void CheckSeatedCrewMass() {
    constexpr unsigned kSeatsHere=6;
    unsigned char vehicle[0x700]{},seats[kSeatsHere][kSeatStride]{};
    unsigned char humans[kSeatsHere][0x690]{},controls[kSeatsHere][16]{},bodies[kSeatsHere][0x108]{};
    unsigned char context[0x60]{},world[0x98]{},native[kSeatsHere][0xB0]{};
    struct BodyProperties { float mass; unsigned other; } properties[kSeatsHere]{};
    Put<void*>(vehicle,kSeats,seats);Put<std::uint64_t>(vehicle,kSeatCount,kSeatsHere);
    Put<void*>(context,0x58,world);Put<const void*>(world,0x18,image+0x18BC740);
    Put<void*>(world,0x38,native);Put<unsigned>(world,0x40,kSeatsHere);Put<void*>(world,0x90,properties);
    Check(SeatedCrewMass(vehicle)==0.0f,"empty seats contribute no mass");

    struct Kind { const char* name; std::size_t vtable; float stock,kitKg,kg; };
    const Kind ranger{"Ranger",0x17CDF28,5000.0f,10.0f,90.0f},wing{"Wing Diver",0x17D0FF8,1000.0f,8.0f,78.0f},
        fencer{"Fencer",0x17CF5B8,500000.0f,103.0f,353.0f},raider{"Air Raider",0x17CF100,5000.0f,8.0f,88.0f},
        guard{"AISECURITYGUARD",0x17CDF28,1.0e8f,5.0f,105.0f},
        loaded{"Fencer, the heaviest kit",0x17CF5B8,500000.0f,322.0f,572.0f},
        launchers{"Ranger, the heaviest kit",0x17CDF28,5000.0f,109.0f,189.0f};
    const auto near1=[](float a,float b){return std::fabs(a-b)<=1e-4f*b;};
    const auto seat=[&](unsigned i,const Kind& k,bool local){
        const unsigned handle=0x02000000u|i;
        Put<const void*>(humans[i],0,image+k.vtable);Put<float>(humans[i],0x2F8,200.0f);humans[i][kDead]=0;
        humans[i][kHumanPlayer]=local ? 1 : 0;Put<void*>(humans[i],kHumanPad,local ? humans[i] : nullptr);
        Put<void*>(humans[i],0x688,bodies[i]);Put<void*>(bodies[i],0x100,context);Put<unsigned>(bodies[i],0xF0,handle);
        Put<unsigned>(native[i],0x50,handle);properties[i].mass=crewmass::EffectiveMass(k.stock,k.kitKg);Put<int>(controls[i],8,1);
        Put<void*>(seats[i],kSeatRider,humans[i]);Put<void*>(seats[i],kSeatRiderCtrl,controls[i]);
    };
    const auto leave=[&](unsigned i){Put<void*>(seats[i],kSeatRiderCtrl,nullptr);};
    for(const Kind* k:{&ranger,&wing,&fencer,&raider,&guard,&loaded,&launchers})for(const bool local:{true,false}) {
        seat(0,*k,local);
        const float kg=SeatedCrewMass(vehicle);
        if(!near1(kg,k->kg))std::printf("%s (%s): %.1f kg, not %.1f\n",k->name,local ? "player" : "AI",kg,k->kg);
        Check(near1(kg,k->kg) && kg==SoldierKg(humans[0]),"a soldier aboard weighs its body's mass, converted, a player and an AI alike");
    }
    seat(0,ranger,true);seat(1,fencer,false);
    Check(near1(SeatedCrewMass(vehicle),443.0f),"player and NPC add up");
    leave(0);
    Check(near1(SeatedCrewMass(vehicle),353.0f),"leaving removes only that rider's mass");
    humans[1][kDead]=1;
    Check(SeatedCrewMass(vehicle)==0.0f,"dead riders do not contribute mass");
    seat(1,fencer,false);Put<const void*>(humans[1],0,image+edf::kDummyRiderVtable);
    Check(SeatedCrewMass(vehicle)==0.0f,"dummy vehicle riders contribute no mass");
    seat(1,fencer,false);Put<unsigned>(native[1],0x50,0x03000001u);
    Check(SeatedCrewMass(vehicle)==0.0f,"a body gone and its index taken over is not read");

    // Fully crewed: every helicopter still flies (the rotor that needs: heli_player_input_test), every full-size jet barely notices.
    const auto fill=[&](unsigned n,const Kind& k){
        for(unsigned i=0;i<kSeatsHere;++i)if(i<n)seat(i,k,false);else leave(i);
        return SeatedCrewMass(vehicle);
    };
    for(const float clean:{burden::kHeliMass506,burden::kHeliMass409,burden::kHeliMass410}) {
        const Burden one=BurdenOver(clean,nullptr,0,fill(1,fencer)),four=BurdenOver(clean,nullptr,0,fill(4,loaded));
        Check(one.mass>1.0f && one.mass<1.08f && four.mass>one.mass && four.mass<=1.42f && four.drag==0.0f,
              "a Fencer weighs a helicopter down by a few percent, four with the heaviest kit by under a half");
    }
    for(const float mark:{7001.0f,7002.0f,7003.0f,7004.0f,7011.0f,7201.0f,7202.0f}) {
        const float crewed=BurdenOf(mark,nullptr,0,fill(2,loaded)).mass;
        Check(crewed>1.0f && crewed<1.07f,"two Fencers with the heaviest kit in a jet: under 7 % over its clean mass");
    }
    fill(0,ranger);
}
void Run() {
    CheckCatalogue();
    CheckFlightStores();
    config.enabled=true;config.stockStores=true;config.debug=false;config.playerJetSwitchKey=0;config.freeLookKey=0;config.freeLookButton=0;
    std::vector<unsigned char> module(0x20B2960);image=module.data();
    unsigned char world[0x80]{},physics[0x30]{};void* gravityTable[]={reinterpret_cast<void*>(&Gravity)};
    Put<void*>(image,0x20B2958,world);Put<void*>(world,0x68,physics);Put<void*>(physics,0x20,gravityTable);
    CheckSeatedCrewMass();
    CheckNativeLifecycle(0x17DADB0,L"WEAPON\\EDF6VC_DRILL_BIT.SGO",false);
    CheckNativeLifecycle(0x17D8B50,L"WEAPON/EDF6VC_KATYUSHA_ROCKETS.SGO",true);
    CheckNativeLifecycle(0x17DEC40,L"WEAPON/EDF6VC_PROTEUS_NATIVE_CANNON.SGO",false);
    CheckNativeLifecycle(0x17DEC40,L"WEAPON/V_407BIGBEGARUTA_CANNON.SGO",false,false);
    VehicleFixture pair(0x17DC620,L"WEAPON/EDF6VC_NATIVE_FLAK_LEFT.SGO");Reset(pair);
    pair.seatList[0][1]=pair.holders[1];pair.seatList[0][2]=pair.holders[2];Put<std::uint64_t>(SeatAt(pair.vehicle,0),kSeatWeaponCount,3);
    Step(pair);unsigned char* weapons[3]{};
    Check(PayloadSightWeapons(pair.vehicle,0,weapons,3)==2 && weapons[0]==pair.native.data && weapons[1]==pair.partner.data,
          "real catalog classification preserves both native flak cofire weapons and excludes the attached store");
    PayloadReadout r{};Check(PlayerPayload(&r) && r.count==3 && r.entry[0].fire==PayloadFire::primary && r.entry[1].fire==PayloadFire::primary && r.entry[2].fire==PayloadFire::store,
          "native two-gun trigger group and add-on store remain distinct in actual readout");
    ResetPayload();ResetTurretCam();ResetLauncher();image=nullptr;
}
} // namespace
} // namespace crew
int main() { crew::Run();std::printf("camera payload lifecycle: %d checks, %d failures\n",crew::checks,crew::failed);return crew::failed ? 1 : 0; }
