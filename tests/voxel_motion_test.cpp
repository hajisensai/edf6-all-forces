// What falls off a building (src/voxel_motion_rules.cpp, src/voxel_motion.cpp, src/voxel_havok_logic.h): it never gains
// energy and never rises over what the building was, whatever the solver does to it; what a landing is; what it becomes and
// where; and one block's life against a port that records.
#include "voxel_core_fixture.h"
#include "voxel_havok_logic.h"
#include "voxel_motion.h"
#include "voxel_movers.h"
#include "voxel_port_fixture.h"
#include <cmath>
#include <limits>

using namespace voxeltest;

namespace {
constexpr float kTick=1.0f/60;
int building=0;
BodyLook Look() { BodyLook l;l.filter=collisiongroup::Compose(kStandingLayer,7,0,0);l.owner=&building;return l; }
float Real(Rng& r,float low,float high) { return low+(high-low)*static_cast<float>(r.Next()%100001)/100000; }
bool Close(float a,float b,float by) { return std::abs(a-b)<=by; }

Grid Slab(Int3 size,Material m=Material::slab,Int3 origin={}) {
    Grid g=Blank(size,{128,128,128},origin);
    Fill(g,{0,0,0},size,Solid(m));
    return g;
}
std::shared_ptr<const Form> Of(const Grid& g) { return std::make_shared<const Form>(FormOf(g)); }
// An L of two materials: its middle is not its centre, its axes are not the grid's.
Grid Ell(Int3 origin={}) {
    Grid g=Blank({12,9,5},{128,136,150},origin);
    Fill(g,{0,0,0},{12,2,5},Solid(Material::concrete));
    Fill(g,{0,2,0},{3,9,2},Solid(Material::masonry));
    return g;
}
void Axis(float x,float y,float z,float angle,float q[4]) {
    const float l=std::sqrt(x*x+y*y+z*z),s=std::sin(angle/2)/l;
    q[0]=x*s;q[1]=y*s;q[2]=z*s;q[3]=std::cos(angle/2);
}
Pose Anywhere(Rng& r) {
    Pose p;
    for(float& v:p.position)v=Real(r,-50,50);
    Axis(Real(r,-1,1),Real(r,-1,1),Real(r,-1,1)+1.01f,Real(r,0,6.2f),p.rotation);
    return p;
}
float Kinetic(const Form& f,const Pose& p,const Motion& m) {     // J per kg
    const float inverse[4]{-p.rotation[0],-p.rotation[1],-p.rotation[2],p.rotation[3]};
    float w[3];Turn(inverse,m.angular,w);
    const float* i=f.inertia;
    return (m.linear[0]*m.linear[0]+m.linear[1]*m.linear[1]+m.linear[2]*m.linear[2]+i[0]*w[0]*w[0]+i[1]*w[1]*w[1]+i[2]*w[2]*w[2]
            +2*(i[3]*w[0]*w[1]+i[4]*w[0]*w[2]+i[5]*w[1]*w[2]))/2;
}
// A frame of the world: gravity, then the pose moved.
void Advance(const Form& f,Pose* p,const Motion& m) {
    float c[3];Place(*p,f.centre,c);
    const float s=std::sqrt(m.angular[0]*m.angular[0]+m.angular[1]*m.angular[1]+m.angular[2]*m.angular[2]);
    if(s>0) {
        float d[4];Axis(m.angular[0],m.angular[1],m.angular[2],s*kTick,d);
        const float* q=p->rotation;
        const float r[4]{d[3]*q[0]+d[0]*q[3]+d[1]*q[2]-d[2]*q[1],d[3]*q[1]+d[1]*q[3]+d[2]*q[0]-d[0]*q[2],
                         d[3]*q[2]+d[2]*q[3]+d[0]*q[1]-d[1]*q[0],d[3]*q[3]-d[0]*q[0]-d[1]*q[1]-d[2]*q[2]};
        const float l=std::sqrt(r[0]*r[0]+r[1]*r[1]+r[2]*r[2]+r[3]*r[3]);
        for(int a=0;a<4;++a)p->rotation[a]=r[a]/l;
    }
    float t[3];Turn(p->rotation,f.centre,t);
    for(int a=0;a<3;++a)p->position[a]=c[a]+m.linear[a]*kTick-t[a];
}

void TheForms() {
    const Grid g=Ell({-700,200,90});
    const Form f=FormOf(g);
    const Mass m=MassOf(g);
    for(int a=0;a<6;++a)Check(std::abs(f.mass.inertia[a]-m.inertia[a])<m.inertia[0]*1e-6,"full boxes weigh what full cells do");
    for(int a=0;a<3;++a)Check(std::abs(f.mass.centre[a]-m.centre[a])<1e-6,"and as far out");
    Check(Close(f.kg,static_cast<float>(m.kg),1) && f.cells.size()<=Solids(g) && !f.corners.empty() && f.corners.size()<64,"the form of an L");
    // The highest and lowest point in any attitude: against every corner of every cell.
    Rng r{11};
    for(int k=0;k<200;++k) {
        const Pose p=Anywhere(r);
        float low=1e9f,high=-1e9f,l,h;
        for(int y=0;y<g.size.y;++y)for(int z=0;z<g.size.z;++z)for(int x=0;x<g.size.x;++x)if(IsSolid(g.At(x,y,z)))for(int c=0;c<8;++c) {
            const float q[3]{(g.origin.x+(x+(c&1))*g.cell.x)/256.0f,(g.origin.y+(y+(c>>1&1))*g.cell.y)/256.0f,(g.origin.z+(z+(c>>2))*g.cell.z)/256.0f};
            float w[3];Place(p,q,w);
            low=std::min(low,w[1]);high=std::max(high,w[1]);
        }
        Extent(f,p,&l,&h);
        Check(Close(l,low,1e-3f) && Close(h,high,1e-3f),"its extent, turned");
    }
    // Cells that are not full: a sheet 1.5 m by 1 m, 12/256 m thick, over three cells of masonry by two. What Havok is told of it is
    // what its boxes weigh.
    {
        Grid sheet=Slab({3,1,2},Material::masonry);
        auto forms=std::make_shared<crew::voxel::Forms>();
        forms->size=sheet.size;forms->rows={0,3,6};forms->x={0,1,2,0,1,2};forms->form={0,0,0,0,0,0};forms->first={0,1};forms->firstStand={0,0};
        Part part;part.high[0]=static_cast<std::int16_t>(sheet.cell.x);part.low[1]=50;part.high[1]=62;part.high[2]=static_cast<std::int16_t>(sheet.cell.z);
        forms->parts={part};forms->hash=77;
        const double all=MassOf(sheet).kg;
        sheet.formsHash=77;
        Check(FormOf(sheet).blocks.empty() && FormOf(sheet).kg==0,"without its forms it is no body");
        sheet.forms=forms;
        const Form thin=FormOf(sheet);
        const double kg=all*12/sheet.cell.y;
        Check(thin.blocks.size()==1 && std::abs(thin.mass.kg-kg)<kg*1e-4 && std::abs(thin.centre[1]-(sheet.origin.y+56)/256.0f)<1e-4f,"a sheet's mass and middle");
        double boxes=0;
        for(const Block& b:thin.blocks)boxes+=static_cast<double>(b.high[0]-b.low[0])*(b.high[1]-b.low[1])*(b.high[2]-b.low[2]);
        Check(std::abs(boxes*10*StrengthOf(Material::masonry).density-kg)<kg*1e-4,"the weight of its boxes");
        Check(std::abs(thin.mass.inertia[0]-kg/12*(1+0.046875*0.046875))<kg*1e-3 && std::abs(thin.mass.inertia[3])<kg*1e-5,"a sheet's inertia");
    }
    // There and back through the messages' pose.
    for(int k=0;k<200;++k) {
        const Pose home=Anywhere(r),at=Anywhere(r),back=Unpack(home,Pack(home,at));
        const float corner[3]{5,3,-4};
        float a[3],b[3];
        Place(at,corner,a);Place(back,corner,b);
        for(int i=0;i<3;++i)Check(Close(a[i],b[i],0.01f),"a pose packed and unpacked");
    }
}

void NeverUpwards() {
    Rng r{77};
    const Grid grids[]{Ell(),Slab({20,1,12}),Slab({2,14,9},Material::masonry),Slab({3,3,3})};
    for(int k=0;k<400;++k) {
        const Form f=FormOf(grids[r.Below(4)]);
        Pose p;p.position[1]=Real(r,-20,30);
        float low,high,c[3];
        Extent(f,p,&low,&high);Place(p,f.centre,c);
        const Flight flight{high+Real(r,0,3),c[1],0,0};
        Motion m;
        for(int frame=0;frame<240;++frame) {
            m.linear[1]-=kGravity*kTick;
            if(r.Below(6)==0)for(int a=0;a<3;++a){m.linear[a]+=Real(r,-25,25);m.angular[a]+=Real(r,-9,9);}   // an overlap let go
            if(r.Below(50)==0)m.linear[r.Below(3)]=std::nanf("");
            const Motion before=m;
            const bool cut=Tame(flight,f,p,&m);
            bool same=true;
            for(int a=0;a<3;++a)same=same && before.linear[a]==m.linear[a] && before.angular[a]==m.angular[a];
            Check(cut!=same,"it says when it cut");
            const float has=Kinetic(f,p,m);
            Place(p,f.centre,c);
            Check(std::isfinite(has) && has<=kGravity*std::max(flight.centreAtStart-c[1],0.0f)*1.001f+1e-4f,"no more than the way down gave");
            if(std::isfinite(Kinetic(f,p,before)))Check(has<=Kinetic(f,p,before)*1.0001f+1e-5f,"never added to");
            Check(m.linear[0]*m.linear[0]+m.linear[1]*m.linear[1]+m.linear[2]*m.linear[2]<=kMostFall*kMostFall*1.001f,"the speed's end");
            Check(m.angular[0]*m.angular[0]+m.angular[1]*m.angular[1]+m.angular[2]*m.angular[2]<=kMostSpin*kMostSpin*1.001f,"the spin's end");
            Advance(f,&p,m);
            Extent(f,p,&low,&high);
            Check(high<=flight.topAtStart+0.05f,"never over what the building was");
        }
    }
    // A long slab that spins: its energy would do to stand it on its end, over the roof it came from.
    {
        const Form f=FormOf(Slab({20,1,12}));
        Pose p;p.position[1]=1;
        float c[3];Place(p,f.centre,c);
        const Flight flight{2,c[1]+1,0,0};
        Motion m;m.angular[2]=1.7f;
        const Motion before=m;
        Check(Kinetic(f,p,m)<kGravity,"energy enough");
        Check(Tame(flight,f,p,&m) && m.angular[2]<before.angular[2]*0.8f && m.angular[2]>0,"a spin held for its end's sake");
        const float rise=m.angular[2]*5;
        Check(1.5f+rise*rise/(2*kGravity)<=2.001f,"its end stays under the top");
    }
    // A fall nothing is in the way of is not touched.
    const Form f=FormOf(Ell());
    Pose p;p.position[1]=30;
    float low,high,c[3];Extent(f,p,&low,&high);Place(p,f.centre,c);
    const Flight flight{high,c[1],0,0};
    Motion m;
    for(int i=0;i<90;++i) {
        m.linear[1]-=kGravity*kTick;
        Advance(f,&p,m);                        // read after the step, as Falling::Step does
        Check(!Tame(flight,f,p,&m),"a free fall is let be");
    }
    Check(Close(p.position[1],30-kGravity*1.5f*1.5f/2,0.3f),"it fell as far as things fall");
}

void Landings() {
    const Grid slab=Slab({20,2,12});
    const Form f=FormOf(slab);
    Landing l;
    Motion before,now;
    before.linear[1]=-10;now.linear[1]=-10-kGravity*kTick;
    Check(!LandingOf(f,{},before,now,kTick,&l),"falling is no landing");
    before={};now={};
    Check(!LandingOf(f,{},before,now,kTick,&l),"nor is lying");
    before.linear[1]=-10;
    Check(LandingOf(f,{},before,now,kTick,&l) && Close(l.speed,10.245f,0.01f) && l.kg==f.kg,"ten metres a second gone at once");
    Check(Close(l.point[1],0.25f,1e-4f) && Close(l.point[0],5,0.3f) && Close(l.point[2],3,0.3f),"flat: the middle of its underside");
    Pose edge;Axis(0,0,1,0.6f,edge.rotation);
    Check(LandingOf(f,edge,before,now,kTick,&l) && l.point[0]<0.3f && l.point[1]<0.3f,"on its edge: there");
    before.linear[1]=0;before.linear[0]=12;     // into a wall on the side it goes to
    Check(LandingOf(f,{},before,now,kTick,&l) && Close(l.point[0],9.75f,1e-3f),"sideways: the side that struck");

    Carve e;
    Check(!BreakBy({{1,1,1},3,50000},slab,&e) && !BreakBy({{1,1,1},9,0},slab,&e) && !BreakBy({{1,1,1},4,20},slab,&e),"too soft, too light");
    Check(BreakBy({{5.25f,0.25f,3.25f},10,20000},slab,&e) && e.kind==CarveKind::impact && e.centre==Int3{1344,64,832},"the event's place");
    Carve hard;
    Check(BreakBy({{5.25f,0.25f,3.25f},20,20000},slab,&hard) && hard.reach[0]>e.reach[0] && hard.damage>e.damage,"harder breaks more");
    Check(BreakBy({{0,0,0},40,1e8f},slab,&hard) && hard.reach[0]==48,"no more than three metres");
    Grid hit=slab;
    const CarveResult done=Apply(hit,e,nullptr);
    Check(done.removed>4 && done.removed<Solids(slab)/2,"it breaks a hole, not the slab");
}

void Becomes() {
    const Limits limits;
    Check(RestOf(9,9,9,false,0,limits)==Rest::heap && RestOf(9,9,9,true,0,limits)==Rest::lie && RestOf(9,2,9,false,0,limits)==Rest::lie,"what a landing left of a block does not vanish");
    Check(RestOf(3,3,3,false,0,limits)==Rest::heap && RestOf(3,3,3,true,0,limits)==Rest::gone && RestOf(3,1,1,false,0,limits)==Rest::gone,"a few cells: rubble or nothing");
    Check(RestOf(100,51,100,false,0,limits)==Rest::heap && RestOf(100,50,100,false,0,limits)==Rest::lie && RestOf(100,0,0,false,0,limits)==Rest::lie,"most must fit");
    Check(RestOf(140,102,102,false,0,limits)==Rest::lie && RestOf(140,102,126,false,0,limits)==Rest::heap && RestOf(140,102,125,false,0,limits)==Rest::lie,"no big piece of it is gone all at once");
    Check(RestOf(9,8,6,false,0,limits)==Rest::heap && RestOf(9,8,5,false,0,limits)==Rest::lie,"of a small one three cells at the most");
    Check(RestOf(100,100,100,true,0,limits)==Rest::lie && RestOf(100,100,100,true,500,limits)==Rest::lie,"nothing is heaped on anybody");
    Check(RestOf(100,26,50,false,64,limits)==Rest::heap && RestOf(100,25,50,false,64,limits)==Rest::lie && RestOf(100,26,49,false,64,limits)==Rest::lie,"at the limit less will do");
    std::vector<LyingRow> rows(64,LyingRow{50,false});
    Check(PickLying(rows,limits)==kNoLying,"room for all");
    rows.push_back({20,true});rows.push_back({30,false});
    Check(PickLying(rows,limits)==65,"the smallest with nobody near");
    for(LyingRow& row:rows)row.somebodyNear=true;
    Check(PickLying(rows,limits)==kNoLying,"none from under anybody");

    // Who leaves: the largest get the room, the others are never refused and never left hanging.
    Check(Admit({5,40,900,30,500},22,0,limits)==std::vector<Leave>{Leave::chips,Leave::drop,Leave::fall,Leave::drop,Leave::fall},"two places in all");
    const std::vector<Leave> many=Admit(std::vector<std::uint32_t>(40,100),0,3,limits);
    int fall=0,drop=0;
    for(const Leave l:many){fall+=l==Leave::fall;drop+=l==Leave::drop;}
    Check(fall==5 && drop==27 && many[4]==Leave::fall && many[5]==Leave::drop && many[31]==Leave::drop && many[32]==Leave::chips,"eight of a building; past the message's room chips");
    Check(Admit({},0,0,limits).empty(),"none");

    // Who may lie: not on or against one that still moves.
    const Form slab=FormOf(Slab({8,2,8}));
    const auto at=[](float x,float y){Pose p;p.position[0]=x;p.position[1]=y;return p;};
    const Flight still{0,0,100,kStillFrames},moves{0,0,100,3},old{0,0,limits.mostFrames,0};
    using Rows=std::vector<std::size_t>;
    Check(PickResting({{&slab,at(0,0),still},{&slab,at(0,5),moves}},limits)==Rows{0},"clear of the other: it lies");
    Check(PickResting({{&slab,at(0,0),still},{&slab,at(0,0.5f),moves}},limits).empty(),"one still moving there: not yet");
    Check(PickResting({{&slab,at(0,0),still},{&slab,at(0,0.5f),still}},limits)==Rows{0,1},"both at rest: both");
    Check(PickResting({{&slab,at(0,0),still},{&slab,at(3,0.5f),still},{&slab,at(6,0),moves}},limits).empty(),"nor one that touches one that waits");
    Check(PickResting({{&slab,at(0,0),old},{&slab,at(0,0.5f),moves}},limits).empty(),"however long it took: not on one that still moves");
    Check(PickResting({{&slab,at(0,0),old},{&slab,at(0,0.5f),old}},limits)==Rows{0,1},"both too long: together");
    Check(Apart(slab,at(0,0),slab,at(0,1)) && Apart(slab,at(0,0),slab,at(4,0)) && !Apart(slab,at(0,0),slab,at(3.9f,0.9f)),"touching is clear");
    Pose turned=at(5.2f,0);Axis(0,1,0,0.785398f,turned.rotation);
    Check(!Apart(slab,at(0,0),slab,at(3.9f,0)) && Apart(slab,at(0,0),slab,turned),"turned bounds");
}

// Whom a lying block would close round.
void Elbows() {
    const Form slab=FormOf(Slab({8,2,8}));      // 4 x 1 x 4 m
    const auto man=[](float x,float y,float z){Somebody s;s.low[0]=x-0.3f;s.high[0]=x+0.3f;s.low[1]=y;s.high[1]=y+1.8f;s.low[2]=z-0.3f;s.high[2]=z+0.3f;return s;};
    Check(Inside(slab,{},man(2,0,2)) && Inside(slab,{},man(4.35f,0,2)),"in it, against it");
    Check(!Inside(slab,{},man(4.45f,0,2)) && !Inside(slab,{},man(2,1.11f,2)) && !Inside(slab,{},man(2,-1.95f,2)),"beside, on, under it");
    Pose turned;Axis(0,1,0,0.785398f,turned.rotation);      // its corner is at the origin, it points along x
    Check(Inside(slab,turned,man(3,0,0)) && !Inside(slab,turned,man(1,0,2)) && !Inside(slab,turned,man(1,0,-2)),"turned");
    // A frame with a hole: who stands in the hole is not in it.
    Grid frame=Slab({12,8,1},Material::masonry);
    Fill(frame,{4,0,0},{8,6,1},Empty(Void::carved));
    const Form hole=FormOf(frame);
    Check(!Inside(hole,{},man(3,0,0.25f)) && Inside(hole,{},man(1,0,0.25f)) && Inside(hole,{},man(3,1.5f,0.25f)),"in the doorway, in the wall, in the lintel");
}

// ---- The ground ----
void OnSlopes() {
    int naive=0,none=0,wrong=0,asked=0;
    for(const float slope:{0.0f,0.05f,0.12f,0.3f,-0.2f})for(int step=0;step<136;++step)for(const float gap:{-0.01f,0.0f,0.004f,0.02f}) {
        const float base=step/256.0f+0.6f,angle=std::atan(slope);
        const auto ground=[&](float x) { return base+slope*(x-10); };
        const HeightAt height=[&](std::int32_t x,std::int32_t) { return static_cast<std::int32_t>(std::lround(ground(x/256.0f)*256)); };
        Grid standing=Blank({40,24,24},{128,136,128});
        Fill(standing,{2,0,2},{6,20,22},Solid(Material::concrete,false));     // a stump of it beside
        for(int z=2;z<22;++z)for(int x=2;x<6;++x)standing.cells[standing.Index(x,0,z)]=Solid(Material::concrete,true);
        Grid body=Blank({10,2,6},{128,136,128});
        Fill(body,{0,0,0},{10,2,6},Solid(Material::masonry));
        Pose p;Axis(0,0,1,angle,p.rotation);
        p.position[0]=9;p.position[2]=5;p.position[1]=ground(9)+gap;
        const PackedPose at=Pack({},p);
        const GroundRest rest=RestRow(standing,body,at,{},height);
        ++asked;
        none+=rest.fits==0;
        naive+=Fits(standing,body,at,{},GroundRow(standing,height(static_cast<std::int32_t>(9*256+320),0)))==0;
        Grid heaped=standing;
        Check(Settle(heaped,body,at,{},rest.row,nullptr)>=rest.fits,"Settle does what was asked for");
        // Where the anchored rubble is, the ground is: right under some of it, and under all of it not further than the block is
        // thick (its upper cells come to lie in the same row further down the slope, or two cells further for want of room).
        bool right=false;
        for(int x=6;x<40;++x)for(int y=0;y<24;++y)for(int z=0;z<24;++z) {
            const Cell c=heaped.At(x,y,z);
            if((c&kAnchored)==0)continue;
            const float up=(y+0.5f)*136/256-ground((x+0.5f)/2);
            right=right || std::abs(up)<0.56f;        // a cell: it is one of its edges that is on the ground
            if(up<-0.4f || up>1.1f+std::abs(slope)*1.6f)++wrong;
        }
        wrong+=!right;
    }
    Check(naive>0,"the terrain's height alone gives the wrong row now and then");
    Check(none==0,"a block on the ground always finds its row");
    Check(wrong==0,"and that row is the ground's");
    // Where it touches the ground is lost (the building was undermined there): the next row it is against holds it.
    {
        const auto ground=[](std::int32_t x) { return 300+x*3/10; };
        Grid standing=Blank({40,24,24},{128,136,128});
        const Grid body=Slab({10,2,6});
        Pose p;Axis(0,0,1,std::atan(0.3f),p.rotation);
        p.position[0]=9;p.position[2]=5;p.position[1]=ground(9*256)/256.0f;
        const PackedPose at=Pack({},p);
        const HeightAt height=[&](std::int32_t x,std::int32_t) { return ground(x); };
        const std::int16_t first=RestRow(standing,body,at,{},height).row;
        Grid all=standing;
        Settle(all,body,at,{},first,nullptr);
        std::vector<std::uint32_t> lost;        // every column that row would stand on
        for(int z=0;z<24;++z)for(int x=0;x<40;++x)if((all.At(x,first,z)&kAnchored)!=0)lost.push_back(static_cast<std::uint32_t>(x+z*40));
        Check(!lost.empty() && Fits(standing,body,at,lost,first)==0,"its first row holds nothing now");
        const GroundRest rest=RestRow(standing,body,at,lost,height);
        Check(rest.fits!=0 && (rest.row==first-1 || rest.row==first+1),"the next one does");
    }
    // In the air, or with no terrain: no row, and nothing anchored.
    Grid standing=Blank({40,24,24});
    const Grid body=Slab({6,2,6});
    PackedPose up;up.position={2560,2560,1280};
    Check(RestRow(standing,body,up,{},[](std::int32_t,std::int32_t){return 0;}).row==kNoGround,"off the ground");
    up.position.y=0;
    Check(RestRow(standing,body,up,{},[](std::int32_t,std::int32_t){return kNoHeight;}).row==kNoGround,"no ground");
    // On the building: it has room there, without a row.
    for(int z=0;z<24;++z)for(int x=0;x<40;++x)Put(standing,{x,0,z},Solid(Material::concrete,true));
    for(int y=1;y<4;++y)for(int z=8;z<12;++z)for(int x=20;x<24;++x)Put(standing,{x,y,z},Solid(Material::column));
    Fill(standing,{10,4,4},{34,5,20},Solid(Material::slab));
    up.position={20*128,5*128,8*128};
    const GroundRest on=RestRow(standing,body,up,{},[](std::int32_t,std::int32_t){return 0;});
    Check(on.row==kNoGround && on.fits==72,"on a floor of the building");
    // A drop: flat enough, or not at all.
    std::int16_t row=0;
    const Grid g=Blank({30,20,10},{128,128,128},{0,-256,0});
    std::vector<std::uint32_t> island;
    for(int x=5;x<25;++x)island.push_back(static_cast<std::uint32_t>(g.Index(x,12,5)));
    Check(DropRow(g,island,[](std::int32_t,std::int32_t){return 70;},&row) && row==3,"flat ground: its row");
    Check(DropRow(g,island,[](std::int32_t x,std::int32_t){return x/25;},&row) && row>=2 && row<=3,"a slight slope");
    Check(!DropRow(g,island,[](std::int32_t x,std::int32_t){return x/4;},&row) && row==kNoGround,"a steep one");
    Check(!DropRow(g,island,[](std::int32_t x,std::int32_t){return x>2000 ? kNoHeight : 0;},&row),"an edge of the world");
    Check(!DropRow(g,island,[](std::int32_t,std::int32_t){return 90000;},&row) && !DropRow(g,{},[](std::int32_t,std::int32_t){return 0;},&row),"out of the grid; nothing");
    // What is in the ground when it leaves.
    const Grid sunk=Slab({8,6,3},Material::masonry,{0,-300,0});
    Check(!BuriedOf(sunk,[](std::int32_t,std::int32_t){return -300+3;}).Any(),"a centimetre is nothing");
    const Buried flat=BuriedOf(sunk,[](std::int32_t,std::int32_t){return 0;});
    Check(flat.stay.size()==2*24 && flat.cuts.size()==1 && flat.cuts[0].cells.size()==24 && flat.cuts[0].level==-44+48,"two rows stay, the third is cut");
    const Buried half=BuriedOf(sunk,[](std::int32_t x,std::int32_t){return x<512 ? 0 : kNoHeight;});
    Check(half.stay.size()==2*12 && half.cuts.size()==1 && half.cuts[0].cells.size()==12,"only where there is ground");
}
// On whatever ground it stood: what is drawn of it has matter to meet within a quarter of a metre, nothing is met that is not drawn, and
// nothing of it is in the ground.
void InTheGround() {
    Rng r{4};
    std::size_t stay=0,cut=0,most=0;
    float worst=0,deep=0;
    for(int n=0;n<60;++n) {
        const Grid g=n%2==0 ? Ell({-700,-400,90}) : Slab({9,7,6},Material::masonry,{-700,-400,90});
        const std::int32_t at=static_cast<std::int32_t>(r.Next()%700),x_=static_cast<std::int32_t>(r.Next()%129)-64,z_=static_cast<std::int32_t>(r.Next()%129)-64;
        const auto ground=[&](std::int32_t x,std::int32_t z) { return -400+at+(x+700)*x_/128+(z-90)*z_/128; };
        const Buried b=BuriedOf(g,ground);
        const Grid drawn=Without(g,b.stay);
        stay+=b.stay.size();for(const GroundCut& c:b.cuts)cut+=c.cells.size();
        Recorder port;
        std::uint32_t boxes=0;
        const ShapeHandle shape=MakeBodyShape(port,drawn,b.cuts,&boxes);
        if(!Valid(shape)){Check(FormOf(drawn).kg<=0,"no shape of what is drawn");continue;}
        most=std::max<std::size_t>(most,b.cuts.size());
        const std::vector<Block>& of=static_cast<Recorder::Shape*>(shape.shape)->boxes;
        for(int y=0;y<g.size.y;++y)for(int z=0;z<g.size.z;++z)for(int x=0;x<g.size.x;++x) {
            const auto m=[](std::int32_t v) { return static_cast<float>(v)/kUnit; };
            const float low[3]={m(g.origin.x+x*g.cell.x),m(g.origin.y+y*g.cell.y),m(g.origin.z+z*g.cell.z)},side[3]={m(g.cell.x),m(g.cell.y),m(g.cell.z)};
            const auto off=[&](const float (&p)[3]) {
                float least=1e9f;
                for(const Block& k:of){float d=0;for(int a=0;a<3;++a){const float by=std::max({0.0f,k.low[a]-p[a],p[a]-k.high[a]});d+=by*by;}least=std::min(least,std::sqrt(d));}
                return least;
            };
            const float middle[3]={low[0]+side[0]/2,low[1]+side[1]*0.98f,low[2]+side[2]/2};
            if(!IsSolid(drawn.At(x,y,z))){Check(off(middle)>0,"met and not drawn");continue;}
            Check(off(middle)==0,"drawn and not met");
            for(int c=0;c<8;++c){const float p[3]={low[0]+(c&1 ? side[0] : 0),low[1]+(c&2 ? side[1] : 0),low[2]+(c&4 ? side[2] : 0)};worst=std::max(worst,off(p));}
            const float down=static_cast<float>(ground(g.origin.x+x*g.cell.x+g.cell.x/2,g.origin.z+z*g.cell.z+g.cell.z/2))/kUnit;
            for(float h=0;h<side[1];h+=0.02f){const float p[3]={middle[0],low[1]+h,middle[2]};if(off(p)==0){deep=std::max(deep,down-p[1]);break;}}
        }
        port.Release(shape);
        // A piece of it has its own part of that.
        Grid from=g;
        std::vector<std::uint32_t> some;
        for(std::uint32_t i=0;i<g.cells.size();++i)if(IsSolid(g.cells[i]) && static_cast<int>(i)%g.size.x>=g.size.x/2)some.push_back(i);
        const Grid piece=Extract(from,some,nullptr);
        const Buried mine=BuriedOf(piece,g,b),anew=BuriedOf(piece,ground);
        bool same=mine.stay==anew.stay && mine.cuts.size()==anew.cuts.size();
        for(std::size_t i=0;same && i<mine.cuts.size();++i)same=mine.cuts[i].level==anew.cuts[i].level && mine.cuts[i].cells==anew.cuts[i].cells;
        Check(same,"a piece's cells in the ground are the body's");
    }
    std::printf("in the ground: %zu cells stay, %zu are cut at %zu levels at most; drawn %.3f m off what is met at most, %.3f m of it in the ground\n",stay,cut,most,worst,deep);
    Check(stay>200 && cut>100,"there were such");
    Check(worst<=0.32f && deep<=0.02f,"what is drawn is met, and starts out of the ground");
}

// ---- A block's life ----
void Lives() {
    Recorder port;
    const Grid g=Ell({512,1024,-256});
    const Form f=FormOf(g);
    Pose at;at.position[0]=40;at.position[1]=6;Axis(0,1,0,0.7f,at.rotation);
    float low,high;Extent(f,at,&low,&high);
    {
        Falling b(port,42,3);
        std::uint32_t n=0;
        port.refuseAt=port.asked+1;
        Check(!b.Begin(Of(g),MakeBodyShape(port,g,{},&n),at,Look(),high,false) && port.live.empty() && !b.There(),"refused by the port");
        port.Clear();
        Check(b.Begin(Of(g),MakeBodyShape(port,g,{},&n),at,Look(),high,false) && b.There(),"it leaves");
        Recorder::Made& body=port.bodies.begin()->second;
        const Mass mass=MassOf(g);
        Check(body.type==2 && body.filter==FallenFilter(Fall::moving) && collisiongroup::Layer(body.filter)==kFallenLayer && port.Fallen({port.bodies.begin()->first}) && body.owner==&building,"whose it is");
        Check(body.pose.position[0]==40 && body.pose.position[1]==6 && body.pose.rotation[1]==at.rotation[1],"where its cells stood");
        Check(body.mass.kg==mass.kg && body.mass.centre[0]==mass.centre[0] && body.mass.centre[1]==mass.centre[1],"the centre is the same grid's");
        Check(body.motion.linear[1]==0 && body.motion.angular[0]==0 && port.Count("motion")==0,"at rest");
        Check(port.Refs()==1,"the shape is the body's alone");
        // Falls, is thrown, is held; lands.
        std::vector<Landing> hits;
        for(int i=0;i<30;++i){body.motion.linear[1]-=kGravity*kTick;Advance(f,&body.pose,body.motion);Check(b.Step(kTick,&hits),"a step");}
        Check(hits.empty() && port.Count("motion")==0 && b.State().frames==30 && b.State().still==0,"a free fall: nothing to say");
        Check(b.Now().position[1]==body.pose.position[1],"drawn where the body is");
        body.motion.linear[1]=25;
        b.Step(kTick,&hits);
        Check(body.motion.linear[1]<8 && b.Moving().linear[1]==body.motion.linear[1],"thrown up: held");
        Check(hits.size()==1,"and it struck something");
        // Reshaped: every point goes on as it went.
        Motion spin;spin.linear[0]=3;spin.linear[1]=-1;spin.angular[0]=0.5f;spin.angular[2]=1;
        body.motion=spin;b.Step(kTick,nullptr);
        spin=b.Moving();
        Grid less=g;Fill(less,{0,2,0},{3,9,2},Empty(Void::carved));++less.version;
        const Form lf=FormOf(less);
        const auto tip=[](const Form& form,const Pose& p,const Motion& m,const float q[3],float* out) {
            float c[3],w[3];Place(p,form.centre,c);Place(p,q,w);
            const float d[3]{w[0]-c[0],w[1]-c[1],w[2]-c[2]};
            out[0]=m.linear[0]+m.angular[1]*d[2]-m.angular[2]*d[1];
            out[1]=m.linear[1]+m.angular[2]*d[0]-m.angular[0]*d[2];
            out[2]=m.linear[2]+m.angular[0]*d[1]-m.angular[1]*d[0];
        };
        const float q[3]{7,4,0.5f};
        float was[3],is[3];
        tip(f,b.Now(),spin,q,was);
        const std::uint32_t id=port.bodies.begin()->first;
        port.Clear();
        Check(!b.Harden({}),"not while it moves");
        Check(b.Reshape(Of(less),MakeBodyShape(port,less,{},&n)) && port.bodies.begin()->first==id && port.Refs()==1,"the same body in another shape");
        Check(port.Count("mass")==1 && Close(static_cast<float>(body.mass.centre[1]),lf.centre[1],1e-4f) && body.mass.kg<mass.kg,"its mass with it");
        tip(lf,b.Now(),b.Moving(),q,is);
        for(int a=0;a<3;++a)Check(Close(was[a],is[a],1e-3f) && b.Moving().linear[a]==body.motion.linear[a],"what is left goes on as it went");
        port.refuseAt=port.asked+1;
        Check(!b.Reshape(Of(g),MakeBodyShape(port,g,{},&n)) && port.Refs()==1 && b.Shape().kg==lf.kg,"a reshape refused");
        // The origin moves; then it comes to rest and lies.
        const float offset[3]{-100,5,10};
        const Flight before=b.State();
        body.pose.position[0]-=100;body.pose.position[1]+=5;body.pose.position[2]+=10;
        b.Shift(offset);
        Check(b.Now().position[1]==body.pose.position[1] && b.State().topAtStart==before.topAtStart+5 && b.State().centreAtStart==before.centreAtStart+5,"moved with the room");
        // It creeps along, no step of it fast: not at rest. Pushed to and fro where it is, no step without a speed: it is.
        for(std::uint32_t i=0;i<3*kStillFrames;++i){body.pose.position[0]+=0.08f*kTick;body.motion={};b.Step(kTick,nullptr);Check(!AtRest(b.State(),{}),"it creeps on");}
        body.pose.position[1]-=0.1f;b.Step(kTick,nullptr);
        for(std::uint32_t i=0;i<kStillFrames;++i) {
            Check(!AtRest(b.State(),{}),"not yet, pushed to and fro");
            body.pose.position[0]+=i%2 ? 0.004f : -0.004f;body.motion={};body.motion.linear[0]=i%2 ? 0.24f : -0.24f;b.Step(kTick,nullptr);
        }
        Check(AtRest(b.State(),{}),"at rest, pushed to and fro");
        body.pose.position[1]-=0.1f;
        body.motion={};b.Step(kTick,nullptr);
        for(std::uint32_t i=0;i<kStillFrames;++i){Check(!AtRest(b.State(),{}),"not yet");body.motion={};b.Step(kTick,nullptr);}
        Check(AtRest(b.State(),{}),"at rest");
        const Pose place=Unpack({},Pack({},b.Now()));
        b.Lie(place);
        Check(b.Lying() && !b.Hard() && body.type==0 && collisiongroup::Layer(body.filter)==kFallenLayer && port.Fallen({port.bodies.begin()->first}) && body.owner==&building,"it lies: still a fallen one, still the building's");
        // Its layer alone says what it meets: no group keeps it from the building's other blocks, whatever either does.
        for(const Fall a:{Fall::moving,Fall::soft,Fall::hard})for(const Fall c:{Fall::moving,Fall::soft,Fall::hard})
            Check(collisiongroup::ByGroup(FallenFilter(a),FallenFilter(c))==collisiongroup::Verdict::layers,"two blocks meet");
        Check(collisiongroup::ByGroup(FallenFilter(Fall::moving),Look().filter)==collisiongroup::Verdict::layers,"and the walls that stand");
        port.Clear();
        b.Lie(place);b.Step(kTick,nullptr);b.Follow(at,kTick);
        Check(port.said.empty(),"and that is all");
        Check(b.Now().position[0]==body.pose.position[0],"drawn where it lies");
        // A wall for people only when nobody is in it.
        Somebody in,off;
        float middle[3];
        Place(b.Now(),b.Shape().centre,middle);
        for(int a=0;a<3;++a){in.low[a]=middle[a]-0.3f;in.high[a]=middle[a]+0.3f;off.low[a]=middle[a]+20;off.high[a]=middle[a]+21;}
        Check(!b.Harden({off,in}) && !b.Hard() && port.said.empty() && collisiongroup::Layer(body.filter)==kFallenLayer,"somebody is in it: it waits");
        Check(b.Harden({off}) && b.Hard() && b.Lying() && port.Count("harden")==1,"they went: it is one");
        Check(body.filter==FallenFilter(Fall::hard) && collisiongroup::Layer(body.filter)==kStandingLayer && port.Fallen({port.bodies.begin()->first}) && body.owner==&building,"the walls' layer, still a block that fell");
        Check(b.Harden({in}) && port.Count("harden")==1,"for good");
    }
    Check(port.bodies.empty() && port.live.empty() && port.errors==0,"gone, all of it");
    // A guest's.
    {
        Falling b(port,42,4);
        std::uint32_t n=0;
        b.Begin(Of(g),MakeBodyShape(port,g,{},&n),at,Look(),high,true);
        Recorder::Made& body=port.bodies.begin()->second;
        Check(body.type==1 && body.filter==FallenFilter(Fall::moving),"keyframed");
        Pose target=at;target.position[1]=2;
        port.Clear();
        b.Follow(target,kTick);
        Check(b.Now().position[1]==6,"there only when the step has been");
        std::vector<Landing> hits;
        body.motion.linear[1]=90;
        b.Step(kTick,&hits);
        Check(b.Now().position[1]==2 && hits.empty() && port.Count("motion")==0 && b.State().frames==0,"follows; judges nothing");
        b.Lie(at);
        Check(body.type==0 && body.pose.position[1]==6,"lies where the host says");
        Check(b.Harden({}) && collisiongroup::Layer(body.filter)==kStandingLayer,"and is a wall there too");
    }
    // Lost by Havok.
    {
        Falling b(port,42,5);
        std::uint32_t n=0;
        b.Begin(Of(g),MakeBodyShape(port,g,{},&n),at,Look(),high,false);
        port.Lose({port.bodies.begin()->first});
        Check(!b.Step(kTick,nullptr) && !b.There() && !b.Step(kTick,nullptr),"out of the world");
    }
    Check(port.bodies.empty() && port.live.empty() && port.errors==0,"gone, all of them");
}

// ---- Many at once ----
// Blocks that leave in the same frame stand face on face, with each other and with what stays, and they meet each other. So
// none may be in another by anything, as Havok has the boxes (shrunk by the radius and rounded back out): the solver would
// drive them apart, and what stood quietly a frame ago would burst.
Block AsMade(Block b) {
    float side=b.high[0]-b.low[0];
    for(int a=1;a<3;++a)side=std::min(side,b.high[a]-b.low[a]);
    const float off=std::min(havok::RadiusOf(side),side/2)*1.7320508f;
    for(int a=0;a<3;++a) {
        const float low=b.low[a]+off,high=std::max(low,b.high[a]-off);
        b.low[a]=low-off;b.high[a]=high+off;
    }
    return b;
}
float Depth(const Block& a,const Block& b) {     // how far one is in the other, m; not above 0: clear
    float least=1e9f;
    for(int i=0;i<3;++i)least=std::min(least,std::min(a.high[i],b.high[i])-std::max(a.low[i],b.low[i]));
    return least;
}
void ManyAtOnce() {
    Rng r{11};
    int several=0,flush=0;
    float worst=-1;
    for(int k=0;k<60;++k) {
        Grid g=Office({static_cast<std::int32_t>(14+r.Below(18)),24,static_cast<std::int32_t>(14+r.Below(12))},{128,136,150},{-900,-333,771});
        // Two sheets of holes: what is between and over them is cut into blocks that touch along edges and faces.
        Dirty dirty;
        for(int i=0;i<6;++i)Apply(g,RandomEvent(g,r),&dirty);
        const std::int32_t row=2+static_cast<std::int32_t>(r.Below(8));
        Fill(g,{0,row,0},{g.size.x,row+1,g.size.z},Empty(Void::carved));
        std::vector<Grid> out;
        for(const auto& island:Solve(g,{}).falling)out.push_back(Extract(g,island,&dirty));
        // And one that breaks in two in the air: the parts leave each other face on face.
        for(std::size_t i=0,n=out.size();i<n;++i)if(out[i].size.x>6) {
            std::vector<std::uint32_t> half;
            for(std::uint32_t c=0;c<out[i].cells.size();++c)
                if(IsSolid(out[i].cells[c]) && static_cast<std::int32_t>(c)%out[i].size.x<out[i].size.x/2)half.push_back(c);
            if(!half.empty())out.push_back(Extract(out[i],half,&dirty));
        }
        several+=out.size()>1;
        std::vector<std::vector<Block>> all{Blocks(g)};
        for(const Grid& o:out)all.push_back(Blocks(o));
        for(auto& blocks:all)for(Block& b:blocks)b=AsMade(b);
        for(std::size_t a=0;a<all.size();++a)for(std::size_t b=a+1;b<all.size();++b)for(const Block& x:all[a])for(const Block& y:all[b]) {
            const float in=Depth(x,y);
            worst=std::max(worst,in);
            flush+=std::abs(in)<1e-5f;
        }
    }
    Check(several>=40 && flush>200,"there were neighbours to be in");
    Check(worst<1e-5f,"face on face at the most: nothing to push apart");
}

// ---- What Havok is told ----
void Sums() {
    Rng r{5};
    const Mass m=MassOf(Ell());
    for(int k=0;k<100;++k) {
        double i[6];
        if(k==0)for(int a=0;a<6;++a)i[a]=m.inertia[a];
        else if(k==1){i[0]=3;i[1]=2;i[2]=1;i[3]=i[4]=i[5]=0;}
        else {
            for(int a=0;a<3;++a)i[a]=Real(r,50,90);
            for(int a=3;a<6;++a)i[a]=Real(r,-20,20);
        }
        const havok::Principal p=havok::PrincipalOf(i);
        float c[3][4];
        havok::Columns(p.rotation,c);
        const double want[3][3]{{i[0],i[3],i[4]},{i[3],i[1],i[5]},{i[4],i[5],i[2]}};
        const double size=i[0]+i[1]+i[2];
        for(int a=0;a<3;++a)for(int b=0;b<3;++b) {
            double sum=0;
            for(int n=0;n<3;++n)sum+=c[n][a]*p.moment[n]*c[n][b];
            Check(std::abs(sum-want[a][b])<size*1e-5,"the moments about their axes are the matrix");
        }
    }
    // The box maker (0xE0EDB0): sqrt(3) x the radius off the low side, the high one never under it, and that much round it all.
    for(const float side:{1/256.0f,0.01f,0.03f,0.05f,0.052f,0.06f,0.5f,8.0f}) {
        const float off=std::min(havok::RadiusOf(side),side/2)*1.7320508f,low=off,high=std::max(low,side-off);
        Check(Close(low-off,0,1e-6f) && Close(high+off,side,1e-6f) && high-low>=side*0.49f,"a box's faces stay, however thin it is");
    }
    Check(havok::RadiusOf(0.5f)==kBoxRadius,"the stock's radius for all but the thin");
    const Form f=FormOf(Ell({900,-300,40}));
    for(int k=0;k<200;++k) {
        const Pose now=Anywhere(r);
        Motion m0;for(int a=0;a<3;++a){m0.linear[a]=Real(r,-20,20);m0.angular[a]=Real(r,-2,2);}
        Pose target=now;
        Advance(f,&target,m0);
        const Motion m1=havok::Towards(now,target,f.centre,kTick);
        Pose there=now;
        Advance(f,&there,m1);
        const float q[3]{6,2,3};
        float a[3],b[3];
        Place(target,q,a);Place(there,q,b);
        for(int i=0;i<3;++i)Check(Close(a[i],b[i],2e-3f) && Close(m1.linear[i],m0.linear[i],0.05f) && Close(m1.angular[i],m0.angular[i],0.05f),"to the pose in one step");
        float c[3][4],back[4],same=0;
        havok::Columns(now.rotation,c);havok::FromColumns(c,back);
        for(int i=0;i<4;++i)same+=back[i]*now.rotation[i];
        Check(Close(std::abs(same),1,1e-4f),"columns and back");
    }
}
}  // namespace

