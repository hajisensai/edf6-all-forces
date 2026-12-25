// The map's NPC commands (src/mapcmd_logic.h) checked offline: the screen and the ground (the centre's ray meets the
// ground at the focus for every map view; a unit projected onto the screen and the ray under that screen point find it
// again), the floor in a cave (src/map_floor.h: the roof seen from above passed through, a lower level kept), the selection (a drag's box, Shift adding; a click picking one, Shift toggling, empty ground clearing; the
// Tab / pad X cycle through one unit at a time and ALL; units gone dropped), what each key press comes to (a command to
// the selection, or the refusal: no unit, no point, online), and the guard formation (slots apart, the first on the point).
//   cmake --build build --target map_cmd_check && build\map_cmd_check.exe      (exit code 1 on a failure)
#include "../src/map_cam.h"
#include "../src/mapcmd_logic.h"
#include <initializer_list>
#include "../src/map_floor.h"
#include <cstdio>

namespace {
int failures=0,cases=0;
void Check(bool ok,const char* what,double a=0.0,double b=0.0) {
    ++cases;
    if(ok)return;
    ++failures;
    std::printf("FAIL %s (%g, %g)\n",what,a,b);
}
bool Near(float a,float b,float tol) { return std::fabs(a-b)<=tol; }

// A made-up cave for map_floor.h: horizontal faces, each a height and its own normal's y (+1 a floor, -1 a roof seen
// from inside); the ray reports the hit's normal as the triangles' own, or turned to face the ray.
struct Face { float y,ny; };
struct Cave {
    const Face* face; int n; bool facing;
    float operator()(const float* a,const float* b,float* hit,float* normal) const {
        float best=2.0f;int k=-1;
        for(int i=0;i<n;++i) {
            const float dy=b[1]-a[1];
            if(std::fabs(dy)<1e-6f)continue;
            const float t=(face[i].y-a[1])/dy;
            if(t>=0.0f && t<=1.0f && t<best){best=t;k=i;}
        }
        if(k<0)return -1.0f;
        float d[3],len=0.0f;
        for(int i=0;i<3;++i){d[i]=b[i]-a[i];hit[i]=a[i]+d[i]*best;len+=d[i]*d[i];}
        float ny=face[k].ny;
        if(facing && ny*d[1]>0.0f)ny=-ny;
        normal[0]=0.0f;normal[1]=ny;normal[2]=0.0f;
        return best*std::sqrt(len);
    }
};

// The map's camera as the HUD draws with it (tools/hud_view.cpp MapCamera: mapcam::Place, field of view 55 deg, the
// game's level right (-f.z, 0, f.x)): a row-vector view-projection.
void MapViewProj(const mapcam::View& v,float w,float h,float* vp) {
    float eye[3],look[3];
    mapcam::Place(v,eye,look);
    float f[3]={look[0]-eye[0],look[1]-eye[1],look[2]-eye[2]};
    float l=std::sqrt(f[0]*f[0]+f[1]*f[1]+f[2]*f[2]);
    for(float& c:f)c/=l;
    float r[3]={-f[2],0.0f,f[0]};
    l=std::sqrt(r[0]*r[0]+r[2]*r[2]);r[0]/=l;r[2]/=l;
    const float u[3]={r[1]*f[2]-r[2]*f[1],r[2]*f[0]-r[0]*f[2],r[0]*f[1]-r[1]*f[0]};
    const float fy=1.0f/std::tan(0.5f*55.0f*mapcam::kPi/180.0f),fx=fy/(w/h),n=1.0f,fa=20000.0f,A=fa/(fa-n),B=-n*fa/(fa-n);
    auto dot=[](const float* a,const float* b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];};
    for(int i=0;i<3;++i){vp[i*4]=r[i]*fx;vp[i*4+1]=u[i]*fy;vp[i*4+2]=f[i]*A;vp[i*4+3]=f[i];}
    vp[12]=-dot(eye,r)*fx;vp[13]=-dot(eye,u)*fy;vp[14]=-dot(eye,f)*A+B;vp[15]=-dot(eye,f);
}
}  // namespace

