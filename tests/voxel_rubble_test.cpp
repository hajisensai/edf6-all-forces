// Matter that comes back (src/voxel_structure.cpp Settle, Fits, Drop; src/voxel_carve.cpp LoseGround): where rubble may be
// anchored, what lost ground does to it, what its cell is when it goes again. What floats is judged by OnGround
// (voxel_core_fixture.h) and by comparing the grids before and after, never by asking Solve or the function under test.
#include "voxel_core_fixture.h"
#include <cmath>

using namespace voxeltest;

namespace {
Int3 Place(const Grid& g,std::size_t i) {
    const auto n=static_cast<std::int32_t>(i);
    return {n%g.size.x,n/(g.size.x*g.size.z),n/g.size.x%g.size.z};
}
int Anchors(const Grid& g,Material m) {
    int n=0;
    for(const Cell c:g.cells)n+=MaterialOf(c)==m && (c&kAnchored)!=0;
    return n;
}
std::size_t Falls(const Grid& g,const std::vector<std::uint32_t>& lost) {
    std::size_t n=0;
    for(const auto& lot:Solve(g,lost).falling)n+=lot.size();
    return n;
}

void Overhang() {
    // A floor in the tenth row on one column; a slab lies on it, and a piece of wall hangs from the slab past the floor's edge
    // down to the eighth row. The wall's foot is the lowest of it, over nothing: that is no ground, whatever row the ground is in.
    for(const std::int32_t ground:{std::int32_t{0},std::int32_t{8},std::int32_t{11},std::int32_t{kNoGround}}) {
        Grid g=Blank({24,20,8});
        Fill(g,{4,0,3},{5,10,4},Solid(Material::column));Put(g,{4,0,3},Solid(Material::column,true));
        Fill(g,{2,10,2},{12,11,6},Solid(Material::slab));
        Grid b=Blank({24,20,8});
        Fill(b,{6,11,2},{13,12,6},Solid(Material::slab));
        Fill(b,{12,8,2},{13,11,6},Solid(Material::masonry));
        const std::uint32_t before=Solids(g),fits=Fits(g,b,{},{},ground),placed=Settle(g,b,{},{},ground,nullptr);
        Check(placed>=fits && fits>=24+4 && Solids(g)==before+placed,"the slab lies on the floor");
        Check(Anchors(g,Material::rubble)==0,"what lies on the building is not anchored");
        Check(OnGround(g,{},0),"it hangs on the building");
        Fill(g,{4,0,3},{5,10,4},Empty(Void::carved));
        Check(Falls(g,{})==Solids(g),"the column gone, all of it comes down");
    }
    // A table on the ground: a plate with one leg. The leg's foot is on the ground, the plate a row above it is not.
    Grid table=Blank({20,10,20});
    Fill(table,{4,3,4},{14,4,14},Solid(Material::slab));
    Fill(table,{8,2,8},{9,3,9},Solid(Material::column));
    Grid yard=Blank({20,10,20});
    const std::uint32_t lies=Settle(yard,table,{},{},2,nullptr);
    const std::uint32_t held=Fits(yard=Blank({20,10,20}),table,{},{},2);
    Check(held>1 && held<lies && lies<=101u,"what the one foot does not hold comes down beside it");
    Settle(yard,table,{},{},2,nullptr);
    Check((yard.At(8,2,8)&kAnchored)!=0 && Anchors(yard,Material::rubble)>1 && OnGround(yard,{},2),"on the ground by the foot");
    // The host names another row than the foot's: on a car, in the air. Nothing lies there.
    for(const std::int32_t ground:{std::int32_t{kNoGround},std::int32_t{0},std::int32_t{1},std::int32_t{5},std::int32_t{10},std::int32_t{4000}}) {
        Grid none=Blank({20,10,20});
        Check(Fits(none,table,{},{},ground)==0 && Settle(none,table,{},{},ground,nullptr)==0 && Solids(none)==0 && none.version==1,"no ground, no rubble");
    }
    // Something of the building right in the ground's row, but itself on nothing: it holds nobody up, and it is not the ground.
    Grid lone=Blank({20,10,20});
    Put(lone,{4,2,4},Solid(Material::slab));
    Check(Settle(lone,table,{},{},2,nullptr)>=held && (lone.At(4,2,4)&kAnchored)==0 && !IsSolid(lone.At(4,3,4)),"a loose cell is no floor");
    Grid sunk=Blank({20,10,20});                                // a foundation whose own ground is gone is as loose
    Put(sunk,{4,2,4},Solid(Material::slab,true));
    Check(Settle(sunk,table,{},{4u+4u*20u},2,nullptr)>=held && !IsSolid(sunk.At(4,3,4)),"nor a foundation over a hole");
    Grid stub=Blank({20,10,20});                                // right under the foot: neither the ground nor held
    Put(stub,{8,1,8},Solid(Material::slab));
    Check(Fits(stub,table,{},{},2)==0,"no anchor on top of what is about to go");
}

void Crater() {
    // A heap beside a building, in a crater. The host's way: Fits, then Settle or lie, then Solve. It may not go round.
    Grid g=Blank({24,12,24});
    Fill(g,{2,0,2},{4,6,4},Solid(Material::column));
    Fill(g,{2,0,2},{4,1,4},Solid(Material::column,true));
    Grid body=Blank({24,12,24});
    Fill(body,{10,0,10},{14,2,14},Solid(Material::slab));
    std::vector<std::uint32_t> lost;
    LoseGround(g,Event(CarveKind::undermine,Centre(g,{12,0,12}),48,0,0),&lost);     // 3 m: all of the body's columns
    int rounds=0;
    for(;rounds<8;++rounds) {
        if(Fits(g,body,{},lost,0)==0)break;                     // it lies there as a body
        Settle(g,body,{},lost,0,nullptr);
        const auto falling=Solve(g,lost).falling;
        if(falling.empty())break;
        body=Extract(g,falling[0],nullptr);
    }
    Check(rounds==0 && Solids(g)==24 && Solids(body)==32,"nothing is heaped up over lost ground");
    // At the crater's lip: half of its columns have ground. Those hold it, three cells out; it stays when asked again.
    lost.clear();
    for(std::uint32_t z=0;z<24;++z)for(std::uint32_t x=12;x<24;++x)lost.push_back(x+z*24);
    Grid lip=g;
    const std::uint32_t fits=Fits(lip,body,{},lost,0);
    Check(fits==32 && Settle(lip,body,{},lost,0,nullptr)==32 && Solve(lip,lost).falling.empty(),"at the lip it lies");
    Check(Anchors(lip,Material::rubble)==8 && (lip.At(11,0,10)&kAnchored)!=0 && (lip.At(12,0,10)&kAnchored)==0,"anchored where there is ground");
    Check(OnGround(lip,lost,0),"it reaches the ground");
    // Dropped there: heaps on the ground that is left, nothing over the hole, and nothing goes round either.
    Grid high=g;
    Fill(high,{9,6,10},{15,9,14},Solid(Material::masonry));
    const auto island=Solve(high,lost).falling;
    Check(island.size()==1 && island[0].size()==72 && Drop(high,island[0],lost,0,nullptr)==12,"three columns of six have ground");
    Check(Anchors(high,Material::rubble)==12 && !IsSolid(high.At(12,0,10)) && Solve(high,lost).falling.empty() && OnGround(high,lost,0),"the drop lies on the ground");
    // Ground in the third row, foundations below it: the heap lies on the ground, not down on the foundation's foot.
    Grid deep=g;
    Fill(deep,{9,6,10},{15,9,14},Solid(Material::masonry));
    Fill(deep,{9,0,10},{10,2,14},Solid(Material::concrete,false));Fill(deep,{9,0,10},{10,1,14},Solid(Material::concrete,true));
    const auto again=Solve(deep,{}).falling;
    Check(again.size()==1 && Drop(deep,again[0],{},2,nullptr)==24,"a drop on a foundation");
    Check(MaterialOf(deep.At(9,2,10))==Material::rubble && (deep.At(9,2,10)&kAnchored)==0 && (deep.At(12,2,12)&kAnchored)!=0 && OnGround(deep,{},2),"on the foundation, and beside it on the ground");
    // Off an island that is under the ground's row already: down to what is solid, or gone.
    Grid pit=Blank({6,8,6});
    Fill(pit,{1,3,1},{4,4,2},Solid(Material::slab));
    Put(pit,{1,0,1},Solid(Material::concrete,true));
    const auto low=Solve(pit,{}).falling;
    Check(low.size()==1 && Drop(pit,low[0],{},5,nullptr)==0 && Solids(pit)==1,"no ground above it");
}

void Voids() {
    // A wall that stands whole, a room behind it, a hole in it. Rubble comes to lie on all three sides and goes again, each of
    // the ways it can: the grid is what it was, so the wall shows no break nobody made.
    Grid g=Blank({24,12,24});
    Fill(g,{0,0,0},{24,1,24},Solid(Material::concrete,true));
    Fill(g,{6,1,2},{7,10,22},Solid(Material::concrete,false,true));
    Fill(g,{7,1,2},{20,10,22},Empty(Void::inside));
    Fill(g,{6,1,10},{7,5,13},Empty(Void::carved));
    Grid body=Blank({24,12,24});
    Fill(body,{3,1,8},{10,3,15},Solid(Material::slab));
    Grid heap=g;
    Check(Settle(heap,body,{},{},1,nullptr)==7*2*7,"beside the wall and through it");
    Check(VoidOf(heap.At(4,1,9))==Void::outside && VoidOf(heap.At(8,1,9))==Void::inside && VoidOf(heap.At(6,1,11))==Void::carved,"rubble knows what it fills");
    std::vector<std::uint32_t> rubble;
    for(std::uint32_t i=0;i<heap.cells.size();++i)if(MaterialOf(heap.cells[i])==Material::rubble)rubble.push_back(i);
    Grid blown=heap;
    Carve only=Event(CarveKind::blast,Centre(g,{6,2,11}),0,0,1);
    only.reach[static_cast<std::size_t>(Material::rubble)]=400;
    Check(Apply(blown,only,nullptr).removed==rubble.size() && blown.cells==g.cells && blown.health==g.health,"dug away");
    Grid shot=heap;
    Apply(shot,Event(CarveKind::round,Centre(g,{4,1,9}),0,60000,1),nullptr);
    Check(shot.At(4,1,9)==Empty(Void::outside),"shot away");
    Grid taken=heap;
    const Grid lot=Extract(taken,rubble,nullptr);
    Check(taken.cells==g.cells && taken.health==g.health,"taken out");
    // The body it leaves as keeps it: broken in its turn, it leaves the same.
    Grid broken=lot;
    Apply(broken,Event(CarveKind::blast,Centre(g,{6,2,11}),2000,0,1),nullptr);
    bool same=Solids(broken)==0 && Solids(lot)==rubble.size();
    for(std::int32_t y=1;y<3;++y)for(std::int32_t z=8;z<15;++z)for(std::int32_t x=3;x<10;++x)if(x!=6 || (z>=10 && z<13)) {
        const Int3 at{x-(lot.origin.x-g.origin.x)/128,y-(lot.origin.y-g.origin.y)/128,z-(lot.origin.z-g.origin.z)/128};
        same=same && broken.At(at.x,at.y,at.z)==g.At(x,y,z);
    }
    Check(same,"a body of rubble keeps what it filled");
    // The wall taken out from between the heaps: in its new grid the heap's cells are what they were as well.
    Grid cut=heap;
    const Grid piece=Extract(cut,{static_cast<std::uint32_t>(g.Index(6,1,9))},nullptr);
    Check(piece.size==Int3{3,3,3} && piece.At(0,1,1)==Empty(Void::outside) && piece.At(2,1,1)==Empty(Void::inside) && piece.At(1,2,1)==Empty(Void::carved),"beside a body");
    // Dropped: out of where it was, into where it lies.
    Grid dropped=heap;
    Drop(dropped,rubble,{},1,nullptr);
    bool stays=true;
    for(std::size_t i=0;i<g.cells.size();++i)
        stays=stays && (MaterialOf(dropped.cells[i])==Material::rubble ? VoidOf(dropped.cells[i])==VoidOf(g.cells[i]) && !IsSolid(g.cells[i]) : dropped.cells[i]==g.cells[i]);
    Check(stays && Solids(dropped)<Solids(heap) && Solids(dropped)>Solids(g),"dropped");
    // The bytes carry it.
    Grid back;
    const auto bytes=Encode(heap);
    Check(Decode(bytes.data(),bytes.size(),&back) && back.cells==heap.cells,"over the wire");
}

void Undermined() {
    Rng rng{77};
    for(int i=0;i<400;++i) {
        const Grid g=Blank({1+rng.Below(30),4,1+rng.Below(30)},{100+rng.Below(200),128,100+rng.Below(200)},{rng.Below(5000)-2500,rng.Below(5000)-2500,rng.Below(5000)-2500});
        std::vector<std::uint32_t> lost,want;
        for(int k=0;k<3;++k) {
            const Carve e=Event(CarveKind::undermine,{g.origin.x+rng.Below(8000)-1000,rng.Below(100000)-50000,g.origin.z+rng.Below(8000)-1000},static_cast<std::uint16_t>(rng.Below(80)),0,0);
            LoseGround(g,e,&lost);
            for(std::int32_t z=0;z<g.size.z;++z)for(std::int32_t x=0;x<g.size.x;++x) {
                const double dx=g.origin.x+(x+0.5)*g.cell.x-e.centre.x,dz=g.origin.z+(z+0.5)*g.cell.z-e.centre.z,r=e.reach[0]*16.0;
                const bool own=std::floor(static_cast<double>(e.centre.x-g.origin.x)/g.cell.x)==x && std::floor(static_cast<double>(e.centre.z-g.origin.z)/g.cell.z)==z;
                if(dx*dx+dz*dz<=r*r || own)want.push_back(static_cast<std::uint32_t>(x+z*g.size.x));
            }
        }
        std::sort(want.begin(),want.end());
        want.erase(std::unique(want.begin(),want.end()),want.end());
        Check(lost==want,"the columns of a crater");
    }
    const Grid g=Blank({8,8,8});
    std::vector<std::uint32_t> lost{5u};
    for(const auto kind:{CarveKind::blast,CarveKind::round,CarveKind::impact,CarveKind::crush,CarveKind::settle})LoseGround(g,Event(kind,Centre(g,{4,0,4}),64,100,0),&lost);
    for(const std::int32_t ends:{0x7FFFFFFF,-0x7FFFFFFF-1})LoseGround(g,Event(CarveKind::undermine,{ends,ends,ends},65535,0,0),&lost);
    LoseGround(Grid{},Event(CarveKind::undermine,{},64,0,0),&lost);
    LoseGround(g,Event(CarveKind::undermine,{},64,0,0),nullptr);
    Check(lost==std::vector<std::uint32_t>{5u},"no other event digs");
    // The row of a height: the one whose foot is nearest.
    for(int i=0;i<4000;++i) {
        const Grid at=Blank({2,1+rng.Below(12),2},{128,40+rng.Below(300),128},{0,rng.Below(4000)-2000,0});
        const std::int32_t height=at.origin.y+rng.Below(5000)-1000;
        int best=kNoGround;
        double nearest=0.5000001*at.cell.y;
        for(std::int32_t y=0;y<=at.size.y;++y) {
            const double off=std::fabs(static_cast<double>(at.origin.y)+y*static_cast<double>(at.cell.y)-height);
            if(off<=nearest){nearest=off;best=y<at.size.y ? y : kNoGround;}     // of two as near, the upper
        }
        Check(GroundRow(at,height)==best,"the ground's row");
    }
    Check(GroundRow(Grid{},0)==kNoGround,"no grid, no ground");
}

// ---- Any pose ----
// Where a body's cells lie at a pose: v + 2 q x (q x v + w v) + position, in floating point.
struct Lying { double x=0,y=0,z=0; };           // cells of the standing grid
std::vector<Lying> Lands(const Grid& standing,const Grid& body,const PackedPose& at) {
    double u[4],n=0;
    for(int a=0;a<4;++a){u[a]=at.rotation[a];n+=u[a]*u[a];}
    for(double& c:u)c/=std::sqrt(n);
    std::vector<Lying> out;
    for(std::size_t i=0;i<body.cells.size();++i)if(IsSolid(body.cells[i])) {
        const Int3 p=Place(body,i);
        const double v[3]{body.origin.x+(p.x+0.5)*body.cell.x,body.origin.y+(p.y+0.5)*body.cell.y,body.origin.z+(p.z+0.5)*body.cell.z};
        const double t[3]{u[1]*v[2]-u[2]*v[1]+u[3]*v[0],u[2]*v[0]-u[0]*v[2]+u[3]*v[1],u[0]*v[1]-u[1]*v[0]+u[3]*v[2]};
        out.push_back({(v[0]+2*(u[1]*t[2]-u[2]*t[1])+at.position.x-standing.origin.x)/standing.cell.x,
                       (v[1]+2*(u[2]*t[0]-u[0]*t[2])+at.position.y-standing.origin.y)/standing.cell.y,
                       (v[2]+2*(u[0]*t[1]-u[1]*t[0])+at.position.z-standing.origin.z)/standing.cell.z});
    }
    return out;
}
std::int32_t Down(double v) { return static_cast<std::int32_t>(std::floor(v)); }

// A slab come to rest aslant on open ground: some of its cells share a place, some are half in the earth. None of it goes for that.
void AsMuchAsItWas() {
    std::uint32_t least=1000,direct=1000;
    std::int32_t tall=0;                        // over what the slab itself reached
    for(const double angle:{0.0,0.1,0.2,0.35,0.5,0.785})for(const int axis:{0,1,2}) {
        Grid g=Blank({24,12,24});
        Grid body=Blank({10,2,5});
        Fill(body,{0,0,0},{10,2,5},Solid(Material::masonry));
        PackedPose at;
        at.rotation[axis]=static_cast<std::int16_t>(std::lround(std::sin(angle/2)*32767));
        at.rotation[3]=static_cast<std::int16_t>(std::lround(std::cos(angle/2)*32767));
        double low=1e9,high=-1e9,x=0,z=0;
        for(const Lying& c:Lands(g,body,at)){low=std::min(low,c.y);high=std::max(high,c.y);x+=c.x/100;z+=c.z/100;}
        at.position={static_cast<std::int32_t>((12-x)*g.cell.x),static_cast<std::int32_t>((2.2-low)*g.cell.y),static_cast<std::int32_t>((12-z)*g.cell.z)};    // its lowest cells' centres a little over the ground, in the third row
        const std::uint32_t fits=Fits(g,body,at,{},2);
        const std::uint32_t stays=Stays(g,body,at,{},2),placed=Settle(g,body,at,{},2,nullptr);
        Check(stays==placed,"what is said to stay does");
        if(fits*2>100){
            direct=std::min(direct,fits);least=std::min(least,placed);
            for(std::size_t i=0;i<g.cells.size();++i)if(IsSolid(g.cells[i]))tall=std::max(tall,Place(g,i).y-Down(high-low+2.2));
        }      // else it is no heap but lies there as it is (RestOf)
        Check(placed==Solids(g) && placed<=100 && Falls(g,{})==0 && OnGround(g,{},2),"it lies, and is no more than it was");
    }
    std::printf("voxel_rubble: of a slab of 100 cells aslant, as a heap, %u at least have a place of their own, %u stay\n",direct,least);
    Check(tall<=4 && direct<90 && least>=97,"what lies there stays as much as it was");
}

struct Seen { int pressed=0,hung=0,anchored=0,lost=0,nothing=0,left=0; };

// One settling judged by what it did to the grid.
void Judge(const Grid& before,const Grid& after,const std::vector<Lying>& cells,const std::vector<std::uint32_t>& lost,std::int32_t ground,
           std::uint32_t fits,std::uint32_t placed,const Dirty& dirty,Seen* seen) {
    std::vector<std::uint8_t> in(before.cells.size(),0),beside(in);       // where a centre is; in a column within four of one
    bool sure=true,over=false,pressed=false;
    std::int32_t lowest=1<<20,touch=1<<20;
    std::uint32_t inside=0;
    const auto dug=[&](Int3 p) { return std::find(lost.begin(),lost.end(),static_cast<std::uint32_t>(p.x+p.z*before.size.x))!=lost.end(); };
    for(const Lying& c:cells) {
        for(const double v:{c.x,c.y,c.z})sure=sure && std::fabs(v-std::round(v))>1e-6;
        const Int3 p{Down(c.x),Down(c.y),Down(c.z)};
        if(!before.Inside(p.x,p.y,p.z))continue;
        ++inside;
        for(std::int32_t y=0;y<before.size.y;++y)for(std::int32_t dz=-4;dz<=4;++dz)for(std::int32_t dx=-4;dx<=4;++dx)
            if(before.Inside(p.x+dx,y,p.z+dz))beside[before.Index(p.x+dx,y,p.z+dz)]=1;
        if(IsSolid(before.At(p.x,p.y,p.z)))continue;
        in[before.Index(p.x,p.y,p.z)]=1;
        lowest=std::min(lowest,p.y);
        if(IsSolid(before.At(p.x,p.y-1,p.z))){pressed=true;touch=std::min(touch,p.y);}
        over=over||(p.y==ground && dug(p));
    }
    if(!sure)return;                            // a centre on a cell's face: either cell is right
    std::uint32_t added=0,anchors=0,bare=0;
    bool only=true,where=true,marked=true;
    const Int3 chunks=before.Chunks();
    for(std::size_t i=0;i<before.cells.size();++i) {
        const Cell a=before.cells[i],b=after.cells[i];
        const Int3 p=Place(before,i);
        const bool foot=p.y==ground && !dug(p) && !pressed;     // not pressed: nothing of the building is under any of it
        if(a==b) {
            only=only && before.health[i]==after.health[i];
            if(!in[i])continue;                 // dust: then nothing it could lie on or lean against is there
            const auto there=[&](Int3 q) { return before.Inside(q.x,q.y,q.z) && IsSolid(after.At(q.x,q.y,q.z)) && (in[before.Index(q.x,q.y,q.z)]!=0 || IsSolid(before.At(q.x,q.y,q.z))); };
            bool lies=foot || there({p.x,p.y-1,p.z});
            for(const Int3 d:{Int3{1,0,0},Int3{-1,0,0},Int3{0,0,1},Int3{0,0,-1}}) {
                const Cell c=after.At(p.x+d.x,p.y,p.z+d.z);
                lies=lies || (IsSolid(c) && MaterialOf(c)!=Material::rubble);
            }
            bare+=lies;                         // empty for those that went elsewhere, one each at most
            continue;
        }
        ++added;
        only=only && beside[i]!=0 && (in[i]!=0 || IsSolid(after.At(p.x,p.y-1,p.z)) || (b&kAnchored)!=0) && !IsSolid(a) && MaterialOf(b)==Material::rubble && VoidOf(b)==VoidOf(a) && (b&kShell)==0 && after.health[i]==kWhole;
        const bool anchored=(b&kAnchored)!=0;
        anchors+=anchored;
        where=where && (anchored==foot || (!anchored && !in[i] && IsSolid(after.At(p.x,p.y-1,p.z))));
        marked=marked && std::binary_search(dirty.cells.begin(),dirty.cells.end(),ChunkOf(chunks,{p.x/kChunk,p.y/kChunk,p.z/kChunk}));
    }
    Check(only,"only rubble, only where the pose puts it, or beside that on something");
    Check(where,"anchored in the ground's row, over ground, off the building; and nowhere else");
    Check(added>=std::min(fits+bare,inside),"what lies on something is not dust");
    Check(marked && added==placed && fits<=placed && (fits!=0 || placed==0) && placed<=cells.size() && after.version==before.version+1,"the count, the marks");
    Check(OnGround(after,lost,ground),"nothing of it floats");
    Check(Falls(after,lost)==0,"and it does not fall at once");
    seen->pressed+=pressed;seen->hung+=pressed && lowest<touch;seen->anchored+=anchors>0;seen->lost+=over;seen->nothing+=added==0;
}

void AnyPose() {
    Rng rng{20261223};
    Seen seen;
    constexpr int kTimes=2500;
    for(int i=0;i<kTimes;++i) {
        // A house of columns and floors, hit once or twice, the ground's row from its foot to its third row, craters round it.
        const Int3 cell{128+rng.Below(3)*32,128+rng.Below(3)*20,0};
        Grid g=Blank({26,18,26},{cell.x,cell.y,cell.x},{rng.Below(4000)-2000,rng.Below(4000)-2000,rng.Below(4000)-2000});
        for(const std::int32_t z:{8,16})for(const std::int32_t x:{8,16}) {
            Fill(g,{x,0,z},{x+1,14,z+1},Solid(Material::column));Put(g,{x,0,z},Solid(Material::column,true));
        }
        const std::int32_t storey=4+rng.Below(3);
        if(i%3!=0)for(std::int32_t y=storey;y<14;y+=storey)Fill(g,{6,y,6},{19,y+1,19},Solid(Material::slab));
        const std::int32_t ground=rng.Below(3);
        std::vector<std::uint32_t> lost;
        for(std::int32_t k=rng.Below(3);k>0;--k)LoseGround(g,Event(CarveKind::undermine,Centre(g,{rng.Below(26),0,rng.Below(26)}),static_cast<std::uint16_t>(16+rng.Below(112)),0,0),&lost);
        for(std::int32_t k=rng.Below(3);k>0;--k)Apply(g,Event(CarveKind::blast,Centre(g,{6+rng.Below(13),rng.Below(14),6+rng.Below(13)}),static_cast<std::uint16_t>(16+rng.Below(40)),0,rng.Next()),nullptr);
        Solved s;
        Resolve(g,lost,nullptr,&s,nullptr,ground);
        Check(OnGround(g,lost,ground),"the house before");
        // Several pieces, one after the other, so they lie on each other as well.
        for(int piece=0;piece<3;++piece) {
            // Plates and walls joined at a corner cell: something always sticks out.
            Grid body=Blank({12,12,12},g.cell,{rng.Below(2000)-1000,rng.Below(2000)-1000,rng.Below(2000)-1000});
            const Int3 joint{3+rng.Below(6),3+rng.Below(6),3+rng.Below(6)};
            for(int k=0;k<3;++k) {
                const Int3 low{rng.Below(joint.x+1),rng.Below(joint.y+1),rng.Below(joint.z+1)},high{joint.x+1+rng.Below(12-joint.x),joint.y+1+rng.Below(12-joint.y),joint.z+1+rng.Below(12-joint.z)};
                Int3 a=low,b=high;
                if(k==0){a.y=joint.y;b.y=joint.y+1;}
                else if(k==1){a.x=joint.x;b.x=joint.x+1;}
                else {a.z=joint.z;b.z=joint.z+1;}
                Fill(body,a,b,Solid(static_cast<Material>(1+rng.Below(6))));
            }
            PackedPose at;
            double q[4],norm=0;
            const std::int32_t kind=rng.Below(4);                       // as it stood, a quarter over, a little aslant, anyhow
            for(int a=0;a<4;++a)q[a]=kind==0 ? (a==3) : kind==1 ? (a==rng.Below(3) || a==3) : kind==2 ? (a==3 ? 10 : rng.Below(200)/100.0-1) : rng.Below(20001)-10000;
            for(const double c:q)norm+=c*c;
            if(norm==0)continue;
            for(int a=0;a<4;++a)at.rotation[a]=static_cast<std::int16_t>(std::lround(q[a]/std::sqrt(norm)*32767));
            // Its middle over a place of the grid's, then down until it is stopped, as a falling body is; one in five stops in the air.
            std::vector<Lying> cells=Lands(g,body,at);
            Lying middle;
            for(const Lying& c:cells){middle.x+=c.x/static_cast<double>(cells.size());middle.y+=c.y/static_cast<double>(cells.size());middle.z+=c.z/static_cast<double>(cells.size());}
            at.position={static_cast<std::int32_t>((3+rng.Below(20)-middle.x)*g.cell.x),static_cast<std::int32_t>((20-middle.y)*g.cell.y),static_cast<std::int32_t>((3+rng.Below(20)-middle.z)*g.cell.z)};
            const std::int32_t quarter=g.cell.y/4,most=rng.Below(5)==0 ? rng.Below(80) : 400;
            for(std::int32_t k=0;k<most;++k) {
                PackedPose next=at;
                next.position.y-=quarter;
                bool stopped=false;
                for(const Lying& c:Lands(g,body,next)) {
                    const Int3 p{Down(c.x),Down(c.y),Down(c.z)};
                    const bool pit=std::find(lost.begin(),lost.end(),static_cast<std::uint32_t>(p.x+p.z*g.size.x))!=lost.end() && g.Inside(p.x,0,p.z);
                    stopped=stopped || p.y<(pit ? ground-i%4 : ground) || IsSolid(g.At(p.x,p.y,p.z));
                }
                if(stopped)break;
                at=next;
            }
            cells=Lands(g,body,at);
            const Grid before=g;
            Dirty d;
            const std::uint32_t fits=Fits(g,body,at,lost,ground);
            Check(g.cells==before.cells && g.version==before.version,"asking changes nothing");
            const std::uint32_t placed=Settle(g,body,at,lost,ground,&d);
            Judge(before,g,cells,lost,ground,fits,placed,d,&seen);
        }
        // The house taken from under it: what lay on it comes down, and what stays has the earth under it.
        for(std::size_t k=0;k<g.cells.size();++k)if(IsSolid(g.cells[k]) && MaterialOf(g.cells[k])!=Material::rubble){g.cells[k]=Empty(Void::carved);g.health[k]=0;}
        const int rounds=Resolve(g,lost,nullptr,&s,nullptr,ground);
        Check(rounds<20 && OnGround(g,lost,ground),"without the house nothing floats");
        seen.left+=Solids(g)>0;
    }
    std::printf("voxel_rubble: %d houses: %d pieces on the building (%d with a part hanging lower), %d on the ground, %d over a crater, %d nowhere; %d heaps left\n",
                kTimes,seen.pressed,seen.hung,seen.anchored,seen.lost,seen.nothing,seen.left);
    Check(seen.pressed>1000 && seen.hung>500 && seen.anchored>500 && seen.lost>300 && seen.nothing>100 && seen.left>500,"enough of each");
}
}  // namespace

