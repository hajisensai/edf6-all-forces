// src/support_arrival_logic.h offline: the paradrop's fall (its speeds, the retro's ignition, the touchdown), the landing
// point's choice, the aircraft's deletion out of sight and entry distance, the drill transport's boring out / in.
#include "../src/support_arrival_logic.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
using namespace crew::arrival;
int checks=0;
void check(bool ok,const char* why){++checks;if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}}
bool Near(float a,float b,float e){return std::fabs(a-b)<=e;}
// p x m (row vector, 4x4)
void Apply(const float* m,const float* p,float* out) {
    for(int j=0;j<3;++j)out[j]=p[0]*m[j]+p[1]*m[4+j]+p[2]*m[8+j]+m[12+j];
}
}  // namespace

int main() {
    // ---- The fall from kDropHeight at 60 fps: drogue, mains, retro, touchdown ----
    {
        DropState s;float y=kDropHeight,t=0.0f,fastest=0.0f,atMains=0.0f,atRetro=-1.0f,lastV=0.0f,retroLevelFirst=-1.0f;
        bool sawMain=false,sawRetro=false;
        const float dt=1.0f/60.0f;
        while(s.phase!=DropPhase::landed && t<120.0f) {
            const float v=DropStep(s,y,dt);
            if(s.phase==DropPhase::landed)break;
            if(-v>fastest)fastest=-v;
            if(s.phase==DropPhase::main && !sawMain){sawMain=true;atMains=y;}
            if(s.phase==DropPhase::retro && !sawRetro){sawRetro=true;atRetro=y;check(Near(-v,kMainSink,0.6f),"the mains have it at their sink when the retro fires");retroLevelFirst=RetroLevel(s);}
            lastV=v;y+=v*dt;t+=dt;
        }
        check(s.phase==DropPhase::landed,"it lands");
        check(Near(fastest,kDrogueSink,0.01f),"the drogue's sink is the fastest it falls");
        check(sawMain && atMains<=kMainOpen && atMains>kMainOpen-1.0f,"the mains open at kMainOpen");
        check(sawRetro && atRetro<=kRetroHeight && atRetro>kRetroHeight-0.2f,"the retro fires at kRetroHeight");
        check(retroLevelFirst>0.9f,"the retro burns full as it fires");
        check(-lastV<=2.0f && -lastV>=1.0f,"it touches down at ~kTouchSpeed (<= 2 m/s)");
        check(t>15.0f && t<30.0f,"the drop takes 15..30 s");
        std::printf("drop: %.1f s, %.1f m/s at the touchdown, mains at %.1f m, retro at %.2f m\n",t,-lastV,atMains,atRetro);
    }
    // The retro never pushes it up; landed it stays still; no ground seen: the drogue's fall goes on.
    {
        DropState s;s.phase=DropPhase::retro;s.vy=-1.0f;
        check(DropStep(s,2.0f,0.02f)==-1.0f,"the retro only slows");
        check(RetroLevel(s)==0.0f,"slow already: the retro burns down");
        check(DropStep(s,0.2f,0.02f)==0.0f && s.phase==DropPhase::landed,"landed at kLanded");
        check(DropStep(s,50.0f,0.02f)==0.0f,"landed stays landed (a bounce is not a second fall)");
        DropState n;
        check(DropStep(n,NAN,0.5f)<0.0f && n.phase==DropPhase::drogue,"no ground under it: it falls on under the drogue");
        check(!MainsOut(n) && MainsOut(DropState{DropPhase::main,-8.0f}),"the mains out only from kMainOpen");
    }
    // The drift held; the upright spin turns a tilt back and keeps the yaw asked.
    {
        float vx=3.0f,vz=4.0f;HoldDrift(vx,vz);
        check(Near(std::sqrt(vx*vx+vz*vz),kDriftMost,1e-4f) && Near(vx/vz,0.75f,1e-4f),"drift held along its way");
        const float up[3]={0.2f,0.98f,0.0f};float spin[3];Upright(up,0.0f,spin);
        check(spin[2]>0.0f && spin[0]==0.0f && spin[1]==0.0f,"tilted to +x: turned about +z back up (up x y)");
        const float upright[3]={0.0f,1.0f,0.0f};Upright(upright,0.0f,spin);
        check(spin[0]==0.0f && spin[2]==0.0f,"upright: no turn");
    }
    // The canopies by the hull (support_spawn.h's bounds) and their lean apart.
    {
        check(ChuteCount(1.04f,2.18f)==1,"the light truck one canopy");
        check(ChuteCount(1.61f,5.60f)==2,"the Blacker two");
        check(ChuteCount(3.19f,5.95f)==3,"the Grape three");
        for(int n=1;n<=3;++n) {
            float dirs[3][2];
            for(int i=0;i<n;++i) {
                float tilt,x,z;ChuteLean(i,n,&tilt,&x,&z);
                check(n==1 ? tilt==0.0f : tilt>0.2f,"leaning out when more than one");
                check(Near(x*x+z*z,1.0f,1e-3f),"a unit lean");
                dirs[i][0]=x;dirs[i][1]=z;
            }
            for(int i=0;i<n;++i)for(int k=i+1;k<n;++k)
                check(dirs[i][0]*dirs[k][0]+dirs[i][1]*dirs[k][1]< -0.4f,"canopies lean apart");
        }
        float down,tilt;CutCanopy(0.0f,14.0f,&down,&tilt);check(down==0.0f && tilt==0.0f,"cut: starts where it was");
        CutCanopy(1.0f,14.0f,&down,&tilt);check(Near(down,14.0f,1e-4f) && tilt>1.0f,"cut: lies on the ground at the end");
    }
    // ---- The landing points ----
    {
        const float target[3]={100,0,100},from[3]={100,0,0},player[3]={100,0,60};
        const DropPoints p=DropCandidates(target,from,player);
        check(p.count>0 && p.count<=kDropMost,"candidates made");
        float lastRing=0.0f;
        for(int i=0;i<p.count;++i) {
            const float dx=p.at[i][0]-target[0],dz=p.at[i][1]-target[2],r=std::sqrt(dx*dx+dz*dz);
            check(r+0.01f>=lastRing,"nearest ring first");lastRing=r;
            const float px=p.at[i][0]-player[0],pz=p.at[i][1]-player[2];
            check(px*px+pz*pz>=kDropPlayerClear*kDropPlayerClear,"never on the player");
        }
        const float d0x=p.at[0][0]-target[0],d0z=p.at[0][1]-target[2];
        check(Near(std::sqrt(d0x*d0x+d0z*d0z),kDropRings[0],0.01f),"the nearest ring first");
        const DropPoints all=DropCandidates(target,nullptr,nullptr);
        check(all.count==kDropMost,"no player: every point");
    }
    {
        DropSite s{{10,10.2f,10.1f,9.9f},{true,true,true,true,true}};
        check(JudgeSite(s,1.6f,5.6f)==SiteVerdict::ok,"level and open: ok");
        s.sky[3]=false;check(JudgeSite(s,1.6f,5.6f)==SiteVerdict::roofed,"a roof beside it: refused");
        s.sky[3]=true;s.corner[1]=11.5f;check(JudgeSite(s,1.6f,5.6f)==SiteVerdict::uneven,"1.5 m over 3.2 m: too steep");
        s.corner[1]=NAN;check(JudgeSite(s,1.6f,5.6f)==SiteVerdict::noGround,"no ground under a corner");
        check(IsDropPlan(460.0f,10.0f) && !IsDropPlan(10.1f,10.0f) && !IsDropPlan(NAN,0.0f),"the plan's hull over its crew marks a drop");
        check(DropAltitude(10.0f,[](float){return false;})==kDropHeight,"no cloud: kDropHeight");
        check(DropAltitude(10.0f,[](float y){return y>=600.0f && y<=700.0f;})==600.0f,"the lowest cloud over it");
        check(DropAltitude(10.0f,[](float y){return y>=900.0f;})==kDropHeight,"a cloud past kDropHighest: not sought");
    }
    // ---- Aircraft out of sight ----
    {
        check(Near(GoneDistance(1000.0f,5000.0f),kGoneLeast,0.01f),"stock 1 km draw: at least kGoneLeast (not deleted in plain sight at 1 km)");
        check(Near(GoneDistance(3000.0f,5000.0f),3300.0f,0.01f),"3 km draw: past it by the margin");
        check(Near(GoneDistance(25000.0f,8000.0f),kGoneFarthest,0.01f),"unlimited view: kGoneFarthest");
        check(Near(GoneDistance(25000.0f,3500.0f),3500.0f,0.01f),"no room in the square past it: at its side");
        check(Near(GoneDistance(25000.0f,1200.0f),1200.0f,0.01f),"a small square: at its side even under kGoneLeast");
        check(!GoneNow(1000.0f,1000.0f,5000.0f,false,false),"1 km from the player in a 1 km view: kept");
        check(GoneNow(1000.0f,1000.0f,5000.0f,true,false),"in a cloud past kCloudGoneLeast: gone");
        check(!GoneNow(500.0f,1000.0f,5000.0f,true,false),"in a cloud but near: kept");
        check(GoneNow(10.0f,1000.0f,5000.0f,false,true),"past its time: gone");
        check(Near(SquareRoom(3000.0f,0.0f,0.0f,1.0f,0.0f),3000.0f,0.01f) && SquareRoom(3000.0f,3100.0f,0.0f,1.0f,0.0f)==0.0f,"the square's room");
        check(Near(EntryAlong(600.0f,2500.0f,5000.0f,1800.0f),1800.0f,0.01f),"past the draw distance where the square holds it");
        check(Near(EntryAlong(600.0f,2500.0f,5000.0f,21000.0f),2500.0f,0.01f),"unlimited view: as far as the square holds");
        check(Near(EntryAlong(600.0f,2500.0f,1400.0f,21000.0f),1400.0f,0.01f),"no more than its journey allows");
        check(Near(EntryAlong(600.0f,500.0f,300.0f,100.0f),600.0f,0.01f),"never nearer than off the map");
    }
    // ---- The drill transport's offsets ----
    {
        const Offset o0=EmergeOffset(0),o1=EmergeOffset(kEmergeMs),oh=EmergeOffset(kEmergeMs/2);
        check(Near(o0.up,-kEmergeDepth,1e-3f) && o0.ahead<0.0f && Near(o0.pitch,kEmergeTilt,1e-5f),"starts deep, behind, nose up");
        check(o1.up==0.0f && o1.ahead==0.0f && o1.pitch==0.0f,"ends in its place");
        check(oh.up>o0.up && oh.up<0.0f && oh.pitch<o0.pitch,"rises and levels out");
        check(Near(o0.ahead/o0.up,std::cos(kEmergeTilt)/std::sin(kEmergeTilt),1e-3f),"along its tilted nose");
        float lastUp=o0.up;
        for(std::uint64_t t=0;t<=kEmergeMs;t+=100){const Offset o=EmergeOffset(t);check(o.up>=lastUp,"never goes back down");lastUp=o.up;}
        const Offset s0=SinkOffset(0),s1=SinkOffset(kSinkMs);
        check(s0.up==0.0f && s0.pitch==0.0f,"sinks from its place");
        check(Near(s1.up,-kEmergeDepth,1e-3f) && s1.ahead>0.0f && s1.pitch<0.0f,"ends deep, ahead, nose down");
        // The matrix: identity with no offset; the emergence's start puts the hull's origin where the offset says.
        const float h[16]={0,0,-1,0, 0,1,0,0, 1,0,0,0, 50,10,20,1};   // heading +x, right -z
        float m[16];OffsetMatrix(h,Offset{0,0,0},3.0f,m);
        for(int i=0;i<16;++i)check(Near(m[i],(i%5==0) ? 1.0f : 0.0f,1e-5f),"no offset: identity");
        OffsetMatrix(h,Offset{-2.0f,-4.0f,0.0f},3.0f,m);
        const float origin[3]={50,10,20};float o[3];Apply(m,origin,o);
        check(Near(o[0],46.0f,1e-4f) && Near(o[1],8.0f,1e-4f) && Near(o[2],20.0f,1e-4f),"moved down and back along its heading");
        OffsetMatrix(h,Offset{0,0,0.5f},3.0f,m);
        const float nose[3]={60,10,20};Apply(m,nose,o);
        check(o[1]>10.0f+3.0f,"pitched nose up about its tail: the nose 10 m ahead rises");
        const float tail[3]={47,10,20};Apply(m,tail,o);
        check(Near(o[0],47.0f,1e-4f) && Near(o[1],10.0f,1e-4f),"the pivot (its tail) stays");
        // A pitch keeps lengths (a rotation).
        const float a[3]={51,12,21};float pa[3],pb[3];Apply(m,a,pa);Apply(m,origin,pb);
        const float d0=std::sqrt(1.0f+4.0f+1.0f),d1=std::sqrt((pa[0]-pb[0])*(pa[0]-pb[0])+(pa[1]-pb[1])*(pa[1]-pb[1])+(pa[2]-pb[2])*(pa[2]-pb[2]));
        check(Near(d0,d1,1e-4f),"lengths kept");
    }
    std::printf("support_arrival: %d checks passed\n",checks);
    return 0;
}
