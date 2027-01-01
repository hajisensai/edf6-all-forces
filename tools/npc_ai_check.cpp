// The NPC AI's decisions (src/npc_logic.h) checked offline: the player's fire lane and the way out of it, the friendly
// fire test of a shot (its line and its blast), the weapon choice by range and target kind (and its hysteresis), the
// engage range from the true reach, the crowd response (back off, side-step, roll), the combat spot beside the player,
// the next leader and the squad join, the dismiss cooldown, the mark's reach, a vehicle's way back to its post.
//   cmake --build build --target npc_ai_check && build\npc_ai_check.exe      (exit code 1 on a failure)
#include "../src/npc_logic.h"
#include <algorithm>
#include <cstdio>
#include <random>

namespace {
int failures=0,cases=0;
void Check(bool ok,const char* what,double a=0.0,double b=0.0) {
    ++cases;
    if(ok)return;
    ++failures;
    std::printf("FAIL %s (%g, %g)\n",what,a,b);
}
bool Near(float a,float b,float tol) { return std::fabs(a-b)<=tol; }

// The intent block: the move's local stick turns back into the world way it was made from (0x56D350's transform), the
// look as 0x4E100 makes it (up is a negative pitch), the roll's stick past the stock 0.35, the script classes.
void Intent() {
    using namespace npc;
    for(float yaw=-3.1f;yaw<3.2f;yaw+=0.37f)
        for(float a=0.0f;a<6.28f;a+=0.41f) {
            const float dir[3]={std::sin(a),0.0f,std::cos(a)};
            float x,z,back[3];
            LocalMove(yaw,dir,0.8f,&x,&z);
            WorldMove(yaw,x,z,back);
            Check(Near(back[0],dir[0]*0.8f,1e-4f) && Near(back[2],dir[2]*0.8f,1e-4f),"local move round trip",yaw,a);
            // The stock's own forward (sin yaw, 0, cos yaw) is local +z.
            const float fwd[3]={std::sin(yaw),0.0f,std::cos(yaw)};
            LocalMove(yaw,fwd,1.0f,&x,&z);
            Check(Near(x,0.0f,1e-4f) && Near(z,1.0f,1e-4f),"forward is +z",yaw);
        }
    float d[2];
    const float up[3]={0.0f,10.0f,10.0f};
    Check(AimDelta(0.0f,0.0f,up,1.0f,10.0f,d) && Near(d[0],-0.785398f,1e-4f) && Near(d[1],0.0f,1e-5f),"up 45 deg: pitch -pi/4",d[0],d[1]);
    const float right[3]={10.0f,0.0f,0.0f};
    Check(AimDelta(0.0f,0.0f,right,0.5f,10.0f,d) && Near(d[1],0.785398f,1e-4f),"yaw +pi/2 at gain 0.5",d[1]);
    const float behind[3]={-0.01f,0.0f,-10.0f};
    Check(AimDelta(0.0f,3.1f,behind,1.0f,10.0f,d) && std::fabs(d[1])<0.1f,"the short way round (wrap)",d[1]);
    Check(AimDelta(0.0f,0.0f,right,1.0f,0.2f,d) && Near(d[1],0.2f,1e-6f),"clamped to most a frame",d[1]);
    Check(AimError(0.0f,0.0f,right)>1.5f && AimError(0.0f,1.5707963f,right)<1e-4f,"aim error");
    // Converging: applying the delta every frame brings the look onto the direction.
    float p=0.3f,y=-2.0f;
    const float tgt[3]={3.0f,-2.0f,-7.0f};
    for(int f=0;f<200;++f){AimDelta(p,y,tgt,0.25f,0.3f,d);p+=d[0];y=Wrap(y+d[1]);}
    Check(AimError(p,y,tgt)<0.01f,"the look converges",AimError(p,y,tgt));
    for(float x=-1.0f;x<=1.0f;x+=0.25f)
        for(float z=-1.0f;z<=1.0f;z+=0.5f) {
            float ox,oz;RollStick(x,z,0.6f,&ox,&oz);
            Check(std::fabs(ox)>0.35f && Near(ox*ox+oz*oz,z==0.0f ? ox*ox : 1.0f,1e-3f),"roll stick past 0.35, unit",x,z);
            if(x<-0.01f)Check(ox<0.0f,"roll keeps its side",x);
        }
    ScriptFacts f{};
    Check(Classify(f)==Control::free,"nothing: free");
    f.npcLeader=true;Check(Classify(f)==Control::squad,"an NPC leader: squad");
    f.rootPlayer=true;Check(Classify(f)==Control::recruited,"root the player: recruited");
    f.directionFrames=5;Check(Classify(f)==Control::hold && Scripted(Classify(f)),"a direction order: hold (scripted)");
    f.directionFrames=0;f.rootRouted=true;f.rootPlayer=false;
    Check(Classify(f)==Control::script,"its leader on a route: script");
    f.escort=true;Check(Classify(f)==Control::escort && Scripted(Classify(f)),"a navigation route: escort");
    f=ScriptFacts{};f.route=true;f.rootPlayer=true;
    Check(Classify(f)==Control::script,"a route wins over recruited");
    f=ScriptFacts{};f.fixed=true;Check(Classify(f)==Control::hold,"fixed: hold");
    // The end of the script's control: once, after the settle time; never for a unit the script never had; a gap
    // between two of the script's orders shorter than the settle time is no end.
    ScriptWatch w{};
    Check(!Step(w,false,1000,3000) && !Step(w,false,9000,3000),"never scripted: never released");
    Check(!Step(w,true,10000,3000),"scripted: not released");
    Check(!Step(w,false,11000,3000) && !Step(w,false,13999,3000),"settling");
    Check(!Step(w,true,13999,3000),"scripted again within the settle: watched afresh");
    Check(!Step(w,false,15000,3000) && !Step(w,false,17000,3000),"settling again");
    Check(Step(w,false,18000,3000),"released after the settle");
    Check(!Step(w,false,30000,3000),"released once");
    ScriptWatch z{};Step(z,true,1,0);
    Check(Step(z,false,2,0) && !Step(z,false,3,0),"settle 0: the first frame off, once");
}

void Lanes() {
    using namespace npc;
    const Lane lane{{0.0f,1.5f,0.0f},{0.0f,1.5f,100.0f},2.0f};
    const float on[3]={0.5f,1.0f,40.0f},beside[3]={5.0f,1.0f,40.0f},behind[3]={0.0f,1.0f,-5.0f},past[3]={0.0f,1.0f,120.0f};
    Check(InLane(lane,on),"in the lane");
    Check(!InLane(lane,beside),"beside the lane");
    Check(!InLane(lane,behind),"behind the player is not the lane");
    Check(!InLane(lane,past),"past the lane's end");
    float out[3];
    Check(LaneEscape(lane,on,out) && out[0]>0.99f && Near(out[2],0.0f,1e-4f),"escape to the side it stands on",out[0],out[2]);
    const float left[3]={-0.5f,1.0f,40.0f};
    Check(LaneEscape(lane,left,out) && out[0]<-0.99f,"escape left from the left",out[0]);
    Check(!LaneEscape(lane,beside,out),"no escape outside the lane");
    // Whatever side and depth, a step of the lane's width along the way out leaves the lane.
    for(float z=5.0f;z<100.0f;z+=7.0f)
        for(float x=-1.9f;x<=1.9f;x+=0.3f) {
            const float p[3]={x,1.0f,z};
            if(!LaneEscape(lane,p,out)){Check(false,"inside but no escape",x,z);continue;}
            const float q[3]={p[0]+out[0]*4.0f,p[1],p[2]+out[2]*4.0f};
            Check(!InLane(lane,q),"the escape leaves the lane",x,z);
        }
}

void Shots() {
    using namespace npc;
    const float from[3]={0.0f,1.0f,0.0f},to[3]={0.0f,1.0f,50.0f};
    const Friend inLine[]={{{0.3f,1.0f,20.0f},0.6f}};
    const Friend wide[]={{{3.0f,1.0f,20.0f},0.6f}};
    const Friend nearTarget[]={{{2.0f,1.0f,52.0f},0.6f}};
    const Friend behindShooter[]={{{0.0f,1.0f,-3.0f},0.6f}};
    Check(!ShotClear(from,to,0.5f,0.0f,inLine,1),"a friend on the line blocks");
    Check(ShotClear(from,to,0.5f,0.0f,wide,1),"a friend 3 m off is clear");
    Check(ShotClear(from,to,0.5f,0.0f,nearTarget,1),"no blast: a friend by the target is not hit");
    Check(!ShotClear(from,to,0.5f,6.0f,nearTarget,1),"blast: a friend by the target blocks");
    Check(ShotClear(from,to,0.5f,0.0f,behindShooter,1),"a friend behind the shooter is clear");
    Check(ShotClear(from,to,0.5f,6.0f,nullptr,0),"no friends: clear");
}

void Arms() {
    using namespace npc;
    // 0 an assault rifle (300 m), 1 a rocket launcher (blast 8 m, 400 m), 2 a homing launcher (anti-air), 3 a shotgun (60 m)
    Arm a[4]={{300.0f,0.0f,100.0f,false,true,false},{400.0f,8.0f,150.0f,false,true,false},
              {500.0f,4.0f,80.0f,true,true,true},{60.0f,0.0f,400.0f,false,true,false}};
    Check(PickArm(a,4,-1,30.0f,TargetKind::light,false)==3,"close: the shotgun",PickArm(a,4,-1,30.0f,TargetKind::light,false));
    Arm marker{};
    marker.reach=200.f;marker.ready=true;
    Check(RaiderArm(marker,100.f,true,false)==1,"Air Raider selects its gunship marker in combat");
    Check(RaiderArm(marker,100.f,false,false)==0 && RaiderArm(marker,100.f,true,true)==0,
          "Air Raider keeps its Limpet in a no-support mission or beside friends");
    Check(RaiderArm(marker,5.f,true,false)==0 && RaiderArm(marker,201.f,true,false)==0,
          "Air Raider uses the marker only at a safe distance within reach");
    marker.ready=false;
    Check(RaiderArm(marker,100.f,true,false)==0,"Air Raider switches back while the gunship marker reloads");
    Check(PickArm(a,4,-1,250.0f,TargetKind::large,false)==1,"far, large: the rocket",PickArm(a,4,-1,250.0f,TargetKind::large,false));
    Check(PickArm(a,4,-1,250.0f,TargetKind::large,true)==0,"far, large, a friend by it: no blast",PickArm(a,4,-1,250.0f,TargetKind::large,true));
    Check(PickArm(a,4,-1,200.0f,TargetKind::air,false)==2,"a flyer: the homing launcher",PickArm(a,4,-1,200.0f,TargetKind::air,false));
    Check(PickArm(a,4,-1,450.0f,TargetKind::light,false)==2,"past the rifle and rocket: only the 500 m one");
    Check(PickArm(a,4,-1,600.0f,TargetKind::light,false)==-1,"out of every reach: none");
    Check(PickArm(a,4,-1,10.0f,TargetKind::large,false)==3,"inside the blast's minimum: never the rocket");
    a[3].ready=false;
    Check(PickArm(a,4,-1,30.0f,TargetKind::light,false)==1,"the shotgun reloading: the rocket (30 m is past its blast)");
    Check(PickArm(a,4,-1,12.0f,TargetKind::light,false)==0,"the shotgun reloading, 12 m: the rifle (inside the blast)");
    a[3].ready=true;
    // Hysteresis: the current arm is kept while it is within a quarter of the best.
    Arm b[2]={{300.0f,0.0f,100.0f,false,true,false},{300.0f,0.0f,110.0f,false,true,false}};
    Check(PickArm(b,2,0,100.0f,TargetKind::light,false)==0,"a 10% better arm does not take over");
    b[1].dps=200.0f;
    Check(PickArm(b,2,0,100.0f,TargetKind::light,false)==1,"a twice better arm takes over");
    // Every pick is usable: in reach, out of its blast, ready.
    for(float d=1.0f;d<700.0f;d+=13.0f)
        for(int k=0;k<3;++k) {
            const int i=PickArm(a,4,-1,d,static_cast<TargetKind>(k),false);
            if(i<0)continue;
            Check(a[i].ready && d<=a[i].reach && d>=MinRange(a[i]),"pick usable",d,i);
        }
    // The engage range comes from the true reach.
    Check(Near(EngageRange(a,4,0.8f),400.0f,0.01f),"engage range 80% of the longest reach",EngageRange(a,4,0.8f));
    const Arm rocketOnly[1]={{30.0f,8.0f,100.0f,false,true,false}};
    Check(EngageRange(rocketOnly,1,0.5f)>=MinRange(rocketOnly[0]),"never inside its own blast",EngageRange(rocketOnly,1,0.5f));
    Check(EngageRange(nullptr,0,0.8f)==0.0f,"no arms: 0");
}

void Crowds() {
    using namespace npc;
    const float me[3]={0.0f,0.0f,0.0f};
    const Threat none[1]={{{100.0f,0.0f,0.0f},1.0f}};
    Check(CrowdResponse(me,none,1,20.0f,1.5f,4.0f,true).move==Move::hold,"far: hold");
    const Threat one[1]={{{0.0f,0.0f,15.0f},1.0f}};
    const Evade s=CrowdResponse(me,one,1,20.0f,1.5f,4.0f,true);
    Check(s.move==Move::sidestep && Near(std::fabs(s.dir[0]),1.0f,1e-3f),"one coming: side-step across",s.dir[0],s.dir[2]);
    const Threat close[1]={{{0.0f,0.0f,3.0f},1.0f}};
    const Evade r=CrowdResponse(me,close,1,20.0f,1.5f,4.0f,true);
    Check(r.move==Move::roll && r.dir[2]<-0.99f,"one at grabbing range, roll ready: roll away",r.dir[2]);
    Check(CrowdResponse(me,close,1,20.0f,1.5f,4.0f,false).move==Move::back,"...roll not ready: back off");
    const Threat pack[3]={{{5.0f,0.0f,5.0f},1.0f},{{-5.0f,0.0f,5.0f},1.0f},{{0.0f,0.0f,7.0f},1.0f}};
    const Evade p=CrowdResponse(me,pack,3,20.0f,1.5f,2.0f,true);
    Check(p.move==Move::back && p.dir[2]<-0.9f,"a pack in front: back off away from it",p.dir[2],p.pressure);
    // Surrounded evenly: still a way out (straight away from the nearest), never NaN.
    const Threat ring[4]={{{6.0f,0.0f,0.0f},1.0f},{{-6.0f,0.0f,0.0f},1.0f},{{0.0f,0.0f,6.0f},1.0f},{{0.0f,0.0f,-6.0f},1.0f}};
    const Evade q=CrowdResponse(me,ring,4,20.0f,1.5f,2.0f,true);
    Check(q.move==Move::back && Near(Len(q.dir),1.0f,1e-3f),"surrounded: back off along a unit way",Len(q.dir));
    // The way out always points away from the weighted centre (or at worst across it).
    for(float a=0.0f;a<6.28f;a+=0.4f) {
        const Threat t[2]={{{std::sin(a)*8.0f,0.0f,std::cos(a)*8.0f},1.0f},{{std::sin(a+0.5f)*9.0f,0.0f,std::cos(a+0.5f)*9.0f},1.0f}};
        const Evade e=CrowdResponse(me,t,2,20.0f,1.0f,2.0f,true);
        const float c[3]={std::sin(a)+std::sin(a+0.5f),0.0f,std::cos(a)+std::cos(a+0.5f)};
        Check(e.move==Move::back && Dot(e.dir,c)<0.0f,"back off away from them",a);
    }
}

void Spots() {
    using namespace npc;
    const float target[3]={0.0f,0.0f,100.0f},player[3]={0.0f,0.0f,0.0f};
    for(float x=-60.0f;x<=60.0f;x+=10.0f) {
        const float me[3]={x,0.0f,20.0f};
        float spot[3];
        CombatSpot(me,target,player,80.0f,0.8f,spot);
        Check(Near(Horiz(spot,target),80.0f,0.01f),"on the ring",x);
        // Never between the player and the target: off their lane by the flank angle.
        const Lane lane{{player[0],1.5f,player[2]},{target[0],1.5f,target[2]},8.0f};
        Check(!InLane(lane,spot),"not in the player's lane",x,spot[0]);
        if(x>5.0f)Check(spot[0]>0.0f,"on my side (right)",x,spot[0]);
        if(x<-5.0f)Check(spot[0]<0.0f,"on my side (left)",x,spot[0]);
    }
    float spot[3];const float me[3]={0.0f,0.0f,40.0f};
    CombatSpot(me,target,nullptr,50.0f,0.8f,spot);
    Check(Near(spot[2],50.0f,0.01f) && Near(spot[0],0.0f,0.01f),"no player: straight back towards me",spot[0],spot[2]);
}

void Squads() {
    using namespace npc;
    Member m[4]={{1,false,false,100.0f,3,{}},{2,true,false,80.0f,1,{}},{3,true,false,90.0f,1,{}},{4,true,true,500.0f,9,{}}};
    Check(PickLeader(m,4)==2,"leader dead: the healthier of equal rank, never the player",PickLeader(m,4));
    m[1].rank=2;
    Check(PickLeader(m,4)==1,"rank first",PickLeader(m,4));
    m[1].alive=m[2].alive=false;
    Check(PickLeader(m,4)==-1,"only the player left: none");
    Member eq[2]={{9,true,false,50.0f,1,{}},{5,true,false,50.0f,1,{}}};
    Check(PickLeader(eq,2)==1,"a tie: the lower id (stable)");
    const float at[3]={0.0f,0.0f,0.0f};
    const float others[3][3]={{300.0f,0.0f,0.0f},{80.0f,0.0f,0.0f},{60.0f,0.0f,0.0f}};
    const int sizes[3]={2,3,8};   // the nearest (60 m) is full
    Check(JoinSquad(1,2,at,others,sizes,3,8,200.0f)==1,"alone: join the nearest with room",JoinSquad(1,2,at,others,sizes,3,8,200.0f));
    Check(JoinSquad(3,2,at,others,sizes,3,8,200.0f)==-1,"enough left: keep going");
    Check(JoinSquad(1,2,at,others,sizes,1,8,200.0f)==-1,"none in range: alone");
    Check(JoinSquad(0,2,at,others,sizes,3,8,200.0f)==-1,"none left: nothing to join");
    Cooldowns<4> c;
    c.Start(7,1000,30000);
    Check(!c.Ready(7,1000) && !c.Ready(7,30999) && c.Ready(7,31000),"cooldown 30 s");
    Check(c.Ready(8,1000),"another squad unaffected");
    Check(c.Left(7,11000)==20000,"time left",static_cast<double>(c.Left(7,11000)));
    for(std::uint32_t s=10;s<20;++s)c.Start(s,2000,1000);   // more than the table holds: the soonest done give way
    Check(!c.Ready(19,2000),"a new cooldown always holds");
}

void Marks() {
    using namespace npc;
    const float me[3]={0.0f,0.0f,0.0f},mark[3]={0.0f,0.0f,250.0f};
    Check(MarkInReach(me,mark,200.0f,60.0f),"reach + move covers it");
    Check(!MarkInReach(me,mark,150.0f,60.0f),"too far: not taken");
}

void Posts() {
    using namespace npc;
    // A level tank: forward f = (sin h, 0, cos h), right r = (cos h, 0, -sin h) (row 0 to the right of row 2 seen from
    // above with y up, as the stock rows make the bearing atan2(d.r, d.f) positive for a post to the right).
    const float post[3]={0.0f,0.0f,0.0f};
    const float north[3]={0.0f,0.0f,1.0f},east[3]={1.0f,0.0f,0.0f};
    const float inside[3]={0.0f,0.0f,-1.0f};
    Check(!ReturnToPost(inside,east,north,post,3.0f,25.0f,2.0f,0.31f).active,"within the hold: nothing");
    const float back10[3]={0.0f,0.0f,-10.0f};
    Steer s=ReturnToPost(back10,east,north,post,3.0f,25.0f,2.0f,0.31f);
    Check(s.active && !s.reverse && s.throttle>0.0f && Near(s.bearing,0.0f,1e-4f) && ThrottleStick(s)<0.0f,
          "post ahead: forward (the stick negative, as a pad's forward)",s.throttle,s.bearing);
    const float fwd10[3]={0.0f,0.0f,10.0f};
    s=ReturnToPost(fwd10,east,north,post,3.0f,25.0f,2.0f,0.31f);
    Check(s.active && s.reverse && s.throttle<0.0f && Near(s.bearing,0.0f,1e-4f) && ThrottleStick(s)>0.0f,"post close behind: reverse",
          s.throttle,s.bearing);
    const float fwd80[3]={0.0f,0.0f,80.0f};
    s=ReturnToPost(fwd80,east,north,post,3.0f,25.0f,2.0f,0.31f);
    Check(s.active && !s.reverse && s.throttle==0.0f && std::fabs(SteerStick(s))>0.99f,"far behind: turn on the spot",s.throttle,s.bearing);
    const float leftOf[3]={10.0f,0.0f,0.0f};   // the post 10 m to its left (-x of the east row)
    s=ReturnToPost(leftOf,east,north,post,3.0f,25.0f,2.0f,0.31f);
    Check(s.bearing<0.0f && SteerStick(s)>0.0f,"post on the left: negative bearing, positive stick (the stock sign)",s.bearing);
    // Steering converges: a tank model turned by the stock's own sign (a negative stick turns it towards a positive
    // bearing, i.e. right) ends at the post from every start.
    for(float a=0.0f;a<6.28f;a+=0.5f)
        for(float d=6.0f;d<=60.0f;d+=18.0f)
            for(float h=0.0f;h<6.28f;h+=1.1f) {
                float p[3]={std::sin(a)*d,0.0f,std::cos(a)*d},heading=h;
                bool done=false;
                for(int f=0;f<60*60 && !done;++f) {
                    const float fw[3]={std::sin(heading),0.0f,std::cos(heading)},rt[3]={std::cos(heading),0.0f,-std::sin(heading)};
                    const Steer t=ReturnToPost(p,rt,fw,post,3.0f,25.0f,2.0f,0.31f);
                    if(!t.active){done=true;break;}
                    // A positive bearing is to the right; turning right grows the heading atan2(f.x, f.z). Tracks turn
                    // the hull the same way whichever way it drives, and the stock steers its reverse by the same formula
                    // (the bearing + pi: the tail's), so the stick's sign holds in reverse too.
                    heading+=-SteerStick(t)*1.2f/60.0f;
                    const float speed=-ThrottleStick(t)*8.0f/60.0f;
                    for(int k=0;k<3;k+=2)p[k]+=fw[k]*speed;
                }
                Check(done,"back at the post within a minute",a,d);
            }
}
}  // namespace

