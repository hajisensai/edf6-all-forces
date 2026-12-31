// The firing shake (src/gun_shake.h, src/gun_shake.cpp as built, the game's readers replaced): sizes by calibre and
// continuous; the jolt's return; the rattle's bound and end; the camera's matrix moved for the recording alone and put
// back bit for bit; whose guns, which camera, the map, a sight, GunShake 0.
#include "../src/gun_shake.cpp"
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <vector>

namespace fixture {
crew::Config config{};
ULONGLONG frame=100;
float alpha=1.0f;
bool map=false;
unsigned char human[2][0x2000]{},vehicle[2][0x1000]{},holders[2][0x48]{},weapon[2][0x1600]{},camera[2][0xC20]{},base[0x10]{};
const wchar_t* file[2]={L"V_505TANK_CANNON01.SGO",L"EDF6VC_GDF005_L.SGO"};
int checks=0,fails=0;
void Check(bool ok,const char* what){++checks;if(!ok){++fails;std::printf("FAIL: %s\n",what);}}
void Reset() {
    crew::ResetGunShake();config=crew::Config{};config.enabled=true;config.gunShake=1.0f;frame=100;alpha=1.0f;map=false;
    std::memset(human,0,sizeof human);std::memset(vehicle,0,sizeof vehicle);std::memset(weapon,0,sizeof weapon);std::memset(camera,0,sizeof camera);
    const float world[16]={0,0,-1,0, 0,1,0,0, 1,0,0,0, 512.5f,20.25f,-300.75f,1};
    for(int i=0;i<2;++i) {
        edf::Put<void*>(human[i],0x1548,vehicle[i]);
        edf::Put<void*>(vehicle[i],crew::kHolders,holders[i]);edf::Put<std::uint64_t>(vehicle[i],crew::kHolderCount,1);
        edf::Put<void*>(holders[i],crew::kHolderWeapon,weapon[i]);
        edf::Put<const void*>(vehicle[i],0,crew::image+crew::punch::kVt505);edf::Put<void*>(weapon[i],crew::punch::kOwner,vehicle[i]);
        edf::Put<float>(weapon[i],crew::kWeaponSpeed,i ? 17.5f : 3.0f);
        edf::Put<const void*>(camera[i],0,crew::image+0x1768C10);edf::Put<void*>(camera[i],0x360,human[i]);
        edf::Put<float>(camera[i],0x24,3.14159265f/4);std::memcpy(camera[i]+0x220,world,64);
        edf::Put<unsigned>(camera[i],0x60,static_cast<unsigned>(i));
        std::memcpy(camera[i]+0xB00,world,64);
    }
}
struct Seen { float angle=0,shift=0;bool moved=false; };
// One frame's recording: what the projection sees of camera `i`, everything else of the camera as it was.
Seen Record(int i) {
    static unsigned char before[sizeof camera[0]];
    std::memcpy(before,camera[i],sizeof before);
    crew::Started();
    crew::Shake(camera[i],nullptr,true);
    crew::Shake(camera[i],nullptr,false);   // projected twice in one recording: moved once
    float m[16],w[16];std::memcpy(m,camera[i]+0x220,64);std::memcpy(w,before+0x220,64);
    Seen s;s.moved=std::memcmp(m,w,64)!=0;
    const float dot=m[8]*w[8]+m[9]*w[9]+m[10]*w[10];
    s.angle=std::acos(std::fmin(1.0f,dot))/crew::gunshake::kDeg;
    for(int c=0;c<3;++c)s.shift+=(m[12+c]-w[12+c])*(m[12+c]-w[12+c]);
    s.shift=std::sqrt(s.shift);
    unsigned char rest[sizeof camera[0]];std::memcpy(rest,camera[i],sizeof rest);std::memcpy(rest+0x220,before+0x220,64);
    Check(std::memcmp(rest,before,sizeof rest)==0,"only the world matrix is written: the HUD's own copy, the field and the rest stay");
    crew::Finished();
    Check(std::memcmp(camera[i],before,sizeof before)==0,"the camera is bit for bit its own as the recording returns, before any step");
    return s;
}
}  // namespace fixture

