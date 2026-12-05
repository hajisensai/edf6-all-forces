// Detached building components in a small test world. The sweeps use game world metres, Y up.
#include "../src/building_voxel_motion.h"
#include "../src/building_visual_contacts.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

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
bool Air(Vec3,Vec3,Vec3,Contact&) {return false;}
bool Floor(Vec3 from,Vec3 to,Vec3 half,Contact& hit) {return SweepFloor(0,from,to,half,hit);}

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
    Check(Near(body.centre.y,Extent(body.half,body.angles).y,0.05f),"the sleeping box rests on the floor");
    const Vec3 settled=body.centre;
    int budget=4,calls=0;
    const auto rest=Step(body,0.1f,budget,[&](Vec3 a,Vec3 b,Vec3 h,Contact& c){++calls;return Floor(a,b,h,c);});
    Check(!rest.steps && !calls && budget==4 && Near(settled,body.centre) && rest.impact.speed==0,
          "sleeping debris consumes no step, sweep or impact feedback");
}

void SideWall() {
    constexpr float wall=2.0f;
    Body body=Detach({0,8,0},{0.2f,0.5f,1.0f},{180,0,0},1.5707963f,4);
    body.spin={};
    auto wallSweep=[wall](Vec3 from,Vec3 to,Vec3 half,Contact& hit) {
        const float free=wall-from.x-half.x;
        const float travel=to.x-from.x;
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
    auto air=[&](Vec3,Vec3,Vec3,Contact&){++calls;return false;};
    const auto first=Step(a,1000,budget,air);
    Check(first.steps==2 && budget==0 && calls>0 && calls<=2*first.steps,"a hitch consumes only the supplied step budget");
    const int before=calls;
    const Vec3 old=b.centre;
    const auto second=Step(b,1.0f/60,budget,air);
    Check(second.steps==0 && calls==before && Near(b.centre,old),"objects share a frame budget without extra sweeps");
}
} // namespace

int main() {
    RotationBounds();
    EccentricSupport();
    FrameRates();
    Landing();
    SideWall();
    VisualContacts();
    Budget();
    return failures ? 1 : 0;
}
