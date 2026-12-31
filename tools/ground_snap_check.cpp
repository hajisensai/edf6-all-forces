// The plugin's ground finders (src/ground_snap.h Find / Correct / Over / Height) and the ground ray past the moving bodies
// (src/map_floor.h FixedHit, as heli.cpp MapGroundRay / MapGroundNear drive it) offline, on a made-up world of flat
// floors: a spot to stand on near a height (dry, open over it), a soldier in the floor lifted onto it but not through a
// bridge over them and not from under the terrain's support bodies, a spawn point raised / put over the ground, and a
// ragdoll (a moving body on the map layers) neither taken for the ground nor for a floor under a soldier sunk in it.
//   cmake --build build --target ground_snap_check && build\ground_snap_check.exe
// <Windows.h> first, as in every plugin file: its empty `near` / `far` macros must not break the finders.
#include <Windows.h>
#include "../src/ground_snap.h"
#include "../src/map_floor.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {
int fails=0,checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){std::printf("FAIL %s\n",what);++fails;}
}

// A floor at height `y` over all of x, z (two-sided, as the map's triangles), of body `body` (moving: a ragdoll).
struct Floor { float y; std::uint32_t body; bool moving; bool parked=false; };
std::vector<Floor> world;

// The nearest floor a->b crosses (a start on a floor sees it): metres, the point, its normal (up: the triangle's own),
// its body; < 0 with none.
float WorldRay(const float* a,const float* b,float* hit,float* normal,std::uint32_t* body) {
    const float d[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
    const float len=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
    if(std::fabs(d[1])<1e-9f)return -1.0f;
    float best=2.0f;const Floor* got=nullptr;
    for(const Floor& f:world) {
        const float t=(f.y-a[1])/d[1];
        if(t>=0.0f && t<=1.0f && t<best){best=t;got=&f;}
    }
    if(!got)return -1.0f;
    for(int i=0;i<3;++i)hit[i]=a[i]+d[i]*best;
    if(normal){normal[0]=0.0f;normal[1]=1.0f;normal[2]=0.0f;}
    if(body)*body=got->body;
    return best*len;
}
mapfloor::Body KindOf(std::uint32_t body) {
    for(const Floor& f:world)if(f.body==body)return f.moving ? mapfloor::Body::moving : mapfloor::Body::fixed;
    return mapfloor::Body::unknown;
}
// MapRay: the first hit of anything. MapFixedRay / MapGroundRay: past the moving bodies (map_floor.h FixedHit).
float PlainRay(const float* a,const float* b,float* hit) { return WorldRay(a,b,hit,nullptr,nullptr); }
float PlainHit(const float* a,const float* b,float* hit,float* normal) { return WorldRay(a,b,hit,normal,nullptr); }
float GroundHit(const float* a,const float* b,float* hit,float* normal) {
    const auto kind=[](std::uint32_t id) {
        for(const Floor& f:world)if(f.body==id && f.parked)return mapfloor::Body::moving;
        return KindOf(id);
    };
    return mapfloor::FixedHit(a,b,[](const float* f,const float* t,float* p,float* n,std::uint32_t* id){ return WorldRay(f,t,p,n,id); },
                              kind,hit,normal);
}
float GroundRay(const float* a,const float* b,float* hit) {
    return mapfloor::Floor(a,b,mapfloor::Normals::own,&GroundHit,hit);
}
float FixedRay(const float* a,const float* b,float* hit) {
    return mapfloor::Fixed(a,b,[](const float* f,const float* t,float* p,std::uint32_t* id){ return WorldRay(f,t,p,nullptr,id); },&KindOf,hit);
}
// MapGroundNear's walk (heli.cpp) with each hit function; no standable test here (Find's own checks are the rest).
template<class Hit>
bool NearWith(Hit hitFn,float x,float z,float y,float* h) {
    const float top[3]={x,y+4000.0f,z},bottom[3]={x,y-4000.0f,z};
    return mapfloor::Near(top,bottom,y,mapfloor::Normals::own,hitFn,h);
}
bool GroundNear(float x,float z,float y,float* h,bool) { return NearWith(&GroundHit,x,z,y,h); }

enum class Sea { unknown, land, water };
Sea sea=Sea::land;
float seaSurface=0.0f;
Sea SeaAt(float,float,float* surface) { *surface=seaSurface;return sea; }
// An obstacle (a ceiling) at `ceiling` over the spot, for Find's open-air ray; none when < -1e8.
float ceiling=-1e9f;
float OpenRay(const float* a,const float* b,float* hit) {
    if(ceiling<-1e8f || !(ceiling>=a[1] && ceiling<=b[1]))return PlainRay(a,b,hit);
    hit[0]=a[0];hit[1]=ceiling;hit[2]=a[2];return ceiling-a[1];
}
void Reset() { world.clear();sea=Sea::land;seaSurface=0.0f;ceiling=-1e9f; }
}  // namespace