// Nothing that is not a number gets to Havok (finite.h; the first live run stood still on a blast at z=NaN).
#define SOUND(c) Check(c,#c)
void OnlyNumbers() {
    const float nan=std::numeric_limits<float>::quiet_NaN(),inf=std::numeric_limits<float>::infinity();
    Pose p;Motion m;Mass k;Block b{{0,0,0},{1,1,1}};
    k.kg=1;
SOUND(havok::Sound(p) && havok::Sound(m) && havok::Sound(k) && havok::Sound(b));
    for(const float bad:{nan,inf,-inf})for(int a=0;a<4;++a) {
        Pose q=p;q.rotation[a]=bad;SOUND(!havok::Sound(q));
        if(a==3)continue;
        q=p;q.position[a]=bad;SOUND(!havok::Sound(q));
        Motion n=m;n.linear[a]=bad;SOUND(!havok::Sound(n));
        n=m;n.angular[a]=bad;SOUND(!havok::Sound(n));
        Mass l=k;l.centre[a]=static_cast<double>(bad);SOUND(!havok::Sound(l));
        l=k;l.inertia[3+a]=static_cast<double>(bad);SOUND(!havok::Sound(l));
        Block c=b;c.low[a]=bad;SOUND(!havok::Sound(c));
        c=b;c.high[a]=bad;SOUND(!havok::Sound(c));
        c=b;c.high[a]=0;SOUND(!havok::Sound(c));       // flat
    }
    p.rotation[3]=0;SOUND(!havok::Sound(p));
    k.kg=0;SOUND(!havok::Sound(k));
SOUND(crew::EachFinite(1.0f,2.0) && !crew::EachFinite(1.0f,nan) && !crew::Finite(&nan,1));
SOUND(crew::WorthALine(8) && !crew::WorthALine(9) && crew::WorthALine(16) && !crew::WorthALine(17));
}

