// Detached building components in a small test world. The sweeps use game world metres, Y up.
#include "../src/building_voxel_motion.h"
#include "../src/building_visual_contacts.h"
#include "../src/building_index.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <random>
#include <vector>

namespace {
using namespace buildingmotion;

int failures=0;
void Check(bool value,const char* message) {
    if(!value){std::printf("FAIL %s\n",message);++failures;}
}

bool Near(float a,float b,float tolerance=1e-4f) {return std::fabs(a-b)<=tolerance;}
bool Near(Vec3 a,Vec3 b,float tolerance=1e-4f) {
    return Near(a.x,b.x,tolerance) && Near(a.y,b.y,tolerance) && Near(a.z,b.z,tolerance);
}
bool Air(const Query&,Contact&) {return false;}
bool Floor(const Query& q,Contact& hit) {return SweepFloor(0,q,hit);}
// Lowest point of the body's oriented collision box.
float Bottom(const Body& b) {return BoxCentre(b).y-Extent(b.half,b.angles).y;}
template<class Sweep>
int Settle(Body& b,Sweep&& sweep,int frames=1800) {
    int frame=0;
    for(;frame<frames && !b.sleeping;++frame) {
        int budget=2;
        Step(b,1.0f/60,budget,sweep);
    }
    return frame;
}
// Keeps `out` as the earliest of the contacts offered so far.
bool Earliest(bool found,Contact& out,bool hit,const Contact& c,std::uint32_t object) {
    if(!hit || (found && c.fraction>=out.fraction))return found;
    out=c;out.object=object;
    return true;
}

void FragmentMotion() {
    const Vec3 centre{8,60,-4},fall{0,-13,0};
    auto m=DebrisMotion::Of(centre,fall,{},{0,0,2});
    Check(Near(m.VelocityAt(centre),fall),"a centre fragment inherits the drop");
    Check(Near(m.VelocityAt(centre+Vec3{3,0,0}),{0,-7,0}) &&
          Near(m.VelocityAt(centre-Vec3{3,0,0}),{0,-19,0}),"opposite ends carry opposite tangential velocity");
    const Vec3 a{0.15f,0.72f,-0.31f},rate{0.2f,-0.4f,0.7f},point{-1,2,3};
    const auto spin=DebrisMotion::Of(centre,fall,a,rate);
    const Vec3 measured=(Rotate(point,a+rate*0.001f)-Rotate(point,a-rate*0.001f))*500.f;
    Check(Near(spin.VelocityAt(centre+Rotate(point,a)),fall+measured,0.001f),"Euler rates rotate into world space");
    int first=0,second=0;
    float pose[16]{},other[16]{};other[12]=1;
    DebrisQueue queue;
    queue.Copy(&first,pose,&m);queue.Copy(&second,other,&spin);
    Check(Near(queue.Take(&second,other).omega,spin.omega),"out-of-order spawn gets its own rotation");
    Check(Near(queue.Take(&first,pose).velocity,fall) && !queue.Take(&first,pose).Moving(),"one-shot delivery");
    queue.Copy(&first,pose,&m);queue.Copy(&first,pose,nullptr);
    Check(!queue.Take(&first,pose).Moving(),"reused init does not inherit a cancelled release");
    queue.Copy(&first,pose,&m);
    Check(!queue.Take(&first,other).Moving(),"other transform refused");
    queue.Copy(&first,pose,&m);queue.Clear();
    Check(!queue.Take(&first,pose).Moving(),"mission end forgets pending motion");
}

void CrashSound() {
    const float placed[16]{1,0,0,0, 0,1,0,0, 0,0,1,0, 7,23,5,1};
    const Vec3 local{4,2,-3};
    const RigidMove move{{7,23,5},{12,6,19},Attitude({0.4f,0.2f,-0.6f})};
    alignas(16) float moved[16];
    MoveMatrix(placed,move,moved);
    const CrashPose pose{placed,moved,local};
    unsigned char source[0x1d0]{},copied[sizeof source]{};
    std::memset(source,0x5a,sizeof source);
    int calls=0;
    pose.Enqueue(placed,source,[&](const float* matrix){
        ++calls;
        Check(matrix==moved,"the moved drawable and its sound travel in the same request");
        std::memcpy(copied,source,sizeof source);
    });
    float xyz[3];
    std::memcpy(xyz,copied+0x180,sizeof xyz);
    Check(calls==1 && Near({xyz[0],xyz[1],xyz[2]},move.Point({11,25,2})),"sound at the rotated falling part centre");
    for(std::size_t i=0;i<sizeof source;++i) {
        Check(source[i]==0x5a,"the native stack is restored");
        if(i<0x180 || i>=0x18c)Check(copied[i]==0x5a,"keep w and all other init fields");
    }
    float other[16]{};
    pose.Enqueue(other,source,[&](const float* matrix){
        ++calls;
        Check(matrix==other && source[0x180]==0x5a,"an unrelated release keeps its own pose");
    });
    Check(calls==2,"each request enqueued once");
}

void RotationBounds() {
    const Vec3 half{0.4f,2.0f,1.3f};
    const Vec3 angles{0.21f,0.61f,-0.54f};
    Vec3 measured{};
    for(int x : {-1,1})for(int y : {-1,1})for(int z : {-1,1}) {
        const Vec3 corner=Rotate({x*half.x,y*half.y,z*half.z},angles);
        measured.x=std::max(measured.x,std::fabs(corner.x));
        measured.y=std::max(measured.y,std::fabs(corner.y));
        measured.z=std::max(measured.z,std::fabs(corner.z));
    }
    Check(Near(measured,Extent(half,angles)),"rotated collision bounds enclose the same corners as the rendered box");
    Check(Near(Extent(half,{0,1.5707963f,0}),{half.z,half.y,half.x}),"a quarter turn swaps the horizontal extents");
    const float yaw=1.37f;
    const Vec3 local{1,2,3},old=Rotate(local,{0,yaw,0});
    const auto delta=RelativeAttitude(angles,yaw);
    Check(Near(Turn(delta,old),Rotate(local,angles)),"the Havok world-space delta removes the original placement yaw once");
    Check(Near(Turn(Product(delta,Attitude({0,yaw,0})),local),Rotate(local,angles)),
          "the GPU instance quaternion puts the same attached vertex on the collision surface");
}

void EccentricSupport() {
    constexpr float yaw=1.19f;
    for(float side : {-1.0f,1.0f}) {
        Body part=Detach({0,50,0},{3,4,1},{},yaw,17,{side*2.8f,-4,0});
        const Vec3 towardSupport=Rotate({side,0,0},{0,yaw,0});
        for(int i=0;i<12;++i) {
            int budget=2;
            Step(part,1.0f/60,budget,Air);
        }
        const Vec3 top=Rotate({0,1,0},part.angles);
        Check(part.pinned && Near(part.centre+Rotate(part.pivotArm,part.angles),part.pivotWorld),
              "the surviving edge stays in place while the centre rotates and drops around it");
        Check(top.x*towardSupport.x+top.z*towardSupport.z < -0.001f,
              "the top tilts away from its former support in world space, including a nonzero initial yaw");
        Check(part.centre.y<50 && part.velocity.y<0,"detached components fall");
    }
}

struct Run {
    Body body=Detach({0,3,0},{0.5f,0.8f,0.4f},{1.1f,-2.0f,0},0.3f,91);
    float strongest=0;
    int steps=0;
};

Run Simulate(int fps) {
    Run run;
    for(int i=0;i<fps*2;++i) {
        int budget=8;
        const auto update=Step(run.body,1.0f/fps,budget,Floor);
        run.strongest=std::max(run.strongest,update.impact.speed);
        run.steps+=update.steps;
    }
    return run;
}

void FrameRates() {
    const Run reference=Simulate(60);
    Check(reference.strongest>2 && reference.steps>0,"the frame-rate comparison includes a landing");
    for(int fps : {30,120}) {
        const Run sample=Simulate(fps);
        Check(sample.steps==reference.steps && Near(sample.body.centre,reference.body.centre) &&
              Near(sample.body.velocity,reference.body.velocity) && Near(sample.body.angles,reference.body.angles) &&
              sample.body.sleeping==reference.body.sleeping && Near(sample.strongest,reference.strongest),
              "30, 60 and 120 FPS produce the same fixed-step motion and landing speed");
    }
}

void Landing() {
    Body body=Detach({0,8,0},{0.6f,1.8f,0.9f},{1.5f,0,0},0.4f,37,{0.5f,-1.8f,0});
    float strongest=0;
    for(int frame=0;frame<1800 && !body.sleeping;++frame) {
        int budget=2;
        const auto result=Step(body,1.0f/60,budget,Floor);
        if(result.impact.speed>strongest) {
            strongest=result.impact.speed;
            Check(result.impact.normal.y>0.99f && std::fabs(result.impact.point.y)<0.05f,"impact reports the floor surface");
        }
    }
    Check(strongest>2 && body.sleeping,"a falling, rolling piece reports its landing and goes to sleep");
    Check(Near(Bottom(body),0,0.01f),"the sleeping box rests on the floor");
    const Vec3 settled=body.centre;
    int budget=4,calls=0;
    const auto rest=Step(body,0.1f,budget,[&](const Query& q,Contact& c){++calls;return Floor(q,c);});
    Check(!rest.steps && !calls && budget==4 && Near(settled,body.centre) && rest.impact.speed==0,
          "sleeping debris consumes no step, sweep or impact feedback");
}

void SideWall() {
    constexpr float wall=2.0f;
    Body body=Detach({0,8,0},{0.2f,0.5f,1.0f},{180,0,0},1.5707963f,4);
    body.spin={};
    auto wallSweep=[wall](const Query& q,Contact& hit) {
        const float free=wall-q.from.x-q.Half().x;
        const float travel=q.to.x-q.from.x;
        if(travel<=0 || travel<free)return false;
        hit.fraction=std::max(0.0f,free/travel);
        hit.normal={-1,0,0};
        hit.penetration=std::max(0.0f,-free);
        hit.object=37;
        return true;
    };
    int budget=8;
    float strongest=0;
    for(int frame=0;frame<6 && strongest==0;++frame) {
        const auto update=Step(body,1.0f/60,budget,wallSweep);
        if(update.impact.speed>0) {
            strongest=update.impact.speed;
            Check(update.impact.object==37,"the reported impact keeps the struck object's id");
            Check(update.impact.normal.x< -0.99f && Near(update.impact.point.x,wall,0.05f),"side impact reports the wall");
        }
    }
    Check(strongest>2 && body.centre.x+Extent(body.half,body.angles).x<=wall+0.01f && body.velocity.x<=0.01f,
          "a fast yawed piece cannot pass through a thin wall");
}

// The mass of a storey with a heavy slab sits far below the middle of its bounds. The box must still be the
// real bounds: a box centred on the mass would reach below the true bottom and float the part above the floor.
void LowMassCentre() {
    Body fall=Detach({0,6,0},{1,2,1},{},0.2f,91,{},{0,1.5f,0});
    Settle(fall,Floor);
    Check(fall.sleeping && Near(Bottom(fall),0,0.01f),"a group whose mass sits low lands with its real bottom on the floor");

    Body standing=Detach({0,0.5f,0},{1,2,1},{},0,5,{},{0,1.5f,0});
    standing.spin={};
    Check(Near(Bottom(standing),0),"the test group starts with its real bottom on the floor");
    for(int frame=0;frame<60;++frame) {
        int budget=2;
        Step(standing,1.0f/60,budget,Floor);
        Check(Near(Bottom(standing),0,0.01f),"a group released on the ground is not pushed up");
    }
    Check(standing.sleeping,"a group released on the ground settles where it is");

    // A wall it was joined to overlaps its bounds by 0.2 m. That joint must not shove the group sideways.
    Body joined=Detach({0,0.5f,0},{1,2,1},{},0,5,{},{0,1.5f,0});
    joined.spin={};
    auto room=[](const Query& q,Contact& out) {
        Contact c{};
        bool found=Floor(q,out);
        return Earliest(found,out,SweepBox({1.6f,2,0},{0.8f,2,1},q,c,0,{},false),c,9);
    };
    for(int frame=0;frame<30;++frame) {
        int budget=2;
        Step(joined,1.0f/60,budget,room);
    }
    Check(Near(BoxCentre(joined).x,0,0.01f) && Near(Bottom(joined),0,0.01f),
          "a part joined to the group at release does not push it out by the shortest way");
    // The same overlap against a solid obstacle (one the body was never joined to) is resolved outwards.
    Contact start{};
    const Vec3 at=BoxCentre(joined);
    Check(SweepBox({1.6f,2,0},{0.8f,2,1},{at,at,joined.half,joined.angles,joined.angles},start) &&
          Near(start.penetration,0.2f,0.001f) && start.normal.x< -0.99f &&
          !SweepBox({1.6f,2,0},{0.8f,2,1},{at,at,joined.half,joined.angles,joined.angles},start,0,{},false),
          "only a solid obstacle reports the overlap a body starts in");
}

// Obstacles are exact boxes in the building's own frame, not world bounds inflated by its yaw.
void YawedColumn() {
    constexpr float yaw=0.7853982f;
    auto world=[](const Query& q,Contact& out) {
        Contact c{};
        bool found=Floor(q,out);
        return Earliest(found,out,SweepBox({0,2,0},{0.5f,2,0.5f},q,c,yaw,{}),c,4);
    };
    Body plate=Detach({0,8,0},{0.45f,0.2f,0.45f},{},yaw,3);
    plate.spin={};
    Settle(plate,world);
    Check(plate.sleeping && Near(Bottom(plate),4,0.05f) && plate.restingOn==4,
          "a plate of a 45 degree building lands on the column top");
    // Clear of the column itself, but inside the column's world box inflated by the yaw.
    Body beside=Detach(Rotate({0.85f,8,0},{0,yaw,0}),{0.3f,0.2f,0.3f},{},yaw,3);
    beside.spin={};
    Settle(beside,world);
    Check(beside.sleeping && Near(Bottom(beside),0,0.01f),"a plate beside the column falls past it to the floor");
}

// A rests on B, C rests on A. When B goes, both wake and A reaches the floor promptly.
void RestingWake() {
    bool columnStands=true;
    Body a=Detach({0,4,0},{0.5f,0.5f,0.5f},{},0,11),c=Detach({0,7,0},{0.3f,0.3f,0.3f},{},0,12);
    a.spin={};c.spin={};
    Body ground=Detach({5,0.5f,0},{0.5f,0.5f,0.5f},{},0,13);
    ground.sleeping=true;
    auto sweepA=[&](const Query& q,Contact& out) {
        Contact hit{};
        bool found=Floor(q,out);
        return columnStands ? Earliest(found,out,SweepBox({0,0.5f,0},{1,0.5f,1},q,hit),hit,7) : found;
    };
    auto sweepC=[&](const Query& q,Contact& out) {
        Contact hit{};
        bool found=Floor(q,out);
        found=Earliest(found,out,SweepBox(BoxCentre(a),Extent(a.half,a.angles),q,hit),hit,100);
        if(found && out.object==100)out.velocity=a.velocity;
        return found;
    };
    Settle(a,sweepA);
    Check(a.sleeping && a.restingOn==7 && Near(Bottom(a),1,0.01f),"A sleeps on the column and records it");
    Settle(c,sweepC);
    Check(c.sleeping && c.restingOn==100,"C sleeps on A and records it");

    struct Item { Body* body;std::uint32_t key; };
    std::vector<Item> items{{&a,100},{&c,101},{&ground,102}};
    const auto body=[](Item& i) -> Body& {return *i.body;};
    const auto key=[](const Item& i){return i.key;};
    Check(WakeResting(items,8,body,key)==0 && a.sleeping,"an unrelated support leaves the pile asleep");
    columnStands=false;
    const std::size_t woken=WakeResting(items,7,body,key);
    Check(woken==2 && !a.sleeping && !c.sleeping && ground.sleeping,
          "removing the column wakes A, then C on A, and nothing on the ground");
    bool landed=false;
    for(int frame=0;frame<30 && !landed;++frame) {
        int budget=2;
        Step(a,1.0f/60,budget,sweepA);
        landed=Bottom(a)<=0.01f;
    }
    Check(landed,"A reaches the floor within 0.5 s of its support going");
}

// A slab that comes down on one edge does not stay balanced on it: it turns about that edge until a face lies flat,
// at its own yaw (nothing snaps it to the building's axes). Leaning on a wall it stays leaning.
void SlantedRest() {
    Body slab=Detach({0,1.2f,0},{1.5f,0.1f,0.8f},{},0.3f,21);
    slab.spin={};slab.angles.z=0.5f;
    const Vec3 lowEdge=BoxCentre(slab)+Rotate({-1.5f,-0.1f,0},slab.angles);
    Settle(slab,Floor);
    const Vec3 edgeNow=BoxCentre(slab)+Rotate({-1.5f,-0.1f,0},slab.angles);
    Check(slab.sleeping && Near(slab.angles.z,0,0.01f) && Near(slab.angles.x,0,0.01f) && Near(Bottom(slab),0,0.01f),
          "a slab landing on its edge turns down flat onto its face");
    Check(Near(slab.angles.y,0.3f,0.01f),"turning flat keeps the slab's own yaw");
    Check(std::fabs(edgeNow.x-lowEdge.x)<0.3f && std::fabs(edgeNow.z-lowEdge.z)<0.3f,
          "the slab turns about the edge it landed on, not about its middle");

    Body leaning=Detach({0.1f,1.2f,0},{1.5f,0.1f,0.8f},{0.5f,0,0},0,22);
    leaning.spin={};leaning.angles.z=0.5f;
    auto room=[](const Query& q,Contact& out) {
        Contact c{};
        bool found=Floor(q,out);
        return Earliest(found,out,SweepBox({2,2,0},{0.5f,2,2},q,c),c,5);
    };
    const int frames=Settle(leaning,room);
    Check(leaning.sleeping && frames<600 && leaning.angles.z>0.4f &&
          BoxCentre(leaning).x+Extent(leaning.half,leaning.angles).x<=1.5f+kTouch+0.001f,
          "a slab leaning against a wall falls asleep leaning, not flat and not in the wall");
}

// NW_DANTI01 record 13 (run3 of the live collapse test, BuildingCollapseMode=rigid): with the middle storey (part 3)
// shot away, the top storey and roof (parts 4 and 5) fell, tumbled 0.55 rad and slept on one bottom edge on the
// ground-floor block (part 1, top at 8.10), the other edge 5.4 m above it: "BUILDING CONTACT record=13 parts=2
// speed=0.00 height=13.33 pitch=0.55 asleep=1 on=00000002". The DSTR boxes, placement and seed are the real ones.
void HangingStorey() {
    const float yaw=1.5707963f;
    const Vec3 place{437.179f,0,183.010f};
    struct Part { Vec3 lo,hi; };
    const Part standing[]={{{-5.5f,-4,-5.5f},{5.5f,0.12f,8.69f}},{{-5.25f,0.1f,-5.25f},{5.19f,8.1f,5.25f}},
                           {{-4.12f,0.1f,1.38f},{2.12f,3.1f,3.88f}}};
    const Vec3 lo{-5.25f,12.09f,-5.19f},hi{5.25f,16.72f,5.19f},mass{0.126f,15.18f,0.198f};
    auto world=[&](const Query& q,Contact& out) {
        bool found=SweepFloor(0,q,out);
        for(std::uint32_t k=0;k<3;++k) {
            Contact c{};
            const auto& p=standing[k];
            found=Earliest(found,out,SweepBox((p.lo+p.hi)*0.5f,(p.hi-p.lo)*0.5f,q,c,yaw,place),c,k+1);
        }
        return found;
    };
    Body top=Detach(place+Rotate(mass,{0,yaw,0}),(hi-lo)*0.5f,{},yaw,13+4,{},(hi+lo)*0.5f-mass);
    Check(Near(top.spin.x,0.8f,0.01f),"the test group tumbles as the live one did");
    Settle(top,world);
    const Axes m=Orientation(top.angles);
    Check(top.sleeping && top.restingOn==2 && std::fabs(m.y.y)>0.999f,
          "the fallen top storey lies flat on the ground-floor block");
    Check(Near(Bottom(top),8.1f,0.03f),"its bottom rests on the block's top, not on one edge above it");
}

// A slab landing flat with its weight past the rim of what it hit turns over the rim and comes down beside it.
void OverTheRim() {
    auto world=[](const Query& q,Contact& out) {
        Contact c{};
        bool found=Floor(q,out);
        return Earliest(found,out,SweepBox({0,1,0},{2,1,2},q,c),c,6);
    };
    Body slab=Detach({2.6f,2.5f,0},{1.5f,0.2f,1},{},0,5);
    slab.spin={};
    Settle(slab,world);
    Check(slab.sleeping && Near(Bottom(slab),0,0.05f),"a slab hanging over a ledge tips off it to the floor");
    Check(!(slab.restingOn==6 && slab.centre.y>2.f),"it is not left lying on the ledge with its weight over nothing");
    Body held=Detach({1.f,2.5f,0},{1.5f,0.2f,1},{},0,5);
    held.spin={};
    Settle(held,world);
    Check(held.sleeping && Near(Bottom(held),2,0.01f) && held.restingOn==6 && Near(held.centre.x,1.f,0.01f),
          "a slab with its weight over the ledge stays where it landed");
}

// The turned box's angles: back to the same axes, nearest the old angles, also straight up and down.
void TurnedAngles() {
    const Vec3 cases[]={{0.3f,1.2f,-0.4f},{2.9f,-3.f,1.4f},{0.f,7.f,1.5707963f},{0.4f,-1.f,-1.5707963f},{-0.2f,0.5f,2.5f}};
    bool same=true,near=true;
    for(const Vec3& a:cases) {
        const Axes m=Orientation(a),back=Orientation(AnglesOf(m,a));
        same=same && Near(m.x,back.x,1e-3f) && Near(m.y,back.y,1e-3f) && Near(m.z,back.z,1e-3f);
        const Vec3 b=AnglesOf(m,a);
        near=near && Dot(b-a,b-a)<0.01f;
    }
    Check(same,"angles taken back from turned axes give the same axes");
    Check(near,"angles taken back stay continuous with the body's old angles");
    const Vec3 a{0.1f,0.4f,0.2f};
    const Quaternion q=AxisAngle({0,0,1},0.3f);
    const Axes turned=Orientation(Turned(a,q)),m=Orientation(a);
    Check(Near(turned.y,Turn(q,m.y),1e-4f),"a turn about a world axis turns every body axis");
    Vec3 normal{};
    Check(OverlapDepth({0,1.01f,0},Orientation({}),{1,1,1},{0,-1,0},{2,1,2},normal)<0,"boxes apart do not overlap");
    Check(OverlapDepth({1.4f,1.2f,0},Orientation({0,0,0.7f}),{1,1,1},{0,-1,0},{2,1,2},normal)>0.1f && normal.y>0.5f,
          "a turned box cut into another overlaps it, pushed out upwards");
    // Its world bounds reach under the top edge at (2,0); its slanted face passes above it.
    const Vec3 beside{3.2f,0.3f,0},quarter{0,0,0.7853982f};
    Check(beside.x-Extent({1,1,1},quarter).x<2 && beside.y-Extent({1,1,1},quarter).y<0 &&
          OverlapDepth(beside,Orientation(quarter),{1,1,1},{0,-1,0},{2,1,2},normal)<0,
          "a turned box beside a box's top edge does not overlap it, though its bounds do");
}

void MountedFixtures() {
    using namespace buildingdata;
    // Two storeys and a pair of doors. The lower door reaches grade and its voxels touch the upper
    // door and floor. It cannot keep the upper storey standing after the bottom storey breaks.
    Model m;
    m.parts={{{0,0,0},{8,3,8},{4,1.5f,4},100,1},
             {{0,3,0},{8,6,8},{4,4.5f,4},100,0},
             {{0,0,0},{1,2.6f,1},{.5f,1.3f,.5f},4,1},
             {{0,3,0},{1,5.6f,1},{.5f,4.3f,.5f},4,0}};
    m.sourceModes={0,0,2,2};
    m.anchors={{0,{0,0,0}},{2,{0,0,0}}};
    m.links={{0,1,{},0,0,kACarriesB,20},{0,2,{},0,0,kBCarriesA,2},{1,2,{},0,0,kBCarriesA,1},
             {1,3,{},0,0,kSideContact,1},{2,3,{},0,0,kACarriesB,1}};
    auto pier=m;
    pier.links.erase(pier.links.begin());
    BindMountedFixtures(pier);
    Check(pier.parts[2].anchored && pier.anchors.size()==2,"a real load path through type 2 is retained");
    BindMountedFixtures(m);
    Check(m.anchors.size()==1 && !m.parts[2].anchored && !m.VisualOnly(2),"door keeps collision, not a ground anchor");
    const SupportRules rules;
    Check(Unsupported(m,{1,1,1,1},rules).empty(),"the intact walls carry the fittings");
    Check(std::fabs(CarriedWeight(m,{1,1,1,1})[0]-208.)<1e-6,"fittings still weigh on their shell");
    auto lost=Unsupported(m,{0,1,1,1},rules);
    Check(lost.size()==1 && lost[0].parts==std::vector<std::uint32_t>{1,2,3},"a door cannot hold up the next floor");
    lost=Unsupported(m,{1,0,1,1},rules);
    Check(lost.size()==1 && lost[0].parts==std::vector<std::uint32_t>{3},"a lower door cannot support an upper door");
    lost=Unsupported(m,{0,0,1,1},rules);
    Check(lost.size()==1 && lost[0].parts==std::vector<std::uint32_t>{2,3},"adjacent fittings fall together");
}

void VisualContacts() {
    VisualSupport fixed;
    fixed.Consider(3,10,0,15,-1);
    fixed.Consider(-1,6,0,1,-1);
    Check(fixed.island==-1 && fixed.ordinal==6,"stationary floor holds a fixture as the roof moves");
    VisualSupport split;
    split.Consider(2,6,0,3,4);
    split.Consider(4,10,0.0001f,1,4);
    split.Consider(-1,8,0.25f,100,4);
    Check(split.island==4 && split.ordinal==10,"separated stationary faces do not catch a moving fixture");
    VisualSupport joined;
    joined.Consider(2,6,0,4,-1);
    joined.Consider(3,4,0,4,-1);
    Check(joined.island==3 && joined.ordinal==4,"equal contact patches have a stable selection");
    VisualSupport unsupported;
    unsupported.Consider(-1,8,1,1,-1);
    Check(unsupported.island==-2,"lost final contact results in a purely visual fall");
    // One rail spans the wall and roof; a second rail touching it cannot hold either up.
    buildingdata::Model m;
    m.parts.resize(4);m.visualOnly={0,0,1,1};
    m.supports={{0,0},{1,0},{0,1}};
    m.links={{0,2,{},0,3},{1,2,{},0,3},{2,3,{},0,3}};
    std::vector<std::uint8_t> present{1,1,1,1};
    std::vector<int> owner{-1,3,-1,-1};
    auto select=[&](){return ChooseVisualSupports(m,present,owner,
        [](unsigned,unsigned,const float*) {return 0.f;});};
    auto choices=select();
    Check(choices[2].ordinal==0 && choices[2].island==-1 && choices[2].contacts==2,
          "rail stays on intact wall during roof separation");
    Check(choices[3].contacts==0,"visual-to-visual adjacency is not structural support");
    present[0]=0;choices=select();
    Check(choices[2].island==3 && choices[2].ordinal==1,"only connected moving roof now takes the fixture");
    present[1]=0;choices=select();
    Check(choices[2].island==-2 && choices[2].contacts==2,"fixture separates once both actual supports are gone");
}

void Budget() {
    Body a=Detach({0,20,0},{1,1,1},{},0,1),b=a;
    int calls=0,budget=2;
    auto air=[&](const Query&,Contact&){++calls;return false;};
    const auto first=Step(a,1000,budget,air);
    Check(first.steps==2 && budget==0 && calls>0 && calls<=2*first.steps,"a hitch consumes only the supplied step budget");
    const int before=calls;
    const Vec3 old=b.centre;
    const auto second=Step(b,1.0f/60,budget,air);
    Check(second.steps==0 && calls==before && Near(b.centre,old),"objects share a frame budget without extra sweeps");
}

// 200 falling pieces, every fourth far from the camera: a frame never spends more than the shared budget,
// the round robin reaches everyone within a few frames, and distant pieces cover two intervals per step.
void FrameBudget() {
    constexpr std::size_t count=200;
    std::vector<Body> crowd(count,Detach({0,500,0},{1,1,1},{},0,1));
    std::vector<float> distance2(count,25.f);
    for(std::size_t k=0;k<count;k+=4)distance2[k]=kFarDistance*kFarDistance*4;
    std::vector<int> stepped(count);
    std::size_t cursor=0;
    bool withinBudget=true,strideRight=true;
    for(int frame=0;frame<30;++frame) {
        int budget=kFrameStepBudget,spent=0;
        cursor=StepFrame(distance2,cursor,budget,[&](std::size_t i,int stride,int& left) {
            strideRight=strideRight && stride==(i%4==0 ? 2 : 1);
            const double owed=std::min(0.25,crowd[i].pending+static_cast<double>(1.0f/60));
            const int had=left;
            const auto result=Step(crowd[i],1.0f/60,left,Air,stride);
            spent+=had-left;
            stepped[i]+=result.steps;
            // The backlog lost stride fixed intervals per step taken.
            strideRight=strideRight && std::fabs(owed-crowd[i].pending-result.steps*stride*kStepSeconds)<1e-9;
        });
        withinBudget=withinBudget && spent<=kFrameStepBudget && budget>=0;
    }
    Check(withinBudget,"one frame never steps more than the shared budget");
    Check(strideRight,"distant pieces step at half rate, two fixed intervals per step");
    Check(std::all_of(stepped.begin(),stepped.end(),[](int n){return n>0;}),
          "an overloaded frame rotates so every piece is stepped within a few frames");
}
// Shatter mode, a tall block falling storey by storey (NW_DANTI01 record 17, 2026-12-08): its three bands come loose
// 150 ms apart and the last release leaves nothing of the building standing. Every band must still go to the native
// pieces, the lowest first, and the building is finished (its whole destruction, +0x188) only after the last of them;
// finished at the last release, no band was ever broken.
void SettledRubble() {
    Body b{};
    b.sleeping=true;b.centre={0,5,0};b.half={1,2,3};b.offset={0,1,0};b.angles={0.4f,0.1f,0.3f};
    RubbleSink sink;
    Check(!sink.Advance(100,b,0,2) && !sink.active,"no immediate sink");
    Wake(b);
    Check(!sink.Advance(2000,b,0,2) && !sink.resting,"losing support cancels the hold");
    b.sleeping=true;
    Check(!sink.Advance(2500,b,0,2) && !sink.Advance(4499,b,0,2) && !sink.active,"hold restarts after settling");
    b.restingOn=42;
    Check(!sink.Advance(4500,b,0,2) && sink.active && !b.restingOn,"support released before sinking");
    Check(!sink.Advance(6000,b,0,2) && Near(b.centre.y,(sink.from+sink.to)*0.5f),"halfway on the game clock");
    Check(sink.Advance(7500,b,0,2) && BoxCentre(b).y+Extent(b.half,b.angles).y<0,"rotated rubble fully submerged");
    Check(sink.Advance(8000,b,0,2) && Near(b.centre.y,sink.to),"no further drift after retirement");
    Check(PartPresent(false,false,true) && !PartPresent(false,true,false),"live collision survives a stale draw flag");
    Check(PartPresent(true,true,false) && !PartPresent(true,false,false),"decorations follow the draw flag");
    Check(!ChargesDurability(2,1) && ChargesDurability(3,1),"radius-only hits leave ordinary HP alone");
    for(unsigned k=0;k<8;++k)
        Check(ChargesDurability(2,k)==(k==2 || k==4 || k==5 || k==6),"native durability categories");
    Check(!ChargesDurability(8,1) && !ChargesDurability(4,1),"forced collapse flags do not independently charge HP");
}

void ShatterBands() {
    ShatterClock bands[3];
    for(int b=0;b<3;++b)bands[b].Arm(1000+150*static_cast<std::uint64_t>(b),0.35f);
    auto pending=[&]{return std::any_of(std::begin(bands),std::end(bands),[](const ShatterClock& c){return c.Pending();});};
    // After the last release nothing stands, but the bands are pending: the building is kept.
    Check(!BuildingKept(false,false) && BuildingKept(true,false),"a building with nothing standing and nothing pending is finished");
    Check(BuildingKept(false,pending()),"the released bands keep the building until they are broken");
    Check(!bands[0].Due(1349) && bands[0].Due(1350) && !bands[1].Due(1350),"each band is due its own time after it came loose");
    // No room for the debris this frame: it stays due and pending, never dropped.
    Check(bands[0].Due(1400) && bands[0].Pending(),"a band without room waits, still pending");
    // Queued once: the second look in the same frame does not queue it again.
    bands[0].Queue();
    Check(!bands[0].Due(1400) && bands[0].Pending(),"a queued band is not queued twice and still keeps the building");
    bands[0].Handed();
    Check(!bands[0].Pending() && BuildingKept(false,pending()),"the first band broken, the others still keep the building");
    // The middle band lands hard on the broken first one before its time: due at once.
    bands[1].Landed(1420,9.f,6.f);
    Check(bands[1].Due(1420) && !bands[2].Due(1420),"a hard landing makes the band due at once");
    bands[2].Landed(1420,3.f,6.f);
    Check(!bands[2].Due(1420) && bands[2].Due(1650),"a soft landing keeps the band's own time");
    bands[1].Queue();bands[1].Handed();
    Check(BuildingKept(false,pending()),"the top band still keeps the building");
    bands[2].Queue();bands[2].Handed();
    Check(!BuildingKept(false,pending()),"the last band broken: the building is finished");
    // Rigid mode never arms.
    ShatterClock rigid;rigid.Arm(1000,-1.f);rigid.Landed(1100,50.f,6.f);
    Check(!rigid.Pending() && !rigid.Due(1000000),"a rigid group never shatters and never keeps its building");
}
} // namespace

