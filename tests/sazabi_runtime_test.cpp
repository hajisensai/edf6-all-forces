// Exercise the production enemy visitor and pose consumers, without loading EDF.dll.
#include "../src/sazabi.cpp"
#include <cstdio>
#include "../tools/sazabi_test_rig.h"
#include "../src/melee_damage.h"
#include "../src/edf_layout.h"
#include "../src/config.h"
#include "../src/plugin_log.h"
#include "../src/scene.h"
#include "../src/boarding.h"
#include "../src/plugin_body.h"
#include "../src/booster.h"
#include "../src/netprobe.h"
#include "../src/sazabi.h"

namespace crew {
bool NpcDriver(const unsigned char* v) noexcept { return v && SeatCount(v)>0 && SeatRider(SeatAt(const_cast<unsigned char*>(v),0))==Rider::dummy; }

unsigned char* image=nullptr;
Config config{};
bool netSession=false,netAuthority=true;
std::int32_t netDriver=42;
ULONGLONG testNow=1000;
int emcCalls=0,damageCalls=0,enemyVisits=0,soundCalls=0;
sazabi_net::State lastNetwork;
PlayerFix player{};
const void* visibleObjects[40]{};
float visiblePositions[40][3]{};
int visibleCount=0;
float testMapHit=-1.0f;
float lastRayFrom[3]{},lastRayEnd[3]{};
const void* fpVehicles[2]{};
const unsigned char* fpHumans[2]{};
fpview::M4 fpEyes[2]{};
bool fpRequests[2]{},observing=false;
bool FirstPersonVehicleView(const void* v,unsigned seat) noexcept {
    for(int i=0;i<2;++i)if(v==fpVehicles[i] && seat==0)return fpRequests[i];
    return false;
}
bool VehicleEye(unsigned char* human,float* eye,RideView* out) noexcept {
    for(int i=0;i<2;++i)if(human==fpHumans[i]) {
        *out=RideView{};out->vehicle=static_cast<unsigned char*>(const_cast<void*>(fpVehicles[i]));out->seat=0;
        std::memcpy(eye,fpEyes[i].m+12,12);std::memcpy(out->frame,fpEyes[i].m,64);return true;
    }
    return false;
}
bool VehicleLookActive(const void*) noexcept { return observing; }
const Config& Cfg() noexcept { return config; }
void Log(const char*,...) noexcept {}
unsigned char* BoneRecord506(const unsigned char*,const wchar_t*) noexcept { return nullptr; }
bool SeatPoint(const unsigned char*,unsigned,float*,float*) noexcept { return false; }
float testClearance=kNoGround;
float GroundClearance(const float*) noexcept {return testClearance;}
// Unused game entry points from the included runtime translation unit.
ULONGLONG GameMs() noexcept { return testNow; }
ULONGLONG GameFrame() noexcept { return 1; }
float GameStep(ULONGLONG) noexcept { return 1.0f/60.0f; }
void NozzleFlames(const unsigned char*,const float (*)[16],int,const float (*)[2],const float*,ULONGLONG) noexcept {}
void FlareFlames(const unsigned char*,const float (*)[3],const float (*)[3],int,ULONGLONG) noexcept {}
PluginBody BodyOf(const void*) noexcept { return PluginBody::sazabi; }
bool Body506Ok() noexcept { return true; }
bool BoardingRequest(unsigned char*) noexcept { return false; }
int axeHits=0,sparks=0;
float cutDamage=0;
bool acceptCut=true;
MeleeSurface testSurface{};
MeleeSurface MeleeRay(const float*,const float*) noexcept {return testSurface;}
std::uint32_t lastBody=0;
bool MeleeContact(unsigned char*,ObjRef,const float*,const float*,std::uint32_t body,float damage) noexcept {
    ++axeHits;lastBody=body;cutDamage=damage;return acceptCut;
}
int traces=0,flashes=0;
void SazabiFlash(SzSfx,const float*) noexcept {++flashes;}
void BladeTrace(const float*,const float*,bool) noexcept {++traces;}
void SazabiExhaust(const float*,const float*,float,float) noexcept {}
void MeleeSparks(const float*,const float*,bool) noexcept {++sparks;}
bool DrillCharge(const unsigned char*,const float*,const float*,float) noexcept { ++axeHits;return true; }
bool EmcRoundReady(EmcRound) noexcept { return false; }
RoundObj EmcFire(EmcRound,const unsigned char*,const float*,const float*,float damage) noexcept {
    ++emcCalls;if(damage>0)++damageCalls;return {};
}
bool RoundSteer(const RoundObj&,const float*,const float*) noexcept { return false; }
bool RoundSize(const RoundObj&,float) noexcept { return false; }
void RoundDrop(RoundObj&) noexcept {}
unsigned char* PlayerHuman() noexcept { return nullptr; }
bool HumanOnFoot(const unsigned char*) noexcept { return false; }
float MapRay(const float* from,const float* end,float*) noexcept {
    std::memcpy(lastRayFrom,from,12);std::memcpy(lastRayEnd,end,12);return testMapHit;
}
float MapFixedRay(const float* from,const float* to,float* hit) noexcept {return MapRay(from,to,hit);}
bool VisitEnemies(const unsigned char*,EnemyVisitor visitor,void* context) noexcept {
    ++enemyVisits;
    for(int i=0;i<visibleCount;++i)visitor(context,visibleObjects[i],visiblePositions[i]);
    return visibleCount>0;
}
bool MapHoldsKeys() noexcept { return true; }
void BodyAttitude(const unsigned char*,const float*,const float*,float,float,float*) noexcept {}
int WeaponLock(const unsigned char*,float*,float*) noexcept { return 0; }
void SazabiSfx(SzSfx,const float*) noexcept { ++soundCalls; }
void SazabiLoop(SzLoop,const float*,const float*,float) noexcept {}
bool InSession() noexcept { return netSession; }
bool IsOnlineAuthority(const void*) noexcept { return netAuthority; }
bool InstallSazabiNet() noexcept { return true; }
std::int32_t SazabiNetController(unsigned char*) noexcept { return netDriver; }
std::int32_t SazabiNetReference(const void*) noexcept { return -1; }
bool SazabiNetSend(unsigned char*,sazabi_net::State s) noexcept { lastNetwork=s;return true; }
}