// The target (2026-10-10, "一堆npc竟然没有攻击蜜蜂"): the nearest in reach before any out of it, however near; the current one
// kept over one a little nearer; with none in reach, the nearest of the rest (it closes on it); out of its scope, none.
void Targets() {
    using namespace npc;
    const float eye[3]={0.0f,1.6f,0.0f},anchor[3]={0.0f,0.0f,0.0f};
    // The log's soldier (reach 150): a flyer 900 m up straight over it, a ground one 140 m off.
    const float aims[3][3]={{0.0f,900.0f,30.0f},{140.0f,2.0f,0.0f},{400.0f,2.0f,0.0f}};
    int current=-1;
    auto aimOf=[&](int i){return aims[i];};
    auto isCurrent=[&](int i){return i==current;};
    auto any=[](int){return true;};
    Check(PickTarget(3,aimOf,isCurrent,any,eye,anchor,500.0f,150.0f)==1,"the one in reach before the flyer out of it");
    current=0;
    Check(PickTarget(3,aimOf,isCurrent,any,eye,anchor,500.0f,150.0f)==1,"the flyer held out of reach let go for the one in it");
    Check(PickTarget(1,aimOf,isCurrent,any,eye,anchor,500.0f,150.0f)==0,"only the flyer: it, out of reach");
    Check(PickTarget(3,aimOf,isCurrent,any,eye,anchor,500.0f,0.0f)==1,"reach unknown: the nearest");
    // Both out of reach: the nearer (the ground one at 400 m before the flyer at 900 m).
    current=-1;
    const float far[2][3]={{0.0f,900.0f,30.0f},{400.0f,2.0f,0.0f}};
    auto farOf=[&](int i){return far[i];};
    Check(PickTarget(2,farOf,isCurrent,any,eye,anchor,500.0f,150.0f)==1,"none in reach: the nearest");
    // Hysteresis among those in reach.
    const float pair[2][3]={{100.0f,0.0f,0.0f},{0.0f,0.0f,90.0f}};
    auto pairOf=[&](int i){return pair[i];};
    current=0;
    Check(PickTarget(2,pairOf,isCurrent,any,eye,anchor,500.0f,150.0f)==0,"the current one kept over one 10 m nearer");
    current=-1;
    Check(PickTarget(2,pairOf,isCurrent,any,eye,anchor,500.0f,150.0f)==1,"no current: the nearer");
    Check(PickTarget(2,pairOf,isCurrent,any,eye,anchor,50.0f,150.0f)==-1,"out of its scope: none");
    // Fire wasted on one (wasted_fire.h: the shut teleportation ship, hits that hurt nothing): passed over, even held.
    current=1;
    auto notOne=[](int i){return i!=1;};
    Check(PickTarget(3,aimOf,isCurrent,notOne,eye,anchor,500.0f,150.0f)==2,"the one its fire is wasted on passed over, held or not");
    auto none=[](int){return false;};
    Check(PickTarget(3,aimOf,isCurrent,none,eye,anchor,500.0f,150.0f)==-1,"fire wasted on all: no target");
    Check(TargetScore(151.0f,150.0f,true)>TargetScore(149.0f,150.0f,false) &&
          TargetScore(140.0f,150.0f,false)<TargetScore(160.0f,150.0f,true),"reach outranks the keep");
}

