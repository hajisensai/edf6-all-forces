// src/barrel_recoil.cpp as built (the production source), with the game's readers replaced: each BMPT barrel kicks
// its own slide on its own shot, in turn, from the bone its muzzle hangs on; a copy's received shots too; no kick that
// adds up over frames the CAS leaves alone; the dead, the disabled and vehicles without twin barrels untouched.
#include "../src/barrel_recoil.cpp"
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <utility>

namespace fixture {
crew::Config config{};ULONGLONG now=1000,frame=1;
unsigned char vehicle[0x3000]{},holders[4*0x48]{},weapon[4][0x1600]{},muzzles[4][0xF0]{},bones[2][0x110]{};
unsigned pairs[4]={1,1,2,2};
const wchar_t* files[4]{};   // null: not a sample gun
unsigned char aim[0x110]{},leaf[2][0x110]{};bool leaves=false,aimIsBone=false;
float leafBind[2][16]={{1,0,0,0,0,1,0,0,0,0,1,0,.13f,0,2.9f,1},{1,0,0,0,0,1,0,0,0,0,1,0,-.13f,0,2.9f,1}};
unsigned char base[0x10]{};
int fails=0,checks=0;
void Check(bool ok,const char* what){++checks;if(!ok){++fails;std::printf("FAIL: %s\n",what);}}
// The slides' locals as the CAS leaves them each frame: the bind (barrel along +z, at the slide's pivot).
const float kBind[2][16]={{1,0,0,0,0,1,0,0,0,0,1,0,.195785f,0,1.444801f,1},{1,0,0,0,0,1,0,0,0,0,1,0,-.195785f,0,1.444801f,1}};
void Cas(){for(int s=0;s<2;++s)std::memcpy(bones[s]+0x70,kBind[s],64);}
float Z(int side){return edf::At<float>(bones[side],0x70+14*4);}
void Reset(){
    crew::ResetBarrelRecoil();std::memset(vehicle,0,sizeof vehicle);config.enabled=true;now=1000;frame=1;
    edf::Put<void*>(vehicle,crew::kHolders,holders);edf::Put<std::uint64_t>(vehicle,crew::kHolderCount,4);
    edf::Put<void*>(vehicle,crew::kSelfCtrl,vehicle+0x2F00);edf::Put<int>(vehicle+0x2F00,8,1);
    for(int i=0;i<4;++i) {
        edf::Put<void*>(holders+i*0x48,crew::kHolderWeapon,weapon[i]);
        std::memset(weapon[i],0,sizeof weapon[i]);edf::Put<void*>(weapon[i],crew::punch::kOwner,vehicle);edf::Put<int>(weapon[i],crew::kWeaponAmmo,425);
        // HE L / HE R / APDS L / APDS R: each its side's slide (vehicle_weapon_setting), one muzzle.
        edf::Put<void*>(weapon[i],edf::kMuzzles,muzzles[i]);edf::Put<std::uint64_t>(weapon[i],edf::kMuzzleCount,1);
        edf::Put<void*>(muzzles[i],0,bones[i%2]);
    }
    for(int s=0;s<2;++s){std::memset(bones[s],0,sizeof bones[s]);}
    Cas();
}
void Frame(){++frame;now+=16;Cas();crew::BarrelRecoilPose(vehicle);}
}  // namespace fixture
namespace crew {
const Config& Cfg() noexcept{return fixture::config;}
ULONGLONG GameMs() noexcept{return fixture::now;}
ULONGLONG GameFrame() noexcept{return fixture::frame;}
unsigned TwinPairOf(const unsigned char* w) noexcept{
    for(int i=0;i<4;++i)if(w==fixture::weapon[i])return fixture::pairs[i];
    return 0;
}
const wchar_t* WeaponFile(const unsigned char* w,std::size_t* n) noexcept{
    for(int i=0;i<4;++i)if(w==fixture::weapon[i] && fixture::files[i]){*n=std::wcslen(fixture::files[i]);return fixture::files[i];}
    return nullptr;
}
unsigned char* BoneRecord506(const unsigned char*,const wchar_t* name) noexcept{
    if(!std::wcscmp(name,L"cannon"))return fixture::aimIsBone ? fixture::bones[0] : fixture::aim;
    for(int i=0;i<2;++i)if(!std::wcscmp(name,recoil::kBarrelBones[i]))return fixture::leaves ? fixture::leaf[i] : nullptr;
    return nullptr;
}
bool BoneBind506(const unsigned char*,const unsigned char* r,float* bind) noexcept{
    for(int i=0;i<2;++i)if(r==fixture::leaf[i]){std::memcpy(bind,fixture::leafBind[i],64);return true;}
    return false;
}
unsigned char* image=fixture::base;
void Log(const char*,...) noexcept{}
}  // namespace crew