// Whoever stands on a slope is on it and not in the box round it, turned or not; what is left of a slope lands on its own faces.
void Askew() {
    const auto forms=std::make_shared<Forms>();
    Plate roof{};
    roof.axis=1;roof.corners=4;roof.depth=-51;
    const std::int16_t at[4][3]{{0,0,0},{0,0,512},{512,512,512},{512,512,0}};
    std::copy(&at[0][0],&at[0][0]+12,&roof.at[0][0]);
    forms->plates={roof};
    const std::vector<Block> slope{{{0,-51.0f/256,0},{2,2,2},forms,0,{0,0,0}}};
    const auto man=[](float x,float y,float z) {
        Somebody s;
        s.low[0]=x-0.3f;s.low[1]=y;s.low[2]=z-0.3f;s.high[0]=x+0.3f;s.high[1]=y+1.8f;s.high[2]=z+0.3f;
        return s;
    };
    Check(!Inside(slope,{},man(1,1.35f,1),0) && !Inside(slope,{},man(0.5f,0.85f,1),0) && !Inside(slope,{},man(1.5f,-1.0f,1),0),"on it, on it lower, under it");
    Check(Inside(slope,{},man(1,1.2f,1),0) && Inside(slope,{},man(1,0.2f,1),0) && Inside(slope,{},man(1.5f,-0.4f,1),0),"in it");
    Pose half;                                  // half round: it falls the other way
    half.rotation[1]=1;half.rotation[3]=0;
    Check(!Inside(slope,half,man(-0.5f,0.85f,-1),0) && Inside(slope,half,man(-0.5f,0.6f,-1),0),"turned with it");
}