// PickTarget asks usable last (2026-11-07, a stress mission's game thread half in WastedFire): the same pick as the
// loop that asked it first, over random crowds with ties, a held one, ones out of scope or reach and usable failing
// on the best; and usable asked only of the few in scope.
int PickTargetUsableFirst(int n,const float (*aims)[3],int current,const bool* usable,const float* eye,
                          const float* anchor,float scope,float reach) {
    using namespace npc;
    int best=-1;float bestScore=0.0f;
    for(int i=0;i<n;++i) {
        if(!usable[i])continue;
        const float* aim=aims[i];
        if(Horiz(anchor,aim)>scope)continue;
        const float score=TargetScore(Dist(eye,aim),reach,i==current);
        if(best<0 || score<bestScore){best=i;bestScore=score;}
    }
    return best;
}
void TargetsUsableLast() {
    using namespace npc;
    std::mt19937 rng(20261107u);
    const float eye[3]={0.0f,1.5f,0.0f},anchor[3]={0.0f,0.0f,0.0f};
    constexpr int kMax=48;
    float aims[kMax][3];bool ok[kMax];
    int mismatches=0,unusableBest=0,picks=0;
    for(int round=0;round<200000;++round) {
        const int n=static_cast<int>(rng()%(kMax+1));
        // A coarse grid on some rounds: many equal distances and scores (ties keep the first index).
        const bool grid=rng()%2==0;
        for(int i=0;i<n;++i)
            for(int k=0;k<3;++k)
                aims[i][k]=grid ? static_cast<float>(static_cast<int>(rng()%9)-4)*20.0f
                                : std::uniform_real_distribution<float>(-400.0f,400.0f)(rng);
        const float scope=std::uniform_real_distribution<float>(0.0f,450.0f)(rng);
        const float reachs[]={0.0f,20.0f,60.0f,150.0f,1000.0f};
        const float reach=reachs[rng()%5];
        const int current=n && rng()%3 ? static_cast<int>(rng()%n) : -1;
        const unsigned share=rng()%4;   // usable none, a quarter, most, all
        for(int i=0;i<n;++i)ok[i]=share==3 || (share>0 && rng()%4<share);
        // Usable failing on the one that would be the best, again and again down the order.
        if(rng()%2) {
            for(int drop=static_cast<int>(rng()%4);drop>0;--drop) {
                std::fill(ok,ok+n,true);
                const int b=PickTargetUsableFirst(n,aims,current,ok,eye,anchor,scope,reach);
                if(b<0)break;
                ok[b]=false;++unusableBest;
            }
        }
        const int want=PickTargetUsableFirst(n,aims,current,ok,eye,anchor,scope,reach);
        const int got=PickTarget(n,[&](int i){return aims[i];},[&](int i){return i==current;},[&](int i){return ok[i];},
                                 eye,anchor,scope,reach);
        picks+=want>=0;
        if(got!=want && ++mismatches<=5)Check(false,"usable asked last: the same pick as asked first",want,got);
    }
    Check(mismatches==0,"usable asked last: no pick differs over 200000 crowds",mismatches);
    Check(unusableBest>10000 && picks>50000,"the crowds cover an unusable best and real picks",unusableBest,picks);
    // 1000 enemies, 10 in scope, all usable: usable asked of those 10 at most, not the 1000.
    static float many[1000][3];
    for(int i=0;i<1000;++i){many[i][0]=i<10 ? 10.0f+static_cast<float>(i) : 600.0f+static_cast<float>(i);many[i][1]=0.0f;many[i][2]=0.0f;}
    int asked=0;
    const int got=PickTarget(1000,[&](int i){return many[i];},[](int){return false;},[&](int){++asked;return true;},
                             eye,anchor,100.0f,150.0f);
    Check(got==0 && asked>=1 && asked<=10,"usable asked only of the ones in scope",got,asked);
    // In scope, nearest last: each one is the new best, so usable is asked of every one; nearest first: once.
    asked=0;
    PickTarget(10,[&](int i){return many[9-i];},[](int){return false;},[&](int){++asked;return true;},eye,anchor,100.0f,150.0f);
    Check(asked==10,"nearest last: asked of each new best",asked);
    asked=0;
    PickTarget(10,[&](int i){return many[i];},[](int){return false;},[&](int){++asked;return true;},eye,anchor,100.0f,150.0f);
    Check(asked==1,"nearest first: asked once",asked);
}