namespace {
int checks=0,failures=0;
int controlDeletes=0;
void DeleteControl(void*) { ++controlDeletes; }
using ControlFn=void(*)(void*);
ControlFn controlVtable[2]={nullptr,&DeleteControl};
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}
bool Near(const float* a,const float* b) {
    for(int i=0;i<3;++i)if(std::fabs(a[i]-b[i])>1e-4f)return false;
    return true;
}
}

int main() {
    using namespace crew;
    Enemies enemies{};
    alignas(16) unsigned char objects[kMostTargets+2][0x318]{},targetControls[kMostTargets+2][0x10]{};
    for(int i=0;i<kMostTargets+2;++i) {
        Put<void*>(objects[i],kSelfCtrl,targetControls[i]);Put<LONG>(targetControls[i],edf::kCtrlUses,1);
        Put<void*>(targetControls[i],0,controlVtable);Put<LONG>(targetControls[i],0xC,1);
    }
    for(int i=0;i<kMostTargets;++i) {
        const float at[3]={static_cast<float>(100+i),0,0};
        SeeEnemy(&enemies,&objects[i],at);
    }
    Check(enemies.n==kMostTargets,"fills every target slot");
    Check(enemies.obj[kMostTargets-1]==&objects[kMostTargets-1],"last slot holds a real enemy");
    const float nearPoint[3]={1,0,0},farPoint[3]={200,0,0};
    SeeEnemy(&enemies,&objects[kMostTargets],nearPoint);
    Check(enemies.n==kMostTargets && enemies.obj[0]==&objects[kMostTargets],"a late near enemy replaces the farthest");
    Check(enemies.obj[kMostTargets-1]==&objects[kMostTargets-2],"only the farthest enemy was evicted");
    SeeEnemy(&enemies,&objects[kMostTargets+1],farPoint);
    Check(enemies.obj[0]==&objects[kMostTargets] && enemies.obj[kMostTargets-1]==&objects[kMostTargets-2],"a late farther enemy leaves the list unchanged");
    bool sorted=true,allReal=true;
    for(int i=0;i<enemies.n;++i){allReal=allReal && enemies.obj[i];if(i)sorted=sorted && enemies.d2[i-1]<=enemies.d2[i];}
    Check(sorted && allReal,"a full target list stays sorted and contains no phantom origin enemy");

    {
        auto* owner=objects[0];auto* victim=objects[1];
        Put<std::int32_t>(owner,kTeam,2);Put<float>(victim,kHp,400);
        const float point[3]={1,2,3},dir[3]={0,0,1};
        const auto target=ObjRef::Of(victim);
        const auto dispatch=[](void* object,std::uint32_t message,void* gdi) {
            const auto* hit=At<const unsigned char*>(gdi,0x78);
            Check(message==kMsgDamage && At<const void*>(gdi,0x10) && At<const void*>(gdi,0x18) &&
                  At<int>(gdi,0x24)==2 && At<float>(gdi,0x58)==0 && At<unsigned short>(gdi,0x60)==0,
                  "vehicle team and attacker, no splash or force");
            Check(At<std::size_t>(gdi,0x88)==1 && At<unsigned>(hit,0x20)==42 && At<float>(hit,8)==3,
                  "single hit record includes point and body");
            auto* obj=static_cast<unsigned char*>(object);
            Put<float>(obj,kHp,At<float>(obj,kHp)-At<float>(gdi,0x50));
            return false;
        };
        Check(melee::Deal(dispatch,owner,target,point,dir,42,120) && At<float>(victim,kHp)==280,
              "actual health change is authoritative");
        Check(!melee::Deal([](void*,std::uint32_t,void*){return true;},owner,target,point,dir,42,120),
              "accepted message with no damage is not a hit");
        Check(!melee::Deal(dispatch,owner,target,point,dir,42,0) && At<float>(victim,kHp)==280,
              "disabled axe never dispatches");
    }

    {
        fl::Support floor{};
        for(int i=0;i<20;++i)Check(floor.Resolve(5,-21,-15,0.016f,false)==5,"real fall remains airborne");
        for(int i=0;i<10;++i)floor.Resolve(5,-21,0,0.016f,false);
        Check(floor.Resolve(5,0,0,0.016f,false)==fl::kFloat,"wide chassis resting across crater stays planted");
        Check(floor.Resolve(5,0,0,0.016f,true)==5,"jump releases ground support");
        Check(floor.Resolve(fl::kNoGround,-21,0,0.2f,false)==fl::kNoGround,"no false support above a void");
    }

    {
        float origin[3]={0,9,0},buried[3]={0,-2,22};
        testSurface={objects[0],{0,3,20},88};
        Check(!ExposedPart(origin,objects[1],buried) && buried[1]==-2,"a nearby body cannot impersonate the target");
        testMapHit=5;
        Check(!ExposedPart(origin,objects[0],buried) && buried[1]==-2,"a wall before the upper body still blocks");
        testMapHit=-1;
        Check(ExposedPart(origin,objects[0],buried) && buried[1]==3,"visible body recovers a buried registry point");
        testSurface={};
    }
    // Production Assist -> Aim, using the actual registry callback and camera rig.
    alignas(16) unsigned char assistVehicle[0x2100]{},assistSeat[kSeatStride]{};
    Put<void*>(assistVehicle,kSeats,assistSeat);
    Mech assisted{};assisted.rootOk=true;
    for(int i=0;i<16;++i)assisted.root[i]=assisted.rootInv[i]=i%5==0 ? 1.0f : 0.0f;
    {
        Mech m=assisted;
        testMapHit=1;Boom(m,0.016f);
        Check(ViewOf(m).back==0 && ViewOf(m).side==0,"tight wall retracts to pivot");
        testMapHit=-1;Boom(m,0.016f);
        Check(m.viewBack>0 && m.viewBack<5 && std::fabs(lastRayFrom[0]+m.viewSide)<0.001f,"ease at actual shoulder");
        const float yaw=m.heading=0.8f,pitch=m.aimPitch=-0.1f;
        for(int i=0;i<100;++i)Boom(m,0.016f);
        const auto cruise=ViewOf(m);
        m.arms.swing=0.45f;m.fl.vel[2]=60;
        for(int i=0;i<100;++i)Boom(m,0.016f);
        const auto cut=ViewOf(m);
        Check(cut.yaw==yaw && cut.pitch==pitch && cut.back>cruise.back && cut.back<cruise.back+6,
              "melee frames the whole body without overriding camera direction");
        const float closeEnemy[3]={2,1,-2};
        for(int i=0;i<90;++i)PullOnto(m,closeEnemy,kLockPull,kLockMostPull,1.0f/60);
        Check(std::fabs(m.heading-yaw)<0.001f && m.aimPitch>=-0.211f,"contact lock cannot spin behind pilot or pitch under feet");
        for(float angle:{-0.95f,-0.55f,-0.2f,0.0f,0.65f}) {
            View camera=cut;camera.pitch=angle;
            float eyePos[3],direction[3],focus[3];ViewRay(camera,m.root+12,eyePos,direction);
            CameraLook(camera,eyePos,direction,focus);
            Check(focus[1]>m.root[13]+10,"native focus stays above the floor through pitch range");
        }
        const float back=m.viewBack;
        Boom(m,0);
        Check(back==m.viewBack,"same frame does not double-step camera springs");
        m=assisted;
        m.fl.air=true;m.fl.vel[2]=-40;Animate(m,0.1f,true);
        Check(m.pose.lean<0,"reverse flight leans back");
        m.fl.vel[2]=0;m.fl.vel[0]=40;Animate(m,0.1f,true);
        Check(m.pose.bank>0,"strafe banks with motion");
        visibleCount=2;
        for(int i=0;i<2;++i) {
            visibleObjects[i]=objects[i];visiblePositions[i][1]=9;visiblePositions[i][2]=24.0f+i;
        }
        ArmsInput axe{};axe.melee=true;
        Tomahawk(m,assistVehicle,axe,0.016f);
        Check(m.arms.axeTarget.obj==objects[0] && m.fl.vel[2]>0,"start lunge");
        visiblePositions[1][2]=28;visiblePositions[0][2]=12;
        axe.melee=false;
        m.rigOk=true;
        auto& edge=m.posed.modelPos[sazabi::kAxeBlade];
        edge[0]=-12;edge[1]=9;edge[2]=12;
        for(int i=0;i<30 && !m.arms.contacted;++i) {
            Tomahawk(m,assistVehicle,axe,0.016f);
            if(m.arms.whooshed)edge[0]=12;
            SweepAxe(m,assistVehicle);
        }
        Check(axeHits==1 && m.arms.axePoint[2]==12 && m.arms.hitStop>0,"one cut stays on first target");
        const float frozen=m.arms.swing;
        axe.melee=true;Tomahawk(m,assistVehicle,axe,0.016f);
        Check(m.arms.swing==frozen && m.arms.queued,"buffer combo during impact");
        axe.melee=false;visibleObjects[0]=objects[1];
        for(int i=0;i<80;++i){Tomahawk(m,assistVehicle,axe,0.016f);SweepAxe(m,assistVehicle);}
        Check(axeHits==1 && !m.arms.axeTarget.obj && At<LONG>(targetControls[0],0xC)==1,"no transfer or leaked weak");
        testMapHit=1;axe.melee=true;Tomahawk(m,assistVehicle,axe,0.016f);
        Check(!m.arms.axeTarget.obj,"wall blocks lunge");
        testMapHit=-1;
    }
    {
        Mech m=assisted;m.rigOk=true;
        visibleCount=1;visibleObjects[0]=objects[0];
        auto& at=visiblePositions[0];at[0]=12;at[1]=25;at[2]=48;
        ArmsInput in{};in.melee=true;m.fl.air=true;
        Tomahawk(m,assistVehicle,in,0.016f);
        Check(m.arms.lunging && m.heading>0 && m.heading<=0.057f && m.fl.vel[1]>0 && m.fl.vel[2]>90,
              "boost approach turns gradually and climbs");
        for(int i=0;i<43;++i)Tomahawk(m,assistVehicle,in,0.016f);
        Check(m.arms.heavy && m.arms.combo==2 && m.arms.swing<sazabi::WindEnd(2),"hold draws then commits overhead");
        ReleaseAxe(m.arms);
        m=assisted;m.rigOk=true;
        at[0]=0;at[1]=9;at[2]=66;
        Tomahawk(m,assistVehicle,in,0.016f);
        Check(!m.arms.axeTarget.obj && !m.arms.lunging,"outside 65m free swing");
        visibleCount=3;
        for(int i=0;i<3;++i) {
            visibleObjects[i]=objects[i%2];
            visiblePositions[i][0]=0;visiblePositions[i][1]=9;visiblePositions[i][2]=11;
        }
        auto& a=m.arms;
        auto& edge=m.posed.modelPos[sazabi::kAxeBlade];
        edge[0]=-14;edge[1]=9;edge[2]=11;
        a.swing=0.50f;SweepAxe(m,assistVehicle);
        const int before=axeHits,oldSparks=sparks;
        edge[0]=14;a.swing=0.60f;
        SweepAxe(m,assistVehicle);
        Check(traces>0 && axeHits==before+2 && sparks==oldSparks+2 && a.hitStop==0.065f && !a.axeTarget.obj,
              "free sweep hits two identities once despite repeated aim point, single stop");
        in.melee=false;Tomahawk(m,assistVehicle,in,0.07f);
        edge[0]=0;SweepAxe(m,assistVehicle);
        Check(axeHits==before+2 && a.hitStop==0,"same swing cannot hit again");
        in.dash=true;m.fl.boosting=true;m.fl.vel[0]=88;
        Tomahawk(m,assistVehicle,in,0.016f);
        Check(a.swing<0 && !a.queued && m.fl.vel[0]==88,"boost cancels without eating lateral burst");
        visibleCount=1;
        a.swing=0.35f;a.combo=2;a.heavy=true;a.struck=false;
        acceptCut=false;SweepAxe(m,assistVehicle);
        Check(axeHits==before+3 && a.hitStop==0 && sparks==oldSparks+2,"refused damage gives no impact");
        acceptCut=true;ReleaseAxe(a);
        a.heavy=true;SweepAxe(m,assistVehicle);
        Check(a.hitStop==0.18f && cutDamage==config.sazabiAxeDamage*3,"charged damage and stop");
        ReleaseAxe(a);
        a.combo=1;a.swing=0.45f;a.struck=false;edge[0]=-13;SweepAxe(m,assistVehicle);
        edge[0]=13;a.swing=0.58f;SweepAxe(m,assistVehicle);
        Check(a.hitStop==0.085f && cutDamage==config.sazabiAxeDamage*1.2f,"last active segment on slow frame");
        ReleaseAxe(a);
        const int prior=axeHits;
        a.struck=false;a.swing=0.40f;edge[0]=0;testMapHit=1;
        visiblePositions[0][2]=16;SweepAxe(m,assistVehicle);
        Check(axeHits==prior && a.hitStop==0,"wall blocks free contact");
        testMapHit=-1;
        m.net.remote=true;SweepAxe(m,assistVehicle);
        Check(axeHits==prior,"replica cannot cut");
        m.net.remote=false;ReleaseAxe(a);
        visiblePositions[0][2]=80;
        testSurface={objects[0],{0,9,22},42};
        Check(TrackAxe(m,assistVehicle,true,0.016f) && a.axePoint[2]==22,"large body surface in range ahead of distant centre");
        edge[2]=20;a.swing=0.37f;SweepAxe(m,assistVehicle);
        edge[2]=24;a.swing=0.42f;SweepAxe(m,assistVehicle);
        Check(axeHits==prior+1 && lastBody==42,"blade ray carries real part identity");
        testSurface={};ReleaseAxe(a);
    }
    {
        Mech m=assisted;m.rigOk=true;m.net.remote=true;
        auto& a=m.arms;
        auto& edge=m.posed.modelPos[sazabi::kAxeBlade];
        const int before=axeHits,seen=enemyVisits,lines=traces;
        CutPath path{};
        a.swing=0.50f;edge[0]=-5;SampleCut(m,path);
        a.swing=0.62f;edge[0]=5;SampleCut(m,path);
        Check(traces==lines+1 && axeHits==before && seen==enemyVisits,"remote sweep draws without damage or scans");
        edge[0]=8;SampleCut(m,path);
        a.combo=1;a.swing=0.42f;edge[0]=-9;SampleCut(m,path);
        Check(traces==lines+1,"frozen or changed cuts cannot bridge with a spurious trail");
    }
    {
        Mech m=assisted;m.npc=true;m.rigOk=true;m.pose.aim=1;
        std::memcpy(m.rig.joint,sazabi::kTestJoints,sizeof m.rig.joint);
        visibleCount=1;visibleObjects[0]=objects[0];
        visiblePositions[0][0]=0;visiblePositions[0][1]=9;visiblePositions[0][2]=11;
        const int before=axeHits;
        constexpr float dt=1.0f/60;
        for(int i=0;i<60;++i)sazabi::Animate(m.pose,m.rig,26,dt,m.anim,&m.posed);
        for(int i=0;i<210;++i) {
            ArmsInput in{};Controls c{};
            Pilot(m,assistVehicle,dt,&c,&in);
            Tomahawk(m,assistVehicle,in,dt);
            ArmsPose(m,dt);sazabi::Animate(m.pose,m.rig,26,dt,m.anim,&m.posed);
            SweepAxe(m,assistVehicle);
            if(m.arms.swing<0)break;
        }
        Check(axeHits==before+3 && m.arms.swing<0 && cutDamage==config.sazabiAxeDamage*2,
              "NPC pilot chains on actual blade contacts");
        testMapHit=1;ArmsInput in{};Controls c{};Pilot(m,assistVehicle,dt,&c,&in);
        Check(!in.melee,"NPC does not initiate through cover");
        testMapHit=-1;
    }
    // Run actual IK, blade transforms, timers and hit testing together.
    for(float height:{3.0f,9.0f})for(int hz:{30,60,144}) {
        Mech m=assisted;m.rigOk=true;
        std::memcpy(m.rig.joint,sazabi::kTestJoints,sizeof m.rig.joint);
        visibleCount=1;visibleObjects[0]=objects[0];
        visiblePositions[0][0]=0;visiblePositions[0][1]=height;visiblePositions[0][2]=11;
        const float dt=1.0f/hz;
        ArmsInput in{};
        m.pose.aim=1;
        for(int i=0;i<hz;++i)sazabi::Animate(m.pose,m.rig,26,dt,m.anim,&m.posed);
        const int prior=axeHits;
        float gaps[3]={100,100,100};
        for(int i=0;i<3*hz;++i) {
            in.melee=i==0 || (m.arms.swing>0.20f && !m.arms.queued && m.arms.combo<2);
            Tomahawk(m,assistVehicle,in,dt);
            ArmsPose(m,dt);
            sazabi::Animate(m.pose,m.rig,26,dt,m.anim,&m.posed);
            SweepAxe(m,assistVehicle);
            const auto& q=m.arms;
            if(q.bladeReady && q.swing>=sazabi::WindEnd(q.combo) && q.swing<=sazabi::StrikeEnd(q.combo)) {
                for(const auto& b:q.lastBlade)gaps[q.combo]=std::fmin(gaps[q.combo],sazabi::VLen(sazabi::Of(b)-sazabi::Of(visiblePositions[0])));
            }
        }
        if(hz==60)std::printf("height %.1f nearest edge %.2f / %.2f / %.2f\n",height,gaps[0],gaps[1],gaps[2]);
        Check(axeHits==prior+3 && m.arms.swing<0,"real rig reaches pinned target on all three cuts");
        if(axeHits!=prior+3)std::printf("rig %d Hz: %d hits\n",hz,axeHits-prior);
    }
    {
        Mech m=assisted;m.rigOk=true;m.pose.aim=1;
        std::memcpy(m.rig.joint,sazabi::kTestJoints,sizeof m.rig.joint);
        visibleCount=1;visibleObjects[0]=objects[0];
        visiblePositions[0][0]=0;visiblePositions[0][1]=3;visiblePositions[0][2]=11;
        const int prior=axeHits;
        ArmsInput in{};in.melee=true;
        for(int i=0;i<150;++i) {
            Tomahawk(m,assistVehicle,in,1.0f/60);
            ArmsPose(m,1.0f/60);
            sazabi::Animate(m.pose,m.rig,26,1.0f/60,m.anim,&m.posed);
            SweepAxe(m,assistVehicle);
            if(i==32)Check(axeHits==prior && m.arms.chargingAxe,"no hit during charge hold");
        }
        Check(axeHits==prior+1 && cutDamage==config.sazabiAxeDamage*3 && m.arms.swing<0,
              "real rig held input delivers a single charged cut");
        Check(At<LONG>(targetControls[0],0xC)==1 && At<LONG>(targetControls[1],0xC)==1,
              "all pinned and contacted weak holds released");
    }
    config.sazabiAimAssist=true;config.sazabiAssistPull=0;
    float eye[3],dir[3];ViewRay(ViewOf(assisted),assisted.root+12,eye,dir);
    visibleCount=kMostTargets+1;
    for(int i=0;i<visibleCount;++i) {
        visibleObjects[i]=&objects[i];
        const float angle=(i==kMostTargets ? 0.1f : 7.0f)*sazabi::kDeg;
        visiblePositions[i][0]=eye[0]+300*std::sin(angle);
        visiblePositions[i][1]=eye[1];visiblePositions[i][2]=eye[2]+300*std::cos(angle);
    }
    Assist(assisted,assistVehicle,1.0f/60.0f);Aim(assisted);
    Check(assisted.arms.hasAssist && assisted.arms.assistObj==&objects[kMostTargets],
          "production assist picks a late central enemy from a crowd");
    Check(assisted.arms.hasAim && Near(assisted.arms.aim,visiblePositions[kMostTargets]),
          "production Aim passes the assisted point to weapons");
    testMapHit=299.0f;Assist(assisted,assistVehicle,1.0f/60.0f);
    Check(!assisted.arms.hasAssist,"production assist releases a held target one metre behind a wall");
    testMapHit=-1;Assist(assisted,assistVehicle,1.0f/60.0f);
    assisted.arms.swing=0;Assist(assisted,assistVehicle,1.0f/60.0f);
    Check(!assisted.arms.hasAssist,"swinging suppresses assistance");
    assisted.arms.swing=-1;Assist(assisted,assistVehicle,1.0f/60.0f);
    config.sazabiAimAssist=false;Assist(assisted,assistVehicle,1.0f/60.0f);
    Check(!assisted.arms.hasAssist,"disabling assistance releases the held target");
    config.sazabiAimAssist=true;Assist(assisted,assistVehicle,1.0f/60.0f);DropArms(assisted);
    Check(!assisted.arms.hasAssist && !assisted.arms.assistObj,"leaving clears the previous pilot's held target");
    // The hard lock must survive crowded scenes, and switching must rank on the requested side rather than keeping
    // the first registry points (or only those nearest the centre on the wrong side).
    assistSeat[kSeatPad]=1;Put<std::uint16_t>(assistSeat,kSeatButtons,0x80);
    Controls lockControls{};LockInput(assisted,assistVehicle,lockControls,1.0f/60.0f);
    Check(assisted.arms.lockOn && assisted.arms.lockOnTarget.obj==&objects[kMostTargets],
          "hard lock acquisition finds the late central enemy in a crowd");
    Check(At<LONG>(targetControls[kMostTargets],0xC)==2,"acquisition pins the target control with one weak reference");
    Assist(assisted,assistVehicle,1.0f/60.0f);
    Check(assisted.arms.lockOn && assisted.arms.hasAssist && assisted.arms.assistObj==&objects[kMostTargets],
          "hard lock retention only gathers its held enemy beyond a full registry buffer");
    assisted.heading=assisted.aimPitch=0;
    ViewRay(ViewOf(assisted),assisted.root+12,eye,dir);
    visibleCount=kMostTargets+2;
    for(int i=0;i<visibleCount;++i) {
        visibleObjects[i]=&objects[i];
        const float angle=(i==kMostTargets ? 0.0f : i==kMostTargets+1 ? 20.0f : -5.0f)*sazabi::kDeg;
        visiblePositions[i][0]=eye[0]+300*std::sin(angle);visiblePositions[i][1]=eye[1];
        visiblePositions[i][2]=eye[2]+300*std::cos(angle);
    }
    std::memcpy(assisted.arms.assist,visiblePositions[kMostTargets],12);
    assisted.arms.flickCool=0;Put<std::uint16_t>(assistSeat,kSeatButtons,0);
    lockControls.turn=20;lockControls.pitch=0.1f;
    LockInput(assisted,assistVehicle,lockControls,1.0f/60.0f);
    Check(assisted.arms.lockOnTarget.obj==&objects[kMostTargets+1],"flick finds the next enemy despite a crowd on the wrong side");
    Check(At<LONG>(targetControls[kMostTargets],0xC)==1 && At<LONG>(targetControls[kMostTargets+1],0xC)==2,
          "switching transfers exactly one weak reference to the next target");
    Check(lockControls.turn==0 && lockControls.pitch==0,"hard lock consumes view input for target switching");
    testMapHit=1;Assist(assisted,assistVehicle,2.0f);
    Check(!assisted.arms.lockOn && !assisted.arms.hasAssist,"hard lock releases after sustained map occlusion");
    testMapHit=-1;assisted.arms.lockOn=true;AssignLockTarget(assisted.arms,ObjRef::Of(objects[0]));visibleCount=0;
    Assist(assisted,assistVehicle,1.0f/60.0f);
    Check(!assisted.arms.lockOn,"hard lock releases a deleted enemy");
    assisted.arms.lockOn=true;AssignLockTarget(assisted.arms,ObjRef::Of(objects[0]));
    assisted.arms.lockKeyHeld=false;Put<std::uint16_t>(assistSeat,kSeatButtons,0x80);
    lockControls.turn=1;LockInput(assisted,assistVehicle,lockControls,1.0f/60.0f);
    Check(!assisted.arms.lockOn && lockControls.turn==1,"pressing the lock key again restores manual view input");
    DropArms(assisted);
    Check(!assisted.arms.lockKeyHeld && assisted.arms.flickCool==0,"leaving clears hard-lock input latches");
    // Destroy a locked object and place another live enemy at exactly the same address, with its new control block.
    visibleCount=1;visibleObjects[0]=objects[0];
    visiblePositions[0][0]=eye[0];visiblePositions[0][1]=eye[1];visiblePositions[0][2]=eye[2]+300;
    LockInput(assisted,assistVehicle,lockControls,1.0f/60.0f);Assist(assisted,assistVehicle,1.0f/60.0f);
    Check(assisted.arms.lockOn,"real-layout enemy is locked before address reuse");
    alignas(16) unsigned char replacementControl[0x10]{};Put<LONG>(replacementControl,edf::kCtrlUses,1);
    Put<void*>(replacementControl,0,controlVtable);Put<LONG>(replacementControl,0xC,1);
    Put<LONG>(targetControls[0],edf::kCtrlUses,0);InterlockedDecrement(reinterpret_cast<volatile LONG*>(targetControls[0]+0xC));
    Check(At<LONG>(targetControls[0],0xC)==1 && controlDeletes==0,"enemy destruction cannot recycle the pinned control");
    Put<void*>(objects[0],kSelfCtrl,replacementControl);
    Put<std::uint16_t>(assistSeat,kSeatButtons,0);
    lockControls.turn=20;assisted.arms.flickCool=0;
    LockInput(assisted,assistVehicle,lockControls,1.0f/60.0f);Assist(assisted,assistVehicle,1.0f/60.0f);
    Check(!assisted.arms.lockOn,"same-address replacement enemy cannot inherit a hard lock");
    Check(lockControls.turn==20 && controlDeletes==1 && At<LONG>(targetControls[0],0xC)==0,
          "expired identity restores input and deletes its control only after the final weak release");
    DropArms(assisted);Put<std::uint16_t>(assistSeat,kSeatButtons,0x80);
    LockInput(assisted,assistVehicle,lockControls,1.0f/60.0f);
    Check(assisted.arms.lockOn && assisted.arms.lockOnTarget.ctrl==replacementControl,"new enemy can be explicitly reacquired");
    objects[0][kDead]=1;Assist(assisted,assistVehicle,1.0f/60.0f);
    Check(!assisted.arms.lockOn && At<LONG>(replacementControl,0xC)==1,"dead enemy releases its held weak");
    objects[0][kDead]=0;DropArms(assisted);
    LockInput(assisted,assistVehicle,lockControls,1.0f/60.0f);
    objects[0][0x18]|=4;Assist(assisted,assistVehicle,1.0f/60.0f);
    Check(!assisted.arms.lockOn && At<LONG>(replacementControl,0xC)==1,"despawn flag releases the held weak");
    objects[0][0x18]=0;
    // The real table reset and stale-slot replacement must release weak references before Mech{} overwrites them.
    AssignLockTarget(mechs[0].arms,ObjRef::Of(objects[0]));ResetSazabi();
    Check(At<LONG>(replacementControl,0xC)==1,"mission reset releases hard-lock references before clearing the table");
    AssignLockTarget(mechs[0].arms,ObjRef::Of(objects[0]));Make(assistVehicle);
    Check(At<LONG>(replacementControl,0xC)==1,"reusing a mech slot releases the previous lock reference");
    ResetSazabi();
    config=Config{};visibleCount=0;

    // Production camera registry: two local pilots retain their own authoritative aim and raw physical monoeye.
    // The eye fixture supplies only VehicleEye's native marker output; all camera/assist/aim consumers are production.
    alignas(16) unsigned char cameraVehicles[2][0x2100]{},cameraSeats[2][kSeatStride]{},cameraHumans[2][0x1600]{};
    alignas(16) unsigned char cameraControls[2][2][0x10]{},newVehicleControl[0x10]{},newRiderControl[0x10]{};
    const auto identity=fpview::Identity();
    config.enabled=config.sazabi=true;config.sazabiAimAssist=false;
    for(int i=0;i<2;++i) {
        auto v=cameraVehicles[i],seat=cameraSeats[i],human=cameraHumans[i];
        Put<void*>(v,kSelfCtrl,cameraControls[i][0]);Put<LONG>(cameraControls[i][0],8,1);
        Put<void*>(human,kSelfCtrl,cameraControls[i][1]);Put<LONG>(cameraControls[i][1],8,1);
        Put<void*>(v,kSeats,seat);Put<std::uint64_t>(v,kSeatCount,1);
        Put<void*>(seat,kSeatRider,human);Put<void*>(seat,kSeatRiderCtrl,cameraControls[i][1]);
        Put<void*>(human,0x1548,v);Put<void*>(human,edf::kHumanPad,cameraControls[i][1]);human[edf::kHumanPlayer]=1;
        std::memcpy(v+kMatrix,identity.m,64);
        fpVehicles[i]=v;fpHumans[i]=human;fpRequests[i]=true;
        fpEyes[i]=fpview::Translate(102.0f+i*30.0f,25.0f,-27.0f);
        Mech* m=Make(v);m->rootOk=true;std::memcpy(m->root,identity.m,64);
        m->root[12]=100.0f+i*30.0f;m->root[13]=5.0f;m->root[14]=-30.0f;
        Check(exhaust::Inverse(m->root,m->rootInv),"translated camera root is invertible");
        m->heading=i==0 ? 0.6f : -0.7f;m->aimPitch=i==0 ? 0.2f : -0.3f;PublishView(*m,v);
    }
    Mech& c0=*Find(cameraVehicles[0]);Mech& c1=*Find(cameraVehicles[1]);
    float cameraFrame[16];std::memcpy(cameraFrame,fpEyes[0].m,64);
    Check(SazabiFirstPersonFrame(cameraVehicles[0],0,cameraFrame),"first local mech reads its own published aim after the second publishes");
    auto expected=fpview::HeadingFrame(c0.heading,c0.aimPitch,fpEyes[0].m+12);
    Check(std::memcmp(cameraFrame,expected.m,64)==0,"first-person frame preserves raw eye and uses authoritative heading/pitch");
    Check(ViewCentred(c0) && !ViewCentred(c1),"one camera placement cannot mark another pilot centred");
    observing=true;Check(!ViewCentred(c0),"free observation cannot claim the weapon follows the displayed centre");observing=false;
    // Real torso animation includes the shield-selection 40-degree left glance, guard turn and melee twist.
    for(int action=0;action<3;++action) {
        sazabi::PoseInput in{};sazabi::Anim animation{};sazabi::Pose animated{};sazabi::Reset(c0.rig,&animated);
        animation.ready=1.0f;
        if(action==0){animation.glance=0.35f;animation.special=0;}
        if(action==1)animation.guard=1.0f;
        if(action==2){animation.melee=1.0f;animation.twist=35.0f;}
        for(int step=0;step<60;++step)sazabi::Torso(in,1.0f/60.0f,animation,&animated);
        sazabi::Finish(&animated);
        auto decorated=fpEyes[0];
        for(int row=0;row<3;++row)for(int col=0;col<3;++col)decorated.m[row*4+col]=animated.modelRot[sazabi::kHead].m[row*3+col];
        const auto raw=decorated;fpEyes[0]=raw;
        if(action==0)Check(std::fabs(std::atan2(raw.m[8],raw.m[10])-40.0f*sazabi::kDeg)<0.01f,
                           "production head pose really contains the 40-degree left glance");
        Check(SazabiFirstPersonFrame(cameraVehicles[0],0,decorated.m) && std::memcmp(decorated.m,expected.m,64)==0,
              action==0 ? "40-degree animated left glance never rotates the pilot camera" : action==1 ?
              "guard chest/head animation never rotates the pilot camera" : "melee torso twist never rotates the pilot camera");
        Check(std::memcmp(decorated.m+12,raw.m+12,16)==0 && std::memcmp(fpEyes[0].m,raw.m,64)==0,
              "animation camera keeps the physical eye exactly and never writes the raw marker");
    }
    c0.heading=-1.1f;c0.aimPitch=-0.4f;PublishView(c0,cameraVehicles[0]);
    std::memcpy(cameraFrame,fpEyes[0].m,64);expected=fpview::HeadingFrame(c0.heading,c0.aimPitch,fpEyes[0].m+12);
    Check(SazabiFirstPersonFrame(cameraVehicles[0],0,cameraFrame) && std::memcmp(cameraFrame,expected.m,64)==0,
          "authoritative heading and pitch can turn back in the opposite direction");
    const View cockpit=ViewOf(c0);ViewRay(cockpit,c0.root+12,eye,dir);
    Check(cockpit.cockpit && Near(eye,fpEyes[0].m+12) && Near(dir,expected.m+8),"game-thread FP ray uses the same raw eye and authoritative direction");
    // Native camera evaluation temporarily uses model origin, while game input sees the collision centre 12.8m up.
    std::memcpy(cameraVehicles[0]+kPosition,c0.root+12,12);float placedEye[3],placedLook[3];
    Check(SazabiCamera(cameraSeats[0],nullptr,nullptr,placedEye,placedLook) && Near(placedEye,eye),
          "camera-thread model origin reconstitutes the same physical FP eye without the collision-centre offset");
    Put<float>(cameraVehicles[0],kPosition+4,c0.root[13]+12.8f);
    float centreEye[3],centreDir[3];ViewRay(ViewOf(c0),c0.root+12,centreEye,centreDir);
    Check(Near(centreEye,eye) && Near(centreDir,dir),"game-thread collision-centre shift cannot contaminate the FP ray");
    Aim(c0);const float aimedPoint[3]={eye[0]+dir[0]*kAimRange,eye[1]+dir[1]*kAimRange,eye[2]+dir[2]*kAimRange};
    Check(Near(lastRayFrom,eye) && Near(lastRayEnd,aimedPoint) && Near(c0.arms.aim,aimedPoint),"production FP Aim fires its ray from the physical monoeye");
    AssistSeen seen{};Gather(c0,cameraVehicles[0],0.4f,800.0f,&seen);
    Check(Near(seen.eye,eye) && Near(seen.dir,dir),"production FP assist gathers from the same eye and direction as Aim");
    PublishCue(c0);Check(cue.firstPerson && cue.heading==c0.heading,"monoeye publishes heading to the flight display");
    fpRequests[0]=false;PublishCue(c0);Check(!cue.firstPerson,"third person removes visor tape");
    PublishView(c0,cameraVehicles[0]);const View third=ViewOf(c0);float thirdEye[3],thirdDir[3];
    ViewRay(third,c0.root+12,thirdEye,thirdDir);
    Check(!third.cockpit && !Near(thirdEye,eye) && Near(thirdDir,dir),"third person restores the original shoulder boom while keeping the same aim direction");
    Check(!SazabiFirstPersonFrame(cameraVehicles[0],0,cameraFrame),"third-person request does not rewrite a cockpit frame");
    fpRequests[0]=true;PublishView(c0,cameraVehicles[0]);
    Check(!SazabiFirstPersonFrame(cameraVehicles[0],1,cameraFrame) && !SazabiFirstPersonFrame(assistVehicle,0,cameraFrame),"wrong seat and wrong vehicle cannot borrow a published view");
    View snapshot{};Check(ReadView(cameraVehicles[0],nullptr,&snapshot),"camera view validates its live vehicle-seat-rider identity");
    Put<LONG>(newVehicleControl,8,1);Put<void*>(cameraVehicles[0],kSelfCtrl,newVehicleControl);
    Check(!ReadView(cameraVehicles[0],nullptr,&snapshot),"same-address vehicle with a new control rejects the old view");
    Put<void*>(cameraVehicles[0],kSelfCtrl,cameraControls[0][0]);
    Put<LONG>(newRiderControl,8,1);Put<void*>(cameraHumans[0],kSelfCtrl,newRiderControl);
    Check(!ReadView(cameraVehicles[0],nullptr,&snapshot),"same-address rider with a new control rejects the old view");
    Put<void*>(cameraHumans[0],kSelfCtrl,cameraControls[0][1]);
    Put<void*>(cameraSeats[0],kSeatRider,cameraHumans[1]);Check(!ReadView(cameraVehicles[0],nullptr,&snapshot),"another occupant cannot inherit the old pilot view");
    Put<void*>(cameraSeats[0],kSeatRider,cameraHumans[0]);
    Put<void*>(cameraVehicles[0],kSeats,cameraSeats[1]);Check(!ReadView(cameraVehicles[0],nullptr,&snapshot),"replacement seat array rejects the old seat identity");
    Put<void*>(cameraVehicles[0],kSeats,cameraSeats[0]);
    cameraHumans[0][kDead]=1;Check(!ReadView(cameraVehicles[0],nullptr,&snapshot),"dead rider rejects the view");cameraHumans[0][kDead]=0;
    Put<LONG>(cameraControls[0][0],8,0);Check(!ReadView(cameraVehicles[0],nullptr,&snapshot),"expired vehicle control rejects the view");Put<LONG>(cameraControls[0][0],8,1);
    testNow+=kViewFresh+1;Check(!ReadView(cameraVehicles[0],nullptr,&snapshot),"stale published view cannot steer a camera");
    PublishView(c0,cameraVehicles[0]);PublishView(c1,cameraVehicles[1]);--testNow;
    Check(!ReadView(cameraVehicles[0],nullptr,&snapshot),"future view timestamp is rejected");++testNow;
    DropView(cameraVehicles[0]);Check(!ReadView(cameraVehicles[0],nullptr,&snapshot) && ReadView(cameraVehicles[1],nullptr,&snapshot),"leaving one mech preserves the other local pilot view");
    std::memcpy(cameraFrame,fpEyes[1].m,64);Check(SazabiFirstPersonFrame(cameraVehicles[1],0,cameraFrame),"second mech keeps its own first-person camera after the first leaves");
    ResetSazabi();Check(!ReadView(cameraVehicles[1],nullptr,&snapshot) && !ViewCentred(c1),"mission reset retires every view and centred timestamp");
    fpVehicles[0]=fpVehicles[1]=nullptr;fpHumans[0]=fpHumans[1]=nullptr;fpRequests[0]=fpRequests[1]=false;
    config=Config{};

    // Real Pose writes and BoneAt/DockPoint reads, interleaved across two different rigs/poses.
    // Both bone arrays are already resolved, so no game model lookup is needed.
    alignas(16) unsigned char vehicle[kModelInst506+kInstBones506+sizeof(void*)]{};
    alignas(16) unsigned char records[2][sazabi::kBoneCount][kBoneLocal506+64]{};
    Mech a{},b{};
    for(int j=0;j<2;++j) {
        Mech& m=j==0 ? a : b;
        m.rigOk=true;
        for(int i=0;i<16;++i)m.root[i]=i%5==0 ? 1.0f : 0.0f;
        for(int i=0;i<sazabi::kBoneCount;++i) {
            m.rec[i]=records[j][i];
            m.rig.joint[i][0]=static_cast<float>(i%3)*(j==0 ? 1.0f : 4.0f);
            m.rig.joint[i][1]=static_cast<float>(i)*(j==0 ? 0.5f : 2.0f);
            m.rig.joint[i][2]=static_cast<float>(i%5);
        }
    }
    b.pose.aim=1.0f;b.pose.aimPitch=0.5f;b.pose.guard=1.0f;
    Pose(a,vehicle);
    float muzzle[3],dock[3],blade[3];
    BoneAt(a,sazabi::kMuzzle,nullptr,muzzle);
    DockPoint(a,0,dock);
    BoneAt(a,sazabi::kAxeBlade,nullptr,blade);
    Pose(b,vehicle);
    float got[3],other[3];
    BoneAt(a,sazabi::kMuzzle,nullptr,got);
    BoneAt(b,sazabi::kMuzzle,nullptr,other);
    Check(!Near(muzzle,other),"second mech has a distinguishable pose");
    Check(Near(muzzle,got),"aim and NPC muzzle remain this mech's after another mech is posed");
    DockPoint(a,0,got);
    Check(Near(dock,got),"funnel dock remains this mech's after another mech is posed");
    BoneAt(a,sazabi::kAxeBlade,nullptr,got);
    Check(Near(blade,got),"melee blade remains this mech's after another mech is posed");

    // Run the production target collection and funnel flight: A vanishes while a funnel still attacks B.
    visibleCount=4;
    for(int i=0;i<visibleCount;++i) {
        visibleObjects[i]=&objects[i];
        visiblePositions[i][0]=static_cast<float>(50+i*10);
        visiblePositions[i][1]=13.0f;
    }
    FlyFunnels(a,vehicle,false,1.0f/60.0f);
    Check(!a.arms.funnelSlot[1],"docked funnels hold no targets");
    a.arms.funnels[0].phase=FunnelPhase::launching;a.arms.funnels[0].wait=1;
    FlyFunnels(a,vehicle,false,1.0f/60.0f);
    Check(a.arms.funnelSlot[1].obj==&objects[1],"B initially occupies target slot 1");
    auto& onB=a.arms.funnels[0];
    onB.phase=FunnelPhase::station;onB.target=1;onB.wait=1.0f;
    std::memcpy(onB.at,visiblePositions[1],12);
    float bPosition[3];std::memcpy(bPosition,onB.at,12);
    auto& onA=a.arms.funnels[1];
    onA.phase=FunnelPhase::station;onA.target=0;onA.wait=1.0f;
    std::memcpy(onA.at,visiblePositions[0],12);
    for(int i=0;i<3;++i){visibleObjects[i]=visibleObjects[i+1];std::memcpy(visiblePositions[i],visiblePositions[i+1],12);}
    visibleCount=3;
    FlyFunnels(a,vehicle,false,1.0f/60.0f);
    Check(a.arms.funnelSlot[0].obj==&objects[1] && onB.target==0,"B's funnel follows B to its compacted slot");
    Check(onB.phase==FunnelPhase::station && Near(onB.at,bPosition),"B's funnel stays on station without teleporting to C");
    Check(onA.phase==FunnelPhase::transit,"the lost A target is reacquired through a flight path");
    const int calls=emcCalls;
    testClearance=-4;testMapHit=1;onB.wait=0;
    FlyFunnels(a,vehicle,false,1.0f/60.0f);
    Check(onB.at[1]>=bPosition[1]+7 && emcCalls==calls,"funnel clears terrain and does not fire through cover");
    testClearance=kNoGround;testMapHit=-1;
    Check(onB.phase==FunnelPhase::transit && onB.target!=0 && onB.shots==0,
          "blocked shot retains ammo and begins a new attack pass");
    onB.phase=FunnelPhase::station;onB.wait=1;onB.target=0;
    Put<void*>(objects[1],kSelfCtrl,targetControls[6]);
    FlyFunnels(a,vehicle,false,1.0f/60.0f);
    Check(onB.phase==FunnelPhase::transit && At<LONG>(targetControls[1],0xC)==1,
          "replacement at B's address cannot inherit its station");
    a.arms.missileAsk.Step(true,0.01f);a.arms.rifleAsk.Step(true,0.01f);a.arms.guard=1;a.arms.meleeHeld=true;
    DropArms(a);
    Check(!a.arms.missileAsk.On() && !a.arms.rifleAsk.On() && !a.arms.meleeHeld && !a.arms.guard &&
          !a.arms.funnelSlot[0] && At<LONG>(targetControls[6],0xC)==1,"unboarding releases targets and buffered actions");
    std::printf("Sazabi runtime: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