namespace edf {
bool Readable(const void* at,std::size_t,bool) noexcept{return at!=nullptr;}
static unsigned scans=0,redirects=0;
static bool acceptSites=false;
bool Matches(const unsigned char* code,std::size_t at,const unsigned char* expected,std::size_t size) noexcept {
    if(code!=crew::image || scans>=4 || at!=crew::kMarkCalls[scans++] || size!=5 || *expected!=0xE8)return false;
    std::int32_t displacement=0;
    std::memcpy(&displacement,expected+1,4);
    return (acceptSites || scans!=4) && static_cast<std::int64_t>(at)+5+displacement==crew::kMarkPoint;
}
bool RedirectCall(unsigned char* at,void* previous,void* replacement,bool& changed,Claim,const char*) noexcept {
    changed=scans==4 && redirects<4 && at==crew::image+crew::kMarkCalls[redirects++] &&
            previous==crew::image+crew::kMarkPoint && replacement==reinterpret_cast<void*>(&crew::ProjectMark);
    return changed;
}
}
namespace crew {
unsigned char* image=fixture::base;
const Config& Cfg() noexcept{return fixture::config;}
ULONGLONG GameFrame() noexcept{return fixture::frame;}
float FrameRateAlpha() noexcept{return fixture::alpha;}
bool MapOwnsView() noexcept{return fixture::map;}
bool InstallShotEntry() noexcept{return true;}
void Log(const char*,...) noexcept{}
int LocalPlayers(unsigned char** out,int most) noexcept{int n=0;for(;n<2 && n<most;++n)out[n]=fixture::human[n];return n;}
const wchar_t* WeaponFile(const unsigned char* w,std::size_t* length) noexcept {
    for(int i=0;i<2;++i)if(w==fixture::weapon[i]){*length=std::wcslen(fixture::file[i]);return fixture::file[i];}
    return nullptr;
}
namespace renderrecord {
bool Install() noexcept{return true;}
void Set(Slot,Before) noexcept{}
void SetAfter(Slot,Before) noexcept{}
void SetProject(Slot,Project) noexcept{}
}
}  // namespace crew

