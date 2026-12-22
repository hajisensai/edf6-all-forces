// A collapse from the release of its storeys to the native's pieces, and the push of the blast that starts it: nothing of
// it goes up. The six storey sample of the big world runs (2026-12-22): 24 x 22 m storeys of 3 m, its foot hit, the ones
// above let go 0.15 s apart and broken into the native's pieces (one a storey) 0.35 s later; two were photographed at
// 22 and 31 m over an 18 m building.
#include "../src/building_blast_push.h"
#include "../src/building_voxel_motion.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {
using namespace crew;
using namespace buildingmotion;
int failures=0;
void Check(bool ok,const char* what) {
    if(!ok){std::printf("FAIL %s\n",what);++failures;}
}
constexpr float kG=14.7f;   // EDF's world gravity
constexpr float kDt=1.f/60.f;
// The highest a body goes from height y at vertical speed v.
float Peak(float y,float v) { return v>0 ? y+v*v/(2*kG) : y; }

struct Storey {
    Body body;
    float placed=0,release=0;
    int part=0;
    bool in=false,out=false;
};
// The run's own release times and mass centre (its log's BUILDING RELEASE lines; the L plan's centre is off its box's).
std::vector<Storey> Storeys() {
    std::vector<Storey> s(4);
    const float release[]={0.311f,0.452f,0.618f,0.765f},placed[]={6.f,10.5f,13.5f,16.5f};
    const int part[]={1,3,4,5};
    for(int k=0;k<4;++k){s[k].placed=placed[k];s[k].release=release[k];s[k].part=part[k];}
    return s;
}

void StoreysComeDown() {
    auto s=Storeys();
    const Vec3 off{2.3f,0,-2.3f};   // the box's middle from the mass centre
    bool never=true,level=true;
    for(int frame=0;frame<90;++frame) {
        const float now=frame*kDt;
        for(auto& a:s) {
            if(!a.in && now>=a.release) {
                a.in=true;
                a.body=Detach({-2.3f,a.placed,2.3f},{12,a.part==1 ? 3.f : 1.5f,11},{},0,{},off);
            }
            if(!a.in || a.out)continue;
            if(now>=a.release+0.35f) {
                a.out=true;
                const auto& b=a.body;
                // Handed over: the native would start its piece as it likes; it gets the storey's own motion.
                const auto motion=DebrisMotion::Of(b.centre,b.velocity,b.angles,b.spin);
                const Vec3 v=motion.Linear({0,24,0},b.centre);
                std::printf("storey %d: placed %.1f handed at %.2f with v.y %.2f, peak %.2f\n",a.part,a.placed,b.centre.y,v.y,Peak(b.centre.y,v.y));
                Check(v.y<=0,"a storey let go starts its pieces downwards");
                Check(Peak(b.centre.y,v.y)<=a.placed+0.01f,"its pieces never go over where it stood");
                Check(a.part==1 || b.centre.y<a.placed-0.8f,"0.35 s of fall behind it");
                continue;
            }
            int budget=4;
            Step(a.body,kDt,budget,[&](const Query& q,Contact& out) {
                bool found=SweepFloor(0,q,out);
                const float v2=Dot(a.body.velocity,a.body.velocity);
                const float dt=v2>1.e-8f ? std::clamp(Dot(q.to-q.from,a.body.velocity)/v2,0.f,kDt) : 0;
                for(const auto& o:s)if(&o!=&a && o.in && !o.out) {
                    Query relative=q;relative.to=q.to-o.body.velocity*dt;
                    Contact c{};
                    if(SweepGroup(o.body,true,relative,c) && (!found || c.fraction<out.fraction)){found=true;out=c;}
                }
                return found;
            });
            never=never && a.body.centre.y<=a.placed+0.01f;
            level=level && std::fabs(a.body.angles.x)+std::fabs(a.body.angles.y)+std::fabs(a.body.angles.z)<1e-4f;
        }
    }
    Check(never,"no storey rises while it falls");
    Check(level,"a storey nothing turned comes down level");
    Check(std::all_of(s.begin(),s.end(),[](const Storey& a){return a.out;}),"every storey is handed over");
}

void Groups() {
    Body under=Detach({0,5,0},{5,1,5},{},0);
    Query q;q.from={0,6.5f,0};q.to={0,6.4f,0};q.size={5,1,5};
    Contact c{};
    Check(!SweepGroup(under,true,q,c),"two falling storeys of one building pass");
    Check(SweepGroup(under,false,q,c) && c.normal.y>0,"another building's rubble is solid");
    under.sleeping=true;
    Check(!SweepGroup(under,true,q,c),"at rest it does not push out what is in it already");
    q.from={0,7.5f,0};q.to={0,6.5f,0};
    Check(SweepGroup(under,true,q,c) && c.normal.y>0 && std::fabs(c.fraction-0.5f)<0.01f,"at rest it carries what lands on it");
}

