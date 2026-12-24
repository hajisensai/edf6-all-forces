// The origin shift probe's pure part (src/streamworld_shift_logic.h): the autopilot's request, the round trip's
// offsets, the samples' schedule and the height threshold.
//   cmake --build build --target streamworld_shift_check && build\streamworld_shift_check.exe
#include "streamworld_shift_logic.h"
#include "creep_probe_logic.h"
#include "aistep_probe_logic.h"
#include "streamworld_turn_logic.h"
#include <algorithm>
#include <cstdio>
#include <iterator>
#include <vector>

namespace {
int failures=0,checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}
}  // namespace

int main() {
    using namespace swshift;
    const char* why="";
    Request r;
    Check(ParseRequest("mode=ABC d=2000 n=6",r,&why),"the full request parses");
    Check(r.modeCount==3 && r.modes[0]==Mode::kPingpong && r.modes[1]==Mode::kRecentre && r.modes[2]==Mode::kRebuild,"modes in order");
    Check(r.d==2000.0f && r.n==6 && r.waitMs==10000,"d, n, the default wait");
    Check(ParseRequest("  n=5   mode=b wait=3 d=-750.5 ",r,&why),"any order, lower case, a negative d");
    Check(r.modeCount==1 && r.modes[0]==Mode::kRecentre && r.n==6 && r.waitMs==3000 && r.d==-750.5f,"n odd rounded up to even");
    Request keep;
    keep.d=123.0f;
    Check(!ParseRequest("d=2000",keep,&why) && keep.d==123.0f,"no mode: refused, the request untouched");
    Check(!ParseRequest("mode=AA",r,&why),"a mode twice");
    Check(!ParseRequest("mode=D",r,&why),"an unknown mode");
    Check(!ParseRequest("mode=A d=0.5",r,&why),"d under a metre");
    Check(!ParseRequest("mode=A d=1e9",r,&why),"d too far");
    Check(!ParseRequest("mode=A d=nan",r,&why),"d not a number");
    Check(!ParseRequest("mode=A n=0",r,&why) && !ParseRequest("mode=A n=201",r,&why),"n out of range");
    Check(!ParseRequest("mode=A n=3x",r,&why),"n not whole");
    Check(!ParseRequest("mode=A x=1",r,&why),"an unknown key");
    Check(!ParseRequest("mode=A d",r,&why),"a token without a value");
    Check(!ParseRequest("mode=A d=",r,&why),"an empty value");
    Check(!ParseRequest(nullptr,r,&why),"no text");

    float off[4];
    Offset(2000.0f,0,off);
    Check(off[0]==2000.0f && off[1]==0.0f && off[2]==2000.0f && off[3]==0.0f,"shift 0 is +d along x and z, w 0");
    Offset(2000.0f,1,off);
    Check(off[0]==-2000.0f && off[2]==-2000.0f,"shift 1 comes back");
    float net=0.0f;
    for(int k=0;k<6;++k){Offset(2000.0f,k,off);net+=off[0];}
    Check(net==0.0f,"an even count ends where it began");

    Check(DueAfter(Tag::kPost0,0,0,10000)==Tag::kCount,"post1 not in the shift's own tick");
    Check(DueAfter(Tag::kPost0,1,16,10000)==Tag::kPost1,"post1 the next tick");
    Check(DueAfter(Tag::kPost1,30,999,10000)==Tag::kCount && DueAfter(Tag::kPost1,60,1000,10000)==Tag::kPost60,"post60 a second on");
    Check(DueAfter(Tag::kPost60,500,9999,10000)==Tag::kCount && DueAfter(Tag::kPost60,600,10000,10000)==Tag::kPost600,"post600 at the wait's end");
    Check(DueAfter(Tag::kPost600,1,99999,10000)==Tag::kCount && DueAfter(Tag::kPre,1,99999,10000)==Tag::kCount,"nothing after post600 or pre");

    Check(RestoresBounds(Mode::kRecentre) && RestoresBounds(Mode::kRebuild) && !RestoresBounds(Mode::kPingpong),"B and C write the bounds back");
    Check(RebuildsCaches(Mode::kRebuild) && !RebuildsCaches(Mode::kRecentre),"C alone rebuilds");
    // The tank's body in the first live run (max at +0x60.., min z +0x6C, min x / y +0x70 / +0x74).
    const float raw[6]={-226.98f,3.26f,226.83f,222.5f,-234.63f,1.70f};
    float lo[3],hi[3];
    AabbOf(raw,lo,hi);
    Check(lo[0]==-234.63f && lo[1]==1.70f && lo[2]==222.5f && hi[0]==-226.98f && hi[1]==3.26f && hi[2]==226.83f,"the AABB's layout");
    const float b3[3]={-3000.0f,-3000.0f,-3000.0f},B3[3]={3000.0f,3000.0f,3000.0f};
    const float m1[3]={2000.0f,-3000.0f,2000.0f},M1[3]={8000.0f,3000.0f,8000.0f};
    Check(Inside(lo,hi,b3,B3) && !Inside(lo,hi,m1,M1),"inside the stock world, outside a world moved +5000 without the tank");
    const float edge[3]={-234.63f,1.70f,222.5f};
    Check(Inside(lo,hi,edge,B3),"touching the bounds is inside");
    const float nanHi[3]={NAN,3.0f,3.0f};
    Check(!Inside(lo,nanHi,b3,B3),"a NaN AABB is out");
    Check(HeightOk(1.20f,1.24f) && !HeightOk(1.20f,1.26f) && !HeightOk(1.2f,NAN),"the height threshold is 5 cm");

    // The live run's (2026-12-22) group body of the tank through four shifts: the game writes the parts' world box into the
    // shape each update, the body's AABB is its position and that box. At -78336 it was out of the world.
    {
        float at[3]={0.0f,0.0f,0.0f};
        float part[3]={-4608.0f,0.0f,4630.0f},box[8]{};
        const auto update=[&]{for(int i=0;i<3;++i){box[i]=part[i]-3.0f;box[4+i]=part[i]+3.0f;}};
        update();
        bool once=true;
        for(int k=0;k<4;++k) {
            const float by[4]={-9216.0f,0.0f,0.0f,0.0f};
            const float was[3]={at[0],at[1],at[2]};
            for(int i=0;i<3;++i){at[i]+=by[i];part[i]+=by[i];}   // shiftWorld, the game side
            float moved[8];
            const bool wrote=ShiftWorldBox(box,by,moved);
            for(int i=0;i<3;++i)at[i]=was[i];
            std::memcpy(box,moved,sizeof box);
            once=once && wrote && at[0]+box[0]==part[0]-3.0f && at[0]+box[4]==part[0]+3.0f && at[2]+box[2]==part[2]-3.0f;   // before the next update
            update();
            once=once && at[0]+box[0]==part[0]-3.0f && at[2]+box[6]==part[2]+3.0f;                                         // and after it
        }
        Check(once && part[0]==-41472.0f,"a world-coordinate box moves by each shift once");
        const float made[8]{},by[4]={100.0f,0.0f,100.0f,0.0f};
        float out[8];
        Check(!ShiftWorldBox(made,by,out) && out[0]==0.0f && out[4]==0.0f,"a box never written stays where it is made");
    }

    {   // the AI's step read on any map (aistep_probe_logic.h)
        float to[3]{};
        bool mine=false;
        Check(aistep::Parse("aistep x=757 y=60 z=-300.5",to,mine) && mine && to[0]==757.0f && to[1]==60.0f && to[2]==-300.5f,"aistep: the place is read");
        for(const char* bad:{"aistep","aistep x=1 y=2","aistep x=1 y=2 z=3 w=4","aistep x=1 y=2 z=90000","aistep x=nan y=2 z=3"})
            Check(!aistep::Parse(bad,to,mine) && mine,"aistep: not whole, refused");
        Check(!aistep::Parse("away",to,mine) && !mine && !aistep::Parse("aisteps x=1 y=2 z=3",to,mine) && !mine && !aistep::Parse(nullptr,to,mine) && !mine,"aistep: another probe's");
        aistep::Most most;
        int rows=0,away=0,row=0;
        double ms=0.0,here=0.0,out=0.0;
        for(unsigned long long t=0;t<=aistep::kOverAt;t+=16)
            if(most.Add(t,aistep::OutAt(t) || t>=aistep::kHomeAt ? 900.0 : t==16000 ? 400.0 : 20.0,row,ms)) {
                Check(row==rows,"aistep: every row once, in order");
                ++rows;away+=aistep::AwayRow(row);
                double& w=aistep::AwayRow(row) ? out : here;
                w=(std::max)(w,ms);
            }
        most.Add(aistep::kOverAt,0.0,row,ms);
        Check(aistep::RowOf(aistep::kOverAt)==9 && rows>=8 && away>=4 && here==400.0 && out==900.0,"aistep: the most of each, the ten seconds back counted as away");
    }

    {   // the creeping tank probe (creep_probe_logic.h)
        using namespace creep;
        unsigned all=0;
        int first=-1,homes=0;
        bool ends=kConditions[0].away==0.0 && kConditions[kConditionCount-1].away==0.0 && kConditions[kConditionCount-1].off==0;
        for(int i=0;i<kConditionCount;++i) {
            const Condition& c=kConditions[i];
            homes+=!c.off && c.away==0.0;
            if(c.off==kAll && first<0)first=i;
            if(c.off==(kAll|kRest))all|=1u;
            if(c.off==kRest)all|=2u;
            if(c.off==kStab)all|=4u;
            if(c.off==kAutoTurret)all|=8u;
            if(c.off)Check(c.away==0.0,"every switch is thrown where the tanks were put");
            Check(std::fmod(c.away,1024.0)==0.0,"the origin moves by whole blocks");
            Check(AwayBefore(i)==(i ? kConditions[i-1].away : 0.0),"a move is from where the last condition stood");
        }
        Check(all==15u && first>0 && !(kAll&kRest),"the turret's writers each alone, all of ours together, the game's own test with and without them");
        Check(homes>=4,"nothing off four times between");
        Check(ends,"it begins and ends where the tanks were put, nothing off");
        Check(Milliseconds()<=150000,"one ground within two and a half minutes");
        const float slope=std::tan(8.0f/57.29578f)*kArm;
        Check(Level(SpotOf(1,1,1,1,1)) && !Slope(SpotOf(1,1,1,1,1)),"level ground");
        Check(Slope(SpotOf(1,1+slope,1-slope,1,1)) && !Level(SpotOf(1,1+slope,1-slope,1,1)),"an 8 degree slope");
        Check(!Slope(SpotOf(0,1,1,0,0)) && !Level(SpotOf(0,1,1,0,0)),"a dip is neither");
        Check(!Level(SpotOf(NAN,1,1,1,1)) && !Slope(SpotOf(1,NAN,1,1,1)),"no ground under an arm");
        Sum s;
        Tick t;
        for(int i=0;i<=100;++i) {   // one turn across +-pi, 1 mm a tick, the spin all from the physics
            t.pos[0]=i*0.001;t.yaw=std::remainder(3.0f+static_cast<float>(i)*0.01f,6.2831853f);
            t.ang[1]=0.6f;t.set[1]=0.5f;t.awake=i%2!=0;t.wheels=i==50 ? 7 : 8;
            s.Add(t);
        }
        Check(s.n==101 && std::fabs(s.turned-1.0)<1e-4 && std::fabs(s.Moved()-0.1)<1e-9 && std::fabs(s.path-0.1)<1e-9,"turned through pi, moved, path");
        Check(std::fabs(s.physics/s.n-0.1)<1e-6 && std::fabs(s.step/(s.n-1)+0.1)<1e-6,"the physics' and the step's share of the spin");
        {   // what keeps a hull up, by the car's own thresholds
            Sum q;
            Tick u;
            u.awake=u.turret=true;u.hinges=2;u.hinge[1].type=2;u.hinge[1].moving=true;u.hinge[1].off=-0.002f;u.hinge[1].rate=-0.5f;
            q.Add(u);                         // still, but for the turret
            u.setLin[1]=0.02f;q.Add(u);       // and its speed
            u.setLin[1]=0.009f;u.set[1]=0.008f;q.Add(u);
            u.set[1]=0.0f;u.input=true;q.Add(u);
            u.input=false;u.awake=false;q.Add(u);
            Check(q.blocked==1 && q.fast==1 && q.spinning==1,"the ticks only the turret keeps it awake");
            Check(q.hinge[1].n==5 && q.hinge[1].moving==5 && std::fabs(q.hinge[1].most-0.002)<1e-8 && std::fabs(q.hinge[1].off/5-0.002)<1e-8 &&
                  q.hinge[1].rate==0.5 && q.hinge[0].moving==0 && q.hinge[2].n==0,"each hinge's way to its target");
        }
        Check(s.awake==50 && s.leastWheels==7 && s.mostWheels==8,"awake ticks, wheels on the ground");
    }

    {   // a drop that is not still: turning on the spot, or going somewhere
        using swturn::Pose;
        const Pose landing[]={   // the empty tank of the run of 2026-12-22 (SWLINE left_*), half a second apart
            {-97.074,-978.421,-2.1768}, {-97.100,-978.385,-2.2192}, {-97.128,-978.350,-2.2616}, {-97.156,-978.318,-2.3025},
            {-97.186,-978.286,-2.3447}, {-97.214,-978.258,-2.3829}, {-97.237,-978.236,-2.4128}, {-97.271,-978.208,-2.4548},
            {-97.304,-978.182,-2.4955}, {-97.341,-978.155,-2.5387}, {-97.377,-978.131,-2.5806}, {-97.414,-978.109,-2.6209},
            {-97.452,-978.089,-2.6626}, {-97.490,-978.070,-2.7027}, {-97.523,-978.055,-2.7375},};
        const swturn::Turn seen=swturn::Fit(std::begin(landing),std::end(landing));
        double step=0;
        for(std::size_t i=1;i<std::size(landing);++i)step=(std::max)(step,std::hypot(landing[i].x-landing[i-1].x,landing[i].z-landing[i-1].z));
        Check(step>0.03 && swturn::OnTheSpot(seen,1.0),"the empty tank whose origin goes 3 cm and more in half a second turns on the spot");
        Check(std::fabs(seen.right)<0.02 && std::fabs(seen.ahead-1.05)<0.02 && seen.off<0.002,"round the point 1.05 m ahead, within 2 mm");
        // 10 s, 20 a second: `spin` rad/s round a point (right, ahead) of the hull that itself goes `slide` m/s; `cosine` narrows one way
        const auto go=[](double spin,double right,double ahead,double slide,double cosine) {
            std::vector<Pose> v;
            for(int i=0;i<=200;++i) {
                const double t=i*0.05,yaw=3.0+spin*t,s=std::sin(yaw),c=std::cos(yaw);
                v.push_back({4000.0+slide*t-right*c-ahead*s,(-500.0+right*s-ahead*c)*cosine,std::remainder(yaw,6.283185307179586)});
            }
            return swturn::Fit(v.begin(),v.end());
        };
        Check(swturn::OnTheSpot(go(0.1,0,1.05,0,1.0),1.0) && std::fabs(go(0.1,0,1.05,0,1.0).turned-1.0)<1e-9,"5.7 deg/s round it, through pi");
        Check(swturn::OnTheSpot(go(-0.1,0,1.05,0,1.0),1.0),"the other way");
        Check(!swturn::OnTheSpot(go(0.0,0,1.05,0.11,1.0),1.0),"a slide of 0.055 m in half a second without a turn is one");
        Check(!swturn::OnTheSpot(go(0.1,0,1.05,0.11,1.0),1.0),"and with one");
        Check(!swturn::OnTheSpot(go(0.1,0,1.05,0.01,1.0),1.0),"1 cm/s of it, the least `still` calls moving");
        Check(!swturn::OnTheSpot(go(0.01,0,1.05,0,1.0),1.0),"too little of a turn to tell");
        Check(!swturn::OnTheSpot(go(0.1,1.6,2.5,0,1.0),1.0),"pushed round something beside it");
        Check(swturn::OnTheSpot(go(0.1,0,1.05,0,0.9932),0.9932),"on a slope of 6.7 degrees");
        const Pose bad[]={{0,0,0},{NAN,0,1},{0,0,2},{0,0,3}};
        Check(!swturn::OnTheSpot(swturn::Fit(std::begin(bad),std::end(bad)),1.0) && !swturn::OnTheSpot(swturn::Fit(bad,bad+1),1.0),"no pose, no verdict");
    }
    std::printf("streamworld_shift_check: %d checks, %d failed\n",checks,failures);
    return failures ? 1 : 0;
}
