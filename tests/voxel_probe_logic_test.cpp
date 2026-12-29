// tests/autopilot/voxel_probe_logic.h without the game. What is expected is worked out here on its own (planes, trigonometry,
// hand-made item lists), never by asking the functions under test.
#include "autopilot/voxel_probe_logic.h"
#include <cstdio>
#include <cwchar>
#include <random>
#include <vector>

using namespace autopilot::voxelprobe;
namespace {
int bad=0,ran=0;
void check(bool ok,const char* what) { ++ran;if(!ok){++bad;std::printf("FAIL %s\n",what);} }
bool Close(float a,float b,float most=1e-3f) { return std::fabs(a-b)<=most; }

// The wall as the two rectangles it is: 8 x 8 m, less the hole x 1.5..6.5, y 0..4. How far (x, y) lies from the outline.
bool InWall(double x,double y,bool holed) { return x>0 && x<8 && y>0 && y<8 && !(holed && x>1.5 && x<6.5 && y<4); }

void Rays() {
    Grid w;
    // Straight on, 3 m before the face, on every seam between cells and between boxes.
    int seams=0,missed=0,edges=0;
    for(const bool holed:{false,true})for(int i=1;i<16;++i)for(int j=1;j<16;++j) {
        const float x=0.5f*static_cast<float>(i),y=0.5f*static_cast<float>(j);
        if(!InWall(x-0.1,y-0.1,holed) || !InWall(x+0.1,y-0.1,holed) || !InWall(x-0.1,y+0.1,holed) || !InWall(x+0.1,y+0.1,holed))continue;
        const float a[3]={x,y,-3},b[3]={x,y,3};
        const WallAnswer got=AskWall(w,holed,a,b);
        ++seams;missed+=!Close(got.distance,3);edges+=got.edge;
    }
    check(seams>250 && !missed,"a ray on a seam inside the wall meets it");
    check(!edges,"a seam inside the wall is no edge");
    const struct { float x,y;bool holed,edge,solid; } rows[]={
        {-0.01f,5,false,true,false},{0.01f,5,false,true,true},{0.05f,5,false,false,true},{-0.05f,5,false,false,false},{4,8.01f,false,true,false},{4,7.95f,false,false,true},
        {1.49f,2,true,true,true},{1.51f,2,true,true,false},{1.45f,2,true,false,true},{1.55f,2,true,false,false},{6.49f,2,true,true,false},{4,3.99f,true,true,false},
        {4,4.01f,true,true,true},{4,4.05f,true,false,true},{4,3.95f,true,false,false},{1.5f,2,false,false,true},{4,4,false,false,true},
    };
    for(const auto& r:rows) {
        const float a[3]={r.x,r.y,-3},b[3]={r.x,r.y,3};
        const WallAnswer got=AskWall(w,r.holed,a,b);
        char what[120];
        std::snprintf(what,sizeof(what),"ray x=%.2f y=%.2f holed=%d: edge %d distance %.3f",r.x,r.y,r.holed,got.edge,got.distance);
        check(got.edge==r.edge && (got.distance>=0)==r.solid,what);
    }
    // The probe's own mix of rays: how many say nothing. Above 5% the judge calls it no measurement (voxel_judge.py EDGE_SHARE).
    std::mt19937 dice(7);
    const auto random=[&](float lo,float hi){return std::uniform_real_distribution<float>(lo,hi)(dice);};
    for(const bool holed:{false,true}) {
        int edge=0,wrong=0;
        for(int i=0;i<100000;++i) {
            float a[3],b[3];
            WallSegment(w,i,random,a,b);
            const WallAnswer got=AskWall(w,holed,a,b);
            edge+=got.edge;
            if(got.edge)continue;
            // Through the slab z 0..0.5: solid where it goes in means a hit there; clear all the way (sampled) means none.
            const auto at=[&](double z,int k){return a[k]+(b[k]-a[k])*(z-a[2])/(b[2]-a[2]);};
            const double in=a[2]<0 ? 0 : 0.5;
            bool any=false;
            for(int s=0;s<=20;++s)any=any || InWall(at(s*0.025,0),at(s*0.025,1),holed);
            if(InWall(at(in,0),at(in,1),holed)!=(got.distance>=0 && got.distance<3.3f && any))wrong+=InWall(at(in,0),at(in,1),holed) || (any!=(got.distance>=0));
        }
        std::printf("edge share holed=%d %.4f\n",holed,edge/1e5);
        check(!wrong,"the grid's answer is the two rectangles'");
        check(edge<4000,"few rays are lost to the edges");
    }
}
void Boxes() {
    for(const bool holed:{false,true}) {
        Grid w;Box out[64];
        const int n=WallBoxes(w,holed,out,64);
        double area=0;
        for(int i=0;i<n;++i)area+=(out[i].high[0]-out[i].low[0])*(out[i].high[1]-out[i].low[1]);
        check(n==(holed ? 3 : 1) && std::fabs(area-(holed ? 44 : 64))<1e-6,"the boxes cover the wall once");
    }
}

// A compound as the game lays one out, of two unit boxes told apart by a byte.
struct Compound { alignas(16) unsigned char head[0x60]{};alignas(16) unsigned char instances[2*0x40]{};alignas(16) unsigned char leaf[2][0x20]{}; };
void Instance(Compound& c,int i,const float* quat,const float* place,std::uint16_t flags) {
    unsigned char* const at=c.instances+i*0x40;
    std::memcpy(at,quat,16);std::memcpy(at+0x10,place,12);std::memcpy(at+0x1E,&flags,2);
    const std::int64_t rel=c.leaf[i]-(at+0x30);
    std::memcpy(at+0x30,&rel,8);
}
void Reach() {
    Compound c;
    c.head[0x18]=11;c.head[0x19]=3;c.head[0x1C]=2;
    const std::int64_t rel=c.instances-(c.head+0x48);const std::int32_t two=2;
    std::memcpy(c.head+0x48,&rel,8);std::memcpy(c.head+0x50,&two,4);
    c.leaf[0][0x18]=c.leaf[1][0x18]=2;
    const float none[4]={0,0,0,1},place0[3]={0,0,0},place1[3]={10,0,0};
    Instance(c,0,none,place0,0x40);Instance(c,1,none,place1,0x40|0x02);
    // The body turned 45 degrees about z and put at (100, 50, 7): a unit box [0,1]^3's corners, by hand.
    const float s=std::sqrt(0.5f);
    const float body[16]={s,s,0,0,-s,s,0,0,0,0,1,0,100,50,7,1};
    const auto readable=[](const void*,std::size_t){return true;};
    const auto unit=[](const unsigned char*,const float* m,float* out) {
        for(int k=0;k<3;++k){out[k]=1e9f;out[4+k]=-1e9f;}
        for(int i=0;i<8;++i)for(int k=0;k<3;++k) {
            const float v=m[12+k]+((i&1) ? m[k] : 0)+((i&2) ? m[4+k] : 0)+((i&4) ? m[8+k] : 0);
            out[k]=std::min(out[k],v);out[4+k]=std::max(out[4+k],v);
        }
        return true;
    };
    Extent e;
    check(ShapeExtent(c.head,body,readable,unit,&e),"a compound has an extent");
    // Box 0: x -s..s, y 0..2s. Box 1 is 10 along the body's x, (10 s, 10 s) away. The compound's own box [0,11]x[0,1] turned would
    // reach x = 11 s and y = 12 s as well, but down to x = -s with y = 50: here the highest is 12 s, the leftmost -s.
    check(Close(e.low[0],100-s) && Close(e.high[0],100+11*s) && Close(e.low[1],50) && Close(e.high[1],50+12*s) && Close(e.low[2],7) && Close(e.high[2],8),"turned corners");
    // An L: the second box above the first's far end is lower than the turned outline's corner.
    const float up[3]={0,4,0};
    Instance(c,1,none,up,0x40|0x02);
    check(ShapeExtent(c.head,body,readable,unit,&e) && Close(e.high[1],50+6*s) && Close(e.low[0],100-5*s) && Close(e.high[0],100+s),"an instance's own place");
    const float quarter[4]={0,0,s,s};             // 90 degrees about z: the box is x -1..0, y 0..1 of the instance
    Instance(c,1,quarter,place1,0x40|0x02|0x04);
    check(ShapeExtent(c.head,body,readable,unit,&e) && Close(e.high[0],100+10*s) && Close(e.high[1],50+11*s),"an instance's own turn");
    Instance(c,1,none,place1,0x40|0x02|0x08);
    check(!ShapeExtent(c.head,body,readable,unit,&e),"a scaled one says nothing");
    Instance(c,1,none,place1,0x02);
    check(ShapeExtent(c.head,body,readable,unit,&e) && Close(e.high[0],100+s),"one switched off is not there");
    check(!ShapeExtent(c.head,body,readable,[](const unsigned char*,const float*,float*){return false;},&e),"no box, no answer");
    check(!ShapeExtent(nullptr,body,readable,unit,&e),"no shape, no answer");
}
void Pushing() {
    Press p;
    for(int i=0;i<200;++i)p.See(static_cast<float>(i)*0.1f);
    check(!p.Over(19.9f),"still coming");
    for(int i=0;i<59;++i)p.See(19.9f);
    check(!p.Over(19.9f),"not a second yet");
    p.See(19.9f);
    check(p.Over(19.9f) && p.Over(19.0f) && !p.Over(21.0f),"stopped at the face, not 1 m before it");
    p.See(20.4f);
    check(!p.Over(19.9f) && Close(p.most,20.4f),"through after all");
}

void Walking() {
    Grid w;w.corner[0]=-4;w.corner[1]=1;w.corner[2]=20;
    Astray a;
    const float on[3]={0.5f,1.2f,10},under[3]={0,-600,40},past[3]={-4.6f,1,30};
    a.See(on,w);
    check(Close(Half(w),4) && Close(a.off,0.2f) && Close(a.aside,0.5f),"a walk at the wall");
    Astray b=a;b.See(under,w);b.See(on,w);
    check(b.off>600,"once under the ground stays said");
    a.See(past,w);
    check(a.aside>Half(w),"round its end");
    Footing f;
    for(int i=0;i<500;++i)check(!f.See(-600,0.8f),"no ground of its own yet");
    for(int i=0;i<59;++i)check(!f.See(0.9f,0.8f),"not a second yet");
    check(!f.See(-10000,0.8f) && f.held==0,"lost again: from the start");
    for(int i=0;i<59;++i)f.See(0.9f,0.8f);
    check(f.See(0.9f,0.8f),"a second on it");
}
void Meetings() {
    Meeting m;
    m.See(1,true,5);check(m.speed<0 && !m.on && !m.through,"not there yet");
    m.See(0.1f,true,5);m.See(0,true,0);check(Close(m.speed,5) && m.on && !m.through,"met while it fell, on top");
    Meeting n;
    n.See(-1,true,3);check(n.through && !n.on,"under its top, inside it");
    Meeting o;
    o.See(-1,false,3);check(!o.through && !o.on,"beside it says nothing");
    Meeting p;
    p.See(-0.2f,true,0);p.See(0.05f,true,0);check(p.on && !p.through,"a corner in it for a tick is not through");
}

void Bodies() {
    check(AWallStops(0x2) && AWallStops(0xA),"what the solver moves, awake or not");
    check(!AWallStops(0x6) && !AWallStops(0xE),"a keyframed part goes through walls");
    check(!AWallStops(0x1) && !AWallStops(0x0),"what stands, what is not there");
    Blocks b;
    for(const std::uint32_t flags:{0x1u,0x9u,0x2u,0xAu,0x6u})b.See(flags);
    check(b.lying==2 && b.moving==3,"static ones lie, all others may move");
}

void PuttingDown() {
    const auto fall=[](float under,float stopsAt,float drift,float floor=2.0f) {      // from 1 m over a surface at 2 m, 60 ticks a second
        PutDown p;p.surface=2;
        float v=0,y=3,x=0;
        for(int i=0;i<120 && !p.Over();++i) {
            v+=14.7f/60;y-=v/60;x+=drift;
            if(y<stopsAt){y=stopsAt;v=0;}
            p.See(y-under,x,y-under-floor);
        }
        return p;
    };
    check(fall(0,2.0f,0).On() && !fall(0,2.0f,0).through,"it lies on it");
    check(fall(0,1.98f,0).On(),"two centimetres into it");
    check(fall(0,0.0f,0).through && !fall(0,0.0f,0).On(),"to the ground through it");
    check(fall(0,1.5f,0).through,"on the ground half a metre lower: through it too");
    const PutDown tilted=fall(0,1.86f,0.002f,1.86f);
    check(tilted.On() && !tilted.through,"down the slope of it a little, and on it");
    check(!fall(0,1.86f,0.002f).On(),"but not where nothing is under it");
    check(fall(0,0.0f,0,0.0f).through && !fall(0,0.0f,0,0.0f).On(),"through it onto the ground is not on it");
    // The thirteenth launch's: let go a metre over a slab that lies at 18 degrees with its top at 1.960 m, it was seen as low as 1.914 and 0.091
    // from it, and 0.3 m along it was then the end of the look: neither on nor through. It slides on down it for as long as there is slab.
    const auto slides=[](float slab) {
        PutDown p;p.surface=1.960f;
        float x=0,v=0.6f;
        for(int i=0;i<22;++i)p.See(2.960f-0.5f*14.7f*static_cast<float>(i*i)/3600,0,1-0.5f*14.7f*static_cast<float>(i*i)/3600);
        for(int i=0;i<120 && !p.Over();++i) {
            x+=v/60;v+=0.3f/60;
            const bool there=x<slab;
            p.See(there ? 1.914f-0.32f*x : 0.0f,x,there ? 0.091f-0.09f*std::min(1.0f,x*4) : 1e9f);
        }
        return p;
    };
    check(slides(3).On() && slides(3).aside>PutDown::kOver && !slides(3).off && !slides(3).through,"what slides down it lies on it all the way");
    check(slides(0.28f).off && !slides(0.28f).On() && !slides(0.28f).through && slides(0.28f).seen>22,"over its edge before half a second: no answer, and said so");
    // Down a slab half a metre thick and into it all the while: out below it is through it, not off it.
    PutDown sunk;sunk.surface=2;
    for(int i=0;i<60 && !sunk.Over();++i){const float d=0.02f*static_cast<float>(i);sunk.See(2-d,d,d<0.5f ? -d : 1e9f);}
    check(sunk.through && !sunk.off && !sunk.On(),"what slides and sinks is through it");
    PutDown over;over.surface=2;
    for(int i=0;i<120;++i)over.See(2.3f,0,0.3f);
    check(!over.Over() && over.seen==120 && over.lies==0,"held off it all the while: looked at long enough to be told from not seen");
    const PutDown stuck=fall(0,2.2f,0);
    check(!stuck.Over(),"held over it by something else: no answer");
}

// A box that lies flat on a slope, as the thirteenth launch's did on a slab at 18 degrees, and one that is sunk into it.
void Sloping() {
    const float turn=24.0f/57.29578f,c=std::cos(turn),s=std::sin(turn);
    const auto surface=[&](float x) { return 2+x*s/c; };
    const auto gap=[&](float over,float* corner) {
        float body[16]={c,s,0,0,-s,c,0,0,0,0,1,0,0,0,0,1};
        for(int k=0;k<2;++k)body[12+k]=(k ? 2.0f : 0.0f)+body[4+k]*(0.15f+over);
        Extent own;own.low[0]=own.low[1]=own.low[2]=-0.15f;own.high[0]=own.high[1]=own.high[2]=0.15f;
        const TurnedBox b=Turn(own,body);
        const float reach=0.15f*(c+s);
        *corner=b.middle[1]-reach-surface(b.middle[0]+reach-0.02f);        // its lowest corner under the highest place beside it: what was asked before
        return GapUnder(b,[&](float x,float from,float,float* y) { *y=surface(x);return *y<=from; });
    };
    float corner=0;
    const float lies=gap(0,&corner);
    std::printf("on a slope: gap %.3f, by its lowest corner %.3f\n",lies,corner);
    check(corner<-PutDown::kOn && std::fabs(lies)<0.01f,"it lies on a slope");
    check(gap(-0.12f,&corner)<-PutDown::kOn,"sunk into it: not on it");
    check(gap(0.15f,&corner)>PutDown::kOn,"over it: not on it");
}

// The underside of a slab that lies tilted over a thin layer of rubble: drawn worn a little into it, or its steel a little under it. A line meets nothing of the box it begins in, as Havok's do.
void Pocket() {
    const float turn=20.0f/57.29578f,c=std::cos(turn),s=std::sin(turn);
    const auto box=[](const float* from,const float* to,const float* low,const float* high) {
        float in=-1e9f,out=1;
        for(int k=0;k<3;++k) {
            const float d=to[k]-from[k];
            if(std::fabs(d)<1e-9f){if(from[k]<low[k] || from[k]>high[k])return -1.0f;continue;}
            const float u=(low[k]-from[k])/d,v=(high[k]-from[k])/d;
            in=std::max(in,std::min(u,v));out=std::min(out,std::max(u,v));
        }
        return in>=0 && in<out ? in*Apart(from,to) : -1.0f;
    };
    const auto cast=[&](const float* a,const float* b) {
        const float from[3]={a[0],a[1]*c-a[2]*s,a[1]*s+a[2]*c},to[3]={b[0],b[1]*c-b[2]*s,b[1]*s+b[2]*c};
        const float slab[2][3]={{-3,-0.25f,-3},{3,0.25f,3}},rubble[2][3]={{-3,-0.95f,-3},{3,-0.75f,3}};
        const float one=box(from,to,slab[0],slab[1]),two=box(a,b,rubble[0],rubble[1]);
        return one<0 ? two : two<0 ? one : std::min(one,two);
    };
    float worst=0;
    for(const float under:{-0.2f,-0.1f,0.05f,0.2f})for(int i=0;i<20;++i) {
        const float x=-0.5f+0.05f*static_cast<float>(i),y=-0.25f-under,z=-0.3f+0.03f*static_cast<float>(i);
        const float p[3]={x,y*c+z*s,-y*s+z*c};
        worst=std::max(worst,std::fabs(NearestMet(p,1e9f,1,kFlatMost,cast,[]{})-std::fabs(under)));
    }
    std::printf("under a slab over rubble: %.3f m off at most\n",worst);
    check(worst<0.02f,"as far from it as it is, whatever lies under it");
}
// The steel that stands out of the edge of a slab which lies tilted (the thirteenth launch's heap): drawn, never met, 0.31 m from it.
void Steel() {
    const float turn=20.0f/57.29578f,c=std::cos(turn),s=std::sin(turn);
    const float half[3]={1.2f,0.25f,1.5f};
    const auto cast=[&](const float* a,const float* b) {      // the slab, by its own frame
        float from[3]={a[0],a[1]*c-a[2]*s,a[1]*s+a[2]*c},to[3]={b[0],b[1]*c-b[2]*s,b[1]*s+b[2]*c};
        float in=0,out=1;
        for(int k=0;k<3;++k) {
            const float d=to[k]-from[k];
            if(std::fabs(d)<1e-9f){if(std::fabs(from[k])>half[k])return -1.0f;continue;}
            const float u=(-half[k]-from[k])/d,v=(half[k]-from[k])/d;
            in=std::max(in,std::min(u,v));out=std::min(out,std::max(u,v));
        }
        return in<out ? in*Apart(a,b) : -1.0f;
    };
    const auto world=[&](float x,float y,float z,float* p) { p[0]=x;p[1]=y*c+z*s;p[2]=-y*s+z*c; };
    float old=0,now=0,off=0;
    for(int i=0;i<200;++i) {
        const float x=-1.0f+0.01f*static_cast<float>(i),y=-0.2f+0.002f*static_cast<float>(i);
        float p[3];
        world(x,y,half[2]+0.31f,p);
        const auto none=[]{};
        old=std::max(old,NearestMet(p,1e9f,1,1e9f,cast,none));        // the thirteen alone
        now=std::max(now,NearestMet(p,1e9f,1,kFlatMost,cast,none));
        world(x,y,half[2]+0.6f,p);
        off=off==0 ? NearestMet(p,1e9f,1,kFlatMost,cast,none) : std::min(off,NearestMet(p,1e9f,1,kFlatMost,cast,none));
    }
    std::printf("steel 0.31 m out of a tilted slab: %.3f by thirteen lines, %.3f by all; 0.6 m: %.3f\n",old,now,off);
    check(old>0.33f && now>=0.309f && now<0.33f,"as far as it is");       // and up to 0.98 m by thirteen out of what is left of a building: voxel_yard_test strays
    check(off>kRoughMost,"a slab drawn 0.6 m from where it is met is still too far");
    Pixel p;p.drawn=p.met=p.mine=p.torn=true;p.drawnToMet=0.32f;p.metToDrawn=0.9f;p.covered=true;     // the wall behind it, which it hides
    check(Weigh(p).kind==Weighed::rough && !Weigh(p).bare && !Weigh(p).ghost,"steel before a wall: neither is wrong");
    p.torn=false;
    check(Weigh(p).bare && Weigh(p).ghost,"on a whole wall it is");
    p.torn=true;p.drawnToMet=0.6f;
    check(Weigh(p).bare && Weigh(p).ghost,"what is drawn where nothing is hides nothing");
    p.drawnToMet=0.32f;p.covered=false;
    check(Weigh(p).ghost,"met before all that is drawn, with nothing drawn near: a ghost");
}

void Items() {
    // Seven items: three of them on one lane (bit 0), two on another, one free, one that wants both lanes and comes after 2.
    const Plan plans[]={{1,0},{2,0},{1,0},{0,0},{2,0},{1|2,1u<<2},{1,0}};
    const int length[]={3,10,2,1,1,2,4};
    constexpr int n=7;
    const auto run=[&](std::uint32_t wanted) {
        Is is[n];int left[n],begun[n],ended[n];
        for(int i=0;i<n;++i){is[i]=(wanted>>i&1) ? Is::waiting : Is::unwanted;left[i]=length[i];begun[i]=ended[i]=-1;}
        int t=0;
        for(;t<200 && !AllOver(is,n);++t) {
            StartItems([&](int i){return plans[i];},is,n);
            for(int i=0;i<n;++i)for(int j=i+1;j<n;++j)check(!(is[i]==Is::running && is[j]==Is::running && (plans[i].uses&plans[j].uses)),"two on one lane");
            for(int i=0;i<n;++i)if(is[i]==Is::running){if(begun[i]<0)begun[i]=t;if(!--left[i]){is[i]=Is::over;ended[i]=t;}}
        }
        for(int i=0;i<n;++i)check((begun[i]>=0)==((wanted>>i&1)!=0) && (begun[i]<0 || ended[i]-begun[i]==length[i]-1),"each wanted one once, the others never");
        return std::vector<int>(begun,begun+n);
    };
    const auto all=run(0x7F);
    check(all[0]==0 && all[1]==0 && all[3]==0,"what shares nothing starts together");
    check(all[2]==3 && all[4]==10 && all[5]==11,"in order on a lane; the one that wants both waits for both");
    check(all[6]==13,"a later one does not overtake the one that waits for the lane");
    const auto some=run(0x60);
    check(some[5]==0 && some[6]==2,"what it is after was not asked for");
    check(run(0)[0]==-1,"nothing wanted, nothing run");
}
// A round foot beside something higher: borne by its edge, he stands over the middle, and that is no gap; he hangs when he is over that too.
void Footing_() {
    const auto beside=[](float at,float up) { return [=](float x,float,float* y) { *y=x>at ? up : 0;return true; }; };
    check(std::fabs(BallOn(0.3f,beside(1,0.5f)))<0.001f,"on the level he stands on it");
    const float edge=BallOn(0.3f,beside(0.25f,0.3f));
    check(edge>0.1f && edge<0.3f,"what is higher right beside him bears him");
    check(std::fabs(BallOn(0.3f,beside(0.31f,0.5f)))<0.001f,"what he does not reach does not");
    check(BallOn(0.3f,[](float,float,float*){return false;})<-1e8f,"nothing under him");
}
// Another way to look at a place: not the one it was missed from, not through what stands about it.
void Elsewhere() {
    const float place[3]={10,1,5},from[3]={0,0.3f,-0.954f};
    const auto open=[](const float*,const float*) { return -1.0f; };
    float was[3]={};
    for(int n=0;n<3;++n) {
        float eye[3];
        check(AgainFrom(place,from,n,eye,open) && std::fabs(Apart(eye,place)-4.5f)<0.001f,"free: from four metres and a half");
        const float along=((eye[0]-place[0])*from[0]+(eye[1]-place[1])*from[1]+(eye[2]-place[2])*from[2])/4.5f;
        check(along<=0.9f && (n==0 || Apart(eye,was)>1),"another way each time, none the one it was missed from");
        std::copy_n(eye,3,was);
    }
    float eye[3];
    check(AgainFrom(place,from,0,eye,[](const float* a,const float* b) { return b[0]>a[0]+0.1f ? -1.0f : 1.0f; }) && eye[0]>place[0],"only where it is free");
    check(!AgainFrom(place,from,0,eye,[](const float*,const float*) { return 1.0f; }),"walled in: from nowhere");
}
// The same place wherever the world's origin is: the game's own floats put it on the screen, the picture back in the world.
void AwayFromTheOrigin() {
    const float c=std::cos(0.6f),s=std::sin(0.6f),zn=0.1f,zf=20000,q=zf/(zf-zn),proj[16]={1.2f,0,0,0, 0,2.1f,0,0, 0,0,q,1, 0,0,-q*zn,0};
    for(const float far_:{0.0f,250.0f,4358.0f,-4358.0f}) {
        const float eye[3]={far_,6,far_*0.1f-20};
        float view[16]={c,0,s,0, 0,1,0,0, -s,0,c,0, 0,0,0,1};
        for(int k=0;k<3;++k)view[12+k]=-(eye[0]*view[k]+eye[1]*view[4+k]+eye[2]*view[8+k]);
        DepthPicture d;
        d.wide=1920;d.high=1080;d.port[2]=1920;d.port[3]=1080;
        float e[3],worst=0;
        check(d.Take(view,proj) && d.Eye(e) && Apart(e,eye)<0.003f,"the eye, far from the origin");
        for(int i=0;i<200;++i) {
            const float away=5+static_cast<float>(i%20),v[4]={away*(static_cast<float>(i%7)-3)*0.1f,away*(static_cast<float>(i%5)-2)*0.1f,away,1};
            float p[3],l[4]={},w[4]={},back[3];
            for(int k=0;k<3;++k)p[k]=eye[k]+v[0]*view[4*k]+v[1]*view[4*k+1]+v[2]*view[4*k+2];
            for(int k=0;k<4;++k)l[k]=p[0]*view[k]+p[1]*view[4+k]+p[2]*view[8+k]+view[12+k];
            for(int k=0;k<4;++k)w[k]=l[0]*proj[k]+l[1]*proj[4+k]+l[2]*proj[8+k]+l[3]*proj[12+k];
            double x=0,y=0;
            if(!d.Pixel(p,&x,&y) || std::fabs(x-((w[0]/w[3]+1)/2*1920-0.5))>0.05 || std::fabs(y-((1-w[1]/w[3])/2*1080-0.5))>0.05)worst=9;
            if(d.At((w[0]/w[3]+1)/2*1920-0.5,(1-w[1]/w[3])/2*1080-0.5,w[2]/w[3],back))worst=(std::max)(worst,Apart(p,back));else worst=9;
        }
        check(worst<0.005f,"what is drawn is where it is, however far the origin");
    }
}
// Along a wall seen nearly edge on a pixel's middle says little; a wall in another place is in another place through all of it.
void EdgeOn() {
    DepthPicture d;
    d.wide=640;d.high=360;d.port[2]=640;d.port[3]=360;
    const float zn=0.1f,zf=2000,q=zf/(zf-zn),view[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1},proj[16]={4,0,0,0, 0,7,0,0, 0,0,q,1, 0,0,-q*zn,0},eye[3]={0,0,0};
    d.Take(view,proj);
    // A wall at x=10 from z=80 to 120, met at x=10+off; seen from the origin, nearly along it.
    const auto ray=[&](double x,double y,float at,float* p) {
        float a[3];
        if(!d.At(x,y,0.5,a) || !(a[0]>0))return false;
        const float t=at/a[0];
        for(int k=0;k<3;++k)p[k]=a[k]*t;
        return p[2]>=80 && p[2]<=120;
    };
    for(int y=0;y<d.high;++y)for(int x=0;x<d.wide;++x){float p[3];d.depth.push_back(ray(x+0.4,y,10,p) ? q-q*zn/p[2] : 1.0f);}       // drawn through elsewhere in the pixel
    int rays=0,straight=0,right=0,apart=0;
    for(int y=100;y<260;y+=7)for(int x=0;x<d.wide;++x)for(const float off:{0.0f,0.3f}) {
        float p[3];
        if(!ray(x,y,10+off,p) || p[2]<82 || p[2]>118)continue;
        const float got=MetToDrawn(d,x,y,eye,p,1,0.15f,[&](double dx,double dy,float* out) { return ray(x+dx,y+dy,10+off,out); });
        if(off==0){++rays;straight+=NearestDrawn(d,x,y,eye,p,1)>0.15f;right+=got<=0.15f;}else apart+=got<=0.15f;
    }
    check(rays>20 && straight>0 && right==rays,"a wall where it is drawn, edge on");
    check(!apart,"one beside where it is drawn is told through any part of the pixel");
}
// What is in a wall, by its own shape and not by the box about it.
void Turned() {
    Extent own,plate;
    const float low[3]={-1.65f,-0.5f,-3.4f},high[3]={1.65f,0.5f,3.4f},pl[3]={-3,0,0},ph[3]={3,12,0.5f};
    own.Add(low,high);plate.Add(pl,ph);
    const auto at=[&](float turn,float x,float z) {
        const float c=std::cos(turn),s=std::sin(turn);
        const float body[16]={c,0,-s,0, 0,1,0,0, s,0,c,0, x,1,z,1};
        return Deep(Turn(own,body),plate);
    };
    check(std::fabs(at(0,0,-3.4f))<1e-4f && std::fabs(at(0,0,-3.2f)-0.2f)<1e-4f && at(0,0,-4)<-0.5f,"straight at it: how far its front is in");
    // Turned by 45 degrees round the wall's end: the box about it is metres in, itself not at all.
    const float turn=0.7854f;
    check(at(turn,5.4f,0)<0 && at(turn,0,-3)>0.5f,"round the end of it");
    check(std::fabs(at(turn,0,-(1.65f+3.4f)*std::sin(turn)))<0.01f,"a corner that touches");
}
// A wall at z=20 with a hole, a floor of the sky behind it, seen from the origin with a slight turn: depth and back.
void Depths() {
    const float c=std::cos(0.2f),s=std::sin(0.2f),zn=0.1f,zf=2000;
    const float eye[3]={3,5,-2};
    // view: row vectors, the eye taken off first, then a turn about y; projection: x right, z ahead, 0..1.
    float view[16]={c,0,s,0, 0,1,0,0, -s,0,c,0, 0,0,0,1};
    for(int k=0;k<3;++k)view[12+k]=-(eye[0]*view[k]+eye[1]*view[4+k]+eye[2]*view[8+k]);
    const float q=zf/(zf-zn),proj[16]={1,0,0,0, 0,1.6f,0,0, 0,0,q,1, 0,0,-q*zn,0};
    double both[16];
    for(int i=0;i<4;++i)for(int j=0;j<4;++j){both[4*i+j]=0;for(int k=0;k<4;++k)both[4*i+j]+=static_cast<double>(view[4*i+k])*proj[4*k+j];}
    DepthPicture d;
    d.wide=320;d.high=200;d.port[2]=320;d.port[3]=200;d.depth.assign(320*200,1.0f);
    check(d.Take(view,proj),"it can be undone");
    float at[3];
    check(d.Eye(at) && Apart(at,eye)<1e-2f,"the eye");
    const auto holed=[](const float* p){return p[0]>-1 && p[0]<1 && p[1]>4 && p[1]<6;};
    for(int y=0;y<200;++y)for(int x=0;x<320;++x) {
        float a[3];
        if(!d.At(x,y,0.5f,a))continue;
        const float t=(20-eye[2])/(a[2]-eye[2]);
        const float p[3]={eye[0]+(a[0]-eye[0])*t,eye[1]+(a[1]-eye[1])*t,20};
        if(t<0 || holed(p))continue;
        double w[4];
        for(int k=0;k<4;++k)w[k]=p[0]*both[k]+p[1]*both[4+k]+p[2]*both[8+k]+both[12+k];
        d.depth[static_cast<std::size_t>(y*320+x)]=static_cast<float>(w[2]/w[3]);
    }
    int walls=0,holes=0,wrong=0;
    for(int y=5;y<195;y+=7)for(int x=5;x<315;x+=7) {
        float p[3],a[3];
        d.At(x,y,0.5f,a);
        const float t=(20-eye[2])/(a[2]-eye[2]);
        const float hit[3]={eye[0]+(a[0]-eye[0])*t,eye[1]+(a[1]-eye[1])*t,20};
        const bool drawn=d.Drawn(x,y,p) && p[2]<100;
        if(holed(hit)) {
            ++holes;
            const float edge=(std::min)({hit[0]+1,1-hit[0],hit[1]-4,6-hit[1]});
            const float off=NearestDrawn(d,x,y,eye,hit,0.8f);
            wrong+=drawn || off<edge-0.02f || (edge<0.5f && off>edge+0.35f);
        } else {++walls;wrong+=!drawn || std::fabs(p[2]-20)>0.02f || NearestDrawn(d,x,y,eye,hit,0.5f)>0.02f;}
    }
    check(walls>200 && holes>3 && !wrong,"the wall where it is, the hole as far from it as its edge");
    const float low[3]={-1,-1,5},high[3]={1,1,7},from[3]={0,0,0},dir[3]={0,0,1},off[3]={1,0,0};
    float in,out;
    check(Within(from,dir,low,high,&in,&out) && in==5 && out==7 && !Within(from,off,low,high,&in,&out),"the part of a ray in a box");
}
// A wall 18 m away in a picture as fine as the game's, of which only what begins half a metre beside the place asked for is drawn, or a
// strip two centimetres wide: found, as far off as it is.
void Beside() {
    const float zn=0.1f,q=2000/(2000-zn),eye[3]={0,0,0},p[3]={0,0,18},fine=1.0f/2560;
    const float view[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1},proj[16]={2/(1400*fine),0,0,0, 0,2/(300*fine),0,0, 0,0,q,1, 0,0,-q*zn,0};
    for(const auto& [from,to]:{std::pair{0.47f,9.0f},std::pair{0.30f,0.32f},std::pair{0.01f,9.0f}}) {
        DepthPicture d;
        d.wide=1400;d.high=300;d.port[2]=1400;d.port[3]=300;
        check(d.Take(view,proj),"it can be undone");
        for(int y=0;y<300;++y)for(int x=0;x<1400;++x){const float at=(static_cast<float>(x)+0.5f-700)*fine*18;d.depth.push_back(at>from && at<to ? q-q*zn/18 : 1.0f);}
        check(std::fabs(NearestDrawn(d,700,150,eye,p,1)-from)<0.015f,"the nearest there is, however many pixels away");
    }
    // The same 58 m away, as far from the world's origin as the testing ground's blocks stand: two neighbouring pixels' rays are told apart by
    // less than what a float there is good for, a hand's breadth from the eye.
    int wrong=0;
    for(int i=0;i<40;++i) {
        const float off=0.47f,far_=58,there[3]={-4326.0f+0.013f*static_cast<float>(i),19.8f,189.5f};
        float moved[16];std::memcpy(moved,view,sizeof moved);
        for(int k=0;k<3;++k)moved[12+k]=-there[k];
        DepthPicture d;
        d.wide=1400;d.high=300;d.port[2]=1400;d.port[3]=300;
        d.Take(moved,proj);
        for(int y=0;y<300;++y)for(int x=0;x<1400;++x)d.depth.push_back((static_cast<float>(x)+0.5f-700)*fine*far_>off ? q-q*zn/far_ : 1.0f);
        const float at[3]={there[0],there[1],there[2]+far_};
        wrong+=std::fabs(NearestDrawn(d,700,150,there,at,1)-off)>0.04f;
    }
    if(wrong)std::printf("  %d of 40 places\n",wrong);
    check(wrong==0,"the nearest there is, far from the world's origin");
}
// Whose a long frame can have been.
void LongFrames() {
    using State=crew::threadwatch::Is;using crew::threadwatch::Look;
    const auto look=[](bool at,State game,State worker,State render) { Look l;l.at=at;l.game=game;l.worker=worker;l.render=render;return l; };
    FrameWas f;
    f.See(look(false,State::kWait,State::kWait,State::kReady),4);                 // nobody of ours about, the render thread without a processor
    f.See(look(true,State::kWait,State::kReady,State::kReady),4);                 // our worker has none either, and nobody is at a lock
    f.See(look(false,State::kLock,State::kWait,State::kWait),4);                  // a lock that no worker of ours can hold
    check(f.kept==8 && f.Ours()==0 && f.unseen==0,"not ours");
    check(f.wait==4 && f.busy && f.Unsure()==4,"what both stood for is not told from ours while we have something under way");
    f=FrameWas{};
    f.See(look(false,State::kWait,State::kWait,State::kRun),4);
    f.See(look(false,State::kRun,State::kWait,State::kReady),4);
    f.own=0.5;
    check(f.run==8 && f.kept==0 && f.wait==0 && !f.busy && f.Ours()==0.5,"one of them works, and what of it is ours is measured by itself");
    f=FrameWas{};
    f.See(look(true,State::kReady,State::kRun,State::kWait),4);                   // ours has the processor
    f.See(look(true,State::kLock,State::kReady,State::kWait),4);                  // it may hold that lock, kept off itself
    f.See(look(true,State::kWait,State::kUnknown,State::kWait),4);
    f.See(look(true,State::kRun,State::kRun,State::kWait),4);
    check(f.held==8 && f.kept==0 && f.wait==4 && f.run==4 && f.Unsure()==4,"our worker keeps them off where they want a lock or its processor, and nowhere else");
    f=FrameWas{};
    f.See(look(false,State::kWait,State::kWait,State::kWait),60);
    f.See(look(false,State::kUnknown,State::kWait,State::kWait),4);
    f.See(look(false,State::kWait,State::kWait,State::kUnknown),4);
    check(f.unseen==68 && f.kept==0 && f.wait==0 && f.Unsure()==68,"what nobody saw is nobody's excuse");
    f=FrameWas{};
    f.See(look(true,State::kWait,State::kRun,State::kReady),4,0.5);               // ours was on one at both looks, and had half a millisecond of it
    f.See(look(true,State::kReady,State::kRun,State::kWait),4,9);                 // two of ours: no more than there was
    f.See(look(true,State::kLock,State::kRun,State::kWait),4,0.5);                // a lock is held off the processor as well
    check(f.held==8.5 && f.kept==3.5,"ours cannot have kept a processor from them for longer than it had one");
    check(StepCost(8,2,false)==2 && StepCost(2,8,false)==2,"a step costs what its threads worked, together, and no more than it took");
    check(StepCost(8,2,true)==8 && StepCost(8,-1,false)==8,"all of it when one of them may have waited for ours, or nobody can tell");
}
// Whose threads ran, of an answer made by hand and of the machine's own.
void Processors() {
    std::vector<unsigned char> a;
    const auto put=[&](std::size_t at,const auto& v) { std::memcpy(a.data()+at,&v,sizeof v); };
    std::size_t last=0;
    const auto process=[&](std::uint32_t pid,const wchar_t* name,std::initializer_list<std::array<std::uint32_t,3>> threads) {     // id, priority, state
        const std::size_t at=a.size(),letters=std::wcslen(name);
        if(at)put(last,static_cast<std::uint32_t>(at-last));
        last=at;
        a.resize(at+0x100+threads.size()*0x50+letters*2+8);
        put(at+4,static_cast<std::uint32_t>(threads.size()));put(at+0x38,static_cast<std::uint16_t>(letters*2));put(at+0x40,std::uint64_t{at+0x100+threads.size()*0x50});
        put(at+0x50,std::uint64_t{pid});
        std::memcpy(a.data()+at+0x100+threads.size()*0x50,name,letters*2);
        std::size_t t=at+0x100;
        for(const auto& x:threads){put(t+0x28,std::uint64_t{pid});put(t+0x30,std::uint64_t{x[0]});put(t+0x38,x[1]);put(t+0x44,x[2]);t+=0x50;}
    };
    process(0,L"",{{0,0,2},{0,0,2}});
    process(40,L"game.exe",{{41,6,2},{42,6,1},{43,15,2},{44,6,2}});
    process(50,L"a b,c.exe",{{51,8,5},{52,8,2}});
    process(60,L"cl.exe",{{61,4,2},{62,10,2},{63,4,1}});
    process(70,L"quiet.exe",{{71,8,5}});
    for(std::size_t at=0;;) {                    // the names' places, now that the answer stays where it is
        std::uint64_t name;std::memcpy(&name,a.data()+at+0x40,8);
        put(at+0x40,name+reinterpret_cast<std::uintptr_t>(a.data()));
        std::uint32_t next;std::memcpy(&next,a.data()+at,4);
        if(!next)break;
        at+=next;
    }
    const Taken t=WhoRuns(a.data(),a.size(),40,{43u});
    check(t.mine==2 && t.others==3 && t.named==2,"those that ran, without the idle ones and the one that asks");
    check(t.starved==1 && t.highest==6,"the game's that stood ready without one, not another program's");
    check(WhoRuns(a.data(),a.size(),40,{42u,43u}).starved==0,"nor the probe's own");
    check(!std::strcmp(t.most[0].name,"cl.exe") && t.most[0].threads==2 && t.most[0].priority==10 && !std::strcmp(t.most[1].name,"a_b_c.exe") && t.most[1].threads==1,"who the others were");
    check(WhoRuns(a.data(),0x80,40,{43u}).others==0 && WhoRuns(a.data(),a.size()-0x120,40,{43u}).named<=2,"cut short");
    // The machine's: this thread runs, and is this process's.
    using QueryFn=LONG(NTAPI*)(int,void*,ULONG,ULONG*);
    const auto query=reinterpret_cast<QueryFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQuerySystemInformation")));
    std::vector<unsigned char> real(8u<<20);
    ULONG got=0;
    const bool answered=query && query(5,real.data(),static_cast<ULONG>(real.size()),&got)>=0;
    const Taken now=WhoRuns(real.data(),got,GetCurrentProcessId(),{}),mine=WhoRuns(real.data(),got,GetCurrentProcessId(),{GetCurrentThreadId()});
    check(answered && now.mine>=1 && mine.mine==now.mine-1,"the machine's own answer has this thread on a processor");
    // Who had them for how long: this process, by the same count the system keeps of it.
    const auto had=WhatRan(real.data(),got);
    const auto self=std::find_if(had.begin(),had.end(),[](const Had& h){return h.pid==GetCurrentProcessId();});
    FILETIME made{},gone{},kernel{},user{};GetProcessTimes(GetCurrentProcess(),&made,&gone,&kernel,&user);
    check(self!=had.end() && self->made==((static_cast<std::uint64_t>(made.dwHighDateTime)<<32)|made.dwLowDateTime) && self->name[0],"this process is in it, as it began");
    const auto had_=[](std::uint64_t pid,std::uint64_t made_,std::uint64_t ticks,const char* name){Had h;h.pid=pid;h.made=made_;h.ran=ticks;strcpy_s(h.name,name);return h;};
    const std::vector<Had> was{had_(1,5,1000000,"scan"),had_(2,5,70000,"game"),had_(3,5,500000,"idles"),had_(4,5,9000000,"old")};
    const std::vector<Had> then{had_(1,5,1300000,"scan"),had_(2,5,900000,"game"),had_(3,5,500000,"idles"),had_(4,6,100000,"cl"),had_(9,7,100000,"cl")};
    const auto shares=Shares(was,then,2,10);         // 10 ms: 100000 of them to a processor
    check(shares.size()==2 && !std::strcmp(shares[0].name,"scan") && std::fabs(shares[0].cores-3)<1e-9 && !std::strcmp(shares[1].name,"cl") && std::fabs(shares[1].cores-2)<1e-9,
          "all of a name together, one that began since from nothing, without the game and who did nothing");
    check(Shares({},then,2,10).empty(),"nothing to hold it against");
}
// A frame that others held up: the processors full, others on them, and one of the game's threads ready without one.
void Robberies() {
    using crew::threadwatch::Is;using crew::threadwatch::Look;
    const auto look=[](Is game,Is render,Is worker=Is::kWait){Look l;l.at=true;l.game=game;l.render=render;l.worker=worker;return l;};
    const auto of=[](const Look& a,const Look& b,double idled=1,double ours=8,bool starved=false,double inStep=0) { Robbed r;r.See(a,b,idled,ours,4,4,inStep,16,starved);return r; };
    const Look ready=look(Is::kWait,Is::kReady),waits=look(Is::kWait,Is::kWait),runs=look(Is::kRun,Is::kReady);
    check(of(ready,ready).two==4 && of(ready,ready).third==0,"ready and none to be had");
    check(of(ready,waits).two==0 && of(runs,ready).two==0,"at one look only");
    check(of(ready,ready,4).two==0 && of(ready,ready,4).full==0,"one of them idled");
    check(of(ready,ready,1,60).two==0,"the game's own had them");
    check(of(ready,ready,-1).ms==0,"nothing counted");
    check(of(look(Is::kWait,Is::kReady,Is::kRun),ready).two==0,"a worker of ours was on one");
    check(of(waits,waits).third==0 && of(waits,waits,1,8,true).third==4,"both wait, and one of the game's has none");
    check(of(waits,waits,1,8,true,3).step==3 && of(ready,ready,1,8,false,9).step==4,"in the physics' step");
    Robbed half;half.See(ready,ready,2,8,4,1,0,16,false);
    check(half.two==1 && half.idle==0.5 && half.mine==2 && half.ms==1,"what of it is in the frame");
}
void Weighing() {
    const auto is=[](const Pixel& p,Weighed::Kind kind,bool bare,bool ghost) { const Weighed w=Weigh(p);return w.kind==kind && w.bare==bare && w.ghost==ghost; };
    using W=Weighed;
    Pixel wall;wall.drawn=wall.met=wall.mine=true;
    check(is(wall,W::flat,false,false),"drawn and met");
    Pixel off=wall;off.drawnToMet=off.metToDrawn=0.03f;
    check(is(off,W::flat,false,false) && Weigh(off).apart==0.03f,"a whole wall 3 cm off is a whole wall 3 cm off, not a break");
    off.drawnToMet=0.4f;
    check(is(off,W::flat,true,false),"and is none however far it is off");
    off.torn=true;
    check(is(off,W::rough,false,false),"as much at a break");
    // Seen, and nothing stops a hand there: a wall of the building, or a block that fell (all of it a break).
    Pixel bare;bare.drawn=true;bare.drawnToMet=9;
    check(is(bare,W::flat,true,false),"seen, not met");
    bare.torn=true;
    check(is(bare,W::rough,true,false),"nor at a break");
    bare.met=true;                               // the ray goes on to somebody else's
    check(is(bare,W::rough,true,false),"nor before another's");
    Pixel ghost;ghost.met=ghost.mine=true;ghost.metToDrawn=9;
    check(is(ghost,W::flat,false,true),"met, not seen");
    ghost.drawn=ghost.ground=true;ghost.drawnToMet=9;
    check(is(ghost,W::flat,false,true),"met before the ground that is seen");
    Pixel theirs;theirs.drawn=theirs.met=true;
    check(is(theirs,W::other,false,false),"another's, both ways");
    theirs.met=false;
    check(is(theirs,W::other,false,false),"another's beside the ray");
    Pixel edge;edge.drawn=edge.mine=true;edge.drawnToMet=0.1f;
    check(is(edge,W::flat,false,false) && Weigh(edge).apart==0.1f,"the building's own, past its edge");
    Pixel none;
    check(is(none,W::open,false,false),"nothing there");
    none.drawn=none.ground=true;none.drawnToMet=9;
    check(is(none,W::open,false,false),"the ground");
    Pixel hid=ghost;hid.before=true;
    check(is(hid,W::other,false,false),"behind something");
}
}  // namespace
// Under a floor, a heap and a block that lies on it, all of the building's; what somebody else put there is where the way down ends.
void Under() {
    struct H { float point[3]{};int whose=0; };
    const std::pair<float,int> layers[]={{1.8f,1},{1.3f,1},{0.8f,1},{0.0f,0},{-3.0f,0}};
    const auto cast=[&](float from,H* h) { for(const auto& [y,whose]:layers)if(y<from){h->point[1]=y;h->whose=whose;return true;}return false; };
    const auto ours=[](const H& h) { return h.whose==1; };
    check(GroundBelow<H>(2.3f,cast,ours)==0.0f && GroundBelow<H>(1.0f,cast,ours)==0.0f,"the ground is under what is the building's");
    check(GroundBelow<H>(2.3f,cast,[](const H&) { return false; })==1.8f,"and not under what is not");
    check(GroundBelow<H>(2.3f,cast,[](const H&) { return true; })==-10000.0f,"none under it at all");
    const auto thin=[](float from,H* h) { for(const auto& [y,whose]:{std::pair<float,int>{0.03f,1},{0.0f,0}})if(y<from){h->point[1]=y;h->whose=whose;return true;}return false; };
    check(GroundBelow<H>(2.3f,thin,ours)==0.0f,"nor is it missed under 3 cm of it");
    int asked=0;
    check(GroundBelow<H>(5,[&](float from,H* h) { ++asked;h->point[1]=from;return true; },[](const H&) { return true; })==-10000.0f && asked==kThroughMost,"it ends");
}
// Wherever a wall or a column of the lowest storey stands, one of the blows is near; round its edge alone, its middle was never met.
void Feet() {
    double most=0;
    for(int i=0;i<=40;++i)for(int j=0;j<=40;++j) {
        double least=9;
        for(int k=0;k<kFootAims;++k){const FootAim a=FootAimAt(k);least=std::min(least,std::hypot(a.x-i/40.0,a.z-j/40.0));}
        most=std::max(most,least);
    }
    check(most<0.18,"every part of its foot is within a quarter of its width of a blow");
    for(int k=0;k<kFootAims;++k){const FootAim a=FootAimAt(k),b=FootAimAt(k+kFootAims);check(a.x==b.x && a.z==b.z,"and again");}
}
// Whatever way a block lies there is a place on it, and a box brought straight down on that place says whether it bears it.
void Spots() {
    for(const float turn:{0.0f,15.0f,28.0f,40.0f})for(const bool roofed:{false,true})for(const bool bears:{true,false}) {
        const float w=turn/57.29578f,c=std::cos(w),s=std::sin(w);
        // A slab 5 x 5 m and 0.5 m thick, turned about x, its lowest edge on the ground; perhaps a floor a metre over its top.
        const auto top=[&](float z) { return 0.5f*c+(z+2.5f*c)*s/c; };
        Extent e;
        const float low[3]={-2.5f,0,-2.5f*c-0.5f*s},high[3]={2.5f,0.5f*c+5*s,2.5f*c};
        e.Add(low,high);
        const float over_=high[1]+1;
        const auto first=[&](float x,float from,float z,float to,float* y) {
            if(roofed && from>over_+0.2f){*y=over_+0.2f;return false;}
            *y=top(z);
            return std::fabs(x)<=2.5f && z>=low[2]+0.5f*s && z<=high[2]-0.01f && *y<=from && *y>=to;
        };
        Spot at;float over=-1;SpotSeen seen;
        const auto find=[&](float most) { at=Spot{};over=-1;seen=SpotSeen{};return FindSpot(e,0.3f,most,0.4f,first,[](float,float,float){return 0.0f;},[&](const float* p){return !roofed || over_-p[1]>0.5f;},&at,&over,&seen); };
        const bool level=find(0.1f);
        check(level==(turn<18),"a level place is a matter of how it lies");
        check(find(0.3f) && seen.met>0,"a place is not");
        // Brought straight down: borne by its lowest corner's side of the slope, turned to lie on it, or through.
        PutDown p;p.surface=at.low;
        const float rest=top(at.at[2]);           // its middle comes to lie half its side square to the slope over this
        float y=at.at[1]+0.1f+0.15f,v=0;
        for(int i=0;i<180 && !p.Over();++i) {
            v+=14.7f/60;y-=v/60;
            const float middle=rest+0.15f/c;
            const float reach=0.15f*(c+s)+0.02f;     // from its middle to its lowest corner
            if(bears && y<middle){y=middle;v=0;}
            if(!bears && y<0.15f){y=0.15f;v=0;}
            p.See(y-reach,0,y-middle);
        }
        check(bears ? p.On() && !p.through : p.through && !p.On(),"and there it says whether it is borne");
    }
}
// vxrun23's block: level at 1.124 m, and up out of it a wall 5 cm thick and 0.47 m high, between the five places that were looked at.
void Uneven() {
    Extent e;
    const float low[3]={-1,0,-1},high[3]={1,1.6f,1};
    e.Add(low,high);
    for(const float thick:{0.03f,0.05f,0.12f})for(const float turn:{0.0f,30.0f,45.0f}) {
        const float w=turn/57.29578f,c=std::cos(w),s=std::sin(w);
        // Walls every 0.44 m: of 25 places across, those that are clear are few, and every other is between a middle and a side of some.
        const auto top=[&](float x,float z) { const float u=(x*c+z*s)/0.44f,off=std::fabs(u-std::round(u))*0.44f;return off<=thick/2 ? 1.6f : 1.124f; };
        const auto first=[&](float x,float from,float z,float,float* y) { *y=top(x,z);return std::fabs(x)<=1 && std::fabs(z)<=1 && *y<=from; };
        Spot at;float over=-1;SpotSeen seen;
        const bool some=FindSpot(e,0.3f,0.16f,0.4f,first,[](float,float,float){return 0.0f;},[](const float*){return true;},&at,&over,&seen);
        float most=0;
        for(int i=0;some && i<61*61;++i)most=std::max(most,top(at.at[0]+(static_cast<float>(i%61)/30-1)*0.15f,at.at[2]+(static_cast<float>(i/61)/30-1)*0.15f));
        check(seen.level>0 && (!some || most<1.13f),"nothing stands up under what is put there");
        check(some || turn>0 || thick>0.1f,"and between two walls there is room");
    }
}
// Asked for as soon as enough is in the air; not before; and at last for what there is.
void Asking() {
    MoveAsk a;
    check(!a.Due(0,60,false) && !a.Due(MoveAsk::kMoving-1,61,false),"too little is on its way down");
    check(a.Due(MoveAsk::kMoving,62,false) && !a.Due(9,63,false),"enough: once");
    MoveAsk b;
    check(!b.Due(0,100,true) && b.Due(1,101,true),"the last house gone: any that moves");
    MoveAsk c;
    check(!c.Due(0,MoveAsk::kLongest-1,true) && c.Due(0,MoveAsk::kLongest,true),"in the end asked all the same, and said so");
}
// A wall of the building's model, and a branch before it that the wind moves.
void Whose() {
    ModelFaces wall;
    check(!wall.Any(),"nothing yet");
    wall.Take({0,0,0, 10,0,0, 10,8,0,  0,0,0, 10,8,0, 0,8,0});
    const float on[3]={3.3f,5.1f,0.04f},off[3]={3.3f,5.1f,0.06f},edge[3]={10.03f,4,0},past[3]={10.06f,4,0},inner[3]={5,4,0};
    check(wall.Any() && wall.Near(on) && wall.Near(edge) && wall.Near(inner),"on the wall, at its edge, on the seam of its triangles");
    check(!wall.Near(off) && !wall.Near(past),"5 cm off it is not");
    const float low[3]={0,0,0},high[3]={10,8,0};
    std::vector<float> m={0,0,0, 10,0,0, 10,8,0,  0,0,0, 10,8,0, 0,8,0};
    check(OfThatSize(m,low,high),"its own model is of its size");
    m[3]=12.9f;check(OfThatSize(m,low,high),"one with a sign on its wall too");
    m[3]=13.1f;check(!OfThatSize(m,low,high),"one that is wider is not");
    for(float& v:m)v*=256;
    check(!OfThatSize(m,low,high),"nor one in 1/256 m");
    m.assign(9,1.0f);check(!OfThatSize(m,low,high),"nor a splinter of it");
    m={0,0,0, 10,0,0, 10,8,0};m[4]=std::numeric_limits<float>::quiet_NaN();check(!OfThatSize(m,low,high),"nor what is no number");
    m.pop_back();check(!OfThatSize(m,low,high) && !OfThatSize({},low,high),"nor half a triangle, nor none");
    {   // A roof over a floor: from above the floor was not to be seen, from beside it was; a wall's own place is no wall before itself.
        ModelFaces house;
        house.Take({0,3,0, 10,3,0, 10,3,10,  0,3,0, 10,3,10, 0,3,10,  0,0,0, 10,0,0, 10,0,10,  0,0,0, 10,0,10, 0,0,10});
        const float above[3]={5,20,4},beside[3]={-20,2,5},floor[3]={5,0.02f,5},roof[3]={5,3,5},rim[3]={0.5f,3.04f,2};
        check(!house.Seen(above,floor) && house.Seen(beside,floor),"a floor the roof was over");
        check(house.Seen(above,roof) && house.Seen(above,rim),"the roof itself");
        const float brink[3]={0.2f,3,5};
        check(house.Broad(roof,1) && !house.Broad(brink,1) && !house.Broad(roof,0),"a face, but not at its brink, nor one that looks another way");
        ModelFaces ledge;
        ledge.Take({0,1,0, 20,1,0, 20,1,0.4f,  0,1,0, 20,1,0.4f, 0,1,0.4f});
        const float on_[3]={10,1,0.2f};
        check(ledge.Near(on_) && !ledge.Broad(on_,1),"a ledge along a wall is none, however long");
    }
    {   // A flight asked for after another that is over: over when it is, not at once.
        Flight f;
        check(!f.Over(true),"none asked for: a photo's word is not a flight's");
        f.Ask();check(!f.Over(false) && f.Over(true),"over when the driver says so");
        check(!f.Over(true),"once");
        f.Ask();check(!f.Over(false),"the next one is not over with the last one's");
    }
    Strangers others;
    check(!others.Near(off),"nobody's before");
    for(int i=0;i<=20;++i){const float p[3]={static_cast<float>(i)*0.1f,4,-0.7f};others.Add(p);}
    const float swung[3]={1.2f,4.3f,-0.45f},away[3]={1.2f,6,-0.7f},beyond[3]={4,4,-0.7f};
    check(others.Near(swung),"a branch a foot from where it was is the same one");
    check(!others.Near(away) && !others.Near(beyond),"what hangs in the air elsewhere is the building's to answer for");
}
void Facing() {
    const float p[3]={1,2,3},east[3]={2,2,3},south[3]={1,2,4},above[3]={5,9,-3},below[3]={5,-9,-3};
    float n[3];
    FaceTo(above,p,east,south,n);check(n[1]>0 && n[0]==0 && n[2]==0,"a roof seen from above looks up");
    FaceTo(above,p,south,east,n);check(n[1]>0,"whichever way round its places are given");
    FaceTo(below,p,east,south,n);check(n[1]<0,"a ceiling seen from below looks down");
}
int main() {
    Rays();Depths();AwayFromTheOrigin();EdgeOn();Turned();Weighing();Beside();Whose();Under();Feet();Processors();Robberies();LongFrames();Boxes();Reach();Pushing();Walking();Meetings();Bodies();PuttingDown();Sloping();Spots();Uneven();Asking();Footing_();Elsewhere();Steel();Pocket();Items();Facing();
    std::printf(bad ? "voxel probe logic: %d checks, %d bad\n" : "voxel probe logic: %d checks\n",ran,bad);
    return bad ? 1 : 0;
}
