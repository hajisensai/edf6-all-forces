// The gunner seats' shared enemy points (common/edf/enemy_points.h) offline: for any vehicle, visiting the side's copy gives
// exactly the visits the live registry walk (heli.cpp ForEachEnemyOf / VisitEnemies) gives it -- the same objects and
// aim points in the same order, the vehicle itself left out -- also after some of them died since the copy was taken.
//   cmake --build build --target enemy_points_check && build\enemy_points_check.exe      (exit code 1 on a failure)
#include "edf/enemy_points.h"
#include <cstdio>
#include <limits>
#include <memory>
#include <random>

namespace {
int failures=0,cases=0;
void Check(bool ok,const char* what,long long a=0,long long b=0) {
    ++cases;
    if(!ok){++failures;std::printf("FAIL: %s (%lld, %lld)\n",what,a,b);}
}
using namespace enemypoints;

struct Seen { const void* object; float aim[3]; };
bool Same(const std::vector<Seen>& a,const std::vector<Seen>& b) {
    if(a.size()!=b.size())return false;
    for(std::size_t i=0;i<a.size();++i)
        if(a[i].object!=b[i].object || std::memcmp(a[i].aim,b[i].aim,12)!=0)return false;
    return true;
}

// A registry in plain memory: a circular list of nodes (next at +0, target at +0x10) through a head node.
struct Registry {
    std::vector<std::unique_ptr<unsigned char[]>> objects,targets,nodes;
    unsigned char head[0x20]{};
    std::int32_t relation[kMaxTeam]{};
};

void Link(Registry& r) {
    unsigned char* prev=r.head;
    for(auto& n:r.nodes){edf::Put<unsigned char*>(prev,0,n.get());prev=n.get();}
    edf::Put<unsigned char*>(prev,0,r.head);
}

// `nodes` lock points of `objectCount` objects (several points each), every rule's way out drawn now and then: another
// target kind, not valid, not lockable, no object, dead, a team out of the table or not an enemy, an aim not finite.
void Make(Registry& r,std::mt19937& rng,int objectCount,int nodes) {
    std::uniform_int_distribution<int> pct(0,99);
    std::uniform_real_distribution<float> pos(-500.0f,500.0f);
    for(auto& rel:r.relation)rel=pct(rng)<45 ? kEnemyRelation : pct(rng)%3;
    for(int i=0;i<objectCount;++i) {
        auto o=std::make_unique<unsigned char[]>(0x400);
        std::memset(o.get(),0,0x400);
        o[edf::kDead]=pct(rng)<8;
        const int t=pct(rng);
        edf::Put<std::int32_t>(o.get(),edf::kTeam,t<3 ? -1 : t<6 ? kMaxTeam+t : static_cast<std::int32_t>(rng()%kMaxTeam));
        r.objects.push_back(std::move(o));
    }
    for(int i=0;i<nodes;++i) {
        auto t=std::make_unique<unsigned char[]>(0x40);
        std::memset(t.get(),0,0x40);
        t[0]=pct(rng)<4 ? 1 : 0;
        t[kTargetValid]=pct(rng)<93;
        t[kTargetLockable]=pct(rng)<90;
        const void* object=pct(rng)<3 ? nullptr : r.objects[rng()%r.objects.size()].get();
        edf::Put<const void*>(t.get(),kTargetObject,object);
        float aim[3]={pos(rng),pos(rng),pos(rng)};
        if(pct(rng)<3)aim[rng()%3]=pct(rng)<50 ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
        std::memcpy(t.get()+kTargetAim,aim,12);
        auto n=std::make_unique<unsigned char[]>(0x20);
        std::memset(n.get(),0,0x20);
        edf::Put<unsigned char*>(n.get(),kNodeTarget,t.get());
        r.targets.push_back(std::move(t));
        r.nodes.push_back(std::move(n));
    }
    Link(r);
}

std::vector<Seen> Live(const Registry& r,const void* self) {
    std::vector<Seen> out;
    Walk(r.head,r.relation,self,[&](const void* o,const float* a){Seen s{o,{}};std::memcpy(s.aim,a,12);out.push_back(s);});
    return out;
}
std::vector<Seen> FromCopy(const std::vector<Point>& points,const void* self) {
    std::vector<Seen> out;
    Visit(points,self,[&](const void* o,const float* a){Seen s{o,{}};std::memcpy(s.aim,a,12);out.push_back(s);});
    return out;
}
}  // namespace

