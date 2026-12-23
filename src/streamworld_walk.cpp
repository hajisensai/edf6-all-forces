// streamworld_walk.h.
#include "streamworld_walk.h"
#include "debug_spawn.h"
#include "edf_layout.h"
#include "heli.h"
#include "mapcmd_logic.h"
#include "memory.h"
#include "netprobe.h"
#include "npcai.h"
#include "objref.h"
#include "plugin_log.h"
#include "scene.h"
#include "support_call.h"
#include "support_soldier.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>

namespace crew::swwalk {
namespace {
constexpr ULONGLONG kMostMs=90000;      // a walker that has not arrived by then did not
constexpr double kArriveSlack=1.0;      // m past the order's reach: the frame it turned to a guard, and its first steps as one
constexpr float kMostStep=8.0f;         // m between the two ends' heights: more is a cliff, not the prop
constexpr float kOver=1.5f;             // m: a roof over a point of the path, not the ground's own rise
constexpr int kMostPoints=64;
struct Walker {
    ObjRef who;
    std::size_t prop=0;
    float goal[3]{};
    bool ordered=false,arrived=false,lost=false;
    ULONGLONG doneAt=0;
    int points=0,inside=0,navmesh=0,grid=0;   // path points judged, those inside; frames by router
    double deepest=-1e30,left=0.0;
    double body=-1e30;                        // the deepest it stood itself
    float at[3]{};
    NpcRoute route{"unasked",false,0};
    bool insideSaid=false;
    float next[3]{};                          // the path's next corner when last asked (hasNext)
    bool hasNext=false;
};
std::vector<Prop> props;
std::vector<Walker> walkers;
ULONGLONG began=0;
int asked=0;
OwnerFn ownerOf=nullptr;

bool Ground(const Prop& p,Point at,float* out) noexcept {
    const float a[3]={static_cast<float>(at.x),static_cast<float>(p.top)+2.0f,static_cast<float>(at.z)};
    const float b[3]={a[0],static_cast<float>(p.foot)-60.0f,a[2]};
    return MapRay(a,b,out)>=0.0f;
}
bool Make(std::size_t prop,const float* from,const float* to) noexcept {
    const float fallback[3]={0.0f,0.0f,1.0f};
    float heading[3];
    alignas(16) float m[16];
    debugspawn::HeadingTo(from,to,fallback,heading);
    debugspawn::FacingMatrix(heading,from,m);
    m[13]+=0.2f;
    ObjRef ref{};
    if(!ApplySupportSoldierResource(m,kSupportRangerResource,nullptr,true,&ref))return false;
    HoldSupportSoldier(ref,false);
    Walker w;
    w.who=ref;w.prop=prop;
    std::memcpy(w.goal,to,12);
    walkers.push_back(w);
    return true;
}
// The prop stands over the point: the map's ray down from above it stops well over the foot that is to stand at height y there.
bool Over(const Prop& p,Point at,float y) noexcept {
    float hit[3];
    return Ground(p,at,hit) && hit[1]>y+kOver;
}
void Judge(Walker& w,Point a,float ya,Point b,float yb) noexcept {
    const Prop& p=props[w.prop];
    const double d=LegDepth(p.outline,a,b,[&p,ya,yb](Point at,double u){return Over(p,at,ya+(yb-ya)*static_cast<float>(u));});
    ++w.points;
    if(d>kInset)++w.inside;
    w.deepest=(std::max)(w.deepest,d);
}
void Step(Walker& w,ULONGLONG ms) noexcept {
    if(w.arrived || w.lost)return;
    if(objref::Identity(w.who)!=objref::Life::present || objref::Dead(w.who)){w.lost=true;w.doneAt=ms;return;}
    const auto h=static_cast<const unsigned char*>(w.who.obj);
    // Its squad (itself) is the AI's to order from its first Think on.
    if(!w.ordered) {
        mapcmd::Command c{mapcmd::Order::move,{w.goal[0],w.goal[1],w.goal[2]}};
        w.ordered=NpcSquadSetOrder(h,c,false);
        return;
    }
    const auto pos=reinterpret_cast<const float*>(h+edf::kPosition);
    const Point at{pos[0],pos[2]};
    Judge(w,at,pos[1],at,pos[1]);
    w.body=(std::max)(w.body,Depth(props[w.prop].outline,at));
    std::memcpy(w.at,pos,sizeof w.at);
    NpcRouteOf(h,&w.route);
    w.left=std::hypot(at.x-w.goal[0],at.z-w.goal[2]);
    if(w.left<=static_cast<double>(NpcOrderReach())+kArriveSlack){w.arrived=true;w.doneAt=ms;return;}
    float path[kMostPoints*3];
    bool navmesh=false;
    const int n=NpcPathPoints(h,path,kMostPoints,&navmesh);
    w.hasNext=n>0;
    if(n<=0)return;
    std::memcpy(w.next,path,sizeof w.next);
    ++(navmesh ? w.navmesh : w.grid);
    Point last=at;
    float lastY=pos[1];
    for(int i=0;i<n;++i) {
        const Point next{path[i*3],path[i*3+2]};
        Judge(w,last,lastY,next,path[i*3+1]);
        if(w.inside && !w.insideSaid) {
            w.insideSaid=true;
            Log("SWPTEST leg inside id=%llu ms=%llu at=(%.1f,%.1f,%.1f) leg=(%.1f,%.1f)-(%.1f,%.1f) router=%s path=%s changed=%d body=%.2f",
                static_cast<unsigned long long>(props[w.prop].id),static_cast<unsigned long long>(ms-began),pos[0],pos[1],pos[2],
                last.x,last.z,next.x,next.z,navmesh ? "navmesh" : "grid",w.route.path,w.route.changed ? 1 : 0,w.body);
        }
        last=next;lastY=path[i*3+1];
    }
}
// What the map's layer has along a->b, whatever it is: how far, the body, how it stands and whose it is.
void SayRay(const Walker& w,const char* what,const float* a,const float* b) noexcept {
    constexpr std::uint32_t kMapLayer=0x16;
    float hit[3]{};
    std::uint32_t id=0xFFFFFFu;
    const float d=LayerRay(a,b,kMapLayer,hit,&id);
    HavokBody body;
    if(d>=0.0f)HavokBodyAt(id,&body);
    Log("SWPTEST stuck ray=%s id=%llu d=%.2f hit=(%.1f,%.1f,%.1f) body=%06X kind=%s layer=%u owner=%llu",what,
        static_cast<unsigned long long>(props[w.prop].id),d,hit[0],hit[1],hit[2],id,body.kind,body.filter&0x1Fu,
        static_cast<unsigned long long>(d>=0.0f && ownerOf ? ownerOf(id) : 0));
}
// Why one is where it is: the ground under it, what is over it, and at its waist what is before it on its way and at its goal.
void SayStuck(const Walker& w) noexcept {
    const Prop& p=props[w.prop];
    Log("SWPTEST stuck id=%llu at=(%.1f,%.1f,%.1f) goal=(%.1f,%.1f,%.1f) path=%s next=%d inside=%.2f cut=%d",static_cast<unsigned long long>(p.id),
        w.at[0],w.at[1],w.at[2],w.goal[0],w.goal[1],w.goal[2],w.route.path,w.hasNext ? 1 : 0,
        Depth(p.outline,{w.at[0],w.at[2]}),p.cut ? 1 : 0);
    constexpr float kWaist=1.0f;
    const float waist[3]={w.at[0],w.at[1]+kWaist,w.at[2]};
    const float under[3]={w.at[0],w.at[1]-3.0f,w.at[2]},sky[3]={w.at[0],(std::max)(static_cast<float>(p.top),w.at[1])+30.0f,w.at[2]};
    SayRay(w,"under",waist,under);
    SayRay(w,"over",sky,waist);
    if(w.hasNext){const float to[3]={w.next[0],w.next[1]+kWaist,w.next[2]};SayRay(w,"next",waist,to);}
    const float to[3]={w.goal[0],w.goal[1]+kWaist,w.goal[2]};
    SayRay(w,"goal",waist,to);
}
}  // namespace

bool Start(std::vector<Prop> all,int crossings,OwnerFn owner) noexcept {
    walkers.clear();
    ownerOf=owner;
    props=std::move(all);
    asked=crossings;
    began=GameMs();
    const unsigned char* const me=PlayerHuman();
    const char* why="";
    std::size_t planned=0;
    if(!me)why="no player";
    else if(InSession())why="a session is on (the probe runs alone)";
    else if(!SupportSoldiersReady())why="the support soldiers are not loaded";
    else {
        const auto p=reinterpret_cast<const float*>(me+edf::kPosition);
        std::vector<Outline> outlines;
        for(const Prop& q:props)outlines.push_back(q.outline);
        // More than asked: one whose ends the ground refuses is passed over.
        const std::vector<Crossing> plan=Plan(outlines,{p[0],p[2]},crossings*8,static_cast<double>(NpcOrderReach()));
        planned=plan.size();
        int made=0;
        for(const Crossing& c:plan) {
            if(made>=crossings)break;
            float a[3],b[3];
            if(!Ground(props[c.prop],c.a,a) || !Ground(props[c.prop],c.b,b) || std::fabs(a[1]-b[1])>kMostStep)continue;
            if(!Make(c.prop,a,b) || !Make(c.prop,b,a)){why="a soldier could not be made";break;}
            ++made;
        }
        if(walkers.empty() && !*why)why="no prop stands free with ground on both sides";
    }
    Log("SWPTEST walk start props=%zu free=%zu walkers=%zu%s%s",props.size(),planned,walkers.size(),*why ? " why: " : "",why);
    if(!*why)return true;
    for(const Walker& w:walkers)DeleteSupportSoldier(w.who);
    walkers.clear();
    Log("SWPTEST path asked=%d walkers=0 arrived=0 lost=0 points=0 inside=0",asked);
    return false;
}

bool Tick() noexcept {
    const ULONGLONG ms=GameMs();
    bool all=true;
    for(Walker& w:walkers){Step(w,ms);all=all && (w.arrived || w.lost);}
    if(!all && ms-began<kMostMs)return false;
    int arrived=0,lost=0,points=0,inside=0;
    for(const Walker& w:walkers) {
        arrived+=w.arrived;lost+=w.lost;points+=w.points;inside+=w.inside;
        Log("SWPTEST walker id=%llu arrived=%d lost=%d ordered=%d ms=%llu left=%.1f points=%d inside=%d deepest=%.2f navmesh=%d grid=%d body=%.2f at=(%.1f,%.1f,%.1f) goal=(%.1f,%.1f) path=%s changed=%d searches=%d",
            static_cast<unsigned long long>(props[w.prop].id),w.arrived,w.lost,w.ordered,
            static_cast<unsigned long long>((w.doneAt ? w.doneAt : ms)-began),w.left,w.points,w.inside,w.deepest,w.navmesh,w.grid,
            w.body,w.at[0],w.at[1],w.at[2],w.goal[0],w.goal[2],w.route.path,w.route.changed ? 1 : 0,w.route.searches);
        if(!w.lost && (!w.arrived || w.inside))SayStuck(w);
        if(!w.lost)DeleteSupportSoldier(w.who);
    }
    Log("SWPTEST path asked=%d walkers=%zu arrived=%d lost=%d points=%d inside=%d",asked,walkers.size(),arrived,lost,points,inside);
    walkers.clear();props.clear();
    return true;
}
void Reset() noexcept { walkers.clear();props.clear(); }
}  // namespace crew::swwalk
