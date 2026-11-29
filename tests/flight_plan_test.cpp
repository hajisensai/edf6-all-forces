// A flight's plan before it comes in (src/flight_plan.h; the user, 2026-11-30: 「应该在入场前就决定怎么入场，并且分配高度
// 速度」「一批次的飞机同时投弹竟然会互相躲避」「没机炮的轰炸其实可以不用俯冲投弹」「俯冲投弹的距离不够啊」「飞机不会自动
// 避让实体」): each aircraft made where its lane starts and on its layer, the lanes' order kept, neighbours never level;
// a dive's floor over its lane's top, its bombs' blast and its pull-out, the whole line flown down above it (so its bombs
// go the whole line, SortieFire's kBombLeastAlt never stops them); bombs only fly level; other traffic kept off by size.
#include "../src/flight_plan.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
int failures=0;
void Check(bool ok,const char* what) {
    if(!ok){std::printf("FAIL %s\n",what);++failures;}
}
float Dot2(const float* a,const float* b) { return a[0]*b[0]+a[2]*b[2]; }
}  // namespace

int main() {
    using namespace crew;
    // Entry slots: lane order across the heading, kLaneGun apart, every other a layer up, the lead at the route's entry.
    for(int count=1;count<=8;++count) {
        const support::Route route{{100.0f,400.0f,-3000.0f},{0.6f,0.0f,0.8f}};
        const float side[3]={route.heading[2],0.0f,-route.heading[0]};   // sortie_plan.h LineThrough's side
        float at[8][3];
        for(int i=0;i<count;++i)flightplan::EntrySlot(route,i,count,spread::kLaneGun,at[i]);
        Check(std::fabs(at[0][0]-route.from[0])<1e-3f && std::fabs(at[0][1]-route.from[1])<1e-3f &&
              std::fabs(at[0][2]-route.from[2])<1e-3f,"the lead is made at the route's entry");
        for(int i=0;i<count;++i) {
            const spread::Place lead{0,count,{0,0,0}},mine{i,count,{0,0,0}};
            const float off[3]={at[i][0]-at[0][0],0.0f,at[i][2]-at[0][2]};
            // Where its lane is from the lead's (flight_spread.h LaneLine onMark: across by LaneUnits x LaneGap).
            const float want=(spread::LaneUnits(mine)-spread::LaneUnits(lead))*spread::LaneGap(spread::kPassGunRun);
            Check(std::fabs(Dot2(off,side)-want)<0.01f,"each made in line with its own lane");
            Check(std::fabs(Dot2(off,route.heading))<0.01f,"none ahead of or behind the others");
            for(int o=0;o<count;++o) {
                if(o==i)continue;
                const spread::Place other{o,count,{0,0,0}};
                const int gap=spread::Rank(mine)-spread::Rank(other);
                const float dx=at[i][0]-at[o][0],dz=at[i][2]-at[o][2];
                Check(std::sqrt(dx*dx+dz*dz)>=spread::kLaneGun-0.01f,"no two nearer than a lane abreast");
                if(gap==1 || gap==-1)
                    Check(std::fabs(std::fabs(at[i][1]-at[o][1])-flightplan::kLayerGap)<0.01f,"neighbouring lanes a layer apart");
            }
        }
    }
    // A dive's floor: over its lane's top, its bombs' blast and the pull-out's drop.
    const float speeds[]={90.0f,140.0f,200.0f};
    const float tops[]={-40.0f,0.0f,30.0f,120.0f};
    for(const float v:speeds)for(const float top:tops)for(int bombs=0;bombs<2;++bombs) {
        const float g=6.0f,least=300.0f,run=500.0f;
        float base=sortie::kStrafeFloor;
        if(top+flightplan::kClearOverTop>base)base=top+flightplan::kClearOverTop;
        if(bombs && sortie::kBombLeastAlt+flightplan::kBombClear>base)base=sortie::kBombLeastAlt+flightplan::kBombClear;
        Check(std::fabs(flightplan::DiveBase(top,bombs!=0)-base)<1e-3f,"its base floor");
        const float lead=flightplan::DiveLead(base,sortie::StrafeHeight(run,500.0f,base),run,least);
        Check(lead>=least-0.01f,"its lead no shorter than its guns' least");
        const float f=flightplan::DiveFloor(top,bombs!=0,v,g,lead);
        const float drop=flightplan::PullDrop(v,g,std::fmin(std::atan(base/lead),flightplan::kDiveAngle));
        // A floor raised over base lengthens the run's real lead, so its real slope at the floor is shallower still.
        Check(flightplan::DiveLead(f,sortie::StrafeHeight(run,500.0f,f),run,least)>=lead-0.01f,"the planned slope its steepest");
        const float lowest=f-flightplan::kFloorDip;   // where StrafeNose pushes its nose up
        Check(drop>0.0f,"a pull-out loses height");
        Check(f>=base-0.01f,"never under the strafe's floor, nor a bomber's under its bombs' blast clearance");
        Check(lowest-drop>=top+flightplan::kClearOverTop-0.01f,"its pull-out's bottom still clear of its lane's top");
        Check(lowest-drop>=top+25.0f-0.01f,"the ground guard (kMinAlt 25 m over the top) never lifts it on the line");
        if(top<=0.0f && !bombs)Check(lowest>=sortie::kStrafeFloor*0.6f-0.01f,"over flat ground no lower than the stock dip");
        if(bombs)Check(f>=sortie::kBombLeastAlt+flightplan::kBombClear-0.01f,"a bomber's floor over its bombs' blast");
        // The whole line flown down above it (StrafeHeight in, StrafeLead from there), any length.
        for(float half=100.0f;half<=1200.0f;half+=50.0f) {
            const float over=sortie::StrafeHeight(half,500.0f,f);
            const float runLead=sortie::StrafeLead(half,over,300.0f,sortie::kStrafeLeadMost,f);
            Check(over>=f*1.2f,"it comes in over its floor");
            // Its lead short of kStrafeLeadMost: the curve itself lasts the line down to its floor. Capped (a long line
            // from a capped height): it meets the floor sooner and flies the rest level on it (jet_sortie.cpp StrafeNose).
            if(runLead<sortie::kStrafeLeadMost-0.01f)
                for(float x=0.0f;x<=2.0f*half;x+=25.0f)
                    Check(sortie::StrafeDescent(over,runLead,x)>=f*0.99f,"a dive stays over its floor the whole line");
            if(bombs)Check(f>=sortie::kBombLeastAlt,"its bombs go to the line's end (never under their blast)");
        }
    }
    // The stock floor's numbers are as they were (the default argument).
    for(float half=100.0f;half<=1200.0f;half+=100.0f) {
        const float h=sortie::StrafeHeight(half,600.0f);
        const float stock=sortie::kStrafeFloor*std::exp(2.0f*half/600.0f);
        const float clamped=stock<sortie::kStrafeLow ? sortie::kStrafeLow : stock>sortie::kStrafeTop ? sortie::kStrafeTop : stock;
        Check(std::fabs(h-clamped)<1e-3f,"StrafeHeight unchanged at the stock floor");
        const float lead=sortie::StrafeLead(half,h,300.0f,sortie::kStrafeLeadMost);
        const float ratio=h/sortie::kStrafeFloor;
        float want=ratio>1.05f ? 2.0f*half/std::log(ratio) : sortie::kStrafeLeadMost;
        want=want>sortie::kStrafeLeadMost ? sortie::kStrafeLeadMost : want<300.0f ? 300.0f : want;
        Check(std::fabs(lead-want)<1e-3f,"StrafeLead unchanged at the stock floor");
    }
    // Bombs only: level, high enough over its lane, their throw ahead of it.
    Check(flightplan::LevelRun(false,false),"bombs only fly level");
    Check(!flightplan::LevelRun(true,false) && !flightplan::LevelRun(false,true),"guns or rockets dive");
    Check(flightplan::LevelOver(-50.0f)==flightplan::kLevelLeast,"a level run's least height");
    Check(flightplan::LevelOver(200.0f)==200.0f+flightplan::kLevelOverTop,"a level run over its lane's top");
    Check(std::fabs(flightplan::LevelThrow(150.0f,120.0f,5000.0f)-120.0f*std::sqrt(300.0f/flightplan::kBombFall))<0.01f,
          "a level bomb's throw");
    Check(flightplan::LevelThrow(600.0f,200.0f,1100.0f)==1100.0f,"the throw capped");
    // Traffic: another flight's Arsenal Bird is kept off by both sizes, a flight-mate by kSepWant only.
    {
        const float pos[3]={0,300,0},vel[3]={0,0,150};
        spread::Mate m{};
        m.pos[0]=140.0f;m.pos[1]=300.0f;m.pos[2]=700.0f;m.vel[0]=0.0f;m.vel[1]=0.0f;m.vel[2]=-60.0f;m.wing=1;
        float want[3]={0,0,1},share=1.0f;
        Check(!spread::Separate(pos,vel,0,&m,1,want,&share),"a mate passing 140 m off is let be");
        m.want=flightplan::TrafficWant(flightplan::Size::light,flightplan::Size::arsenal);
        Check(spread::Separate(pos,vel,0,&m,1,want,&share),"the Arsenal Bird passing 140 m off is turned from");
        Check(want[0]<0.0f,"turned away from it");
    }
    // Rooms off the measured collision meshes (flight_plan.h): each size's room covers its widest airframe with the margin.
    {
        using flightplan::Size;
        Check(flightplan::Radius(Size::arsenal)>=101.5f+flightplan::kRoomMargin,"the Arsenal Bird's room covers its 101.5 m");
        Check(flightplan::Radius(Size::carrier)>=40.5f+flightplan::kRoomMargin,"a carrier's covers the Helicarrier's 40.5 m");
        Check(flightplan::Radius(Size::carrier)>=38.7f+flightplan::kRoomMargin,"and the V508's 38.7 m");
        Check(flightplan::Radius(Size::transport)>=20.3f+flightplan::kRoomMargin,"the C-130 transport's covers its 20.3 m");
        Check(flightplan::Radius(Size::gunship)>=25.9f+flightplan::kRoomMargin,"the gunship's covers the BOMBER401 twin's 25.9 m");
        Check(flightplan::Radius(Size::light)<flightplan::Radius(Size::transport) &&
              flightplan::Radius(Size::transport)<flightplan::Radius(Size::gunship) &&
              flightplan::Radius(Size::gunship)<flightplan::Radius(Size::carrier) &&
              flightplan::Radius(Size::carrier)<flightplan::Radius(Size::arsenal),"rooms ordered by size");
        // A hovering helicopter (light, traffic: below every jet's wing) kept off a passing C-130 by both rooms.
        const float pos[3]={0,300,0},vel[3]={0,0,80};
        spread::Mate m{};
        m.pos[0]=40.0f;m.pos[1]=300.0f;m.pos[2]=300.0f;m.wing=-1;
        m.want=flightplan::TrafficWant(Size::transport,Size::light);
        float want[3]={0,0,1},share=1.0f;
        Check(spread::Separate(pos,vel,0,&m,1,want,&share),"a hovering helicopter 40 m off the C-130's line is turned from");
        Check(want[0]<0.0f,"turned away from the helicopter");
    }
    if(failures){std::printf("%d failures\n",failures);return EXIT_FAILURE;}
    std::printf("flight_plan: ok\n");
    return EXIT_SUCCESS;
}