namespace {
using namespace fixture;
using namespace crew::gunshake;
// Sizes: the table in gun_shake.h, continuous, never falling with the calibre for the jolt.
void Sizes() {
    std::printf("mm    jolt deg / cm    settles s   rattle most deg / cm\n");
    for(const float mm:{20.0f,32.0f,38.0f,57.0f,90.0f,115.0f,155.0f}) {
        State s;Hit(s,mm,1.0f,0.0);
        float peak=0;double settle=0,at=0;
        for(int i=1;i<=1200;++i){Advance(s,i/1000.0);const float x=std::fabs(s.x);if(x>peak){peak=x;at=i/1000.0;}if(x>JoltAngle(mm)*0.03f)settle=i/1000.0;}
        std::printf("%5.0f  %.3f / %.1f  %.2f  %.3f / %.2f\n",mm,peak/kDeg,peak*kJoltBack*100,settle,RattleAngle(mm)/kDeg,RattleAngle(mm)*kRattleShift*100);
        Check(std::fabs(peak-JoltAngle(mm))<=JoltAngle(mm)*0.01f,"a struck spring peaks at the table's angle");
        if(mm>=90)Check(settle>0.25 && settle<0.5 && at<0.09,"a big gun: up within 0.09 s, still (3 %) before 0.5 s");
    }
    float jolt=0,rattle=RattleAngle(15),last=JoltAngle(15);
    for(float mm=15;mm<200;mm+=0.25f) {
        jolt=(std::max)(jolt,std::fabs(JoltAngle(mm)-last));rattle=(std::max)(rattle,0.0f);
        Check(JoltAngle(mm)>=last-1e-9f && std::fabs(RattleAngle(mm+0.25f)-RattleAngle(mm))<0.01f*kDeg,"continuous in the calibre");
        last=JoltAngle(mm);
    }
    Check(jolt<0.02f*kDeg,"no step in the jolt");
    Check(JoltAngle(200)<2*kDeg && JoltAngle(400)<5*kDeg,"held down even for the largest");
    // Any division of the time gives the same place (frames between the steps).
    State a,b;Hit(a,115,1,0);Hit(b,115,1,0);
    for(int i=1;i<=24;++i)Advance(a,i/240.0);
    Advance(b,0.1);
    Check(std::fabs(a.x-b.x)<1e-6f && std::fabs(a.v-b.v)<1e-4f,"the spring is exact whatever the frame rate");
    // Four guns at once stay within kJoltMost of one.
    State m;for(int i=0;i<4;++i)Hit(m,115,1,0);
    float most=0;for(int i=1;i<500;++i){Advance(m,i/1000.0);most=(std::max)(most,m.x);}
    Check(most<=JoltAngle(115)*kJoltMost*1.001f,"several at once do not add up");
}
void Rattle() {
    // The GDF-005: two rounds every 6 frames for 5 s, then it stops.
    State s;double now=0;float early=0,late=0,quiet=0;
    for(int f=0;f<300;++f,now+=1/60.0) {
        if(f%6==0){Hit(s,38,1,now);Hit(s,38,1,now);}
        Advance(s,now);const Offset o=Now(s);
        const float a=(std::max)(std::fabs(o.pitch),std::fabs(o.yaw));
        if(f<60)early=(std::max)(early,a);if(f>=240)late=(std::max)(late,a);
        Check(a<=RattleAngle(38) && s.energy<=1.0f,"the rattle is bounded");
    }
    Check(late>0.3f*RattleAngle(38) && late<1.3f*early,"it keeps on and does not grow");
    for(int f=0;f<30;++f,now+=1/60.0){Advance(s,now);if(f>24)quiet=(std::max)(quiet,std::fabs(Now(s).pitch));}
    Check(quiet<0.05f*RattleAngle(38),"gone half a second after it stops");
    State one;Hit(one,38,1,0);Check(one.energy<0.5f,"it builds with the fire, not at the first round");
}
void Camera() {
    Reset();crew::installed=true;
    Check(!Record(0).moved,"no shot: the camera untouched");
    crew::GunShakeShot(weapon[0]);
    float peak=0,shift=0;int last=0;
    for(int f=1;f<=60;++f){++frame;const Seen s=Record(0);if(s.angle>peak)peak=s.angle;if(s.shift>shift)shift=s.shift;if(s.angle>0.03f*0.78f)last=f;}
    std::printf("Blacker shell: peak %.2f deg, %.1f cm, last seen at frame %d\n",peak,shift*100,last);
    Check(peak>0.6f && peak<0.9f && shift>0.04f && shift<0.1f && last<=30,"the Blacker's shell jolts its own player's picture");
    Check(!Record(0).moved,"then nothing at all is written");
    // Split screen: each its own; the other rides 0 m away here, a friend's big gun a little.
    Reset();crew::GunShakeShot(weapon[1]);frame+=2;
    Check(Record(1).moved && !Record(0).moved,"the GDF-005's rattle is its own player's alone");
    Reset();crew::GunShakeShot(weapon[0]);frame+=3;
    const float own=Record(0).angle,near0=Record(1).angle;
    Check(near0>0.1f*own && near0<0.35f*own,"a friend's big gun beside: a little");
    Reset();edf::Put<float>(human[1],0x90,200.0f);crew::GunShakeShot(weapon[0]);frame+=3;
    Check(!Record(1).moved,"a friend's big gun far off: nothing");
    // The setting, the map, a sight, on foot, a gun outside the sample.
    Reset();config.gunShake=0;crew::GunShakeShot(weapon[0]);frame+=3;Check(!Record(0).moved,"GunShake 0: never touched");
    Reset();crew::GunShakeShot(weapon[0]);config.gunShake=0;frame+=3;Check(!Record(0).moved,"GunShake turned to 0 in the middle: none");
    Reset();crew::GunShakeShot(weapon[0]);map=true;frame+=3;Check(!Record(0).moved,"the map's view: none");
    Reset();edf::Put<float>(camera[0],0x24,3.14159265f/16);crew::GunShakeShot(weapon[0]);frame+=3;
    const float sight=Record(0).angle;Check(sight>0 && sight*4<own*0.55f,"through a 4x sight the picture moves half as much");
    Reset();edf::Put<void*>(human[0],0x1548,nullptr);edf::Put<void*>(human[1],0x1548,nullptr);crew::GunShakeShot(weapon[0]);frame+=3;
    Check(!Record(0).moved,"on foot: none");
    Reset();file[0]=L"V_601TANK_CANNON01.SGO";crew::GunShakeShot(weapon[0]);frame+=3;Check(!Record(0).moved,"a gun outside the sample: none");
    file[0]=L"V_505TANK_CANNON01.SGO";
    Reset();edf::Put<const void*>(camera[0],0,nullptr);crew::GunShakeShot(weapon[0]);frame+=3;Check(!Record(0).moved,"another class of camera: none");
    // Someone else wrote the camera inside the recording: theirs stays.
    Reset();crew::GunShakeShot(weapon[0]);frame+=3;crew::Started();crew::Shake(camera[0],nullptr,true);
    edf::Put<float>(camera[0],0x250,7.0f);crew::Finished();
    Check(edf::At<float>(camera[0],0x250)==7.0f,"a matrix that is no longer the shake's is left to its writer");
    // Frames between two steps move on.
    Reset();crew::GunShakeShot(weapon[0]);frame+=2;alpha=0.25f;const float q=Record(0).angle;alpha=0.75f;
    Check(Record(0).angle>q,"a frame between two steps stands between them");
    Reset();crew::GunShakeShot(weapon[0]);crew::ResetGunShake();frame+=3;Check(!Record(0).moved,"a new mission starts still");
    // The moved matrix stays rigid.
    float m[16]={0,0,-1,0, 0,1,0,0, 1,0,0,0, 1,2,3,1},out[16];
    Offset o;o.pitch=0.01f;o.yaw=-0.004f;o.roll=0.003f;o.back=0.05f;Apply(m,o,1,out);
    for(int r=0;r<3;++r)for(int k=0;k<3;++k){float d=0;for(int c=0;c<3;++c)d+=out[r*4+c]*out[k*4+c];Check(std::fabs(d-(r==k ? 1.0f : 0.0f))<1e-6f,"rigid");}
    Check(out[9]>0.009f && std::fabs(out[12]-(1-0.05f))<1e-6f,"the nose goes up, the eye back");
}

using Matrix=crew::fpview::M4;
const void* expectedContext=nullptr;
unsigned calls=0;
unsigned __fastcall DrawOriginal(void* result,const void* at,const float* vp,const void* context,
                                 unsigned char clip,float margin) {
    Check(clip==1 && margin==.375f && context==expectedContext,"marker arguments including the stack");
    auto* xy=static_cast<float*>(result);
    const auto* point=static_cast<const float*>(at);
    const auto component=[&](int n) {
        return point[0]*vp[n]+point[1]*vp[4+n]+point[2]*vp[8+n]+vp[12+n];
    };
    const float w=component(3);
    xy[0]=component(0)*960.f/w;xy[1]=component(1)*540.f/w;
    ++calls;
    return 0x12;
}
Matrix Projection(const unsigned char* cam,unsigned offset) {
    Matrix axes,inv,clip{};
    std::memcpy(axes.m,cam+offset,64);
    Check(crew::fpview::InverseAffine(axes,&inv),"synthetic view invertible");
    clip.m[0]=1.35f;clip.m[5]=2.4f;clip.m[10]=1.f;clip.m[11]=1.f;clip.m[14]=-.1f;
    return crew::fpview::Mul(inv,clip);
}
void WorldMarks() {
    edf::scans=edf::redirects=0;
    Check(!crew::InstallMarkers() && edf::scans==4 && !edf::redirects,"changed last site refuses the whole marker group");
    edf::acceptSites=true;edf::scans=0;
    crew::marksReady=crew::InstallMarkers();
    Check(crew::marksReady && edf::redirects==4,"four actual marker calls routed");
    for(bool snapshot:{false,true}) {
        Reset();crew::installed=true;
        crew::GunShakeShot(weapon[0]);frame+=3;
        alignas(16) unsigned char projection[sizeof camera[0]],alias[sizeof camera[0]];
        std::memcpy(projection,camera[0],sizeof projection);
        auto* work=snapshot?projection:camera[0];
        if(snapshot) {
            edf::Put<float>(work,0x250,512.125f);
            std::memcpy(work+0xB00,work+0x220,64);
        }
        const auto aim=Projection(camera[0],0x220);
        const auto unshaken=Projection(work,0xB00);
        crew::Started();crew::Shake(work,nullptr,true);
        const auto actual=Projection(work,0x220);
        crew::Finished();
        std::memcpy(alias,work,sizeof alias);
        auto* marker=snapshot?alias:camera[0];
        auto* const saved=crew::image;
        crew::image=reinterpret_cast<unsigned char*>(reinterpret_cast<std::uintptr_t>(&DrawOriginal)-crew::kMarkPoint);
        edf::Put<const void*>(marker,0,crew::image+0x1768C10);
        edf::Put<const void*>(camera[0],0,crew::image+0x1768C10);
        edf::Put<const void*>(camera[1],0,crew::image+0x1768C10);
        std::memcpy(marker+0x490,unshaken.m,64);
        const float point[3]={612.5f,24.25f,-305.75f};
        float stock[2]{},screen[2]{},drawn[2]{},gauge[2]{};
        expectedContext=marker+0x460;
        DrawOriginal(stock,point,unshaken.m,expectedContext,1,.375f);
        DrawOriginal(screen,point,actual.m,expectedContext,1,.375f);
        const auto before=calls;
        const auto flags=crew::ProjectMark(drawn,point,reinterpret_cast<const float*>(marker+0x490),expectedContext,1,.375f);
        Check(flags==0x12 && calls==before+1,"one native marker, original visibility flags");
        Check(std::fabs(screen[1]-stock[1])>10.f,"reproduced original displacement at 1080p");
        Check(std::fabs(drawn[0]-screen[0])<.02f && std::fabs(drawn[1]-screen[1])<.02f,"marker tracks gun recoil");
        Matrix moved{};
        Check(crew::GunShakeWorldView(camera[0],aim.m,moved.m),"follower projection for the same owner");
        DrawOriginal(gauge,point,moved.m,expectedContext,1,.375f);
        Check(std::fabs(gauge[0]-screen[0])<.02f && std::fabs(gauge[1]-screen[1])<.02f,"world gauge uses displayed projection");
        Check(!std::memcmp(marker+0x490,unshaken.m,64) && !std::memcmp(aim.m,Projection(camera[0],0x220).m,64),
              "aim ray and reticle projection unchanged");
        Check(!crew::GunShakeWorldView(camera[1],aim.m,moved.m),"second player isolated");
        edf::Put<unsigned>(marker,0x60,1);
        Check(!crew::GunShakeWorldView(marker,aim.m,moved.m),"same actor, different viewport");
        edf::Put<unsigned>(marker,0x60,0);
        crew::Started();crew::Finished();
        Check(!crew::GunShakeWorldView(camera[0],aim.m,moved.m),"no stale shake frames");
        std::printf("world marks snapshot=%u old error %.4f px, current %.4f px, gauge %.4f px\n",
                    unsigned(snapshot),double(std::fabs(stock[1]-screen[1])),double(std::fabs(drawn[1]-screen[1])),
                    double(std::fabs(gauge[1]-screen[1])));
        crew::image=saved;
    }
}

}  // namespace

int main(){
    Sizes();Rattle();Camera();WorldMarks();
    std::printf("gun shake: %d checks, %d failures\n",checks,fails);
    return fails ? 1 : 0;
}