void Handed() {
    const Vec3 at{1,2,3},stock{0,24,0},spin{1,1,1};
    const auto still=DebrisMotion::Of(at,{},{},{});
    Check(Dot(still.Linear(stock,at),still.Linear(stock,at))==0 && Dot(still.Angular(spin),still.Angular(spin))==0,
          "a storey at rest starts at rest, not with the native's burst");
    const auto fall=DebrisMotion::Of(at,{0,-5,0},{},{});
    Check(fall.Linear(stock,at).y==-5,"the native's is replaced, not added to");
    const DebrisMotion none{};
    Check(none.Linear(stock,at).y==24 && none.Angular(spin).x==1,"a part of nobody's keeps the native's");
    DebrisQueue queue;
    const float matrix[16]{};
    int key=0;
    queue.Copy(&key,matrix,&still);
    Check(queue.Take(&key,matrix).Ours(),"rest is carried through the native's queue");
}

// The foot storey as the DSTR has it: its box, and a solid volume as thick walls and a slab make it.
buildingblast::Box Foot(float volume=300.f) {return {{-12,0,-11},{12,3,11},{-2.3f,1.5f,2.3f},volume};}
float Speed(Vec3 v) {return std::sqrt(Dot(v,v));}
void BlastPush() {
    using buildingblast::PushOf;
    const Vec3 below{0,-0.5f,0};
    const auto rocket=PushOf(Foot(),below,3.2f);
    std::printf("foot storey, r 3.2 under it: v=(%.4f,%.4f,%.4f) w=(%.4f,%.4f,%.4f), peak %.3f m over it\n",rocket.velocity.x,rocket.velocity.y,
                rocket.velocity.z,rocket.omega.x,rocket.omega.y,rocket.omega.z,Peak(0,rocket.velocity.y));
    Check(rocket.velocity.y>0,"away from the blast");
    Check(Peak(0,rocket.velocity.y)<0.1f,"a rocket under a storey of hundreds of tonnes does not lift it");
    // The momentum is the wave's on the faces, whatever the part weighs: the speed goes with one over the mass.
    const auto light=PushOf(Foot(150.f),below,3.2f);
    Check(std::fabs(light.velocity.y/rocket.velocity.y-2.f)<0.001f,"half the mass, twice the speed");
    // Against the model's own number: a wall 2 x 2 m, 20 m from the blast, takes PushImpulse at that range on its face.
    const buildingblast::Box wall{{20,-1,-1},{20.2f,1,1},{20.1f,0,0},0.8f};
    const auto wave=blast::FreeField(20.0,10.f);
    const double expected=blast::PushImpulse(wave,{1600.f,4.f,1.05f,1.f},0,blast::TailEnd(wave))/1600.0;
    const auto pushed=PushOf(wall,{0,0,0},10.f);
    std::printf("wall at 20 m, r 10: v %.4f, the model's %.4f\n",pushed.velocity.x,expected);
    Check(std::fabs(pushed.velocity.x/expected-1.0)<0.01 && std::fabs(pushed.velocity.y)<1.e-4f && Speed(pushed.omega)<1.e-3f,
          "a small far wall: impulse over mass, straight away");
    // Off its middle it turns: hit at the end (+z), that end goes first.
    const buildingblast::Box panel{{2,0,-5},{2.2f,3,5},{2.1f,1.5f,0},6.f};
    const auto ended=PushOf(panel,{0,1.5f,5},6.f);
    Check(ended.velocity.x>0 && Cross(ended.omega,{0,0,5}).x>0 && std::fabs(ended.omega.x)<1.e-3f,"the struck end leads");
    Check(Speed(PushOf(Foot(),{0,1.5f,0},3.2f).velocity)==0,"inside its box: no face is pushed outwards");
    Check(Speed(PushOf(Foot(),below,0).velocity)==0,"no blast, no push");
}
void WorldPush() {
    // A building turned a quarter at (100, 50, 200): its x axis is the world's -z.
    const float matrix[16]{0,0,-1,0, 0,1,0,0, 1,0,0,0, 100,50,200,1};
    const buildingblast::Box wall{{20,-1,-1},{20.2f,1,1},{20.1f,0,0},0.8f};
    const auto local=buildingblast::PushOf(wall,{},10.f);
    const auto m=buildingblast::MotionOf(wall,matrix,{},{100,50,200},10.f);
    Check(m.Ours() && std::fabs(m.velocity.z+local.velocity.x)<1.e-5f && std::fabs(m.velocity.x)<1.e-5f &&
          std::fabs(m.centre.z-179.9f)<1.e-3f && std::fabs(m.centre.x-100.f)<1.e-3f,"in the building's frame, out in the world's");
    const auto fall=DebrisMotion::Of(m.centre,{0,-7,0},{},{});
    const auto both=buildingblast::MotionOf(wall,matrix,fall,{100,50,200},10.f);
    Check(std::fabs(both.velocity.y+7)<1.e-4f && std::fabs(both.velocity.z-m.velocity.z)<1.e-5f,"a falling part hit: its fall and the push");
    const auto let=buildingblast::MotionOf(wall,matrix,fall,{100,50,200},0);
    Check(std::fabs(let.velocity.z)<1.e-6f && let.velocity.y==-7,"let go by a collapse: its own motion alone");
}
}  // namespace

int main() {
    StoreysComeDown();
    Groups();
    Handed();
    BlastPush();
    WorldPush();
    if(!failures)std::printf("ok\n");
    return failures ? 1 : 0;
}
