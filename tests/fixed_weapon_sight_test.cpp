// Actual mount classifier and stock ballistic consumer; only world terrain is synthetic.
#include "../src/payload.h"
#include "../src/vehicle_target.cpp"
#include "../src/vhud.cpp"
#include <cstdio>
#include <vector>
namespace crew {
bool VehicleShieldOf(const void*,float*,float*) noexcept { return false; }   // the sight fixture carries no vehicle shield
unsigned char* image=nullptr;Config config{};
const Config& Cfg() noexcept{return config;}
void Log(const char*,...) noexcept{}
int WeaponLock(const unsigned char*,float*,float*) noexcept{return 0;}
bool terrain=true;
float MapRay(const float* a,const float* b,float* hit) noexcept {
    const float floor=a[0]<0 ? 0.0f : -10.0f;
    if(!terrain || a[1]<floor || b[1]>floor || a[1]==b[1])return -1;
    const float t=(floor-a[1])/(b[1]-a[1]);
    for(int i=0;i<3;++i)hit[i]=a[i]+(b[i]-a[i])*t;
    return vec::Dist(a,hit);
}
ULONGLONG GameMs() noexcept{return 100;}
ULONGLONG GameFrame() noexcept{return 100;}
bool CameraRay(float*,float*) noexcept{return false;}
PluginBody BodyOf(const void*) noexcept{return PluginBody::none;}
bool HighCamOn(const void*) noexcept{return false;}
bool TurretCamHighTransition(const void*) noexcept{return false;}
bool BargaOwnsCannon(const void*) noexcept{return false;}
const unsigned char* PlayerTurretGun(const unsigned char*,const unsigned char*) noexcept{return nullptr;}
float SightZoomNow(const void*) noexcept{return 1;}
int SightZoomRange(const void*,float*) noexcept{return 0;}
int StabState(unsigned char*,unsigned) noexcept{return 0;}
int DriveGearOf(const void*) noexcept{return kNoDriveGear;}
bool IsSub(const void*) noexcept{return false;}
bool IsPlayerJet(const void*) noexcept{return false;}
namespace jet {int LockersOf(const void*,float (*)[3],int) noexcept{return 0;}}
int MissilesHomingAt(const float*,float,float (*)[3],int) noexcept{return 0;}
unsigned char* hudHuman=nullptr;
unsigned char* PlayerHuman() noexcept{return hudHuman;}
bool IsHelicopter(const void*) noexcept{return false;}
bool VisitEnemies(const unsigned char*,void(*)(void*,const void*,const float*),void*) noexcept{return false;}
const char* VehicleClassName(const void*) noexcept{return "fixture";}
bool HudReady() noexcept{return true;}
bool FuelGauge(const void*,FuelReading*) noexcept{return false;}
bool IsFuelTank(const unsigned char*) noexcept{return false;}
unsigned char* PayloadPicked(const void*) noexcept{return nullptr;}
unsigned char* PayloadOwnSecondaryPicked(const void*) noexcept{return nullptr;}
const StoreSpec* sightStore=nullptr;
const StoreSpec* StoreOf(const unsigned char*) noexcept{return sightStore;}
const wchar_t* WeaponFile(const unsigned char*,std::size_t* length) noexcept{*length=0;return nullptr;}   // a stock gun: the computer
bool AmmoWeaponFuzeTag(const void*,bool,wchar_t*,std::size_t) noexcept { return false; }
unsigned char* PayloadSightPicked(const void*,unsigned) noexcept{return nullptr;}
int PayloadSightWeapons(const void*,unsigned,unsigned char**,int) noexcept{return 0;}
int PayloadTriggerWeapons(const void*,unsigned,unsigned char**,int) noexcept{return 0;}
// The Proteus's borrowed stock mounts (proteus.cpp): `proteusLent` lent to seat `proteusSeat`.
const unsigned char* proteusLent=nullptr;unsigned proteusSeat=0;
int ProteusBorrowedWeapons(const unsigned char*,unsigned seat,const unsigned char** out,int max) noexcept{
    if(!proteusLent || seat!=proteusSeat || max<1)return 0;
    out[0]=proteusLent;return 1;
}
namespace {
int checks=0,failed=0;
void Check(bool b,const char* name){++checks;if(!b){++failed;std::printf("FAIL %s\n",name);}}
void Matrix(unsigned char* b,float x=0,float y=5,float z=0){const float m[]={1.f,0.f,0.f,0.f,0.f,1.f,0.f,0.f,0.f,0.f,1.f,0.f,x,y,z,1.f};std::memcpy(b,m,64);}
const float* __fastcall Gravity(void*){static float g[]={0.f,-9.8f,0.f,0.f};return g;}
struct Fixture {
    unsigned char vehicle[0x1100]{},seat[kSeatStride]{},holder[0x30]{},weapon[0x1100]{},muzzle[2*edf::kMuzzleStride]{};
    unsigned char bones[4*weaponmount::kStride]{},own[2*weaponmount::kStride]{},mapping[2][0x38]{};
    Fixture() {
        Put<void*>(vehicle,weaponmount::kVehicleModel+0x10,bones);Put<int>(vehicle,weaponmount::kVehicleModel+0x20,4);
        for(int i=0;i<4;++i){Put<int>(bones+i*weaponmount::kStride,0xC,i);Put<int>(bones+i*weaponmount::kStride,0x10,i-1);}
        Put<void*>(holder,kHolderWeapon,weapon);Put<void*>(holder,0x18,bones+3*weaponmount::kStride);
        Put<void*>(weapon,edf::kMuzzles,muzzle);Put<std::uint64_t>(weapon,edf::kMuzzleCount,1);
        Matrix(weapon+edf::kWeaponMatrix);Matrix(muzzle+edf::kMuzzleLocal);
        Put<float>(weapon,edf::kWeaponAmmoSpeed,2);Put<float>(weapon,edf::kWeaponAmmoGravity,1);Put<int>(weapon,edf::kWeaponAmmoAlive,300);
        for(int i=0;i<2;++i){auto axis=seat+kSeatAim+kAimAxes+i*kAxisStride;Put<float>(axis,0,-1);Put<float>(axis,4,1);Put<void*>(axis,0x28,mapping[i]);Put<std::uint64_t>(axis,0x38,1);Put<int>(mapping[i],0,i+1);Put<float>(mapping[i],4,-1);Put<float>(mapping[i],8,1);}
    }
    weaponmount::Freedom Freedom(){return weaponmount::Of(vehicle,seat,holder);}
};
void Run(){
    Fixture f;auto a=f.Freedom();Check(a.known&&a.yaw&&a.pitch,"slide inherits both native seat axes");
    {
        // Exercise the gunner's paired read on changing axes, broken
        // ancestors and both disabled and invalid rotation entries.
        for(int i=0;i<4;++i)Matrix(f.bones+i*weaponmount::kStride+0xb0,float(i),5.f,0.f);
        for(int i=0;i<4;++i)for(int j=0;j<4;++j)for(int parent:{-1,2,3})for(bool need:{false,true}) {
            Put<int>(f.mapping[0],0,i);Put<int>(f.mapping[1],0,j);
            Put<int>(f.bones+3*weaponmount::kStride,0x10,parent);
            float p[3]{},y[3]{},both[3]{};
            const int pitch=weaponmount::AxisPivot(f.vehicle,f.seat,f.holder,1,p);
            const int yaw=need ? weaponmount::AxisPivot(f.vehicle,f.seat,f.holder,0,y) : -1;
            const auto pair=weaponmount::GunPivots(f.vehicle,f.seat,f.holder,both,need);
            Check(pair.pitch==pitch && pair.yaw==yaw && !std::memcmp(p,both,12),"two gun pivots share only one attachment chain");
            if(parent==2)Check(pair.pitch==1 && both[0]==float(j) && both[1]==5.f,"pitch comes from its current world row");
        }
        Put<int>(f.mapping[0],0,1);Put<int>(f.mapping[1],0,2);
        Put<int>(f.bones+3*weaponmount::kStride,0x10,2);
        std::memset(f.bones+0xb0,0,64);
        for(int i=1;i<4;++i)std::memset(f.bones+i*weaponmount::kStride+0xb0,0,64);
    }
    Put<float>(f.mapping[0],4,1);Put<float>(f.mapping[0],8,-1);Check(f.Freedom().yaw,"reversed bone rotation mapping remains articulated");
    Put<void*>(f.holder,0x18,f.bones);a=f.Freedom();Check(a.known&&!a.yaw&&!a.pitch,"body fixed gun ignores unrelated seat turret axes");
    Put<void*>(f.holder,0x18,f.bones+3*weaponmount::kStride);
    Put<float>(f.seat,kSeatAim+kAimAxes,0);Put<float>(f.seat,kSeatAim+kAimAxes+4,0);a=f.Freedom();Check(a.known&&!a.yaw&&a.pitch,"dual artillery is pitch-only and cannot get free camera steering");
    Put<float>(f.seat,kSeatAim+kAimAxes,-1);Put<float>(f.seat,kSeatAim+kAimAxes+4,1);
    Put<int>(f.bones+3*weaponmount::kStride,0x10,3);Check(!f.Freedom().known,"cyclic ancestry fails closed");
    Put<int>(f.bones+3*weaponmount::kStride,0x10,2);
    Put<void*>(f.holder,0x18,f.bones+1);Check(!f.Freedom().known,"misaligned attached bone fails closed");
    Put<void*>(f.holder,0x18,f.bones+3*weaponmount::kStride);
    Put<std::uint64_t>(f.seat+kSeatAim+kAimAxes,0x38,0x100000001ULL);Check(!f.Freedom().yaw,"axis mapping count uses full 64 bits");
    Put<std::uint64_t>(f.seat+kSeatAim+kAimAxes,0x38,1);
    Put<int>(f.muzzle,edf::kMuzzleMode,1);Put<void*>(f.weapon,0xE88,f.bones+3*weaponmount::kStride);Put<void*>(f.weapon,0xF40,f.own);
    Put<void*>(f.weapon,weaponmount::kWeaponModel+0x10,f.own);Put<int>(f.weapon,weaponmount::kWeaponModel+0x20,2);
    for(int i=0;i<2;++i){Put<int>(f.own+i*weaponmount::kStride,0xC,i);Put<int>(f.own+i*weaponmount::kStride,0x10,i-1);f.own[i*weaponmount::kStride+8]=1;}
    Put<void*>(f.muzzle,0,f.own+weaponmount::kStride);a=f.Freedom();Check(a.known&&a.yaw&&a.pitch,"mode1 weapon-model root bridges to actual vehicle holder ancestry");
    f.own[weaponmount::kStride+8]=0;Check(!f.Freedom().known,"independent weapon bone cannot claim seat articulation");f.own[weaponmount::kStride+8]=1;
    Put<void*>(f.weapon,0xE88,f.bones);Check(!f.Freedom().known,"different bridge bone cannot claim articulation");
    Put<int>(f.muzzle,edf::kMuzzleMode,2);Check(!f.Freedom().known,"unknown transform mode fails closed");
    Check(!weaponmount::Of(nullptr,f.seat,f.holder).known,"null vehicle fails closed");
    Put<int>(f.muzzle,edf::kMuzzleMode,1);Matrix(f.own+weaponmount::kStride+edf::kBoneRows,-3);
    // A second actual muzzle sits right of the first and sees a different terrain height.
    std::memcpy(f.muzzle+edf::kMuzzleStride,f.muzzle,edf::kMuzzleStride);Matrix(f.muzzle+edf::kMuzzleStride+edf::kMuzzleLocal,6,0,0);
    Put<std::uint64_t>(f.weapon,edf::kMuzzleCount,2);
    std::vector<unsigned char> module(0x20B2960);image=module.data();unsigned char world[0x80]{},physics[0x30]{};
    void* table[]={reinterpret_cast<void*>(&Gravity)};Put<void*>(image,0x20B2958,world);Put<void*>(world,0x68,physics);Put<void*>(physics,0x20,table);
    // The untrusted gun ends at a page boundary. Its muzzle and ballistics are
    // valid in both cases, but only the second span includes the rounds field.
    {
        SYSTEM_INFO info{};GetSystemInfo(&info);
        auto* pages=static_cast<unsigned char*>(VirtualAlloc(nullptr,2*info.dwPageSize,MEM_RESERVE,PAGE_NOACCESS));
        if(pages && VirtualAlloc(pages,info.dwPageSize,MEM_COMMIT,PAGE_READWRITE)) {
            Fixture seatGun;
            unsigned char* holders[]={seatGun.holder};
            Put<void*>(seatGun.vehicle,kSeats,seatGun.seat);Put<std::uint64_t>(seatGun.vehicle,kSeatCount,1);
            Put<void*>(seatGun.seat,kSeatWeapons,holders);Put<std::uint64_t>(seatGun.seat,kSeatWeaponCount,1);
            for(std::size_t size:{kWeaponAmmo,kWeaponAmmo+sizeof(std::int32_t)}) {
                auto* weapon=pages+info.dwPageSize-size;
                std::memcpy(weapon,f.weapon,size);
                Put<void*>(seatGun.holder,kHolderWeapon,weapon);
                if(size>kWeaponAmmo)Put<std::int32_t>(weapon,kWeaponAmmo,17);
                Guns guns{};
                ReadGuns(seatGun.vehicle,0,guns);
                Check(size==kWeaponAmmo ? guns.n==0 : guns.n==1 && guns.g[0].rounds==17,
                      "ReadGuns requires exactly the span through the ammo count");
            }
        } else Check(false,"allocate a gun ending at an unreadable page");
        if(pages)VirtualFree(pages,0,MEM_RELEASE);
    }
    StockArm fixed{};Arm(f.weapon,true,fixed);
    Check(fixed.aimed&&fixed.paths==2&&fixed.path[0].hit&&fixed.path[1].hit,"production consumer predicts both real muzzles");
    Check(fixed.path[0].at[0]<0&&fixed.path[1].at[0]>0&&fixed.path[0].at[1]==0&&fixed.path[1].at[1]==-10,"two barrels never use averaged impact between terrains");
    target.ok=true;target.at[0]=-3;target.at[1]=5;target.at[2]=30;
    StockArm withTarget{};Arm(f.weapon,true,withTarget);
    Check(!withTarget.ranged&&withTarget.ladder.ticks==0,"fixed gun has no camera-selected movable guide");
    Check(withTarget.hit==fixed.hit&&vec::Dist(withTarget.at,fixed.at)<.001f&&withTarget.flight==fixed.flight,"camera target cannot move fixed physical hit");
    StockArm turret{};turret.physicalOnly=false;Arm(f.weapon,true,turret);
    Check(turret.ranged&&turret.targetRange>0,"articulated gun retains optional target lead guide");
    {   // The guide is the aim point the fire control solves (roundaim::Solve: lead and drop together): a round fired at it
        // meets the target, and for a still target it stands above the target's own line by the drop.
        RoundModel m{};roundaim::Round round{};float shooter[3],pos[3],dir[3];
        const bool ok=ReadRound(f.weapon,&m) && ArcRoundOf(f.weapon,m,&round,shooter) && edf::MuzzleFrame(f.weapon,f.muzzle,pos,dir);
        float way[3]={turret.lead[0]-pos[0],turret.lead[1]-pos[1],turret.lead[2]-pos[2]};
        float line[3]={target.at[0]-pos[0],target.at[1]-pos[1],target.at[2]-pos[2]};
        const bool unit=vec::Normalize(way) && vec::Normalize(line);
        const roundaim::Pass p=roundaim::Fire(round,pos,way,shooter,target.at,target.vel);
        Check(ok && unit && p.ok && p.miss<3.0f && turret.leadFlight>0.0f,"fired at the guide, the round meets the target");
        Check(way[1]>line[1]+1e-4f,"a still target's guide stands above its line by the drop");
        // Behind the ground (under the floor at y 0 left of the middle): the solved round meets the map first: no guide.
        const auto was=target;
        target.at[1]=-5;
        StockArm hidden{};hidden.physicalOnly=false;Arm(f.weapon,true,hidden);
        Check(!hidden.ranged,"a target behind the map gets no guide (the solved round lands first)");
        target=was;
    }
    Check(turret.hit==fixed.hit&&vec::Dist(turret.at,fixed.at)<.001f&&turret.flight==fixed.flight,"articulated target guide also cannot replace physical map hit");
    terrain=false;StockArm sky{};Arm(f.weapon,true,sky);
    Check(sky.paths==2&&!sky.hit&&!sky.path[1].hit&&sky.flight==5,"no terrain keeps explicit finite lifetime endpoints");
    Check(sky.path[0].at[0]<0&&sky.path[1].at[0]>0&&sky.at[2]>500,"no-hit path still follows actual barrels");
    {   // The loadout strip's left-to-right order (SideOf -> hud_cue.h SideOrder) is read in the hull's frame: never across
        // a view the free-look key turns round the vehicle (2026-10-21: "鼠标中键移动视角的时候，底下的挂载会变化"; SideOf
        // takes no view at all), nor across the bore alone, which the mouse turns with the turret (2026-11-21:
        // 「载具的挂载不要跟随视角变位置」). The fixture's mount bone 3 hangs under bone 2 (the pitch axis) under bone 1 (the
        // yaw axis, mapping[0]): bone 1's origin, 1 m behind and 1 m right of the hull's origin, is the pivot.
        Matrix(f.vehicle+kMatrix,0,5,0);const float centre[3]={0,5,0};std::memcpy(f.vehicle+kPosition,centre,12);
        const float pivot[3]={-1,5,-1};std::memcpy(f.bones+weaponmount::kStride+weaponmount::kBoneOrigin,pivot,12);
        float pos[3],dir[3],got[3];
        Check(edf::MuzzleFrame(f.weapon,f.muzzle,pos,dir),"fixture muzzle frame");
        Check(weaponmount::YawPivot(f.vehicle,f.seat,f.holder,got)==1 && got[0]==-1 && got[2]==-1,"the yaw-turned ancestor's origin is the pivot");
        const float s0=SideOf(f.vehicle,f.seat,f.holder);
        Check(std::fabs(s0-(-3.0f))<1e-4f,"a gun right of the middle reads right in the hull");
        // Turn the turret (the muzzle's bone round the pivot, the bore with it) 90 / 180 / -90: the side stays.
        const float off[3]={pos[0]-pivot[0],pos[1]-pivot[1],pos[2]-pivot[2]};
        bool kept=true;
        for(const float deg:{90.0f,180.0f,-90.0f}) {
            const float ang=deg*3.14159265f/180.0f,c=std::cos(ang),s=std::sin(ang);
            const float rows[16]={c,0,-s,0, 0,1,0,0, s,0,c,0, pivot[0]+off[0]*c+off[2]*s,pivot[1]+off[1],pivot[2]-off[0]*s+off[2]*c,1};
            std::memcpy(f.own+weaponmount::kStride+edf::kBoneRows,rows,64);
            if(std::fabs(SideOf(f.vehicle,f.seat,f.holder)-s0)>1e-4f)kept=false;
            const float bore[3]={s,0,c},old[3]={bore[2],0,-bore[0]};   // across the bore alone it moved by the pivot's offset
            const float moved=(rows[12]-centre[0])*old[0]+(rows[14]-centre[2])*old[2];
            if(deg==90.0f)Check(std::fabs(moved-s0)>0.5f,"  (the bore-only reading moved with the turret)");
        }
        Check(kept,"the turret turned any way: the weapon's side stays");
        Matrix(f.own+weaponmount::kStride+edf::kBoneRows,-3);
        // A hull-fixed mount (bone 0, no axis turns it): its muzzle across the hull's left from the origin.
        Put<void*>(f.holder,0x18,f.bones);
        Check(weaponmount::YawPivot(f.vehicle,f.seat,f.holder,got)==0,"a hull-fixed mount has no pivot");
        Check(std::fabs(SideOf(f.vehicle,f.seat,f.holder)-(-3.0f))<1e-4f,"a hull-fixed gun: across the hull from the origin");
        // A mount whose bone is not the vehicle's: unknown (0), not guessed hull-fixed.
        Put<void*>(f.holder,0x18,f.bones+1);
        Check(weaponmount::YawPivot(f.vehicle,f.seat,f.holder,got)<0 && SideOf(f.vehicle,f.seat,f.holder)==0.0f,"an unreadable mount: unknown");
        Put<void*>(f.holder,0x18,f.bones+3*weaponmount::kStride);
    }
    Put<float>(f.weapon,edf::kWeaponAmmoOwnerMove,1);Put<float>(f.weapon,edf::kWeaponOwnerVel,12);StockArm moving{};Arm(f.weapon,true,moving);
    Check(moving.at[0]>sky.at[0]+50,"physical path retains inherited vehicle velocity");
    Put<std::uint64_t>(f.weapon,edf::kMuzzleCount,0);StockArm absent{};Arm(f.weapon,true,absent);Check(!absent.aimed&&!absent.paths,"missing muzzle has no fictitious point");
    // Feed production ReadRound with checked factory RTTI, then production Arm/GunMarkOf.
    const auto named=[&](unsigned vt,const char* name,unsigned scratch) {
        Put<void*>(image,vt-8,image+scratch);Put<unsigned>(image+scratch,0xC,scratch+0x40);
        strcpy_s(reinterpret_cast<char*>(image+scratch+0x50),100,name);
    };
    named(0x179ECA8,".?AVFactory@EfsExposureBullet@@",0x10000);
    named(0x179FC60,".?AVFactory@LaserBullet01@@",0x10200);
    named(0x17A3E90,".?AVFactory@SolidBullet01@@",0x10400);
    named(0x17E5E40,".?AVWeapon_VehicleMaser@@",0x10600);
    InstallRounds();
    unsigned char factory[16]{};Put<void*>(f.weapon,0x7F8,factory);Put<std::uint64_t>(f.weapon,edf::kMuzzleCount,2);
    Put<float>(f.weapon,edf::kWeaponAmmoOwnerMove,0);Put<float>(f.weapon,edf::kWeaponAmmoGravity,0);
    Put<float>(f.weapon,edf::kWeaponAmmoSpeed,10);Put<int>(f.weapon,edf::kWeaponAmmoAlive,30);
    Put<void*>(factory,0,image+0x179ECA8);StockArm nixBeam{};nixBeam.physicalOnly=false;Arm(f.weapon,true,nixBeam);
    Check(nixBeam.style==WeaponStyle::beam && nixBeam.paths==2 && nixBeam.ladder.ticks==0 && !nixBeam.ranged,
          "Nix EfsExposure beam retains real muzzle endpoints without ballistic ladder or target lead");
    Put<void*>(factory,0,image+0x179FC60);StockArm laser{};laser.physicalOnly=false;Arm(f.weapon,true,laser);
    Check(laser.style==WeaponStyle::laser && laser.paths==2 && laser.ladder.ticks==0 && !laser.ranged,
          "native LaserBullet gun has energy semantics and no artificial drop marks");
    Put<void*>(factory,0,image+0x17A3E90);Put<void*>(f.weapon,0,image+0x17E5E40);
    StockArm maser{};maser.physicalOnly=false;Arm(f.weapon,true,maser);
    Check(maser.style==WeaponStyle::maser && !std::strcmp(maser.label,"MASER") && maser.ladder.ticks==0,
          "actual Weapon_VehicleMaser wins over SolidBullet carrier class and does not become a machine gun");
    Put<void*>(f.weapon,0,nullptr);StockArm ordinary{};ordinary.physicalOnly=false;Arm(f.weapon,true,ordinary);
    Check(ordinary.style==WeaponStyle::projectile && !std::strcmp(ordinary.label,"GUN") && ordinary.ladder.ticks>0,
          "ordinary SolidBullet gun retains its genuine gun semantics and range ladder");
    // A catalogued round the numbers misname (2026-10-19): a HEAT store bursts but its sight says HEAT, not HE; a
    // canister is a penetrating body but says CAN; an uncatalogued weapon keeps the sight's own reading.
    Put<float>(f.weapon,kBlast,3.0f);StockArm burst{};burst.physicalOnly=false;Arm(f.weapon,true,burst);
    Check(burst.shell==reticle::Shell::he,"a bursting gun round without a store reads HE");
    const StoreSpec heat{L"EDF6VC_HEAT_","HEAT-MP",StoreRole::gun,0,0,0,0,false,StoreShell::heat},
                    can{L"EDF6VC_CANISTER_","Canister",StoreRole::gun,0,0,0,0,false,StoreShell::canister},
                    plain{L"EDF6VC_HE_","HE",StoreRole::gun,0,0};
    sightStore=&heat;StockArm heatArm{};heatArm.physicalOnly=false;Arm(f.weapon,true,heatArm);
    Check(heatArm.shell==reticle::Shell::heat && !std::wcscmp(reticle::ShellTag(heatArm.shell),L"HEAT"),"a HEAT store reads HEAT");
    sightStore=&plain;StockArm heArm{};heArm.physicalOnly=false;Arm(f.weapon,true,heArm);
    Check(heArm.shell==reticle::Shell::he,"a native-tagged store keeps the sight's reading");
    Put<float>(f.weapon,kBlast,0.0f);sightStore=&can;StockArm canArm{};canArm.physicalOnly=false;Arm(f.weapon,true,canArm);
    Check(canArm.shell==reticle::Shell::canister && !std::wcscmp(reticle::ShellTag(canArm.shell),L"CAN"),"a canister store reads CAN");
    sightStore=nullptr;
    // The production HUD consumer lists the stock mounts a Proteus seat borrows, though native seat 0 holds none.
    unsigned char human[0x400]{},riderCtrl[16]{},hudSeats[2*kSeatStride]{};
    human[edf::kHumanPlayer]=1;Put<void*>(human,edf::kHumanPad,human);Put<int>(riderCtrl,8,1);hudHuman=human;
    Put<void*>(f.vehicle,kSeats,hudSeats);Put<std::uint64_t>(f.vehicle,kSeatCount,2);
    Put<void*>(hudSeats,kSeatRider,human);Put<void*>(hudSeats,kSeatRiderCtrl,riderCtrl);
    Put<std::uint64_t>(f.weapon,edf::kMuzzleCount,2);
    config.stockVehicleHud=true;proteusLent=f.weapon;proteusSeat=0;StockHudFrame(f.vehicle);StockHudReadout hud{};
    Check(PlayerStockHud(&hud) && hud.seat==0 && hud.arms==1 && hud.aimOk && hud.arm[0].coFired && hud.arm[0].aimed,
          "the driver's no-holder HUD lists the stock cannon it borrows, from its own muzzle");
    proteusLent=nullptr;StockHudFrame(f.vehicle);PlayerStockHud(&hud);
    Check(hud.arms==0 && !hud.aimOk,"nothing borrowed: no stale weapon on the driver's HUD");
    Put<void*>(hudSeats,kSeatRider,nullptr);Put<void*>(hudSeats,kSeatRiderCtrl,nullptr);
    Put<void*>(hudSeats+kSeatStride,kSeatRider,human);Put<void*>(hudSeats+kSeatStride,kSeatRiderCtrl,riderCtrl);
    proteusLent=f.weapon;proteusSeat=1;StockHudFrame(f.vehicle);PlayerStockHud(&hud);
    Check(hud.seat==1 && hud.arms==1 && hud.arm[0].coFired && hud.arm[0].aimed && hud.arm[0].paths==2,
          "the gunner's HUD appends the paired right cannon's firing paths");
    proteusLent=nullptr;hudHuman=nullptr;image=nullptr;
}
}}
int main(){crew::Run();std::printf("fixed_weapon_sight: %d checks, %d failed\n",crew::checks,crew::failed);return crew::failed ? 1 : 0;}