namespace {
using namespace fixture;
using namespace crew::recoil;
void Model(bool withLeaves,bool onAim=false){leaves=withLeaves;aimIsBone=onAim;edf::Put<void*>(vehicle,crew::kModelInst506+crew::kInstBones506,withLeaves ? leaf[0] : bones[0]);}
void Guns(const wchar_t* l,const wchar_t* r,float speed,int interval){
    files[0]=l;files[1]=r;files[2]=files[3]=nullptr;
    for(int i=0;i<4;++i){edf::Put<float>(weapon[i],crew::kWeaponSpeed,speed);edf::Put<int>(weapon[i],0x36C,interval);pairs[i]=0;}
}
void Fire(int i){edf::Put<int>(weapon[i],crew::kWeaponAmmo,edf::At<int>(weapon[i],crew::kWeaponAmmo)-1);}
void Samples(){
    // The runs by calibre: further, slower back out, in battery before the barrel's next round.
    std::printf("mm    interval  back cm  furthest  in battery\n");
    float last=0;
    for(const auto [mm,interval]:{std::pair{32.0f,12},std::pair{38.0f,6},std::pair{90.0f,100},std::pair{115.0f,120}}){
        const Run r=RunOf(mm,interval);float peak=0;int at=0,done=0;
        for(int f=0;f<interval+5;++f){const float o=Offset(r,f);if(o>peak){peak=o;at=f;}if(o>0)done=f+1;}
        std::printf("%5.0f %5d  %6.1f  %6d  %6d\n",mm,interval,peak*100,at+1,done+1);
        Check(Offset(r,interval-1)==0.0f,"in battery at the last pose before the next round: it leaves the muzzle at rest");
        Check(peak>last && peak>0.9f*r.travel && done-at>at,"a bigger gun runs further; back faster than out");
        last=peak;
    }
    Check(RunOf(38,1).travel<0.02f && RunOf(0,10).travel==0.0f && RunOf(400,300).travel<=0.6f,"too quick a gun: next to nothing; bounded");
    for(float mm=20;mm<200;mm+=0.5f)Check(std::fabs(RunOf(mm+.5f,200).travel-RunOf(mm,200).travel)<0.01f,"continuous in the calibre");
    // The BMPT by calibre: in turn, each its own slide.
    Reset();Model(false);Guns(L"EDF6VC_BMPT_L.SGO",L"EDF6VC_BMPT_R.SGO",16,12);pairs[0]=pairs[1]=1;Frame();
    Fire(0);Frame();
    Check(kBind[0][14]-Z(0)>0.12f && Z(1)==kBind[1][14],"the BMPT's left barrel by its calibre, the right one still");
    config.gunBarrelRecoil=false;Reset();Model(false);Frame();Fire(0);Frame();
    Check(std::fabs(kBind[0][14]-Z(0)-kTravel)<1e-6f,"GunBarrelRecoil=0: the twin barrels' old kick");
    pairs[0]=pairs[1]=0;Fire(0);Frame();for(int i=0;i<8;++i)Frame();Fire(1);Frame();
    Check(Z(0)==kBind[0][14] && Z(1)==kBind[1][14],"GunBarrelRecoil=0: a sample gun not of a twin pair is not touched");
    config.gunBarrelRecoil=true;
    // The GDF-005: both holders on the one lifting bone (bones[0]), a barrel leaf each, both rounds together.
    Reset();Model(true);Guns(L"EDF6VC_GDF005_L.SGO",L"EDF6VC_GDF005_R.SGO",17.5f,6);
    for(int i=0;i<2;++i){edf::Put<void*>(muzzles[i],0,bones[0]);edf::Put<float>(muzzles[i],edf::kMuzzleLocal+48,i ? -.13f : .13f);std::memset(leaf[i],0,0x110);}
    Frame();
    const auto leafZ=[](int i){return edf::At<float>(leaf[i],0x70+14*4);};
    Check(leafZ(0)==2.9f && leafZ(1)==2.9f && edf::At<int>(leaf[0],8)==1,"at rest: the barrels at their bind, posed by the plugin");
    for(int shot=0;shot<5;++shot){
        Check(leafZ(0)==2.9f && leafZ(1)==2.9f,"in battery as the next pair of rounds leaves");
        Fire(0);Fire(1);Frame();
        Check(2.9f-leafZ(0)>0.13f && leafZ(0)==leafZ(1),"both barrels back at once");
        Check(Z(0)==kBind[0][14],"the bone the muzzles hang on does not move: the feed, the cradle and the rounds' start stay");
        for(int i=0;i<5;++i)Frame();
    }
    Fire(0);Frame();Check(leafZ(0)<2.8f,"back by the shot");
    vehicle[crew::kDead]=1;Frame();Check(leafZ(0)==2.9f && leafZ(1)==2.9f,"dead in the middle of a kick: back in battery");
    vehicle[crew::kDead]=0;for(int i=0;i<10;++i)Frame();
    Fire(0);Frame();config.gunBarrelRecoil=false;Frame();Check(leafZ(0)==2.9f,"the setting off in the middle of a kick: back in battery");
    config.gunBarrelRecoil=true;for(int i=0;i<10;++i)Frame();
    Fire(1);Frame();Check(leafZ(0)==2.9f && leafZ(1)<2.8f,"the right round alone: the right barrel, by the muzzle's side");
    Model(false);Reset();Model(false);Frame();Fire(0);Fire(1);Frame();
    Check(Z(0)==kBind[0][14],"two barrels on one bone and no leaves: the whole mass is not run back");
    for(int i=0;i<4;++i)edf::Put<float>(muzzles[i],edf::kMuzzleLocal+48,0);
    // The Blacker: one barrel, its CAS 'fire' 17 cm back and out over 80 frames.
    // The same gun on another vehicle (the 4.1 V301, a custom one): no sample.
    Reset();Model(false);Guns(L"V_505TANK_CANNON01.SGO",nullptr,3,120);for(int i=0;i<30;++i)Frame();
    Fire(0);Frame();Check(Z(0)==kBind[0][14],"the Blacker's gun on another vehicle keeps its own animation");
    const auto blacker=[&](bool onAim){
        Reset();Model(false,onAim);Guns(L"V_505TANK_CANNON01.SGO",nullptr,3,120);
        edf::Put<const void*>(vehicle,0,crew::image+crew::punch::kVt505);
    };
    blacker(false);for(int i=0;i<30;++i)Frame();
    const auto native=[](int f){return f<0 ? 0.0f : 0.17f*std::exp(-static_cast<float>(f)/22.0f)*(f<80 ? 1.0f : 0.0f);};
    float deepest=0,previous=0;int reach=0;
    for(int round=0;round<3;++round)for(int f=0;f<120;++f){
        if(!f){Check(std::fabs(Z(0)-kBind[0][14])<1e-6f,"the shell leaves the muzzle at rest");Fire(0);}
        ++frame;now+=16;Cas();edf::Put<float>(bones[0],0x70+14*4,kBind[0][14]-native(f));
        crew::BarrelRecoilPose(vehicle);
        const float back=kBind[0][14]-Z(0);
        Check(back>=native(f)-1e-5f && back<=RunOf(116,120).travel+1e-5f,"the further of the two, never their sum");
        if(f>3)Check(back<=previous+1e-5f,"one way out: no second jolt");
        if(back>deepest){deepest=back;reach=f;}
        previous=back;
    }
    Check(deepest>0.38f && reach<=3,"the shell's run back");
    blacker(true);Frame();Fire(0);Frame();
    Check(crew::CalibreOfWeapon(weapon[0])>0.0f,"...a sample gun all the same");
    Check(Z(0)==kBind[0][14],"a muzzle on the pitching bone: the gun is not dragged back by it");
    Reset();Model(false);files[0]=L"EDF6VC_DRILL_BIT.SGO";Frame();Fire(0);Frame();
    Check(Z(0)==kBind[0][14],"the same class with another gun (the drill tank): untouched");
}
}  // namespace