// How high what falls of it comes to lie, straight down and unbroken: each lot on what lies there already, the lowest first.
double Piled(Grid g,const std::vector<std::uint32_t>& lost) {
    std::vector<std::int32_t> top(static_cast<std::size_t>(g.size.x)*static_cast<std::size_t>(g.size.z),0);
    const auto layer=static_cast<std::uint32_t>(top.size());
    for(const auto& lot:Solve(g,lost).falling) {
        std::int32_t drop=g.size.y;
        for(const std::uint32_t i:lot)drop=std::min(drop,static_cast<std::int32_t>(i/layer)-top[i%layer]);
        for(const std::uint32_t i:lot)top[i%layer]=std::max(top[i%layer],static_cast<std::int32_t>(i/layer)-drop+1);
    }
    return static_cast<double>(*std::max_element(top.begin(),top.end()));
}
// A building that is brought down lies low: cut loose alone it would stand where it stood, one block on the other.
void Razed() {
    constexpr std::int32_t kHigh=36;            // six floors of 3 m
    Grid g=Blank({24,kHigh+2,24});
    Fill(g,{2,0,2},{22,kHigh,22},Solid(Material::masonry));
    Fill(g,{3,0,3},{21,kHigh,21},Emptied(0));
    Fill(g,{9,0,3},{10,kHigh,21},Solid(Material::masonry));Fill(g,{3,0,14},{21,kHigh,15},Solid(Material::masonry));     // walls that cross
    Fill(g,{14,0,5},{17,kHigh,8},Solid(Material::masonry));       // a pillar as wide as a floor needs be
    for(std::int32_t y=0;y<=kHigh;y+=6)Fill(g,{2,y,2},{22,y+1,22},Solid(Material::slab,y==0));
    const Grid whole=g;
    std::vector<std::uint32_t> lost;
    const Carve some=Event(CarveKind::undermine,Centre(g,{12,0,12}),48,0,0),all=Event(CarveKind::undermine,Centre(g,{12,0,12}),400,0,0);
    Check(!Buckle(g,some,nullptr) && !Buckle(g,Event(CarveKind::blast,Centre(g,{12,0,12}),400,0,0),nullptr) && g.cells==whole.cells,"a hole dug under a part of it takes no wall");
    LoseGround(g,all,&lost);
    Check(Piled(g,lost)>=kHigh,"cut loose and no more it stands as high as before");
    Dirty dirty;
    Check(Buckle(g,all,&dirty) && !dirty.cells.empty(),"all of its ground: it buckles");
    Check(Piled(g,lost)<=0.4*kHigh,"and lies low");
    std::int32_t floors=0;
    for(std::int32_t y=0;y<=kHigh;++y)floors+=IsSolid(g.At(12,y,12));
    Check(floors==7,"every floor of it is still there to fall");
    Grid shaft=Blank({12,50,12});               // no floor in it: rings of it are left, not nothing
    Fill(shaft,{2,0,2},{10,48,10},Solid(Material::masonry));Fill(shaft,{3,0,3},{9,48,9},Emptied(0));
    const std::uint32_t before=Solids(shaft);
    Check(Buckle(shaft,all,nullptr) && Solids(shaft)*4<before && Solids(shaft)*8>before,"a shaft");
}

int main() {
    Overhang();
    Crater();
    AsMuchAsItWas();
    Voids();
    Undermined();
    AnyPose();
    Razed();
    return Done("voxel_rubble");
}