// The boarding walk's stop (BoardStop): standing anywhere within it on the floor under the riding point (and up to the
// walk's 0.05 m of height slack) is inside the trigger sphere, for every drop the floor ray can give; the old fixed
// 0.5 m stop is not (the negative control: the case the user hit).
void Boards() {
    using namespace npc;
    const float reaches[]={0.6f,1.2f,2.3f,4.0f};
    for(float reach:reaches) {
        for(int k=-10;k<=10;++k) {
            const float drop=reach*0.1f*static_cast<float>(k);
            const float stop=BoardStop(drop,reach);
            const float up=std::fabs(drop)+kBoardFeet;
            if(stop<=0.0f){Check(reach*reach-up*up<(kBoardStopLeast/kBoardShare)*(kBoardStopLeast/kBoardShare)*1.01f,
                                 "no stand only at the sphere's rim or out of it",reach,drop);continue;}
            const float worst=std::sqrt(stop*stop+up*up);
            Check(worst<reach,"arrived anywhere in the stop: inside the trigger",reach,drop);
            Check(stop<=kBoardStopMost,"never wider than the old stop",stop);
        }
    }
    const float reach=1.0f,drop=0.9f;   // a riding point high over its floor (inside the old floor test: drop < reach)
    Check(std::sqrt(0.5f*0.5f+drop*drop)>=reach,"negative control: the old 0.5 m stop can arrive outside the trigger");
    const float stop=BoardStop(drop,reach);
    Check(stop>=kBoardStopLeast && std::sqrt(stop*stop+(drop+kBoardFeet)*(drop+kBoardFeet))<reach,
          "that floor: a narrower stop, every arrival inside",stop);
    Check(BoardStop(1.2f,reach)==0.0f,"a floor out of the sphere: no stand");
    Check(BoardStop(0.0f,reach)==kBoardStopMost,"a floor-level door keeps the 0.5 m stop");
    Check(BoardStop(std::nanf(""),reach)==0.0f && BoardStop(0.0f,std::nanf(""))==0.0f,"not finite: no stand");
    {
        const float door[]={2,1,3};
        float foot[3]{};
        int probes=0;
        auto gap=[&](const float* a,const float*,float* hit) {
            ++probes;
            if(a[0]<=2.f)return -1.f;
            hit[0]=a[0];hit[1]=.25f;hit[2]=a[2];return 1.05f;
        };
        const float room=BoardingFloor(door,1.f,foot,gap);
        Check(probes==2 && room>=kBoardStopLeast && foot[0]>2.f,"an offset floor rescues a gap at the seat");
        const float side=foot[0]-door[0]+room;
        Check(side*side+.8f*.8f<1.f,"the entire hull exemption stays inside the sphere");
        Check(BoardingFloor(door,.8f,foot,gap)==0.f,"a different floor at the edge cannot board");
        probes=0;
        Check(BoardingFloor(door,1.f,foot,[&](const float*,const float*,float*){++probes;return -1.f;})==0.f &&
              probes==5,"a missing floor has bounded work and no synthetic fallback");
    }
    // Measured 2026-10-12 (report #12): 95 m to the Proteus's driver seat at ~2.3 m/s, about 41 s.
    BoardWalk w{1e30f,0};
    bool kept=true;
    for(std::uint64_t ms=0;ms<=41000;ms+=100)kept=kept && BoardWalking(w,95.0f-2.3f*static_cast<float>(ms)*0.001f,ms,20000,1.0f);
    Check(kept,"a soldier walking 95 m keeps its board order past 20 s",w.best);
    BoardWalk stuck{1e30f,0};
    bool held=true;
    for(std::uint64_t ms=0;ms<=19000;ms+=100)held=held && BoardWalking(stuck,40.0f,ms,20000,1.0f);
    Check(held && !BoardWalking(stuck,40.0f,20100,20000,1.0f),"one that does not get nearer drops it after the window");
    BoardWalk back{1e30f,0};
    BoardWalking(back,30.0f,0,20000,1.0f);
    bool pulled=true;
    for(std::uint64_t ms=100;ms<=20000;ms+=100)pulled=BoardWalking(back,30.0f+static_cast<float>(ms)*0.001f,ms,20000,1.0f);
    Check(pulled && !BoardWalking(back,50.0f,20100,20000,1.0f),"one pulled away from its seat drops it after the window");
    BoardWalk jitter{1e30f,0};
    BoardWalking(jitter,20.0f,0,20000,1.0f);
    for(std::uint64_t ms=100;ms<=20000;ms+=100)BoardWalking(jitter,20.0f-0.5f*static_cast<float>(ms%200==0),ms,20000,1.0f);
    Check(!BoardWalking(jitter,19.5f,20100,20000,1.0f),"jitter under the step does not renew it");
}