// The break events' lookups (building_index.h) answer what the scans they replaced did: a record's part, a descriptor's
// ordinal (the lowest of two that share one), and which parts move.
void BuildingLookups() {
    using buildingdata::AddressIndex;
    std::mt19937 random(7);
    for(int round=0;round<200;++round) {
        const unsigned count=random()%64;
        std::vector<unsigned char> memory(256);
        std::vector<const unsigned char*> table;
        AddressIndex index;
        for(unsigned k=0;k<count;++k) {
            table.push_back(memory.data()+random()%(round%2 ? 256 : 48));   // even rounds: many share an address
            if(round%4==3)std::sort(table.begin(),table.end());
        }
        for(unsigned k=0;k<count;++k)index.Add(table[k],k);
        index.Close();
        for(const auto& byte:memory) {
            std::uint32_t scan=AddressIndex::kNone,odd=AddressIndex::kNone;
            for(unsigned k=0;k<count && scan==AddressIndex::kNone;++k)if(table[k]==&byte)scan=k;
            for(unsigned k=0;k<count && odd==AddressIndex::kNone;++k)if(table[k]==&byte && (k&1u))odd=k;
            Check(index.First(&byte)==scan,"an address's first number is the scan's");
            Check(index.FirstOf(&byte,[](std::uint32_t k){return (k&1u)!=0;})==odd,"the first number taken is the scan's");
        }
    }
    AddressIndex none;none.Close();
    int here=0;
    Check(none.First(&here)==AddressIndex::kNone,"an empty table has none");

    struct Member { unsigned ordinal; };
    struct Island { int owner; std::vector<Member> parts; };
    const std::vector<Island> islands{{1,{{0},{3}}},{2,{{1}}},{1,{{5},{99}}},{1,{}}};
    std::vector<std::uint8_t> parts{1,1,0,1,1,1};
    buildingdata::ExcludeMoving(islands,[](const Island& g){return g.owner==1;},parts);
    Check(parts==std::vector<std::uint8_t>{0,1,0,0,1,0},
          "the building's moving parts are cleared, another building's and an ordinal past the end are not its own");
}

int main() {
    BuildingLookups();
    FragmentMotion();
    CrashSound();
    RotationBounds();
    EccentricSupport();
    FrameRates();
    Landing();
    SideWall();
    LowMassCentre();
    YawedColumn();
    RestingWake();
    SlantedRest();
    HangingStorey();
    OverTheRim();
    TurnedAngles();
    MountedFixtures();
    VisualContacts();
    Budget();
    FrameBudget();
    SettledRubble();
    ShatterBands();
    return failures ? 1 : 0;
}
