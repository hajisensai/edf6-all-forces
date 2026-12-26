// src/blast_propagation_logic.h offline: the rays over made-up ground (a plane, a street, a far wall), the material
// shares, the Mach stem's merge, the separate echo, the superposition, the diffraction grid round a wall, the bullet's
// foot reflection, and the wave train's damage and push.
#include "../src/blast_propagation_logic.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
int checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",what);std::exit(1);}
}
bool Within(double v,double want,double rel) { return std::fabs(v-want)<=std::fabs(want)*rel; }

using namespace crew::blast;
using namespace crew::blast::prop;
namespace plume=crew::plume;

// Planes n . x = d (n unit, facing the side the burst is on), each of a material; the first one a -> b crosses.
struct Plane { double n[3]; double d; int surface; };
struct World {
    std::vector<Plane> planes;
    bool operator()(const float* a,const float* b,SurfaceHit* hit) const {
        double best=2.0;const Plane* met=nullptr;
        for(const Plane& p:planes) {
            const double da=p.n[0]*a[0]+p.n[1]*a[1]+p.n[2]*a[2]-p.d,db=p.n[0]*b[0]+p.n[1]*b[1]+p.n[2]*b[2]-p.d;
            if(!(da>0.0 && db<0.0))continue;   // only from the open side
            const double t=da/(da-db);
            if(t<best){best=t;met=&p;}
        }
        if(!met)return false;
        for(int k=0;k<3;++k){hit->point[k]=static_cast<float>(a[k]+(b[k]-a[k])*best);hit->normal[k]=static_cast<float>(met->n[k]);}
        hit->surface=met->surface;
        return true;
    }
};
std::vector<Segment> TraceAll(const TraceSpec& s,const World& w) {
    std::vector<Segment> segs;
    for(int i=0;i<s.rays;++i) {
        RayState r=StartRay(s,i);
        while(StepRay(r,s,w,segs)) {}
    }
    return segs;
}
// What reaches a point (the direct path clear) and the waves it makes.
Arrivals At(const TraceSpec& s,const std::vector<Segment>& segs,const float* centre,const float* p,bool clear,
            std::vector<Contribution>* seen=nullptr) {
    std::vector<Contribution> c;
    if(clear)c.push_back(Direct(centre,p));
    Reflections(segs.data(),segs.size(),s.rays,p,c);
    if(seen)*seen=c;
    const double range=std::sqrt((p[0]-centre[0])*(p[0]-centre[0])+(p[1]-centre[1])*(p[1]-centre[1])+(p[2]-centre[2])*(p[2]-centre[2]));
    return Combine(c,s.radius,range);
}
double ShareOf(const std::vector<Contribution>& c,double upTo) {
    double e=0.0;
    for(const auto& x:c)if(x.d<=upTo)e+=x.e;
    return e;
}
}  // namespace