int main(){
    using namespace fixture;
    Reset();Frame();
    Check(Z(0)==kBind[0][14] && Z(1)==kBind[1][14],"no shot: the slides as the CAS left them");
    edf::Put<int>(weapon[0],crew::kWeaponAmmo,424);Frame();
    Check(std::fabs(Z(0)-(kBind[0][14]-crew::recoil::kTravel))<1e-6f && Z(1)==kBind[1][14],
          "the left barrel's shot kicks the left slide back its full travel, the right one not");
    Check(edf::At<float>(bones[0],0x70+12*4)==kBind[0][12] && edf::At<int>(bones[0],8)==1,
          "back along the barrel only, the local owning the bone this frame");
    const float first=Z(0);crew::BarrelRecoilPose(vehicle);
    Check(Z(0)==first,"a second pose in one frame kicks nothing again");
    Frame();
    Check(Z(0)>first && Z(0)<kBind[0][14],"the next frame: on its way out again");
    // A frame the CAS does not rewrite the local: the kick is taken from the base, never added to itself.
    ++frame;now+=16;crew::BarrelRecoilPose(vehicle);
    const float held=Z(0);++frame;now+=16;crew::BarrelRecoilPose(vehicle);
    Check(Z(0)>held && Z(0)<=kBind[0][14],"no rewrite by the CAS: the kick still runs out, it does not add up");
    for(int i=0;i<crew::recoil::kReturnFrames;++i)Frame();
    Check(Z(0)==kBind[0][14],"back in battery after kReturnFrames");
    ++frame;now+=16;edf::Put<int>(weapon[1],crew::kWeaponAmmo,424);crew::BarrelRecoilPose(vehicle);
    ++frame;now+=16;crew::BarrelRecoilPose(vehicle);for(int i=0;i<crew::recoil::kReturnFrames+1;++i){++frame;now+=16;crew::BarrelRecoilPose(vehicle);}
    Check(Z(1)==kBind[1][14],"no CAS rewrite at all: the slide is given its base back at rest");
    // Turn about: right, then left, each its own slide.
    Frame();edf::Put<int>(weapon[1],crew::kWeaponAmmo,423);Frame();
    Check(Z(1)<kBind[1][14] && Z(0)==kBind[0][14],"the right barrel's shot: the right slide");
    // The APDS belt rides the same slides (its muzzle's bone): its shot kicks that side.
    for(int i=0;i<8;++i)Frame();
    edf::Put<int>(weapon[2],crew::kWeaponAmmo,424);Frame();
    Check(Z(0)<kBind[0][14] && Z(1)==kBind[1][14],"an APDS round from the left: the left slide, found by its muzzle's bone");
    // A copy: the shooter's machine fired it; the shots heard (+0x1544) above those played (+0xBD0).
    for(int i=0;i<8;++i)Frame();
    edf::Put<int>(weapon[1],0x1544,1);Frame();
    Check(Z(1)<kBind[1][14],"a copy: a shot received from the operator's machine kicks too");
    for(int i=0;i<8;++i)Frame();
    edf::Put<int>(weapon[1],crew::kWeaponAmmo,425);Frame();
    Check(Z(1)==kBind[1][14],"a reload (rounds up) is no shot");
    // The dead, the disabled, a vehicle without twin barrels: the CAS's locals untouched.
    edf::Put<int>(weapon[0],crew::kWeaponAmmo,100);config.enabled=false;Frame();
    Check(Z(0)==kBind[0][14],"the plugin off: no kick");config.enabled=true;
    vehicle[edf::kDead]=1;edf::Put<int>(weapon[0],crew::kWeaponAmmo,99);Frame();
    Check(Z(0)==kBind[0][14],"a wreck: no kick");vehicle[edf::kDead]=0;
    for(auto& p:pairs)p=0;edf::Put<int>(weapon[0],crew::kWeaponAmmo,98);Frame();
    Check(Z(0)==kBind[0][14],"no twin barrels (a Kepler, the M163): never touched");
    // The offsets themselves.
    Check(crew::recoil::Offset(0)==crew::recoil::kTravel && crew::recoil::Offset(crew::recoil::kReturnFrames)==0.0f &&
          crew::recoil::Offset(2)<crew::recoil::Offset(1),"the kick: full at the shot, out again by kReturnFrames");
    Samples();
    std::printf("barrel recoil: %d checks, %d failures\n",checks,fails);
    return fails ? 1 : 0;
}