int main() {
    using namespace mapcmd;
    // --- The screen and the ground: for views over the whole range of the map, the centre's ray meets the level ground at
    // the focus, and ground points on the screen are found again by the ray under them.
    int found=0;
    for(float h=mapcam::kMinHeight;h<=mapcam::kMaxHeight;h*=1.7f)
        for(float pitch=mapcam::kMinPitch;pitch<=mapcam::kMaxPitch;pitch+=0.2f)
            for(float yaw=-3.0f;yaw<=3.0f;yaw+=1.1f) {
                const mapcam::View v{{123.0f,-37.0f,-910.0f},yaw,pitch,h};
                float eye[3],look[3];
                mapcam::Place(v,eye,look);
                float dir[3]={look[0]-eye[0],look[1]-eye[1],look[2]-eye[2]};
                const float len=std::sqrt(dir[0]*dir[0]+dir[1]*dir[1]+dir[2]*dir[2]);
                for(float& d:dir)d/=len;
                float hit[3];
                const bool ok=RayLevel(eye,dir,v.focus[1],hit);
                Check(ok && Near(hit[0],v.focus[0],0.05f) && Near(hit[2],v.focus[2],0.05f) && Near(hit[1],v.focus[1],0.01f),
                      "centre ray meets the ground at the focus",h,pitch);
                float vp[16];
                MapViewProj(v,1920.0f,1080.0f,vp);
                for(float ox=-0.4f;ox<=0.41f;ox+=0.2f)
                    for(float oz=-0.4f;oz<=0.41f;oz+=0.2f) {
                        const float p[3]={v.focus[0]+ox*h,v.focus[1],v.focus[2]+oz*h};
                        float x,y;
                        if(!Project(vp,p,1920.0f,1080.0f,&x,&y) || x<0.0f || x>1920.0f || y<0.0f || y>1080.0f)continue;
                        float e[3],d[3],back[3];
                        const bool rayOk=ScreenRay(vp,1920.0f,1080.0f,x,y,e,d) && RayLevel(e,d,v.focus[1],back);
                        const float tol=0.002f*h;
                        Check(rayOk && Near(back[0],p[0],tol) && Near(back[2],p[2],tol),"the ray under a projected ground point finds it",
                              rayOk ? back[0]-p[0] : -1.0,rayOk ? back[2]-p[2] : -1.0);
                        ++found;
                    }
            }
    Check(found>500,"enough ground points on screen to check",found);
    {
        const float eye[3]={0,100,0},up[3]={0,1,0},level[3]={1,0,0},down[3]={0,-1,0};
        float hit[3];
        Check(!RayLevel(eye,up,0.0f,hit),"a ray away from the ground meets nothing");
        Check(!RayLevel(eye,level,0.0f,hit),"a level ray meets nothing");
        Check(RayLevel(eye,down,20.0f,hit) && Near(hit[1],20.0f,1e-4f),"straight down onto a plane at 20 m",hit[1]);
        const float singular[16]{};
        float inv[16];
        Check(!Invert4(singular,inv),"a singular matrix has no inverse");
        float e[3],d[3];
        Check(!crew::screenview::Ray(singular,0.0,0.0,e,d),"no camera's matrix: no ray");
    }
    // The ray at the track's coordinates (runs 10 and 14 of 2026-12-23), whatever the depth range: the eye and the look it was made of.
    {
        double worstEye=0.0,worstLook=0.0;
        int none=0,n=0;
        for(const double nearest:{0.01,0.1,1.0})
            for(const int depth:{0,1,2})   // the usual, reversed, reversed without a far plane
                for(int k=0;k<4000;++k,++n) {
                    const double yaw=k*0.37,pitch=std::sin(k*0.11)*1.5,at[3]={1700.0+k*0.001,20.0+k*0.05,690.0+k*0.01},sx=1.1,sy=1.95,last=60000.0;
                    const double f[3]={std::sin(yaw)*std::cos(pitch),std::sin(pitch),std::cos(yaw)*std::cos(pitch)},r[3]={std::cos(yaw),0.0,-std::sin(yaw)};
                    const double u[3]={f[1]*r[2]-f[2]*r[1],f[2]*r[0]-f[0]*r[2],f[0]*r[1]-f[1]*r[0]};
                    const double q=depth==0 ? last/(last-nearest) : depth==1 ? -nearest/(last-nearest) : 0.0,t=depth==0 ? -nearest*q : depth==1 ? -last*q : nearest;
                    float vp[16];
                    double back[3]={0.0,0.0,0.0};
                    for(int i=0;i<3;++i) {
                        vp[4*i]=static_cast<float>(r[i]*sx);vp[4*i+1]=static_cast<float>(u[i]*sy);vp[4*i+2]=static_cast<float>(f[i]*q);vp[4*i+3]=static_cast<float>(f[i]);
                        back[0]-=r[i]*at[i];back[1]-=u[i]*at[i];back[2]-=f[i]*at[i];
                    }
                    vp[12]=static_cast<float>(back[0]*sx);vp[13]=static_cast<float>(back[1]*sy);vp[14]=static_cast<float>(back[2]*q+t);vp[15]=static_cast<float>(back[2]);
                    float e[3],d[3];
                    if(!crew::screenview::Ray(vp,0.0,0.0,e,d)){++none;continue;}
                    double off=0.0,turn=0.0;
                    for(int i=0;i<3;++i){off=std::fmax(off,std::fabs(e[i]-at[i]));turn=std::fmax(turn,std::fabs(d[i]-f[i]));}
                    worstEye=std::fmax(worstEye,off);worstLook=std::fmax(worstLook,turn);
                }
        std::printf("the ray at 1700 m: %d views, the eye off by %.6f m, the look by %.8f at most\n",n,worstEye,worstLook);
        Check(!none,"every view has its ray",none);
        Check(worstEye<0.005 && worstLook<2e-6,"the eye and the look the view was made of",worstEye,worstLook);
    }

    // --- The selection: the cycle.
    static const char a=0,b=0,c=0,gone=0;
    const void* ids[]={&a,&b,&c};
    auto one=[](const Selection& s,const void* id){ return s.n==1 && s.id[0]==id; };
    Selection s;
    Cycle(s,ids,3,1);Check(one(s,&a),"none, next: the first");
    Cycle(s,ids,3,1);Check(one(s,&b),"next steps on");
    Cycle(s,ids,3,1);Cycle(s,ids,3,1);Check(IsAll(s,3),"after the last: ALL (every unit)",s.n);
    Cycle(s,ids,3,1);Check(one(s,&a),"after ALL: the first again");
    s.Clear();Cycle(s,ids,3,-1);Check(IsAll(s,3),"none, previous: ALL");
    Cycle(s,ids,3,-1);Check(one(s,&c),"previous from ALL: the last");
    s.Clear();s.Add(&a);Cycle(s,ids,3,-1);Check(IsAll(s,3),"previous from the first: ALL");
    s.Clear();s.Add(&a);s.Add(&c);Cycle(s,ids,3,1);Check(one(s,&a),"a boxed selection, next: the first");
    s.Clear();Cycle(s,ids,1,1);Check(one(s,&a),"one unit: it");
    Cycle(s,ids,1,1);Check(one(s,&a),"one unit: no ALL, it stays");
    s.Clear();Cycle(s,ids,0,1);Check(s.n==0,"no unit: no selection");
    s.Clear();s.Add(&a);s.Add(&gone);s.Add(&c);Keep(s,ids,3);
    Check(s.n==2 && s.Has(&a) && s.Has(&c) && !s.Has(&gone),"a unit no longer listed is dropped",s.n);
    s.Clear();s.Add(&gone);Cycle(s,ids,3,1);Check(one(s,&a),"next from a gone unit: the first");

    // --- The box and the click (screen px).
    const Mark marks[]={{&a,100.0f,100.0f,true},{&b,300.0f,120.0f,true},{&c,310.0f,400.0f,true},{&gone,150.0f,110.0f,false}};
    s.Clear();Box(s,marks,4,50.0f,50.0f,350.0f,200.0f,false);
    Check(s.n==2 && s.Has(&a) && s.Has(&b),"a box takes the units inside it",s.n);
    Check(!s.Has(&gone),"a unit behind the eye is never boxed");
    Box(s,marks,4,350.0f,450.0f,250.0f,350.0f,false);
    Check(one(s,&c),"a new box (corners either way round) replaces the selection",s.n);
    Box(s,marks,4,50.0f,50.0f,150.0f,150.0f,true);
    Check(s.n==2 && s.Has(&a) && s.Has(&c),"Shift + box adds",s.n);
    Box(s,marks,4,500.0f,500.0f,600.0f,600.0f,true);
    Check(s.n==2,"Shift + an empty box changes nothing");
    Box(s,marks,4,500.0f,500.0f,600.0f,600.0f,false);
    Check(s.n==0,"an empty box clears");
    s.Clear();s.Add(&a);s.Add(&b);
    Check(Click(s,marks,4,305.0f,395.0f,22.0f,false)==&c && one(s,&c),"a click on a unit selects it alone");
    Check(Click(s,marks,4,104.0f,96.0f,22.0f,true)==&a && s.n==2 && s.Has(&a) && s.Has(&c),"Shift + click adds");
    Check(Click(s,marks,4,104.0f,96.0f,22.0f,true)==&a && one(s,&c),"Shift + click on a selected one takes it out");
    Check(Click(s,marks,4,700.0f,700.0f,22.0f,true)==nullptr && one(s,&c),"Shift + click on empty ground keeps the selection");
    Check(Click(s,marks,4,700.0f,700.0f,22.0f,false)==nullptr && s.n==0,"a click on empty ground clears");
    Check(Click(s,marks,4,150.0f,110.0f,22.0f,false)==nullptr,"a unit behind the eye is never clicked");
    const Mark close[]={{&a,100.0f,100.0f,true},{&b,112.0f,100.0f,true}};
    Check(Click(s,close,2,109.0f,100.0f,22.0f,false)==&b,"two in reach: the nearer");
    // The squad panel's order and fold (the user, 2026-10-09: "小队太多了…看不过来"; 37 squads in that mission).
    {
        Check(SquadRank(true,false,false)<SquadRank(false,false,false) && SquadRank(false,false,false)<SquadRank(false,false,true) &&
              SquadRank(false,false,true)<SquadRank(false,true,false) && SquadRank(true,true,true)==SquadRank(false,true,false),
              "the panel's order: the player's, the free, the riding, a script's");
        Check(RosterListed(0) && RosterListed(1) && !RosterListed(2) && !RosterListed(3),"the roster lists the ones that take orders only");
    }
    // The roster (the user, 2026-11-27: 「左上角的小队也可以重新设计吧」): grouped by class, a header each, folded groups
    // only their header, the lines capped with one line for the rows left out; no text wall for the unlisted.
    {
        Check(SquadClass("RANGER")==0 && SquadClass("WING DIVER x3")==1 && SquadClass("FENCER")==2 && SquadClass("AIR RAIDER x1")==3 &&
              SquadClass("RANGERS")==kRosterGroups-1 && SquadClass(nullptr)==kRosterGroups-1,"a squad's group by its class word");
        const int cls[]={2,0,-1,2,0,3};   // two fencers, two rangers, one not listed, an air raider
        RosterLine out[16];int hidden=-1;
        int n=RosterLines(cls,6,kRosterAllOpen,16,out,&hidden);
        const RosterLine want[]={{0,kRosterHead},{0,1},{0,4},{2,kRosterHead},{2,0},{2,3},{3,kRosterHead},{3,5}};
        bool same=n==8 && hidden==0;
        for(int i=0;same && i<8;++i)same=out[i].group==want[i].group && out[i].row==want[i].row;
        Check(same,"open: each group's header, then its rows in their order; the groups in class order; the unlisted out");
        n=RosterLines(cls,6,kRosterAllOpen&~(1u<<2),16,out,&hidden);
        Check(n==6 && out[3].group==2 && out[3].row==kRosterHead && out[4].group==3 && hidden==0,"a folded group: its header only");
        n=RosterLines(cls,6,kRosterAllOpen,5,out,&hidden);
        int heads=0;for(int i=0;i<n;++i)heads+=out[i].row==kRosterHead;
        Check(n==5 && heads==3 && out[4].row==kRosterMore && hidden==4,"capped: every header kept, one line for the rows left out");
        int many[40];for(int& v:many)v=1;
        n=RosterLines(many,40,kRosterAllOpen,kRosterLinesMost,out,&hidden);
        Check(n==kRosterLinesMost && out[0].row==kRosterHead && out[n-1].row==kRosterMore && hidden==40-(kRosterLinesMost-2),
              "40 squads of one class: fits the lines, the rest counted");
        n=RosterLines(many,40,0,kRosterLinesMost,out,&hidden);
        Check(n==1 && hidden==0,"folded: one header line");
        Check(RosterLines(cls,0,kRosterAllOpen,16,out,&hidden)==0,"no squads: no lines");
        const int orders[]={3,1,3,1,1};
        Check(CommonOrder(orders,5)==1 && CommonOrder(orders,3)==3,"a group's order: the most common, the first of a tie");
        Check(RosterCode(3,true)!=RosterCode(3,false) && (RosterCode(3,true)&~kRosterFoldBit)==3,"a header's codes: its group, the arrow apart");
    }
    // Shown but not picked (Mark::pick; the user, 2026-10-09: a box of 30 units none of which took the order; a tank's
    // crew squad selected with the tank): the box passes over them, a click on one leaves the selection as it was.
    {
        int tank=0,crew=0,script=0;
        const Mark field[]={{&tank,200.0f,200.0f,true,true},{&crew,201.0f,199.0f,true,false},{&script,260.0f,220.0f,true,false}};
        s.Clear();Box(s,field,3,150.0f,150.0f,300.0f,300.0f,false);
        Check(one(s,&tank),"a box over a tank and its riding crew and a script's squad: the tank alone",s.n);
        Check(Click(s,field,3,260.0f,220.0f,22.0f,false)==&script && one(s,&tank),"a click on a script's squad: named, the selection kept");
        s.Clear();
        Check(Click(s,field,3,203.0f,198.0f,22.0f,false)==&tank && one(s,&tank),"a click on the crew over its tank: the tank");
        const Mark alone[]={{&crew,201.0f,199.0f,true,false}};
        Check(Click(s,alone,1,203.0f,198.0f,22.0f,false)==&crew && one(s,&tank),"a click on a riding crew alone: named, not picked");
    }
    // The enemy under the pointer (mapcmd.cpp Hover): an enemy has a mark at its lock point and one up its pin; either
    // under the pointer finds it, behind the eye never, out of reach none.
    const Mark foes[]={{&a,400.0f,300.0f,true},{&a,400.0f,240.0f,true},{&b,600.0f,300.0f,true},{&b,600.0f,240.0f,false}};
    Check(Nearest(foes,4,402.0f,244.0f,22.0f)==1,"hover: an enemy found up its pin");
    Check(Nearest(foes,4,398.0f,305.0f,22.0f)==0,"hover: an enemy found at its lock point");
    Check(Nearest(foes,4,600.0f,242.0f,22.0f)<0,"hover: a mark behind the eye is never under the pointer");
    Check(Nearest(foes,4,500.0f,300.0f,22.0f)<0,"hover: nothing within reach");
    Check(Nearest(foes,0,400.0f,300.0f,22.0f)<0,"hover: no enemies");
    {   // A box on a real map view: the left half of the screen takes exactly the units drawn there.
        const mapcam::View v{{0.0f,0.0f,0.0f},0.6f,mapcam::kStartPitch,mapcam::kStartHeight};
        float vp[16];
        MapViewProj(v,1920.0f,1080.0f,vp);
        static char unit[25];
        Mark m[25];
        int left=0;
        for(int i=0;i<25;++i) {
            const float p[3]={static_cast<float>(i%5-2)*120.0f,0.0f,static_cast<float>(i/5-2)*120.0f};
            m[i]=Mark{&unit[i],0.0f,0.0f,false};
            m[i].on=Project(vp,p,1920.0f,1080.0f,&m[i].x,&m[i].y);
            left+=m[i].on && m[i].x>=0.0f && m[i].x<960.0f && m[i].y>=0.0f && m[i].y<=1080.0f ? 1 : 0;
        }
        Selection boxed;
        Box(boxed,m,25,0.0f,0.0f,959.99f,1080.0f,false);
        Check(boxed.n==left && left>0 && left<25,"a box over the left half takes the units drawn there",boxed.n,left);
    }

    // --- The presses.
    const float point[3]={10.0f,2.0f,-30.0f};
    const Press none{},guard{false,false,true,false,false},follow{false,false,false,true,false},release{false,false,false,false,true};
    Step st=Decide(0,guard,true,point,true);
    Check(!st.issue && st.why==Refusal::noUnit,"guard with nothing selected: refused (no unit)");
    st=Decide(2,guard,false,point,true);
    Check(!st.issue && st.why==Refusal::disabled,"the plugin off: refused");
    st=Decide(2,guard,true,point,false);
    Check(!st.issue && st.why==Refusal::noPoint,"guard with no ground at the pointer: refused");
    st=Decide(1,follow,true,point,false);
    Check(st.issue && st.cmd.order==Order::follow,"follow needs no point");
    st=Decide(3,guard,true,point,true);
    // G (and pad Y) give an attack-move since 2026-10-09: it turns into a guard of its point once there (the GUARD button
    // went from the card, the user: "看看还有什么指令能砍一砍").
    Check(st.issue && st.cmd.order==Order::attackMove && st.cmd.at[0]==10.0f && st.cmd.at[1]==2.0f && st.cmd.at[2]==-30.0f,
          "G: an attack-move to the pointer's point");
    st=Decide(3,release,true,point,true);
    Check(st.issue && st.cmd.order==Order::none,"release");
    st=Decide(3,none,true,point,true);
    Check(!st.issue && st.why==Refusal::none,"no press: nothing");
    // The squads' orders (docs/notes/npc-ai-design.md §6.2): no point needed; focus needs a mark; vehicles take only three.
    Press engage{};engage.engage=true;
    st=Decide(2,engage,true,point,false);
    Check(st.issue && st.cmd.order==Order::engage,"engage needs no point");
    Press focus{};focus.focus=true;
    st=Decide(2,focus,true,point,true,false);
    Check(!st.issue && st.why==Refusal::noMark,"focus with no mark: refused");
    st=Decide(2,focus,true,point,true,true);
    Check(st.issue && st.cmd.order==Order::focus,"focus on the mark");
    Press dismiss{};dismiss.dismiss=true;dismiss.recruit=true;
    st=Decide(1,dismiss,true,point,true);
    Check(st.issue && st.cmd.order==Order::dismiss,"dismiss before recruit (one order a frame)");
    Press recruit{};recruit.recruit=true;
    st=Decide(1,recruit,false,point,true);
    Check(!st.issue && st.why==Refusal::disabled,"recruit with the plugin off: refused");
    Press board{};board.board=true;
    Check(Decide(1,board,true,point,true).cmd.order==Order::board,"board");
    Press off{};off.dismount=true;
    Check(Decide(1,off,true,point,true).cmd.order==Order::dismount,"dismount");
    Press allOff{};allOff.dismountAll=true;allOff.dismount=true;
    Check(Decide(1,allOff,true,point,true).cmd.order==Order::dismountAll,"ALL OUT before DISMOUNT (Shift+N sets only it)");
    Press away{};away.withdraw=true;
    Check(Decide(1,away,true,point,false).issue && Decide(1,away,true,point,false).cmd.order==Order::withdraw,
          "the WITHDRAW button gives its order (no point)");
    // Which seats a dismount empties (the user, 2026-10-09: "下车是除了驾驶员，炮手等操作席都下车。全体下车是全部人").
    Check(!LeavesSeat(kSeatDriver,false) && !LeavesSeat(kSeatGunner,false) && LeavesSeat(kSeatPassenger,false),
          "DISMOUNT: the passengers off, the driver and the gunners stay");
    Check(LeavesSeat(kSeatDriver,true) && LeavesSeat(kSeatGunner,true) && LeavesSeat(kSeatPassenger,true),"ALL OUT: every seat");
    Check(DismountOrder(Order::dismount) && DismountOrder(Order::dismountAll) && !DismountOrder(Order::board) &&
          !VehicleOrder(Order::dismountAll) && !PointOrder(Order::dismountAll),"the dismounts: no point, no vehicle's own order");
    Check(VehicleOrder(Order::guard) && VehicleOrder(Order::follow) && VehicleOrder(Order::none),"vehicles: guard, follow, release");
    Check(!VehicleOrder(Order::engage) && !VehicleOrder(Order::dismiss) && !VehicleOrder(Order::board),"vehicles: no squad orders");
    Check(!VehicleOrder(Order::focus) && AirOrder(Order::focus) && AirOrder(Order::guard) && AirOrder(Order::none) &&
          !AirOrder(Order::engage) && !AirOrder(Order::board),"aircraft: a vehicle's orders and focus fire, no other squad order");

    // --- The formation.
    float out[3];
    Formation(0,1,point,30.0f,out);
    Check(out[0]==point[0] && out[2]==point[2],"one unit: on the point");
    const int counts[]={2,7,8,19,40};
    for(int k:counts) {
        float slot[40][3];
        for(int i=0;i<k;++i)Formation(i,k,point,30.0f,slot[i]);
        Check(slot[0][0]==point[0] && slot[0][2]==point[2],"the first slot: the point itself",k);
        float least=1e9f,most=0.0f;
        for(int i=0;i<k;++i) {
            most=std::fmax(most,std::sqrt((slot[i][0]-point[0])*(slot[i][0]-point[0])+(slot[i][2]-point[2])*(slot[i][2]-point[2])));
            for(int j=i+1;j<k;++j)
                least=std::fmin(least,std::sqrt((slot[i][0]-slot[j][0])*(slot[i][0]-slot[j][0])+(slot[i][2]-slot[j][2])*(slot[i][2]-slot[j][2])));
        }
        Check(least>=29.0f,"slots at least the spacing apart (no two on one spot)",k,least);
        int need=0;
        while(1+3*need*(need+1)<k)++need;   // rings of 6, 12, 18... round the point hold 1 + 3 r (r + 1)
        const float rings=static_cast<float>(need);
        Check(most<=30.0f*rings+0.01f,"slots within their rings",k,most);
    }

    // --- The floor in a cave (map_floor.h).
    {
        using mapfloor::Normals;
        const Face cave[]={{0.0f,1.0f},{12.0f,-1.0f}};                            // a floor and its roof
        const Face two[]={{0.0f,1.0f},{12.0f,-1.0f},{20.0f,1.0f},{32.0f,-1.0f}};     // two levels
        const Cave own{cave,2,false},facing{cave,2,true},levels{two,4,false};
        // Learn: a floor seen from above and from just under it, as heli.cpp LearnMapNormals casts.
        auto learn=[](const Cave& c){
            float h1[3],n1[3],h2[3],n2[3];
            const float top[3]={0.0f,1.5f,0.0f},bottom[3]={0.0f,-20.0f,0.0f};
            c(top,bottom,h1,n1);
            const float u[3]={0.0f,h1[1]-0.08f,0.0f},o[3]={0.0f,h1[1]+0.08f,0.0f};
            c(u,o,h2,n2);
            return mapfloor::Learn(n1,n2);
        };
        Check(learn(own)==Normals::own,"learn: the triangles' own normals");
        Check(learn(facing)==Normals::facing,"learn: normals facing the ray");
        const float wall[3]={1.0f,0.0f,0.0f},down[3]={0.0f,-1.0f,0.0f};
        Check(mapfloor::Learn(wall,down)==Normals::unknown,"learn: no floor, nothing learned");
        // The pointer's ray from the map's eye over the cave: through the roof's back onto the floor.
        float hit[3];
        const float eye[3]={0.0f,300.0f,-200.0f},end[3]={0.0f,-300.0f,200.0f};
        float m=mapfloor::Floor(eye,end,Normals::own,own,hit);
        Check(m>0.0f && Near(hit[1],0.0f,0.01f) && Near(hit[2],0.0f,0.5f),"pick: the cave's floor, not its roof",hit[1],hit[2]);
        Check(Near(m,std::sqrt(300.0f*300.0f+200.0f*200.0f),0.2f),"pick: metres from the eye to the floor",m);
        m=mapfloor::Floor(eye,end,Normals::own,levels,hit);
        Check(m>0.0f && Near(hit[1],20.0f,0.01f),"pick: the upper level's floor first",hit[1]);
        m=mapfloor::Floor(eye,end,Normals::facing,own,hit);
        Check(m>0.0f && Near(hit[1],12.0f,0.01f),"pick, normals facing the ray: the first hit as before",hit[1]);
        m=mapfloor::Floor(eye,end,Normals::unknown,own,hit);
        Check(m>0.0f && Near(hit[1],12.0f,0.01f),"pick, normals not known: the first hit as before",hit[1]);
        // The ground under a point: of the floors there, the one nearest the height asked about.
        const float top[3]={5.0f,4000.0f,5.0f},bottom[3]={5.0f,-4000.0f,5.0f};
        float h=0.0f;
        Check(mapfloor::Near(top,bottom,1.0f,Normals::own,own,&h) && h==0.0f,"ground: the cave's floor under a unit in it",h);
        Check(mapfloor::Near(top,bottom,21.0f,Normals::own,levels,&h) && h==20.0f,"ground: the upper level for a unit up there",h);
        Check(mapfloor::Near(top,bottom,3.0f,Normals::own,levels,&h) && h==0.0f,"ground: the lower level for a unit down there",h);
        Check(mapfloor::Near(top,bottom,1.0f,Normals::facing,own,&h) && h==0.0f,"ground, normals facing: still the nearest (the floor)",h);
        Check(mapfloor::Near(top,bottom,5000.0f,Normals::own,levels,&h) && h==20.0f,"ground: high over a cave, its top floor",h);
        const Face flat[]={{3.0f,1.0f}};
        const Cave open{flat,1,false};
        Check(mapfloor::Near(top,bottom,50.0f,Normals::own,open,&h) && h==3.0f,"ground: open ground as before",h);
        // A building on open ground: its roof, its underside half a metre up, the ground under it. A slot asked for at
        // ground height but inside its footprint stands on the roof (the ground there has no room over it).
        const Face building[]={{30.0f,1.0f},{0.5f,-1.0f},{0.0f,1.0f}};
        const Cave block{building,3,false};
        auto room=[&](const float* p){
            float hh[3],nn[3];
            const float lo[3]={p[0],p[1]+0.3f,p[2]},hi[3]={p[0],p[1]+2.5f,p[2]};
            return block(lo,hi,hh,nn)<0.0f;
        };
        Check(mapfloor::Near(top,bottom,0.0f,Normals::own,block,room,&h) && h==30.0f,"slot: inside a building's footprint, on its roof",h);
        Check(mapfloor::Near(top,bottom,0.0f,Normals::own,block,&h) && h==0.0f,"ground (any): the ground nearest",h);
        // An obstructed floor just below the requested height must not stop the search: a lower cave floor can be
        // nearer than the already accepted roof. The y=0 floor has only 1 m clearance; y=-5 has 4 m.
        const Face obstructed[]={{30.0f,1.0f},{1.0f,-1.0f},{0.0f,1.0f},{-1.0f,-1.0f},{-5.0f,1.0f}};
        const Cave lower{obstructed,5,false};
        auto lowerRoom=[&](const float* p){
            float hh[3],nn[3];
            const float lo[3]={p[0],p[1]+0.3f,p[2]},hi[3]={p[0],p[1]+2.5f,p[2]};
            return lower(lo,hi,hh,nn)<0.0f;
        };
        const bool lowerFound=mapfloor::Near(top,bottom,0.5f,Normals::own,lower,lowerRoom,&h);
        Check(lowerFound && Near(h,-5.0f,0.01f),
              "slot: skip an obstructed floor below the reference to find a nearer standable lower level",h);
        // Five cave levels over the one asked about (two hits each from the sky): still found.
        const Face deep[]={{0.0f,1.0f},{8.0f,-1.0f},{20.0f,1.0f},{28.0f,-1.0f},{40.0f,1.0f},{48.0f,-1.0f},{60.0f,1.0f},
                           {68.0f,-1.0f},{80.0f,1.0f},{88.0f,-1.0f},{100.0f,1.0f},{108.0f,-1.0f}};
        const Cave stack{deep,12,false};
        Check(mapfloor::Near(top,bottom,1.0f,Normals::own,stack,&h) && Near(h,0.0f,0.01f),"ground: the bottom level under five more",h);
        const Cave empty{flat,0,false};
        Check(!mapfloor::Near(top,bottom,0.0f,Normals::own,empty,&h),"ground: none (off the world)");
    }

    // --- The map view's eye over the fixed world only (map_floor.h Fixed / BodyOf; the user, 2026-10-17: with a sky
    // platform up, the M view stayed over it and could not go below). Horizontal faces, each on a body of its own.
    {
        using mapfloor::Body;
        Check(mapfloor::BodyOf(0x1u)==Body::fixed,"body flags: static");
        Check(mapfloor::BodyOf(0x9u)==Body::fixed,"body flags: static, active bit too");
        Check(mapfloor::BodyOf(0x2u)==Body::moving && mapfloor::BodyOf(0x6u)==Body::moving && mapfloor::BodyOf(0xAu)==Body::moving,
              "body flags: dynamic / keyframed / active dynamic");
        Check(mapfloor::BodyOf(0x0u)==Body::unknown && mapfloor::BodyOf(0x8u)==Body::unknown,"body flags: no live body");
        struct Slab { float y; std::uint32_t body; };
        struct World {
            const Slab* slab; int n;
            float operator()(const float* a,const float* b,float* hit,std::uint32_t* body) const {
                float best=2.0f;int k=-1;
                for(int i=0;i<n;++i) {
                    const float dy=b[1]-a[1];
                    if(std::fabs(dy)<1e-6f)continue;
                    const float t=(slab[i].y-a[1])/dy;
                    if(t>=0.0f && t<=1.0f && t<best){best=t;k=i;}
                }
                if(k<0)return -1.0f;
                float len=0.0f;
                for(int i=0;i<3;++i){hit[i]=a[i]+(b[i]-a[i])*best;len+=(b[i]-a[i])*(b[i]-a[i]);}
                *body=slab[k].body;
                return best*std::sqrt(len);
            }
        };
        // Bodies 0 terrain, 1 a building's roof, 2 / 3 a sky platform's top and underside (an Earth Eater's part), 4 one
        // of unknown kind.
        const Body kinds[]={Body::fixed,Body::fixed,Body::moving,Body::moving,Body::unknown};
        auto kind=[&](std::uint32_t b){ return b<5u ? kinds[b] : Body::unknown; };
        const float top[3]={0.0f,4200.0f,0.0f},bottom[3]={0.0f,-3800.0f,0.0f};
        float hit[3];
        const Slab sky[]={{420.0f,2u},{380.0f,3u},{0.0f,0u}};
        const World platform{sky,3};
        float m=mapfloor::Fixed(top,bottom,platform,kind,hit);
        Check(m>0.0f && Near(hit[1],0.0f,0.01f),"eye floor: through a sky platform's top and underside to the terrain",hit[1]);
        Check(Near(m,4200.0f,0.5f),"eye floor: metres from the top of the ray",m);
        // The eye kept kEyeClear (map.cpp: 40 m) over it: a view 250 m up under a platform at 380..420 m stays at 250.
        const float clear=40.0f,eye=250.0f;
        Check(eye>=hit[1]+clear,"eye under the platform is not lifted over it",eye,hit[1]+clear);
        // What stays: a building's roof (fixed) holds the eye over it, so does a fixed slab over a cave (its rock).
        const Slab roofed[]={{420.0f,2u},{380.0f,3u},{60.0f,1u},{0.0f,0u}};
        const World town{roofed,4};
        m=mapfloor::Fixed(top,bottom,town,kind,hit);
        Check(m>0.0f && Near(hit[1],60.0f,0.01f),"eye floor: a building's roof under the platform still counts",hit[1]);
        const Slab rock[]={{300.0f,0u},{12.0f,0u},{0.0f,0u}};
        const World cave{rock,3};
        m=mapfloor::Fixed(top,bottom,cave,kind,hit);
        Check(m>0.0f && Near(hit[1],300.0f,0.01f),"eye floor: a cave's rock top, as before",hit[1]);
        // A body of unknown kind (no body table: the old answer) stops the ray as before.
        const Slab odd[]={{420.0f,4u},{0.0f,0u}};
        const World unknown{odd,2};
        m=mapfloor::Fixed(top,bottom,unknown,kind,hit);
        Check(m>0.0f && Near(hit[1],420.0f,0.01f),"eye floor: an unknown body stops it, the old first hit",hit[1]);
        // Only moving bodies under it: nothing found (map.cpp TopAt falls back to the focus's level).
        const Slab only[]={{420.0f,2u},{380.0f,3u}};
        const World air{only,2};
        Check(mapfloor::Fixed(top,bottom,air,kind,hit)<0.0f,"eye floor: none when only moving bodies are on the ray");
        // A stack of moving bodies longer than the hits looked at: none (not the last moving one).
        Slab many[mapfloor::kMaxHitsDown+1];
        for(int i=0;i<=mapfloor::kMaxHitsDown;++i)many[i]=Slab{1000.0f-10.0f*static_cast<float>(i),2u};
        const World pile{many,mapfloor::kMaxHitsDown+1};
        Check(mapfloor::Fixed(top,bottom,pile,kind,hit)<0.0f,"eye floor: gives up past kMaxHitsDown moving hits");
    }

    // --- The RTS orders (the user, 2026-10-09): move and attack-move take the pointer's point as guard does; the right
    // button's order; what a move does over the soldiers' own fight (Pursuit) and that it ends as a guard of its point.
    {
        Press move{};move.move=true;
        st=Decide(2,move,true,point,true);
        Check(st.issue && st.cmd.order==Order::move && st.cmd.at[0]==10.0f && st.cmd.at[2]==-30.0f,"move: the pointer's point");
        Check(!Decide(2,move,true,point,false).issue && Decide(2,move,true,point,false).why==Refusal::noPoint,"move with no ground: refused");
        Press am{};am.attackMove=true;am.guard=true;
        Check(Decide(1,am,true,point,true).cmd.order==Order::attackMove,"attack-move and G together: one attack-move");
        Check(PointOrder(Order::guard) && PointOrder(Order::move) && PointOrder(Order::attackMove) && !PointOrder(Order::focus) &&
              !PointOrder(Order::follow),"the point orders");
        Check(VehicleOrder(Order::move) && VehicleOrder(Order::attackMove) && VehicleCommandOf(Order::move)==Order::guard &&
              VehicleCommandOf(Order::attackMove)==Order::guard && VehicleCommandOf(Order::follow)==Order::follow,
              "a vehicle takes a move / attack-move as its post's guard");
        Check(static_cast<int>(kLastOrder)==static_cast<int>(Order::decoy) && static_cast<int>(Order::recruit)==8 &&
              static_cast<int>(Order::attackMove)==10 && static_cast<int>(Order::withdraw)==11 && static_cast<int>(Order::dismountAll)==12,
              "the wire's order values: recruit stays 8, the new ones after it (move, attack-move, withdraw, dismount all, hold)");
        Check(!VehicleOrder(Order::withdraw) && !AirOrder(Order::withdraw) && !PointOrder(Order::withdraw),
              "withdraw: a squad's transport order, no vehicle's own and no point");
        // The command's priority over the soldier's own fight.
        Check(PursuitOf(Order::move).forced && !PursuitOf(Order::move).fightFirst,"move: forced, before its dodge / combat spot");
        Check(!PursuitOf(Order::attackMove).forced && PursuitOf(Order::attackMove).fightFirst,"attack-move: fights first, then walks on");
        Check(!PursuitOf(Order::guard).forced && !PursuitOf(Order::guard).fightFirst && !PursuitOf(Order::engage).forced,
              "guard and engage: the soldier's own fight as before");
        {   // Pursues (the user, 2026-10-09: "一个移动攻击是全消灭再走。一个移动攻击是先走次要消灭"): a move always walks;
            // an attack-move's squad stands while it fights (AttackMoveHolds) and walks on once the ground is clear.
            const auto mv=PursuitOf(Order::move),atk=PursuitOf(Order::attackMove),gd=PursuitOf(Order::guard);
            Check(Pursues(mv,true) && Pursues(mv,false),"move: walks whatever it fights");
            Check(!Pursues(atk,true) && Pursues(atk,false),"attack-move: stands while it holds, walks once clear");
            Check(!Pursues(gd,false) && !Pursues(gd,true),"guard: never pursues");
            constexpr unsigned long long g=kAttackMoveGraceMs,never=~0ull;
            Check(!AttackMoveHolds(false,0,0),"no target round the squad: clear, it walks on");
            Check(AttackMoveHolds(true,0,never) && AttackMoveHolds(true,g-1,never),"a target: it stands, the first shot given its grace");
            Check(AttackMoveHolds(true,60000,0) && AttackMoveHolds(true,60000,g-1),"...and as long as it keeps firing, however long");
            Check(!AttackMoveHolds(true,g,never) && !AttackMoveHolds(true,60000,g),
                  "a target none can shoot at (behind a wall, out of reach): past the grace it walks on, not stuck");
        }
        Check(Arrive(Order::move,5.0f,6.0f)==Order::guard && Arrive(Order::attackMove,6.0f,6.0f)==Order::guard,"at the point: a guard of it");
        Check(Arrive(Order::move,6.5f,6.0f)==Order::move && Arrive(Order::guard,0.0f,6.0f)==Order::guard &&
              Arrive(Order::follow,0.0f,6.0f)==Order::follow,"not there yet / other orders: unchanged");
        // The right button let go on the map.
        Check(!RightClickOrder(0,true,true).issue && !RightClickOrder(0,false,true).issue,"nothing selected: nothing");
        Check(RightClickOrder(3,false,true).issue && RightClickOrder(3,false,true).order==Order::move,"on the ground: move there");
        Check(RightClickOrder(1,true,false).issue && RightClickOrder(1,true,false).order==Order::focus,"on an enemy: attack it");
        Check(!RightClickOrder(2,false,false).issue,"no ground under it: nothing");
        // Recruitment offered: nobody's, on foot, not cooling down.
        Check(OffersRecruit(false,false,false,false),"a free squad on foot: offered");
        Check(!OffersRecruit(false,false,false,true),"riding a vehicle: not offered");
        Check(!OffersRecruit(true,false,false,false) && !OffersRecruit(false,true,false,false) && !OffersRecruit(false,false,true,false),
              "the player's own, a script's, a dismissed one: not offered");
        // VanillaRecruit=0: a script's squad the stock walk-up would have let in is recruited from the map instead.
        Check(OffersRecruit(false,true,false,false,true),"a script's squad the stock would let in: offered");
        Check(!OffersRecruit(false,true,true,false,true) && !OffersRecruit(false,true,false,true,true) &&
              !OffersRecruit(true,true,false,false,true),"...but never cooling down, riding or already the player's");
        // The mark on the body: a ground unit's kBodyLift m up from its feet, a flying one's on it; never the pin's top.
        const float feet[3]={5.0f,20.0f,-7.0f};float mark[3];
        BodyPoint(feet,false,mark);
        Check(mark[0]==5.0f && Near(mark[1],20.0f+kBodyLift,1e-4f) && mark[2]==-7.0f,"a soldier's mark at its middle");
        BodyPoint(feet,true,mark);
        Check(mark[1]==20.0f,"an aircraft's on it");
        const float pinTop=mapcam::PinHeight(800.0f,mapcam::kStartPitch);
        Check(kBodyLift<pinTop*0.1f,"the body point far below where the pin's icon stood",pinTop);
    }

    // --- The RTS groups, the pad's held buttons, the Shift queue, a double click's kind, HOLD (2026-10-19) ---
    {
        Check(GroupKey(true,false,false)==GroupAct::assign && GroupKey(true,true,false)==GroupAct::append &&
              GroupKey(false,true,true)==GroupAct::add && GroupKey(false,false,false)==GroupAct::recall &&
              GroupKey(false,false,true)==GroupAct::centre,"Ctrl+N keeps, Ctrl+Shift+N adds to, Shift+N adds, N selects, NN centres");
        Tap t{};
        Check(!DoubleTap(t,1,1000) && DoubleTap(t,1,1200) && !DoubleTap(t,1,1300),"the same key twice in time: a double tap; a third starts over");
        Check(!DoubleTap(t,2,5000) && !DoubleTap(t,3,5100) && !DoubleTap(t,3,5100+kDoubleTapMs+1),"another key, or too late: none");
        Held h{};
        Check(StepHeld(h,true,0,600)==TapHold::none && StepHeld(h,true,300,600)==TapHold::none && StepHeld(h,false,350,600)==TapHold::tap,
              "a pad button let go before its hold: a tap on the release");
        Check(StepHeld(h,true,1000,600)==TapHold::none && StepHeld(h,true,1600,600)==TapHold::hold && StepHeld(h,true,2000,600)==TapHold::none &&
              StepHeld(h,false,2100,600)==TapHold::none,"held: its hold once, no tap after it");
        Held swallowed{};swallowed.down=swallowed.fired=true;
        Check(StepHeld(swallowed,false,10,600)==TapHold::none,"a press a side panel took: its release is no tap");
        Check(PlainPress(true,false,false,false) && !PlainPress(true,true,false,false) && !PlainPress(false,true,false,false) &&
              !PlainPress(true,false,true,false) && !PlainPress(true,false,false,true),"a key's press: not with Ctrl or Alt, not held on");
        Check(PadGroup(0)==0 && PadGroup(3)==3 && PadGroup(4)==-1,"the D-pad: groups 1-4");
        Check(SameKind("RANGER x4","RANGER x2") && !SameKind("RANGER x4","FENCER x4") && SameKind("TANK","TANK") &&
              !SameKind("TANK","TANKS"),"a kind: the name up to its count");
        Mark ms[3]={{reinterpret_cast<const void*>(1),10,10,true},{reinterpret_cast<const void*>(2),20,20,true},
                    {reinterpret_cast<const void*>(3),30,30,false}};
        const char* kinds[3]={"RANGER x4","RANGER x1","RANGER x3"};const int owners[3]={3,3,3};
        Selection kindSel;
        Check(SelectKind(kindSel,ms,kinds,owners,3,0,false)==2 && kindSel.n==2,"a double click: its kind on the screen (not one off it)");
        // The queue.
        const float there[3]={100,0,0},far2[3]={300,0,0},far3[3]={500,0,0},start[3]={0,0,0};
        Waypoints w{};
        const Command idle{Order::none,{0,0,0}},go{Order::move,{100,0,0}},second{Order::move,{300,0,0}},third{Order::attackMove,{500,0,0}};
        Check(Enqueue(w,idle,start,20,go) && w.active && w.n==0,"Shift with nothing on the way: given at once");
        Check(!Enqueue(w,go,start,20,second) && !Enqueue(w,go,start,20,third) && w.n==2,"Shift while on the way: queued");
        Command next{};
        Check(Advance(w,go,start,20,&next)==QueueStep::wait,"not there: waits");
        Check(Advance(w,Command{Order::guard,{100,0,0}},there,20,&next)==QueueStep::give && next.at[0]==300 && w.n==1,
              "there (its move turned guard on arrival): the next one");
        Check(Advance(w,second,far2,20,&next)==QueueStep::give && next.order==Order::attackMove && w.n==0,"the last one");
        Check(Advance(w,third,far3,20,&next)==QueueStep::done && !w.active,"the last reached: done");
        Waypoints taken{};
        Check(!Enqueue(taken,go,start,20,second) && taken.issued.at[0]==100,"Shift while a plain move is on its way: it stays first");
        Check(Advance(taken,Command{Order::follow,{0,0,0}},start,20,&next)==QueueStep::dropped && !taken.active,
              "another order now: the queue dropped");
        Waypoints full{};
        Enqueue(full,idle,start,20,go);
        for(int i=0;i<kWaypointsMost+3;++i)Enqueue(full,go,start,20,second);
        Check(full.n==kWaypointsMost,"a full queue keeps its first points");
        Replace(full,Command{Order::follow,{0,0,0}});
        Check(!full.active && !full.n,"a plain order replaces the queue");
        // B3: a plain point order registers nothing (no unit in the table for an order with nothing after it); a later
        // Shift still goes after it, found on its way by its order now.
        Waypoints plain{};
        Replace(plain,go);
        Check(!plain.active && !plain.n,"a plain move: nothing registered");
        Check(!Enqueue(plain,go,start,20,second) && plain.active && plain.issued.at[0]==100 && plain.n==1,
              "Shift after a plain move: queued after it, from its order now");
        // HOLD: an order of its own (wire value appended), a vehicle's guard of its spot, no point of the pointer's.
        Check(static_cast<int>(Order::hold)==13 && PlaceOrder(Order::hold) && !PointOrder(Order::hold) &&
              VehicleOrder(Order::hold) && VehicleCommandOf(Order::hold)==Order::guard,"HOLD: the vehicles' guard of their spot");
        Press holdPress{};holdPress.hold=true;
        const Step hs=Decide(2,holdPress,true,point,false);
        Check(hs.issue && hs.cmd.order==Order::hold,"H needs no point under the pointer");
        Check(RightClickOrder(1,false,true,true).order==Order::follow && RightClickOrder(1,true,true,true).order==Order::focus,
              "the right button on the player: follow (an enemy over it still first)");
        // The formation order (v7): appended (14), no point, no vehicle's; its parameter's two bytes. The Broken Arrow
        // orders (v11) after it.
        Check(static_cast<int>(Order::formation)==14 && kLastOrder==Order::decoy && !PointOrder(Order::formation) &&
              !PlaceOrder(Order::formation) && !VehicleOrder(Order::formation) && !AirOrder(Order::formation),
              "FORMATION: appended, no point, a squad's alone");
        Check(static_cast<int>(Order::fastMove)==15 && static_cast<int>(Order::reverseMove)==16 && static_cast<int>(Order::unloadAt)==17 &&
              static_cast<int>(Order::holdFire)==18 && static_cast<int>(Order::altitude)==19 && static_cast<int>(Order::sprint)==20 &&
              static_cast<int>(Order::smoke)==21 && static_cast<int>(Order::decoy)==22,
              "the Broken Arrow orders on the wire after FORMATION (v11): fast, reverse, unload at, hold fire, altitude, sprint, smoke, decoy");
        // FAST MOVE and SMOKE retired (2026-11-27, command protocol v12): their wire values kept, no order of them.
        Check(Retired(Order::fastMove) && Retired(Order::smoke) && !Retired(Order::move) && !Retired(Order::decoy) &&
              !PointOrder(Order::fastMove) && !MoveOrder(Order::fastMove) && !JudgedMove(Order::fastMove),
              "FAST MOVE / SMOKE retired: no point, no move");
        // The moves: points, walked to and guarded once there; the states no place.
        for(Order o:{Order::move,Order::reverseMove,Order::unloadAt})
            Check(PointOrder(o) && MoveOrder(o) && PlaceOrder(o) && Arrive(o,1.0f,5.0f)==Order::guard && Arrive(o,9.0f,5.0f)==o &&
                  JudgedMove(o) && PursuitOf(o,true).forced && !PursuitOf(o,true).fightFirst && !PursuitOf(o,false).forced &&
                  PursuitOf(o,false).fightFirst,"MOVE / REVERSE / UNLOAD AT: a point walked to, pushed on or fought by the squad's judgement",
                  static_cast<int>(o));
        Check(!JudgedMove(Order::attackMove) && PursuitOf(Order::attackMove,true).fightFirst && !PursuitOf(Order::attackMove,true).forced &&
              PursuitOf(Order::attackMove,false).fightFirst,"ATTACK-MOVE: always the fight first, whatever the judgement");
        // A move's judgement (the user, 2026-11-27: 「感觉像是快速移动可以交给npc自己判断？」): blocked fights; a long way
        // or under fire pushes on; near the point it fights a threat ahead, walks past a weak one.
        {
            const unsigned long long calm=~0ull;
            Check(!MoveRushes({kMoveRushFarM*3.0f,true,0,0.0f}),"blocked on the way: it fights, however far and hurt");
            Check(MoveRushes({kMoveRushFarM+1.0f,false,calm,kMoveRushThreat*4.0f}),"a long way to go: it pushes on past a threat");
            Check(MoveRushes({40.0f,false,kMoveRushHurtMs-1,kMoveRushThreat*4.0f}) && !MoveRushes({40.0f,false,kMoveRushHurtMs,kMoveRushThreat*4.0f}),
                  "under fire (hurt within kMoveRushHurtMs): it pushes on; the fire past, it fights");
            Check(MoveRushes({40.0f,false,calm,kMoveRushThreat-0.5f}) && !MoveRushes({40.0f,false,calm,kMoveRushThreat}),
                  "near the point: a weak lot ahead walked past, a threat fought");
            Check(MoveRushes({kMoveRushFarM,false,calm,0.0f}) && kMoveJudgeMs>0 && kMoveBlockM<kMoveThreatM && kMoveThreatM<kMoveRushFarM,
                  "the judgement's distances: blocked < threat < a long way");
        }
        Check(!MoveOrder(Order::guard) && !MoveOrder(Order::hold) && MoveOrder(Order::move) && MoveOrder(Order::attackMove),
              "guard and hold are no moves");
        for(Order o:{Order::holdFire,Order::altitude,Order::sprint,Order::decoy})
            Check(!PointOrder(o) && !PlaceOrder(o),"a state order has no place",static_cast<int>(o));
        Check(StateOrder(Order::holdFire) && VehicleOrder(Order::holdFire) && AirOrder(Order::holdFire) &&
              !VehicleOrder(Order::altitude) && AirOrder(Order::altitude) && !VehicleOrder(Order::sprint),
              "HOLD FIRE every unit's; ALTITUDE the aircraft's");
        Check(VehicleCommandOf(Order::reverseMove)==Order::guard && VehicleCommandOf(Order::reverseMove,true)==Order::reverseMove &&
              VehicleCommandOf(Order::move,true)==Order::guard && VehicleCommandOf(Order::holdFire)==Order::holdFire,
              "REVERSE MOVE reaches a module that backs as itself, others as their post's guard");
        // The states' rules.
        Check(Hurt(100.0f,90.0f) && !Hurt(100.0f,100.0f) && !Hurt(0.0f,0.0f) && !Hurt(90.0f,100.0f),"hurt: health down since the last look");
        Check(HoldsFire(true,kReturnFireMs) && !HoldsFire(true,kReturnFireMs-1) && !HoldsFire(false,~0ull),
              "HOLD FIRE: silent unless hurt within kReturnFireMs");
        Check(kHeliHighShare>1.0f && kJetHighShare>1.0f && kSprintRestShare<1.0f && kSprintRestShare>0.0f && kAfterburnerSpeed>1.0f &&
              kSprintMs>0,"ALTITUDE raises, SPRINT shortens the rests and speeds the jets");
        Check(JetOver(300.0f,false)==300.0f && JetOver(300.0f,true)==300.0f*kJetHighShare,"ALTITUDE: a jet's height high or low");
        // The params (command_protocol.cpp ValidRequest).
        Check(OrderParamValid(Order::holdFire,0) && OrderParamValid(Order::holdFire,1) && !OrderParamValid(Order::holdFire,2) &&
              OrderParamValid(Order::altitude,kAltitudeHigh) && !OrderParamValid(Order::altitude,7) &&
              OrderParamValid(Order::sprint,0) && !OrderParamValid(Order::sprint,1) && !OrderParamValid(Order::decoy,1),
              "the switches' params 0 / 1, none for the rest");
        // The right drag's line (v11's point param).
        {
            const std::uint32_t p=LineParam(1.5707963f,40.0f);
            Check(IsLine(p) && LineParamValid(p) && std::fabs(LineLength(p)-40.0f)<0.5f && std::fabs(LineHeading(p)-1.5707963f)<1e-3f,
                  "a line's param: its length and facing");
            Check(LineParamValid(0) && !LineParamValid(0x1234u) && !LineParamValid(kLineFlag) && OrderParamValid(Order::move,p) &&
                  OrderParamValid(Order::reverseMove,p) && !OrderParamValid(Order::holdFire,p),"a point order takes a line or none");
            const float la[3]={0,0,0},lb[3]={40,0,0},look[2]={0,1};float mid[3];
            const std::uint32_t q=LineOf(la,lb,look,mid);
            float fwd[2];LineFacing(q,fwd);
            Check(mid[0]==20.0f && mid[2]==0.0f && std::fabs(LineLength(q)-40.0f)<0.5f && fwd[1]>0.99f,
                  "a drag along x seen down +z: its middle, its units facing away from the eye",fwd[0],fwd[1]);
            const float lookBack[2]={0,-1};
            LineFacing(LineOf(la,lb,lookBack,mid),fwd);
            Check(fwd[1]<-0.99f,"seen from the other side: they face the other way",fwd[0],fwd[1]);
            float s0[3],s2[3],s1[3];
            LineSlot(0,3,mid,q,s0);LineSlot(1,3,mid,q,s1);LineSlot(2,3,mid,q,s2);
            Check(std::fabs(s0[0]-0.0f)<0.5f && std::fabs(s2[0]-40.0f)<0.5f && std::fabs(s1[0]-20.0f)<0.5f &&
                  std::fabs(s0[2])<0.5f && std::fabs(s2[2])<0.5f,"three on a 40 m line: its ends and middle",s0[0],s2[0]);
            const std::uint32_t shortLine=LineParam(0.0f,4.0f);
            LineSlot(0,3,la,shortLine,s0);LineSlot(2,3,la,shortLine,s2);
            Check(std::fabs(std::fabs(s2[0]-s0[0])-2.0f*kLineLeast)<0.01f,"a short line grows to kLineLeast between units",s0[0],s2[0]);
            LineSlot(0,1,la,q,s0);
            Check(s0[0]==0.0f && s0[2]==0.0f,"one unit alone: the line's middle");
        }
        // The right button on a friendly vehicle: board it.
        Check(RightClickOrder(1,false,true,false,true).order==Order::board && RightClickOrder(1,true,true,false,true).order==Order::focus &&
              RightClickOrder(1,false,true,true,true).order==Order::follow,"the right button on a friendly vehicle: BOARD (an enemy, the player first)");
        // The keys' presses.
        {
            Order o{};
            Press p{};p.reverseMove=true;Check(Wanted(p,&o) && o==Order::reverseMove,"R: reverse move");
            p=Press{};p.unloadAt=true;Check(Wanted(p,&o) && o==Order::unloadAt,"U and a click: unload at");
            p=Press{};p.unloadNow=true;Check(Wanted(p,&o) && o==Order::dismountAll,"U twice: everyone off where they are");
            p=Press{};p.back=true;Check(Wanted(p,&o) && o==Order::withdraw,"B: back to base");
            p=Press{};p.holdFire=true;Check(Wanted(p,&o) && o==Order::holdFire,"H: hold fire");
            p=Press{};p.altitude=true;Check(Wanted(p,&o) && o==Order::altitude,"V: altitude");
            p=Press{};p.sprint=true;Check(Wanted(p,&o) && o==Order::sprint,"Z: sprint");
            p=Press{};p.decoy=true;Check(Wanted(p,&o) && o==Order::decoy,"C: decoys");
            p=Press{};p.guardAt=true;p.attackMove=true;Check(Wanted(p,&o) && o==Order::guard,"the card's GUARD and a click: a guard, not an attack-move");
        }
        // Tab's sub-selection: the kinds, stepped through and back to all.
        {
            const char* sel[5]={"RANGER x4","RANGER x2","Grape","FENCER x3","Grape"};const char* kindsOut[5];
            const int k=SubKinds(sel,5,kindsOut,5);
            Check(k==3 && SameKind(kindsOut[0],"RANGER x1") && SameKind(kindsOut[1],"Grape") && SameKind(kindsOut[2],"FENCER x1"),"the selection's three kinds",k);
            Check(NextSub(-1,3)==0 && NextSub(0,3)==1 && NextSub(2,3)==-1 && NextSub(-1,1)==-1,"Tab: each kind, then all again; one kind: none to step");
        }
        // UNLOAD AT: the move, then DISMOUNT ALL once there, before what was queued after it.
        {
            Waypoints uw{};
            const Command u{Order::unloadAt,{10,0,0}};
            Replace(uw,u);
            Check(uw.active && uw.n==1 && uw.next[0].order==Order::dismountAll,"UNLOAD AT: DISMOUNT ALL trails it");
            const float uFar[3]={0,0,0},uThere[3]={10,0,0};Command uOut{};
            Check(Advance(uw,Command{Order::guard,{10,0,0}},uFar,3.0f,&uOut)==QueueStep::wait,"on its way: it waits");
            Check(Advance(uw,Command{Order::guard,{10,0,0}},uThere,3.0f,&uOut)==QueueStep::give && uOut.order==Order::dismountAll,
                  "there: everyone off");
            Check(Advance(uw,Command{Order::guard,{10,0,0}},uThere,3.0f,&uOut)==QueueStep::done,"then done");
            Waypoints uPlain{};Replace(uPlain,Command{Order::move,{1,0,0}});
            Check(!uPlain.active,"a plain move registers nothing");
        }
        const std::uint32_t cycle=FormationParam(-2,7),set=FormationParam(3,-1),march=FormationParam(-1,5);
        Check(FormationCycles(cycle) && FormationGuardShape(cycle)==-1 && FormationMarchShape(cycle)==7 && FormationParamValid(cycle),
              "T: the defence cycled, the march set");
        Check(!FormationCycles(set) && FormationGuardShape(set)==3 && FormationMarchShape(set)==-1 && FormationParamValid(set),
              "a defence from the menu");
        Check(FormationGuardShape(march)==-1 && FormationMarchShape(march)==5 && FormationParamValid(march),"a march from the menu");
        Check(!FormationParamValid(0) && !FormationParamValid(0x10000u|set) && !FormationParamValid(0xFF00u),
              "nothing said, a third byte, or a march 'cycled': not a formation order");
        Check(Command{}.param==0 && Command{Order::guard,{1,2,3}}.param==0,"every other order's param is 0");
        // UnitRef (B2): a squad found again through any member alive; its top's identity written back.
        const UnitKey top{reinterpret_cast<const void*>(0x100),reinterpret_cast<const void*>(0x101)},
                      m1{reinterpret_cast<const void*>(0x200),reinterpret_cast<const void*>(0x201)},
                      m2{reinterpret_cast<const void*>(0x300),reinterpret_cast<const void*>(0x301)},
                      other{reinterpret_cast<const void*>(0x400),reinterpret_cast<const void*>(0x401)};
        UnitRef ref{};const UnitKey ms2[2]={m1,m2};Remember(ref,top,ms2,2);
        Check(ref.n==2 && Names(ref,top) && Names(ref,m2) && !Names(ref,other),"a squad's ref: its top and members");
        const UnitKey listed[2]={other,top};
        struct World { bool topAlive,m1Alive,m2Alive; UnitKey m2Top; } wd{true,true,true,top};
        const auto topOf=[&](const UnitKey& k,UnitKey* t){
            if(SameKey(k,top)){if(!wd.topAlive)return false;*t=top;return true;}
            if(SameKey(k,m1)){if(!wd.m1Alive)return false;*t=top;return true;}
            if(SameKey(k,m2)){if(!wd.m2Alive)return false;*t=wd.m2Top;return true;}
            if(SameKey(k,other)){*t=other;return true;}
            return false;
        };
        bool alive=false;
        Check(ResolveUnit(ref,listed,2,topOf,&alive)==1 && alive,"its top listed: that one");
        wd.topAlive=false;wd.m1Alive=false;wd.m2Top=other;
        const UnitKey listedNew[1]={other};
        Check(ResolveUnit(ref,listedNew,1,topOf,&alive)==0 && alive && SameKey(ref.top,other),
              "its top dead: the top of its living member (a guest's view: no hand-over record)");
        wd.m2Alive=false;UnitRef lost{};lost.top=m1;lost.n=1;lost.member[0]=m2;
        Check(ResolveUnit(lost,listedNew,1,topOf,&alive)==-1 && !alive,"none of it alive: gone");
        wd.m2Alive=true;wd.m2Top=m2;UnitRef apart{};apart.top=m1;apart.n=1;apart.member[0]=m2;
        Check(ResolveUnit(apart,listedNew,1,topOf,&alive)==-1 && alive,"alive but not listed (out of the update a while): kept");
        UnitKey many[kUnitMembers+4];
        for(int i=0;i<kUnitMembers+4;++i)many[i]=UnitKey{reinterpret_cast<const void*>(static_cast<std::uintptr_t>(0x1000+16*i)),nullptr};
        UnitRef big{};Remember(big,top,many,kUnitMembers+4);
        Check(big.n==kUnitMembers,"members bounded (kUnitMembers)");
        UnitRef grown=ref;const UnitKey now1[1]={m2};Remember(grown,top,now1,1);
        Check(grown.n==2 && SameKey(grown.member[0],m2) && Names(grown,m1),"members taken in again: the ones now first, the old kept");
    }

    std::printf("map_cmd_check: %d cases, %d failures\n",cases,failures);
    return failures ? 1 : 0;
}