// LOS-aware combat movement (PlanCombatMove): advancing round corners when occluded, peeking past pillars,
// respecting leash and blast minRange, and holding clear positions instead of retreating behind cover.
void CombatLos() {
    using namespace npc;
    const float pos[3]={0.0f,0.0f,0.0f},anchor[3]={0.0f,0.0f,0.0f};
    const float enemyCorner[3]={20.0f,2.0f,20.0f};
    auto noSight=[](const float*) noexcept { return false; };
    auto allSight=[](const float*) noexcept { return true; };
    auto allClear=[](const float*) noexcept { return true; };
    auto noClear=[](const float*) noexcept { return false; };

    // 1. Street/corridor corner: occluded now, peek and CombatSpot occluded -> advance toward enemy (not back to 80 m).
    CombatMove m=PlanCombatMove(pos,enemyCorner,anchor,nullptr,80.0f,120.0f,0.0f,40.0f,0.5f,3.0f,false,noSight,allClear);
    Check(m.advance && !m.holdHere && Near(m.goal[0],20.0f,1e-3f) && Near(m.goal[1],2.0f,1e-3f) && Near(m.goal[2],20.0f,1e-3f) &&
          Near(m.stop,kAdvanceStopMin,1e-3f),"corner occluded: advance toward enemy preserving y",m.goal[0],m.stop);

    // 2. Occluded enemy past leash: advance clamped to leash, preserving target y for 3D navmesh.
    const float farEnemy[3]={80.0f,6.0f,0.0f};
    m=PlanCombatMove(pos,farEnemy,anchor,nullptr,80.0f,120.0f,0.0f,40.0f,0.5f,3.0f,false,noSight,allClear);
    Check(m.advance && Near(m.goal[0],40.0f,1e-3f) && Near(m.goal[1],6.0f,1e-3f) && Near(m.goal[2],0.0f,1e-3f),
          "occluded past leash: clamped to leash",m.goal[0],m.goal[1]);

    // 3. Blast weapon minRange respected when advancing.
    m=PlanCombatMove(pos,enemyCorner,anchor,nullptr,80.0f,120.0f,12.0f,40.0f,0.5f,3.0f,false,noSight,allClear);
    Check(m.advance && Near(m.stop,12.0f,1e-3f),"blast weapon: advance stop respects minRange",m.stop);

    // 4. Pillar peek: right side-step is clear and sees target -> peek sideways instead of charging straight in.
    const float ahead[3]={0.0f,0.0f,30.0f};
    auto rightSees=[](const float* p) noexcept { return p[0]>2.0f; };
    m=PlanCombatMove(pos,ahead,anchor,nullptr,80.0f,120.0f,0.0f,40.0f,0.5f,3.0f,false,rightSees,allClear);
    Check(m.advance && Near(m.goal[0],kPeekStep,1e-3f) && Near(m.goal[2],0.0f,1e-3f) && Near(m.stop,kPeekStop,1e-3f),
          "pillar peek: step out to clear side",m.goal[0],m.stop);

    // 5. Narrow corridor: side-step blocked by wall (stepClear false) -> do not peek through wall, advance along route.
    m=PlanCombatMove(pos,ahead,anchor,nullptr,80.0f,120.0f,0.0f,40.0f,0.5f,3.0f,false,rightSees,noClear);
    Check(m.advance && Near(m.goal[0],0.0f,1e-3f) && Near(m.goal[2],30.0f,1e-3f) && Near(m.stop,kAdvanceStopMin,1e-3f),
          "narrow corridor: blocked side-step ignored, advances to enemy",m.goal[0],m.goal[2]);

    // 6. Just stepped round corner (hasLos true) within reach, but CombatSpot is behind the corner -> hold here (no ping-pong).
    m=PlanCombatMove(pos,enemyCorner,anchor,nullptr,80.0f,120.0f,0.0f,40.0f,0.5f,3.0f,true,noSight,allClear);
    Check(!m.advance && m.holdHere && Near(m.goal[0],0.0f,1e-3f) && Near(m.goal[2],0.0f,1e-3f),
          "clear LOS with occluded CombatSpot: hold here, no retreat behind corner",m.goal[0],m.goal[2]);

    // 7. Clear LOS with player: primary flank occluded, opposite flank clear -> pick opposite flank.
    const float playerAt[3]={0.0f,0.0f,-5.0f};
    const float soldierRight[3]={3.0f,0.0f,0.0f};
    auto leftFlankSees=[](const float* p) noexcept { return p[0]<-5.0f; };
    m=PlanCombatMove(soldierRight,ahead,anchor,playerAt,25.0f,120.0f,0.0f,60.0f,0.6f,3.0f,true,leftFlankSees,allClear);
    Check(!m.advance && !m.holdHere && m.goal[0]<-5.0f,"clear LOS: switches to opposite clear flank",m.goal[0]);

    // 8. Clear LOS but out of reach, CombatSpot occluded -> advance to close into reach.
    const float distant[3]={0.0f,0.0f,150.0f};
    m=PlanCombatMove(pos,distant,anchor,nullptr,80.0f,100.0f,0.0f,200.0f,0.5f,3.0f,true,noSight,allClear);
    Check(m.advance && Near(m.goal[2],150.0f,1e-3f),"clear LOS but out of reach: closes in",m.goal[2]);

    // 9. Clear LOS and clear CombatSpot -> normal CombatSpot behavior preserved.
    m=PlanCombatMove(pos,ahead,anchor,nullptr,20.0f,120.0f,0.0f,60.0f,0.5f,3.0f,true,allSight,allClear);
    Check(!m.advance && !m.holdHere && Near(m.goal[2],10.0f,1e-3f) && Near(m.stop,3.0f,1e-3f),
          "clear LOS and clear CombatSpot: normal combat spot",m.goal[2]);
}

int main() {
    Boards();
    Intent();
    Lanes();
    Shots();
    Arms();
    Crowds();
    Spots();
    CombatLos();
    Squads();
    Marks();
    Posts();
    Targets();
    TargetsUsableLast();
    Boards();
    std::printf("npc_ai_check: %d cases, %d failures\n",cases,failures);
    return failures ? 1 : 0;
}