int main() {
    // Rays by yield, the critical angle, the materials.
    Check(RayCount(0.01)==0,"a bullet's charge: no rays");
    Check(RayCount(0.5)==kLeastRays && RayCount(1.0)==kLeastRays,"up to 1 kg: 64 rays");
    Check(RayCount(1000.0)==kMostRays && RayCount(1.0e5)==kMostRays,"from 1 t: 1024 rays");
    for(double w=0.05;w<2000.0;w*=1.5)Check(RayCount(w*1.5)>=RayCount(w),"more rays for more yield");
    constexpr double kDeg=3.14159265358979323846/180.0;
    Check(Within(CriticalIncidence(5.0e6),40.0*kDeg,1e-9),"a strong shock: Mach from 40 degrees");
    Check(Within(CriticalIncidence(5.0e3),55.0*kDeg,1e-9),"a weak shock: Mach only from 55 degrees");
    for(double p=1.0e4;p<1.0e6;p*=1.3)Check(CriticalIncidence(p*1.3)<=CriticalIncidence(p),"the critical angle falls as the shock grows");
    Check(ReflectedShare(plume::kSand,1.0)<ReflectedShare(plume::kSoil,1.0) &&
          ReflectedShare(plume::kSoil,1.0)<ReflectedShare(plume::kConcrete,1.0),"sand < soil < concrete");
    Check(ReflectedShare(plume::kSand,0.1)==0.9,"a steep face is a wall: rigid");
    {
        double sx=0,sy=0,sz=0;
        for(int i=0;i<512;++i){const D3 d=SphereDir(i,512);Check(Within(Len(d),1.0,1e-9),"unit directions");sx+=d.x;sy+=d.y;sz+=d.z;}
        Check(std::fabs(sx)<2.0 && std::fabs(sy)<1e-6 && std::fabs(sz)<2.0,"the lattice is even over the sphere");
    }

    const float centre[3]={0.0f,1.0f,0.0f};
    TraceSpec spec=SpecFor(centre,10.0);   // 21 kg
    spec.rays=1024;
    // Nothing round the burst: no reflections; the direct path alone is the free field.
    {
        const World none;
        const auto segs=TraceAll(spec,none);
        Check(segs.size()==static_cast<std::size_t>(spec.rays),"free field: one piece per ray");
        const float p[3]={6.0f,1.0f,0.0f};
        const Arrivals a=At(spec,segs,centre,p,true);
        Check(a.n==1 && Within(a.s[0].pressure_scale,1.0,1e-4) && Within(a.s[0].impulse_scale,1.0,1e-4),"free field: scales 1");
        Check(Within(a.s[0].arrival_s,FreeField(6.0,10.0).ta,1e-4),"free field: the table's arrival");
        Check(a.s[0].wind_dir.x>0.99f,"free field: the wind away from the burst");
    }
    // On rigid ground the burst acts as about twice its charge; on sand as less; never as more than 2 W.
    double onConcrete=0.0;
    {
        World ground;ground.planes.push_back(Plane{{0,1,0},0.0,plume::kConcrete});
        const auto segs=TraceAll(spec,ground);
        const float p[3]={8.0f,1.0f,0.0f};
        std::vector<Contribution> seen;
        const Arrivals a=At(spec,segs,centre,p,true,&seen);
        Check(a.n==1,"over flat ground: one wave (the reflection merged)");
        const double e=ShareOf(seen,1.0e9);
        Check(e>1.5 && e<2.4,"rigid ground: about 1.9 W");
        Check(a.s[0].pressure_scale>1.2f,"rigid ground: more pressure than the free field");
        onConcrete=a.s[0].pressure_scale;
        World sand;sand.planes.push_back(Plane{{0,1,0},0.0,plume::kSand});
        const Arrivals b=At(spec,TraceAll(spec,sand),centre,p,true);
        Check(b.n==1 && b.s[0].pressure_scale<onConcrete && b.s[0].pressure_scale>1.0f,"sand: between the free field and concrete");
    }
    // A street between two walls focuses the wave: more than open ground at the same range.
    {
        World street;
        street.planes.push_back(Plane{{0,1,0},0.0,plume::kPaving});
        street.planes.push_back(Plane{{0,0,1},-4.0,plume::kConcrete});    // z = -4 facing +z
        street.planes.push_back(Plane{{0,0,-1},-4.0,plume::kConcrete});   // z = 4 facing -z
        const auto segs=TraceAll(spec,street);
        const float p[3]={20.0f,1.0f,0.0f};
        std::vector<Contribution> seen;
        At(spec,segs,centre,p,true,&seen);
        World open;open.planes.push_back(Plane{{0,1,0},0.0,plume::kPaving});
        std::vector<Contribution> seenOpen;
        At(spec,TraceAll(spec,open),centre,p,true,&seenOpen);
        Check(ShareOf(seen,1.0e9)>ShareOf(seenOpen,1.0e9)*1.3,"the street focuses the wave");
    }
    // A wall far behind the target: its echo comes long after the first wave's td, a second wave blowing back.
    {
        World wall;wall.planes.push_back(Plane{{-1,0,0},-40.0,plume::kConcrete});   // x = 40 facing -x
        const float high[3]={0.0f,50.0f,0.0f};
        TraceSpec s2=SpecFor(high,10.0);s2.rays=1024;
        const auto segs=TraceAll(s2,wall);
        const float p[3]={10.0f,50.0f,0.0f};
        const Arrivals a=At(s2,segs,high,p,true);
        Check(a.n==2,"a far wall: two waves");
        Check(a.s[1].arrival_s>a.s[0].arrival_s+0.1f,"the echo is late (70 m against 10 m)");
        Check(a.s[1].wind_dir.x<-0.9f,"the echo blows back from the wall");
        Check(a.s[1].pressure_scale<a.s[0].pressure_scale,"the echo is weaker");
    }
    // The Mach stem: a grazing reflection reaching a point low over its face comes with the incident front; high over
    // it, a separate reflected wave.
    {
        Segment s;
        s.from[0]=10.0f;s.from[1]=0.05f;s.from[2]=0.0f;
        const double inc=80.0*kDeg;   // incidence from the normal: grazing
        s.dir[0]=static_cast<float>(std::sin(inc));s.dir[1]=static_cast<float>(std::cos(inc));s.dir[2]=0.0f;
        s.length=200.0f;s.bounce=1;s.share=0.9f;s.mach=true;
        s.image[0]=0.0f;s.image[1]=-2.0f;s.image[2]=0.0f;
        s.incident[0]=0.0f;s.incident[1]=2.0f;s.incident[2]=0.0f;
        s.face[0]=10.0f;s.face[1]=0.0f;s.face[2]=0.0f;
        s.faceNormal[1]=1.0f;
        s.stemSlope=static_cast<float>(std::tan(80.0*kDeg-CriticalIncidence(2.0e5)));
        const float low[3]={30.0f,3.0f,0.0f};
        std::vector<Contribution> c;
        Reflections(&s,1,64,low,c);
        Check(c.size()==1,"the stem reaches the low point");
        Check(Within(c[0].d,std::sqrt(30.0*30.0+1.0),1e-6),"in the stem: the incident front's path");
        Check(std::fabs(c[0].dir.y)<1e-6 && c[0].dir.x>0.99,"in the stem: along the face");
        Segment r=s;r.mach=false;
        std::vector<Contribution> c2;
        Reflections(&r,1,64,low,c2);
        Check(c2.size()==1 && Within(c2[0].d,std::sqrt(30.0*30.0+25.0),1e-6),"a regular reflection: from its image");
        const float above[3]={60.0f,40.0f,0.0f};
        Segment up=s;
        up.dir[0]=static_cast<float>(50.0/std::sqrt(50.0*50.0+40.0*40.0));up.dir[1]=static_cast<float>(40.0/std::sqrt(50.0*50.0+40.0*40.0));
        std::vector<Contribution> c3;
        Reflections(&up,1,64,above,c3);
        Check(c3.size()==1 && Within(c3[0].d,std::sqrt(60.0*60.0+42.0*42.0),1e-6),"over the stem: the separate reflection");
    }
    // Flat ground over its whole reach: every grazing echo of a low point is in the stem, so its arrival is the direct one.
    {
        World ground;ground.planes.push_back(Plane{{0,1,0},0.0,plume::kRock});
        const auto segs=TraceAll(spec,ground);
        const float p[3]={30.0f,0.5f,0.0f};
        std::vector<Contribution> seen;
        At(spec,segs,centre,p,true,&seen);
        const double direct=std::sqrt(30.0*30.0+0.25);
        double merged=0.0,late=0.0;
        for(const auto& x:seen){if(x.e>=1.0)continue; if(Within(x.d,direct,1e-6))merged+=x.e; else late+=x.e;}
        Check(merged>0.5 && merged>late,"the low point's ground echo rides the incident front");
    }

    // Diffraction: a wall 10 m high between the burst and a point behind it; the path over it is longer, later, weaker.
    {
        const float burst[3]={0.0f,1.0f,0.0f};
        const float behind[3]={20.0f,1.0f,0.0f};
        const float* pts[1]={behind};
        Grid g=GridFor(burst,pts,1);
        for(int c=0;c<g.Columns();++c) {
            double x,z;ColumnAt(g,c,&x,&z);
            g.floor[c]=(x>9.0 && x<12.0) ? 10.0f : 0.0f;   // the wall: 3 m thick, 10 m high, across the whole box
        }
        Solve(g,burst);
        Check(g.reached,"the field is solved");
        Bent b;
        Check(Diffracted(g,behind,10.0,&b),"a path over the wall");
        const double straight=20.0;
        const double over=std::sqrt(10.5*10.5+9.0*9.0)+std::sqrt(8.0*8.0+9.0*9.0);   // over the wall's crest
        Check(b.length>straight+2.0 && b.length<over*1.25,"the path goes over the crest");
        Check(b.corners>=1 && b.pressure>0.0 && b.pressure<1.0/std::sqrt(3.0),"the crest costs Maekawa's loss");
        const Contribution bc=FromBent(b,10.0);
        Check(Within(FreeField(b.length,10.0*std::cbrt(bc.e)).ps,b.pressure*FreeField(b.length,10.0).ps,1e-3),
              "the diffracted wave's virtual charge gives its pressure");
        Check(b.dir.y<0.0,"behind the wall the wave comes down over it");
        // The waves that make: later than the direct one would be, weaker.
        std::vector<Contribution> c;
        c.push_back(bc);
        const Arrivals a=Combine(c,10.0,straight);
        Check(a.n==1 && a.s[0].arrival_s>FreeField(straight,10.0).ta && a.s[0].pressure_scale<0.5f,"behind the wall: later and weaker");
        // A clear point in the same field: the path is about the straight line.
        const float clear[3]={-15.0f,1.0f,5.0f};
        const float* pts2[2]={behind,clear};
        Grid g2=GridFor(burst,pts2,2);
        for(int col=0;col<g2.Columns();++col)g2.floor[col]=0.0f;
        Solve(g2,burst);
        Bent b2;
        Check(Diffracted(g2,clear,10.0,&b2) && Within(b2.length,std::sqrt(15.0*15.0+25.0),0.1),"open ground: the straight line");
        // Out of the box: no path.
        const float out[3]={500.0f,1.0f,0.0f};
        Bent b3;
        Check(!Diffracted(g2,out,10.0,&b3),"outside the grid: none");
    }
    // A bullet's charge: the direct path and the ground under the target.
    {
        const float burst[3]={0.0f,0.05f,0.0f},p[3]={2.0f,0.3f,0.0f},foot[3]={2.0f,0.0f,0.0f},up[3]={0.0f,1.0f,0.0f};
        Contribution f;
        Check(FootReflection(burst,p,foot,up,plume::kConcrete,&f) && Within(f.d,std::sqrt(4.0+0.35*0.35),1e-5) && Within(f.e,0.9,1e-9),
              "the foot reflection from the burst's image");
        const float under[3]={0.0f,-0.5f,0.0f};
        Check(!FootReflection(under,p,foot,up,plume::kConcrete,&f),"a burst under the face: none");
        std::vector<Contribution> c{Direct(burst,p)};
        FootReflection(burst,p,foot,up,plume::kConcrete,&f);c.push_back(f);
        const Arrivals a=Combine(c,0.9,std::sqrt(4.0+0.25*0.25));
        Check(a.n==1 && a.s[0].pressure_scale>1.0f,"a bullet's burst on the ground: its reflection merges, about 2 W");
        // Higher up the reflection's path is longer by more than the small charge's td: a wave of its own.
        const float high[3]={0.0f,0.6f,0.0f},beside[3]={0.8f,0.6f,0.0f};
        std::vector<Contribution> c2{Direct(high,beside)};
        FootReflection(high,beside,foot,up,plume::kConcrete,&f);c2.push_back(f);
        Check(Combine(c2,0.9,0.8).n==2,"a small charge's echo off the ground parts from it");
    }
    // The wave train: one wave is phase 1's damage; an echo adds its own load; the cap holds; the pushes add per wind.
    {
        const Wave first=FreeField(5.0,10.0);
        LaterWaves none;
        Check(Within(TrainBlastDamage(100.0,first,none,10.0).blast,BlastDamage(100.0,first,10.0).blast,1e-9),"one wave: phase 1");
        Arrivals a;a.n=2;
        a.s[0].arrival_s=static_cast<float>(first.ta);a.s[0].wind_dir=Vec3{1,0,0};
        a.s[1].arrival_s=static_cast<float>(first.ta+0.2);a.s[1].pressure_scale=0.3f;a.s[1].impulse_scale=0.3f;a.s[1].wind_dir=Vec3{-1,0,0};
        const LaterWaves echo=Later(5.0,10.0,a);
        Check(echo.n==1 && echo.dir[0].x<0.0f,"the echo kept with its wind");
        const double two=TrainBlastDamage(100.0,first,echo,10.0).blast;
        Check(two>BlastDamage(100.0,first,10.0).blast,"the echo adds damage");
        Check(TrainBlastDamage(100.0,FreeField(0.5,10.0),echo,10.0).blast<=200.0+1e-9,"the cap holds for the burst");
        Check(TrainTail(first,echo)>TailEnd(first),"the push lasts to the echo's tail");
        const Body man=HumanBody(100.0f);
        const Vec3 v=TrainPushDv(first,Vec3{1,0,0},echo,man,0.0,1.0);
        Check(v.x>0.0f && v.x<static_cast<float>(PushDv(first,man,0.0,1.0)),"the echo pushes back a little");
        const Vec3 vRel=TrainPushStepDv(first,Vec3{1,0,0},echo,man,Vec3{20,0,0},0.0,1.0);
        const Vec3 vRelRest=TrainPushStepDv(first,Vec3{1,0,0},echo,man,Vec3{0,0,0},0.0,1.0);
        Check(vRel.x<vRelRest.x,"relative-velocity train push shrinks when target already moves with the wind");
        // Initial human push merges near-simultaneous reflections (<= 60 ms) and leaves late echoes separate.
        const Body soldier=SoldierBody(80.0f);
        const CombinedPush sep=TrainInitialHumanPush(first,Vec3{1,0,0},echo,soldier,0.06);
        Check(sep.mergedMask==0 && sep.dvPeak>1.0,"late echo at +0.2 s is not merged into initial push");
        Arrivals aNear=a;aNear.s[1].arrival_s=static_cast<float>(first.ta+0.02);aNear.s[1].wind_dir=Vec3{1,0,0};
        const LaterWaves nearEcho=Later(5.0,10.0,aNear);
        const CombinedPush merged=TrainInitialHumanPush(first,Vec3{1,0,0},nearEcho,soldier,0.06);
        Check(merged.mergedMask==1 && merged.dvPeak>sep.dvPeak,"near echo at +20 ms merges into initial push");
    }
    // The runtime's bounds: the stand-in, the wait, the listener's traces.
    {
        const Arrivals open=StandIn(20.0,10.0,Vec3{1,0,0},true),shut=StandIn(20.0,10.0,Vec3{1,0,0},false);
        Check(open.n==1 && open.s[0].pressure_scale==1.0f && Within(open.s[0].arrival_s,FreeField(20.0,10.0).ta,1e-5),
              "the stand-in in the open: the free field");
        Check(shut.n==1 && shut.s[0].pressure_scale==kShadowScale && shut.s[0].arrival_s>open.s[0].arrival_s,
              "the stand-in behind cover: the shadow's, later");
        Check(StandIn(20.0,0.0,Vec3{},true).n==0,"no charge: nothing");
        Check(!prop::WaitedOut(0.0) && !prop::WaitedOut(0.49) && prop::WaitedOut(0.5) && prop::WaitedOut(1e9),
              "a target waits half a second at most");
        Check(prop::kMostPending>0 && prop::kMostJobs>=prop::kMostPending,"the queues are bounded");
        Check(prop::ListenerTraced(399.0) && !prop::ListenerTraced(401.0),"the listener traced within 400 m");
        Check(prop::ListenerRays(512,50.0)==512 && prop::ListenerRays(512,100.0)==512,"near: every ray");
        Check(prop::ListenerRays(512,400.0)==128,"at the reach: a quarter");
        const int mid=prop::ListenerRays(512,250.0);
        Check(mid<512 && mid>128,"between: fewer the farther");
        Check(prop::ListenerRays(64,400.0)==64,"never under the least count");
        Check(prop::ListenerRays(0,50.0)==0,"a bullet's: none");
    }
    std::printf("blast_propagation_logic: %d checks passed\n",checks);
    return 0;
}