int main() {
    using namespace groundsnap;
    constexpr float kWade=0.35f;   // ground_navigation.h Profile maxWaterDepth

    // Parked height fields are static bodies. Only the ground query skips them, regardless of depth.
    {
        const float start[3]={-252.5f,-24.f,220.8f},end[3]={start[0],-3024.f,start[2]};
        float hit[3]{},y=0;
        world={{-1200,1,false,true},{-1600,2,false,true},{-2000,3,false,true},{-2400,4,false,true}};
        Check(FixedRay(start,end,hit)>=0 && hit[1]==-1200,"parked blocks really are fixed");
        Check(GroundRay(start,end,hit)==-1.f,"four parked blocks leave no floor");
        Check(!GroundNear(start[0],start[2],start[1],&y,false),"near skips every parked block");
        world={{-1200,1,false,true},{-1500,2,false}};
        Check(GroundRay(start,end,hit)>=0 && hit[1]==-1500,"ground under a parked block");
        Check(GroundNear(start[0],start[2],start[1],&y,false) && y==-1500,"near finds the real ground below parking");
        world={{-2100,1,false}};
        Check(GroundRay(start,end,hit)>=0 && hit[1]==-2100,"deep real terrain has no height cutoff");
    }

    // --- Find ---
    {
        Reset();world={{0.0f,1,false},{12.0f,2,false}};   // the ground and a deck 12 m over it
        float floor=99.0f;
        Check(Find(0.0f,0.0f,1.0f,kStandHeight,kWade,&GroundNear,&SeaAt,&OpenRay,&floor) && floor==0.0f,
              "find: the floor nearest the height asked about (the ground, not the deck over it)");
        Check(Find(0.0f,0.0f,11.0f,kStandHeight,kWade,&GroundNear,&SeaAt,&OpenRay,&floor) && floor==12.0f,
              "find: asked near the deck, the deck");
        sea=Sea::water;seaSurface=0.3f;floor=99.0f;
        Check(Find(0.0f,0.0f,1.0f,kStandHeight,kWade,&GroundNear,&SeaAt,&OpenRay,&floor) && floor==0.0f,
              "find: 0.3 m of water is waded");
        seaSurface=0.5f;floor=99.0f;
        Check(!Find(0.0f,0.0f,1.0f,kStandHeight,kWade,&GroundNear,&SeaAt,&OpenRay,&floor) && floor==99.0f,
              "find: 0.5 m of water refused, the floor left untouched");
        sea=Sea::unknown;
        Check(!Find(0.0f,0.0f,1.0f,kStandHeight,kWade,&GroundNear,&SeaAt,&OpenRay,&floor),"find: no water answer is no spot");
        sea=Sea::land;ceiling=1.5f;
        Check(!Find(0.0f,0.0f,1.0f,kStandHeight,kWade,&GroundNear,&SeaAt,&OpenRay,&floor),
              "find: something 1.5 m over the floor leaves no room for a soldier");
        Check(Find(0.0f,0.0f,1.0f,1.2f,kWade,&GroundNear,&SeaAt,&OpenRay,&floor),"find: room for a 1.2 m tall thing under it");
        ceiling=-1e9f;world.clear();
        Check(!Find(0.0f,0.0f,1.0f,kStandHeight,kWade,&GroundNear,&SeaAt,&OpenRay,&floor),"find: no floor, no spot");
    }
    // --- a ragdoll is no ground (MapGroundNear's walk past the moving bodies) ---
    {
        Reset();world={{0.0f,1,false},{0.6f,7,true}};   // a ragdoll lying 0.6 m over the ground
        float h=99.0f;
        Check(NearWith(&PlainHit,0.0f,0.0f,1.0f,&h) && std::fabs(h-0.6f)<1e-2f,"near (old hit): the ragdoll taken for the ground");
        h=99.0f;
        Check(NearWith(&GroundHit,0.0f,0.0f,1.0f,&h) && h==0.0f,"near: past the ragdoll, the ground under it");
        float floor=99.0f;   // the open-air ray still meets it: no spawning into it either
        const bool found=Find(0.0f,0.0f,1.0f,1.0f,kWade,&GroundNear,&SeaAt,&OpenRay,&floor);
        Check(!found && floor==99.0f,"find: never stands a unit on the ragdoll, nor into it");
        world={{0.6f,7,true}};h=99.0f;
        Check(!NearWith(&GroundHit,0.0f,0.0f,1.0f,&h),"near: a ragdoll alone is no ground at all");
        // FixedHit hands on the normal of the floor it takes.
        world={{0.0f,1,false},{0.6f,7,true}};
        const float a[3]={0.0f,5.0f,0.0f},b[3]={0.0f,-5.0f,0.0f};
        float p[3],n[3]={9.0f,9.0f,9.0f};
        const float m=GroundHit(a,b,p,n);
        Check(std::fabs(m-5.0f)<1e-3f && p[1]==0.0f && n[1]==1.0f && n[0]==0.0f,"fixed hit: metres, point and normal of the fixed floor");
        Check(std::fabs(FixedRay(a,b,p)-5.0f)<1e-3f && p[1]==0.0f,"fixed (no normal): the same floor");
    }
    // --- Correct ---
    {
        Reset();world={{0.0f,1,false}};
        float at[3]={0.0f,-1.0f,0.0f},to=99.0f;
        Check(Correct(at,&GroundRay,&GroundNear,&to)==Fix::lift && to==kLift,"correct: a metre in the floor, put on it");
        at[1]=-0.05f;
        Check(Correct(at,&GroundRay,&GroundNear,&to)==Fix::keep,"correct: feet a few cm in a slope are left standing");
        at[1]=0.5f;
        Check(Correct(at,&GroundRay,&GroundNear,&to)==Fix::keep,"correct: over the floor, left there");
        at[1]=-3.0f;to=99.0f;
        Check(Correct(at,&GroundRay,&GroundNear,&to)==Fix::lift && to==kLift,"correct: as deep as the support bodies reach, lifted");
        at[1]=-3.5f;to=99.0f;
        Check(Correct(at,&GroundRay,&GroundNear,&to)==Fix::deep && to==99.0f,
              "correct: under the support bodies (3.5 m), reported and not moved");
        at[1]=-12.0f;
        Check(Correct(at,&GroundRay,&GroundNear,&to)==Fix::deep,"correct: 12 m under, reported");
        // Under a bridge: the deck 2.5 m over them is nearer than the ground, but the ground under them keeps them there.
        world={{0.0f,1,false},{6.0f,2,false}};
        at[1]=3.5f;
        Check(Correct(at,&GroundRay,&GroundNear,&to)==Fix::keep,"correct: a legal exit under a bridge stays under it");
        at[1]=5.5f;
        Check(Correct(at,&GroundRay,&GroundNear,&to)==Fix::keep,"correct: half a metre under the deck, the ground still below");
        // A ragdoll fell through the ground and lies 10 m under it: no floor under a soldier sunk a metre in.
        world={{0.0f,1,false},{-10.0f,7,true}};
        at[1]=-1.0f;to=99.0f;
        float hit[3];const float below[3]={0.0f,-1.0f-kProbeDown,0.0f};
        Check(mapfloor::Floor(at,below,mapfloor::Normals::own,&PlainHit,hit)>=0.0f,"correct (old ray): the ragdoll under them looked like a floor");
        Check(Correct(at,&GroundRay,&GroundNear,&to)==Fix::lift && to==kLift,"correct: past the fallen ragdoll, put on the ground");
        world.clear();at[1]=-1.0f;
        Check(Correct(at,&GroundRay,&GroundNear,&to)==Fix::keep,"correct: no floor anywhere, left to the game");
    }
    // --- Over / Height ---
    {
        Reset();world={{10.0f,1,false},{30.0f,7,true}};   // the ground at 10 m, an Earth Eater's part at 30 m
        float p[3]={0.0f,12.0f,0.0f};
        Check(Over(p,5.0f,Lay::raise,kReachUp,kReachDown,&FixedRay) && p[1]==15.0f,"over: raised to 5 m over the ground");
        p[1]=40.0f;
        Check(Over(p,5.0f,Lay::raise,kReachUp,kReachDown,&FixedRay) && p[1]==40.0f,"over: already higher, left (and the part passed)");
        Check(Over(p,0.5f,Lay::put,kReachUp,kReachDown,&FixedRay) && p[1]==10.5f,"over: put 0.5 m over the ground, down");
        p[1]=-5.0f;
        Check(Over(p,0.0f,Lay::put,kReachUp,kReachDown,&FixedRay) && p[1]==10.0f,"over: from under it, put on it");
        p[1]=12.0f;
        Check(Over(p,0.0f,Lay::put,kReachUp,kReachDown,&PlainRay) && p[1]==30.0f,"over (old ray): the part taken for the ground");
        p[1]=2000.0f;
        Check(!Over(p,0.0f,Lay::put,kReachUp,kReachDown,&FixedRay) && p[1]==2000.0f,"over: ground out of reach, untouched");
        Check(Height(0.0f,12.0f,0.0f,400.0f,400.0f,&FixedRay)==10.0f,"height: the ground under it");
        Check(Height(0.0f,900.0f,0.0f,400.0f,400.0f,&FixedRay)==900.0f,"height: none in reach, the height asked about");
    }

    {
        world={{-8,5,false},{3,7,true},{20,9,false}};
        float y=100;
        int rays=0;
        auto ray=[&](const float* a,const float* b,float* p,float* n,std::uint32_t* id) {
            ++rays;return WorldRay(a,b,p,n,id);
        };
        auto probe=[&](float top,float low) {return mapfloor::ScorchSurface(2,top,3,low,&y,ray,KindOf);};
        Check(probe(25,10) && y==20 && rays==1,"scorch: overhead bridge at its own height");
        rays=0;
        Check(probe(10,-12) && y==-8 && rays==2,"scorch: ground under bridge, past moving body, in world coordinates");
        rays=0;
        Check(!probe(4,1) && y==-8 && rays<=2,"scorch: no floor in this vertical band");
        Check(!mapfloor::ScorchSurface(0.f,25.f,0.f,10.f,&y,ray,
              [](std::uint32_t){return mapfloor::Body::unknown;}),"scorch: no unclassified body is accepted");
        auto underside=[&](const float* a,const float* b,float* p,float* n,std::uint32_t* id) {
            const float d=WorldRay(a,b,p,n,id);n[1]=-1.f;return d;
        };
        Check(!mapfloor::ScorchSurface(0.f,25.f,0.f,-12.f,&y,underside,KindOf) && y==-8,
              "scorch: a fixed downward face does not paint the floor on its other side");
        rays=0;
        Check(!probe(2,2) && !probe(NAN,0) && !probe(0,2) && rays==0,"scorch: invalid bands never trace");
    }
    std::printf("ground_snap_check: %d checks, %d failed\n",checks,fails);
    return fails ? 1 : 0;
}