// Who is where, by the world's own memory. A soldier's ragdoll is taken out of the world when he gets up and its bodies stay as they
// were, bounds and all: a block that came down there never became a wall (the sixteenth run and two more, tread on=block through=1).
void Whose() {
    std::vector<unsigned char> world(0x200),bodies(6*movers::kBodyStride);
    std::vector<std::int32_t> waiting(6,-1),queue(3*3,-1);
    const auto put=[](std::vector<unsigned char>& to,std::size_t at,const auto& v) { std::memcpy(to.data()+at,&v,sizeof v); };
    put(world,movers::kBodies,bodies.data());put(world,movers::kBodyCount,std::uint32_t{6});
    put(world,movers::kWaiting,waiting.data());put(world,movers::kQueue,queue.data());
    constexpr std::uint32_t kMans=9;
    const auto body=[&](std::uint32_t i,std::uint32_t flags,std::uint32_t motion,unsigned char in,std::uint32_t layer) {
        const std::size_t b=i*movers::kBodyStride;
        put(bodies,b+movers::kId,0x3000000u|i);put(bodies,b+movers::kFlags,flags);put(bodies,b+movers::kMotion,motion);
        put(bodies,b+movers::kInBroadphase,in);put(bodies,b+movers::kFilter,layer|0x10400u);
        const float raw[6]={2,3,4,1,1,2};        // high, then low: z, x, y
        put(bodies,b+movers::kAabb,raw);
    };
    body(0,2,5,1,kMans);body(1,2,6,0,kMans);body(2,2,7,0,kMans);body(3,1,0,1,kMans);body(4,2,8,1,3);body(5,0,9,1,kMans);
    waiting[2]=1;queue[1*3+1]=4;
    std::string who;
    Somebody s;
    for(std::uint32_t i=0;i<6;++i)if(movers::MoverOf(world.data(),i,1u<<kMans,&s)) {
        who+=static_cast<char>('0'+i);
        Check(s.body==(0x3000000u|i) && s.low[0]==1 && s.low[1]==2 && s.low[2]==1 && s.high[0]==2 && s.high[1]==3 && s.high[2]==4,"where he is");
    }
    Check(who=="02","who is there, and who is on his way in; not what was taken out, stands for good, passes walls or is gone");
    // All of them by their motions: a second body on one, a motion let go of whose number is still on a body, one with no body on it.
    std::vector<unsigned char> motions(10*movers::kMotionStride);
    put(world,movers::kMotions,motions.data());put(world,movers::kMotionRoom,std::uint32_t{10});put(world,movers::kMotionPeak,std::uint32_t{8});
    for(std::uint32_t m=0;m<10;++m){put(motions,m*movers::kMotionStride+movers::kFirstBody,0xFFFFFFu);put(motions,m*movers::kMotionStride+movers::kInUse,static_cast<unsigned char>(m!=4));}
    const auto on=[&](std::uint32_t m,std::uint32_t first,std::initializer_list<std::uint32_t> ring) {
        put(motions,m*movers::kMotionStride+movers::kFirstBody,0x3000000u|first);
        for(auto i=ring.begin();i!=ring.end();++i)put(bodies,*i*movers::kBodyStride+movers::kNext,0x3000000u|(i+1==ring.end() ? *ring.begin() : *(i+1)));
    };
    on(5,0,{0,2});on(6,1,{1});on(8,4,{4});on(9,5,{5});
    who.clear();
    movers::Gather(world.data(),1u<<kMans,[&](const Somebody& one) { who+=static_cast<char>('0'+(one.body&0xF)); });
    Check(who=="02","the same, by their motions");
    // And so the block he left behind him is a wall.
    std::vector<Somebody> there;
    if(movers::MoverOf(world.data(),1,1u<<kMans,&s))there.push_back(s);
    const Grid g=Ell();
    Recorder port;
    std::uint32_t boxes=0;
    Falling block(port,1,1);
    Check(block.Begin(Of(g),MakeBodyShape(port,g,{},&boxes),{},Look(),9,false),"a block");
    block.Lie({});
    Check(block.Harden(there) && block.Hard(),"nobody is in it: a wall");
}

int main() {
    Whose();
    OnlyNumbers();
    Askew();
    TheForms();
    NeverUpwards();
    Landings();
    Becomes();
    Elbows();
    OnSlopes();
    InTheGround();
    Lives();
    ManyAtOnce();
    Sums();
    return Done("voxel_motion");
}