int main() {
    std::mt19937 rng(1107);
    int bad=0,badStop=0,badAfterDeaths=0,visits=0,selfSkipped=0,runs=0;
    for(int run=0;run<300;++run) {
        Registry r;
        Make(r,rng,1+static_cast<int>(rng()%200),static_cast<int>(rng()%1500));
        std::vector<Point> copy;
        Collect(r.head,r.relation,copy);
        // Every object as the vehicle asking, none, and one not in the registry at all.
        unsigned char stranger[0x400]{};
        std::vector<const void*> selves{nullptr,stranger};
        for(auto& o:r.objects)selves.push_back(o.get());
        for(const void* self:selves) {
            const auto live=Live(r,self),got=FromCopy(copy,self);
            bad+=!Same(live,got);
            const auto limit=1+run%(live.size()+1);
            std::vector<Seen> prefix;
            bool stop=false;
            const auto n=Walk(r.head,r.relation,self,[&](const void* o,const float* a) {
                Seen point{o,{}};std::memcpy(point.aim,a,12);prefix.push_back(point);
                stop=prefix.size()==limit;
            },~0ull,&stop);
            std::size_t count=0;
            Walk(r.head,r.relation,self,[&](const void*,const float*) {++count;},n);
            auto expected=live;
            if(expected.size()>limit)expected.resize(limit);
            badStop+=count!=prefix.size() || !Same(expected,prefix) || stop!=(limit<=live.size());
            visits+=static_cast<int>(live.size());
            selfSkipped+=self && Live(r,nullptr).size()!=live.size();
        }
        // Some die after the copy was taken: the copy still visits what the walk would now.
        for(auto& o:r.objects)if(rng()%5==0)o[edf::kDead]=1;
        for(const void* self:selves)badAfterDeaths+=!Same(Live(r,self),FromCopy(copy,self));
        ++runs;
    }
    std::printf("  %d registries: %d visits compared, %d asks that left their own vehicle out\n",runs,visits,selfSkipped);
    Check(bad==0,"the copy's visits equal the live walk's for every vehicle",bad);
    Check(badStop==0,"early exit preserves the exact prefix and node count",badStop);
    Check(badAfterDeaths==0,"and after some died since the copy",badAfterDeaths);
    Check(visits>10000 && selfSkipped>1000,"the registries exercise the filter and the vehicle's own points",visits,selfSkipped);
    // Nearest (the gunner seats' pick): the object, its distance and every usable() asked, as the nearest-within-reach
    // visitor over the live walk; also after some died since the copy. usable() refuses some objects (WastedFire).
    {
        int badPick=0,picked=0,asked=0,badPacked=0,badFlight=0,badHeli=0,nearbyCount=0;
        auto dist=[](const float* a,const float* b){
            const float d[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};return std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
        };
        for(int run=0;run<200;++run) {
            Registry r;
            Make(r,rng,1+static_cast<int>(rng()%200),static_cast<int>(rng()%1500));
            std::vector<Point> copy;
            Collect(r.head,r.relation,copy);
            std::vector<Four> packed;
            Pack(copy,packed);
            if(run%2)for(auto& o:r.objects)if(rng()%6==0)o[edf::kDead]=1;
            std::uniform_real_distribution<float> pos(-500.0f,500.0f),reachOf(0.0f,700.0f);
            for(int k=0;k<20;++k) {
                const void* self=r.objects[rng()%r.objects.size()].get();
                const float from[3]={pos(rng),pos(rng),pos(rng)};
                const float reach=k==0 ? 1e9f : reachOf(rng);
                const unsigned refuse=static_cast<unsigned>(rng()%5);
                std::vector<const void*> askedLive,askedCopy;
                const void* liveBest=nullptr;float liveD=1e30f;
                Walk(r.head,r.relation,self,[&](const void* o,const float* a){
                    const float d=dist(from,a);
                    if(d<=reach && d<liveD) {
                        askedLive.push_back(o);
                        if((reinterpret_cast<std::uintptr_t>(o)>>4)%5!=refuse){liveBest=o;liveD=d;}
                    }
                });
                const Pick got=Nearest(copy,self,from,reach,dist,[&](const void* o){
                    askedCopy.push_back(o);return (reinterpret_cast<std::uintptr_t>(o)>>4)%5!=refuse;
                });
                badPick+=got.object!=liveBest || std::memcmp(&got.dist,&liveD,4)!=0 || askedLive!=askedCopy;
                picked+=got.object!=nullptr;asked+=static_cast<int>(askedCopy.size());
                askedCopy.clear();
                const auto fast=NearestPacked(copy,packed,self,from,reach,[&](const void* o){
                    askedCopy.push_back(o);return (reinterpret_cast<std::uintptr_t>(o)>>4)%5!=refuse;
                });
                badPacked+=fast.object!=liveBest || std::memcmp(&fast.dist,&liveD,4)!=0 || askedLive!=askedCopy;

                // A sweep has its own range check. Current/focus can be
                // arbitrarily far away and still change the answer.
                const auto* current=r.objects[rng()%r.objects.size()].get();
                const auto* focus=k%3 ? nullptr : r.objects[rng()%r.objects.size()].get();
                const float anchor[3]={pos(rng),pos(rng),pos(rng)};
                const float* centre=k%4 ? anchor : nullptr;
                const float range2=reach*reach;
                const void* winner=nullptr;
                float score=0;
                std::vector<const float*> watch;
                auto visit=[&](const void* o,const float* aim) {
                    if(o==focus){watch.push_back(aim);winner=o;score=-1e30f;return;}
                    const float dx=anchor[0]-aim[0],dy=anchor[1]-aim[1],dz=anchor[2]-aim[2];
                    if(o!=current && centre && dx*dx+dy*dy+dz*dz>range2)return;
                    float cost=dist(from,aim);
                    if(o==current)cost=k%2 ? cost*.6f-90 : -1e29f;
                    if(winner && cost>=score)return;
                    watch.push_back(aim);
                    if((reinterpret_cast<std::uintptr_t>(o)>>4)%5==refuse)return;
                    cost+=static_cast<float>((reinterpret_cast<std::uintptr_t>(o)>>4)%4)*30.0f;
                    if(!winner || cost<score){winner=o;score=cost;}
                };
                Visit(copy,self,visit);
                const auto expected=watch;
                const auto* target=winner;const float expectedScore=score;
                watch.clear();winner=nullptr;score=0;
                Flight(copy,packed,self,{from,centre,range2,current,focus,&winner,&score},visit);
                badFlight+=winner!=target || score!=expectedScore || watch!=expected;

                // A gun's bonuses apply only after reach. A pilot takes a
                // focus target at any distance, still checking for landing
                // hazards around the player. Preserve all live query order.
                for(const bool door:{false,true}) {
                    bool nearby=false;
                    const float landingRange=reach*.5f;
                    auto heliVisit=[&](const void* o,const float* aim) {
                        const float dx=aim[0]-from[0],dz=aim[2]-from[2];
                        if(!door && dx*dx+dz*dz<landingRange*landingRange)nearby=true;
                        const float d=dist(from,aim);
                        if(door && (d>reach || d<3.f))return;
                        if(!door && o!=current && o!=focus) {
                            const float x=anchor[0]-aim[0],y=anchor[1]-aim[1],z=anchor[2]-aim[2];
                            if(x*x+y*y+z*z>range2)return;
                        }
                        float cost=d-(o==current ? 90.f : 0.f);
                        if(o==focus)cost=door ? cost-50.f : -1.e30f;
                        if(winner && cost>=score)return;
                        watch.push_back(aim);
                        if((reinterpret_cast<std::uintptr_t>(o)>>4)%5==refuse)return;
                        winner=o;score=cost;
                    };
                    watch.clear();winner=nullptr;score=0.f;
                    Visit(copy,self,heliVisit);
                    const auto expectedHeli=watch;
                    const void* heliWinner=winner;const float heliScore=score;
                    const bool hazard=nearby;nearbyCount+=hazard;
                    watch.clear();winner=nullptr;score=0.f;nearby=false;
                    HelicopterFilter q{{from,door ? nullptr : anchor,range2,current,focus,&winner,&score},
                        from,landingRange*landingRange,door ? nullptr : &nearby,door ? reach : 0.f};
                    FlightCandidates(copy,packed,self,q,heliVisit);
                    badHeli+=winner!=heliWinner || score!=heliScore || watch!=expectedHeli || nearby!=hazard;
                }
            }
        }
        std::printf("  Nearest: %d picks, %d usable() asks\n",picked,asked);
        Check(badPick==0,"Nearest: the live visitor's pick, distance and usable() asks",badPick);
        Check(!badPacked,"four-lane nearest: identity, distance bits and eligibility order",badPacked);
        Check(!badFlight,"four-lane flight: focus, sweep, current bonus, query order and score",badFlight);
        Check(!badHeli && nearbyCount>100,"pilot and door: landing, reach, bonuses, query order, score and target",badHeli,nearbyCount);
        Check(picked>1000 && asked>picked,"Nearest: picks made and refusals exercised",picked,asked);
    }
    // The walk's node count (the registry's own, its +0x10): no more nodes than it says, a list of any length whole.
    {
        constexpr int kCount=300,kLonger=kCount+10;
        Registry tail;
        for(auto& rel:tail.relation)rel=kEnemyRelation;
        auto o=std::make_unique<unsigned char[]>(0x400);std::memset(o.get(),0,0x400);
        tail.objects.push_back(std::move(o));
        for(int i=0;i<kLonger;++i) {
            auto t=std::make_unique<unsigned char[]>(0x40);std::memset(t.get(),0,0x40);
            t[kTargetValid]=t[kTargetLockable]=1;
            edf::Put<const void*>(t.get(),kTargetObject,tail.objects[0].get());
            auto n=std::make_unique<unsigned char[]>(0x20);std::memset(n.get(),0,0x20);
            edf::Put<unsigned char*>(n.get(),kNodeTarget,t.get());
            tail.targets.push_back(std::move(t));tail.nodes.push_back(std::move(n));
        }
        Link(tail);
        std::vector<Point> cut,all;
        Collect(tail.head,tail.relation,cut,kCount);
        Collect(tail.head,tail.relation,all);
        Check(cut.size()==static_cast<std::size_t>(kCount),"the copy stops at the node count given",
              static_cast<long long>(cut.size()));
        Check(all.size()==static_cast<std::size_t>(kLonger),"no count given: the whole list",static_cast<long long>(all.size()));
    }
    {
        Registry r;
        Make(r,rng,20,400);
        StepPoints a,b;
        int reads=0;
        bool readable=true;
        auto collect=[&](auto& out) {
            ++reads;
            Collect(r.head,r.relation,out);
            return readable;
        };
        a.Refresh(&r,7,1,collect);
        a.EnsurePacked();
        Check(a.packed && !a.watched,"packing for the pilot does not consume a seat's damage watch");
        a.watched=true;
        a.Refresh(&r,7,1,collect);
        Check(reads==1 && a.packed && a.watched && Same(Live(r,nullptr),FromCopy(a.points,nullptr)),"shared within a step");
        b.Refresh(&r,7,1,collect);
        Check(reads==2,"another side reads independently");
        a.Refresh(&r,8,1,collect);
        Check(reads==3 && !a.packed && !a.watched,"new simulation step invalidates packed blocks and watched state");
        a.Refresh(&r,8,2,collect);
        a.Refresh(&b,8,2,collect);
        Check(reads==5,"mission and scene each invalidate a repeated step number");
        readable=false;
        a.Refresh(&b,9,2,collect);
        Check(!a.ok && a.points.empty(),"partial read is never published");
        readable=true;
        a.Refresh(&b,9,2,collect);
        Check(a.ok && reads==7,"same step retries after failed read");
    }
    // A move between two queries with the same scene, step and mission.
    {
        unsigned char objects[40][0x400]{};
        StepPoints side;
        int reads=0;
        auto root=[](const void* object,float* out) {
            std::memcpy(out,static_cast<const unsigned char*>(object)+edf::kPosition,12);
            return true;
        };
        auto place=[&](float x) {
            for(auto& object:objects) {
                edf::Put<float>(object,edf::kPosition,x);
                x+=32.f;
            }
        };
        auto query=[&](float x) {
            side.Refresh(objects,7,1,[&](auto& out) {
                ++reads;
                for(auto& object:objects)out.push_back(Point{object,1,{edf::At<float>(object,edf::kPosition),0,0}});
                return true;
            });
            side.EnsurePacked();
            int hits=0;
            side.VisitBox(nullptr,x-1,-1,x+1,1,root,[&](const void* object,const float* aim) {
                if(object==objects[0] && aim[0]==x)++hits;
            });
            return hits;
        };
        place(0);
        Check(query(0)==1 && side.gridded && side.packed,"index built before the move");
        side.watched=true;
        place(-4096);
        side.Invalidate();
        Check(!side.ok && !side.packed && !side.watched && !side.gridded,"the entire side expires on an origin shift");
        Check(query(-4096)==1 && reads==2 && side.gridded,"same-step box finds the recollected aim after the move");
    }
    // Spatial grid VisitBox: exact superset of overlapping root-to-aim segments in registry order.
    {
        int badBox=0,boxChecks=0,boxCulled=0,boxHits=0;
        std::uniform_real_distribution<float> pos(-400.0f,400.0f),off(-5.0f,5.0f);
        for(int run=0;run<40;++run) {
            Registry r;
            Make(r,rng,120,600);
            for(std::size_t i=0;i<r.objects.size();++i) {
                float p[3]={pos(rng),pos(rng),pos(rng)};
                // Exercise normal, wide-offset (boss > 8m), and non-finite roots.
                if(i%19==0)p[0]=std::numeric_limits<float>::quiet_NaN();
                std::memcpy(r.objects[i].get()+edf::kPosition,p,12);
            }
            // Place most aim points near their object's root so the grid buckets them tightly.
            for(auto& t:r.targets) {
                const auto* obj=edf::At<const unsigned char*>(t.get(),kTargetObject);
                if(!obj)continue;
                const float* root=reinterpret_cast<const float*>(obj+edf::kPosition);
                if(!std::isfinite(root[0]))continue;
                float a[3]={root[0]+off(rng),root[1]+off(rng),root[2]+off(rng)};
                if(rng()%25==0)a[0]+=40.0f;   // wide root-to-aim span (> kMaxRootOffset)
                std::memcpy(t.get()+kTargetAim,a,12);
            }
            StepPoints sp;
            sp.Refresh(&r,1,1,[&](auto& out){ Collect(r.head,r.relation,out); return true; });
            if(run%2)for(auto& o:r.objects)if(rng()%7==0)o[edf::kDead]=1;
            auto rootOf=[](const void* obj,float* out) noexcept {
                std::memcpy(out,static_cast<const unsigned char*>(obj)+edf::kPosition,12);
                return true;
            };
            for(int q=0;q<25;++q) {
                const void* self=r.objects[rng()%r.objects.size()].get();
                const float cx=pos(rng),cz=pos(rng),half=18.0f;
                const float x0=cx-half,x1=cx+half,z0=cz-half,z1=cz+half;
                auto overlaps=[&](const void* obj,const float* aim) noexcept {
                    const float* root=reinterpret_cast<const float*>(static_cast<const unsigned char*>(obj)+edf::kPosition);
                    if(!std::isfinite(root[0]+root[1]+root[2]))return true;
                    const float loX=root[0]<aim[0] ? root[0] : aim[0],hiX=root[0]>aim[0] ? root[0] : aim[0];
                    const float loZ=root[2]<aim[2] ? root[2] : aim[2],hiZ=root[2]>aim[2] ? root[2] : aim[2];
                    return !(hiX<x0 || loX>x1 || hiZ<z0 || loZ>z1);
                };
                std::vector<Seen> expected,got;
                Visit(sp.points,self,[&](const void* o,const float* a){
                    if(overlaps(o,a)){Seen s{o,{}};std::memcpy(s.aim,a,12);expected.push_back(s);}
                });
                int visited=0;
                sp.VisitBox(self,x0,z0,x1,z1,rootOf,[&](const void* o,const float* a){
                    ++visited;
                    if(overlaps(o,a)){Seen s{o,{}};std::memcpy(s.aim,a,12);got.push_back(s);}
                });
                badBox+=!Same(expected,got);
                ++boxChecks;
                boxHits+=static_cast<int>(expected.size());
                if(visited<static_cast<int>(sp.points.size())/2)++boxCulled;
            }
        }
        Check(badBox==0 && boxCulled>boxChecks/2 && boxHits>100,
              "StepPoints::VisitBox matches full Visit in registry order while culling distant cells",badBox,boxCulled);
    }
    // The negative control: a copy that does not leave the asking vehicle out differs from the walk.
    {
        Registry r;
        Make(r,rng,20,400);
        std::vector<Point> copy;
        Collect(r.head,r.relation,copy);
        int differ=0;
        for(auto& o:r.objects)differ+=!Same(Live(r,o.get()),FromCopy(copy,nullptr));
        Check(differ>0,"the control: the copy unfiltered for the vehicle differs",differ);
    }
    std::printf("enemy_points_check: %d cases, %d failures\n",cases,failures);
    return failures ? 1 : 0;
}
