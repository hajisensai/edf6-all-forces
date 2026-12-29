// What holds and what falls (src/voxel_structure.cpp): the rules one by one, the bits against a plain flood written from the
// rules, and ten thousand random events after none of which anything floats. With --bench: the times on the plan's three
// buildings (docs/plan-2026-12-22-voxel-buildings.md §9), printed, never judged.
#include "voxel_core_fixture.h"
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>

using namespace voxeltest;

namespace {
constexpr int kNever=1<<20;
int TierOf(Cell c) {
    switch(MaterialOf(c)) {
    case Material::slab: case Material::concrete: case Material::column: case Material::girder: return 0;
    case Material::curtain: case Material::masonry: return 1;
    default: return 2;
    }
}
// The rules as they read, one cell at a time: steps relaxed until nothing changes, then the load in order of the steps.
struct Plain {
    std::vector<int> step;
    std::vector<std::uint32_t> falling,overloaded;
    std::uint32_t standing=0;
    std::uint64_t ground=0,weight=0;            // what reaches the ground, what stands
};
Plain Rules(const Grid& g,const std::vector<std::uint32_t>& lost) {
    Plain out;
    const std::size_t n=g.cells.size();
    out.step.assign(n,kNever);
    const std::size_t row=static_cast<std::size_t>(g.size.x),layer=row*static_cast<std::size_t>(g.size.z);
    const auto anchored=[&](std::size_t i) {
        return (g.cells[i]&kAnchored)!=0 && !std::binary_search(lost.begin(),lost.end(),static_cast<std::uint32_t>(i%layer));
    };
    const auto span=[&](std::size_t i) {
        const int side=std::max(g.cell.x,g.cell.z);
        return std::max(1,(StrengthOf(MaterialOf(g.cells[i])).spans*256+side)/(2*side));
    };
    // The six ways from a cell, in the order the load's remainder goes: below first.
    const auto around=[&](std::size_t i,std::size_t (&to)[6]) {
        const std::size_t x=i%row,z=i/row%static_cast<std::size_t>(g.size.z),y=i/layer,none=n;
        to[0]=y>0 ? i-layer : none;
        to[1]=x>0 ? i-1 : none;to[2]=x+1<row ? i+1 : none;
        to[3]=z>0 ? i-row : none;to[4]=z+1<static_cast<std::size_t>(g.size.z) ? i+row : none;
        to[5]=i+layer<n ? i+layer : none;
    };
    // What a cell's step is by way of neighbour `j` (way 0: from below).
    const auto via=[&](std::size_t i,int way,std::size_t j) {
        if(j==n || !IsSolid(g.cells[j]) || out.step[j]==kNever)return kNever;
        const int a=TierOf(g.cells[i]),b=TierOf(g.cells[j]);
        if(b>a)return kNever;
        const int from=b<a ? 0 : out.step[j];
        if(way==0)return from;
        return from+1<=span(i) ? from+1 : kNever;
    };
    std::size_t to[6];
    for(int tier=0;tier<3;++tier)for(bool changed=true;changed;) {
        changed=false;
        const auto visit=[&](std::size_t i) {
            if(!IsSolid(g.cells[i]) || TierOf(g.cells[i])!=tier)return;
            int best=anchored(i) ? 0 : kNever;
            around(i,to);
            for(int w=0;w<6;++w)best=std::min(best,via(i,w,to[w]));
            if(best<out.step[i]){out.step[i]=best;changed=true;}
        };
        for(std::size_t i=0;i<n;++i)visit(i);
        for(std::size_t i=n;i-->0;)visit(i);
    }
    std::vector<std::uint32_t> order;
    for(std::size_t i=0;i<n;++i)if(IsSolid(g.cells[i])) {
        if(out.step[i]==kNever)out.falling.push_back(static_cast<std::uint32_t>(i));
        else order.push_back(static_cast<std::uint32_t>(i));
    }
    out.standing=static_cast<std::uint32_t>(order.size());
    std::sort(order.begin(),order.end(),[&](std::uint32_t a,std::uint32_t b) {
        const int ta=TierOf(g.cells[a]),tb=TierOf(g.cells[b]);
        if(ta!=tb)return ta>tb;
        return out.step[a]!=out.step[b] ? out.step[a]>out.step[b] : a>b;
    });
    std::vector<std::uint64_t> load(n,0);
    struct Over { double by;std::uint32_t cell; };
    std::vector<Over> over;
    for(const std::uint32_t i:order) {
        const Strength& s=StrengthOf(MaterialOf(g.cells[i]));
        out.weight+=s.density*8u;
        const std::uint64_t carried=load[i]+s.density*8u;
        std::uint64_t down=0;
        if(anchored(i)){out.ground+=carried;down=carried;}
        else {
            around(i,to);
            std::vector<std::pair<std::size_t,int>> ends;
            for(int w=0;w<6;++w)if(via(i,w,to[w])==out.step[i])ends.push_back({to[w],w});
            for(std::size_t k=0;k<ends.size();++k) {
                const std::uint64_t part=carried/ends.size()+(k<carried%ends.size() ? 1 : 0);
                load[ends[k].first]+=part;
                if(ends[k].second==0)down=part;
            }
        }
        // kPa, as a person would write it.
        const double pressure=static_cast<double>(down)/8*10*g.cell.y/256*9.81/1000,bears=s.bears*10.0*g.health[i]/255;
        if(pressure>bears)over.push_back({static_cast<double>(down)/(static_cast<double>(s.bears)*g.health[i]),i});
    }
    std::sort(over.begin(),over.end(),[](const Over& a,const Over& b){return a.by!=b.by ? a.by>b.by : a.cell<b.cell;});
    for(std::size_t i=0;i<over.size() && i<64;++i)out.overloaded.push_back(over[i].cell);
    return out;
}
void Agrees(const Grid& g,const std::vector<std::uint32_t>& lost,const Solved& s) {
    const Plain p=Rules(g,lost);
    std::vector<std::uint32_t> falling;
    for(const auto& lot:s.falling)falling.insert(falling.end(),lot.begin(),lot.end());
    std::sort(falling.begin(),falling.end());
    Check(falling==p.falling,"what falls, by the rules");
    Check(s.standing==p.standing,"what stands, by the rules");
    Check(p.ground==p.weight,"the ground gets what stands");
    Check(s.overloaded==p.overloaded,"what is overloaded, by the rules");
}
Solved Both(const Grid& g,const std::vector<std::uint32_t>& lost={}) {
    const Solved s=Solve(g,lost);
    Agrees(g,lost,s);
    return s;
}
std::uint32_t Falls(const Grid& g,const std::vector<std::uint32_t>& lost={}) {
    std::uint32_t n=0;
    for(const auto& lot:Both(g,lost).falling)n+=static_cast<std::uint32_t>(lot.size());
    return n;
}

void Spans() {
    // A floor on one column: 14 cells of it hold, the 15th and what is past it falls.
    Grid g=Blank({40,6,3});
    Fill(g,{0,0,1},{1,4,2},Solid(Material::column));
    Put(g,{0,0,1},Solid(Material::column,true));
    Fill(g,{0,4,1},{31,5,2},Solid(Material::slab));
    const Solved s=Both(g);
    Check(s.falling.size()==1 && s.falling[0].size()==16 && s.falling[0].front()==g.Index(15,4,1) && s.standing==4+15,"a floor's span");
    // On cells twice as big, half as many.
    Grid coarse=g;
    coarse.cell={256,256,256};
    Check(Falls(coarse)==30-7,"spans are lengths, not cells");
    // A second column under the far end: nothing falls.
    Grid two=g;
    Fill(two,{30,0,1},{31,4,2},Solid(Material::column));Put(two,{30,0,1},Solid(Material::column,true));
    Check(Falls(two)==1,"held from both ends");     // 14 from each side of the 29 between: the middle one is 15 from both
    // Hanging from a floor is a step like a sideways one.
    Grid hang=Blank({3,40,3});
    Fill(hang,{0,0,1},{1,30,2},Solid(Material::column));Put(hang,{0,0,1},Solid(Material::column,true));
    Fill(hang,{1,0,1},{2,30,2},Solid(Material::concrete));Put(hang,{1,15,1},Empty(Void::carved));
    Check(Falls(hang)==0,"beside a column");
    // Ends exactly at the row's end: the next row's first cell is no neighbour.
    Grid wrap=Blank({4,2,4});
    Put(wrap,{3,0,0},Solid(Material::concrete,true));Put(wrap,{0,0,1},Solid(Material::concrete));
    Put(wrap,{1,0,3},Solid(Material::concrete,true));Put(wrap,{1,1,0},Solid(Material::concrete));
    Check(Both(wrap).falling.size()==2,"no way round the edge");
    for(Cell& c:wrap.cells)if(IsSolid(c))c^=kAnchored;         // and none the other way
    Check(Both(wrap).falling.size()==2,"no way back round the edge");
}
// A deck of steel on concrete piers 28 m apart, as the stock's elevated road has them: 25 m from a support it holds, so with one
// pier of the three gone the deck over it comes down, and no more than that.
void Girders() {
    Grid g=Blank({121,14,3});
    for(const std::int32_t x:{4,60,116}) {
        Fill(g,{x,0,1},{x+1,12,2},Solid(Material::concrete));
        Put(g,{x,0,1},Solid(Material::concrete,true));
    }
    Fill(g,{0,12,1},{121,13,2},Solid(Material::girder));
    const Solved whole=Both(g);
    Check(whole.falling.empty() && whole.overloaded.empty(),"steel spans from pier to pier");
    Grid slab=g;
    for(Cell& c:slab.cells)if(MaterialOf(c)==Material::girder)c=Solid(Material::slab);
    Check(Falls(slab)>0,"a floor would not");
    for(std::int32_t y=0;y<12;++y)Put(g,{60,y,1},Empty(Void::carved));
    const Solved s=Both(g);
    Check(s.falling.size()==1 && s.falling[0].size()==11 && s.falling[0].front()==g.Index(55,12,1),"without the pier between them it comes down");
    Grid end=Blank({80,6,3});
    Fill(end,{0,0,1},{1,4,2},Solid(Material::concrete));Put(end,{0,0,1},Solid(Material::concrete,true));
    Fill(end,{0,4,1},{70,5,2},Solid(Material::girder));
    Check(Falls(end)==19,"50 cells of 0.5 m, and no further");
}
void Tiers() {
    // A floor on glass or on rubble alone comes down; glass and brick on a floor stay.
    for(const auto [prop,holds]:{std::pair{Material::curtain,false},{Material::masonry,false},{Material::rubble,false},{Material::concrete,true}}) {
        Grid g=Blank({5,6,5});
        Fill(g,{1,0,1},{2,3,2},Solid(prop,false));Put(g,{1,0,1},Solid(prop,true));
        Fill(g,{0,3,0},{5,4,5},Solid(Material::slab));
        Check(Falls(g)==(holds ? 0u : 25u),"who may carry a floor");
    }
    Grid g=Blank({12,8,3});
    Fill(g,{0,0,1},{1,8,2},Solid(Material::column));Put(g,{0,0,1},Solid(Material::column,true));
    Fill(g,{0,3,1},{12,4,2},Solid(Material::slab));
    Fill(g,{11,4,1},{12,7,2},Solid(Material::masonry));     // stands at the far end: its own span starts here
    Fill(g,{8,6,1},{11,7,2},Solid(Material::curtain));      // and a pane beside it
    Put(g,{5,2,1},Solid(Material::curtain));                // hung under the floor
    Put(g,{5,4,1},Solid(Material::rubble));
    Check(Falls(g)==0,"what a floor carries");
    Put(g,{8,5,1},Solid(Material::slab));                   // a beam under the pane, on nothing itself
    Check(Falls(g)==1,"a beam does not hang on a pane");
}
void Ground() {
    Grid g=Office({28,31,28});
    Check(Falls(g)==0 && Both(g).overloaded.empty(),"the office stands");
    // The ground dug away under one half: the building leans on the other as far as its spans go, no further.
    std::vector<std::uint32_t> lost;
    for(std::int32_t z=0;z<28;++z)for(std::int32_t x=0;x<28;++x)if(z<20)lost.push_back(static_cast<std::uint32_t>(x+z*28));
    Check(Falls(g,lost)>0,"dug away under most of it");
    for(std::int32_t z=20;z<28;++z)for(std::int32_t x=0;x<28;++x)lost.push_back(static_cast<std::uint32_t>(x+z*28));
    lost.push_back(5000000u);
    const Solved all=Both(g,lost);
    Check(all.falling.size()==1 && all.falling[0].size()==Solids(g) && all.standing==0,"all of it dug away");
}
void Loads() {
    // A lone column carries itself up to exactly what the table says: bears 30 MPa over 2400 kg/m^3 x 9.81 is 1274 m, so
    // the health is brought down to where the foot gives: 0.5 m x 200 cells of it press 2.35 MPa, 7.8 % of it.
    Grid g=Blank({3,201,3});
    Fill(g,{1,0,1},{2,200,2},Solid(Material::column));Put(g,{1,0,1},Solid(Material::column,true));
    g.health[g.Index(1,0,1)]=21;
    Check(Both(g).overloaded.empty(),"8.2 % of a column's strength is enough");
    g.health[g.Index(1,0,1)]=19;
    const Solved s=Both(g);
    Check(s.overloaded==std::vector<std::uint32_t>{static_cast<std::uint32_t>(g.Index(1,0,1))} && s.falling.empty(),"7.5 % is not: it says so and still stands");
    // Worst first, at most 64.
    for(std::int32_t y=0;y<100;++y)g.health[g.Index(1,y,1)]=static_cast<std::uint8_t>(1+y/20);
    const Solved worst=Both(g);
    Check(worst.overloaded.size()==64 && worst.overloaded[0]==g.Index(1,0,1),"worst first");
}

// The chain: a tall block loses the columns of one half at the first floor, the supports left are too few, give way after each other
// (crush), and what they held comes down. It ends by itself, and nothing floats at any stage.
void Chain() {
    Grid g=Office({52,150,52},{128,128,128},{});
    Check(Both(g).falling.empty() && Both(g).overloaded.empty(),"the tower stands");
    const std::uint32_t whole=Solids(g);
    for(std::int32_t y=1;y<5;++y)for(std::int32_t z=0;z<52;++z)for(std::int32_t x=0;x<26;++x)
        if(MaterialOf(g.At(x,y,z))==Material::column)Put(g,{x,y,z},Empty(Void::carved));
    std::uint32_t crushed=0;
    int waves=0;
    Solved s;
    for(;waves<400;++waves) {
        Resolve(g,{},nullptr,&s);
        if(waves%16==0)Agrees(g,{},s);
        if(s.overloaded.empty())break;
        for(const std::uint32_t i:s.overloaded) {
            const Int3 at{static_cast<std::int32_t>(i)%g.size.x,static_cast<std::int32_t>(i)/(g.size.x*g.size.z),static_cast<std::int32_t>(i)/g.size.x%g.size.z};
            if(IsSolid(g.At(at.x,at.y,at.z)))crushed+=Apply(g,Event(CarveKind::crush,Centre(g,at),1,0,0),nullptr).removed;
        }
    }
    std::printf("voxel_structure: the tower: %d waves, %u cells crushed, %u of %u left\n",waves,crushed,Solids(g),whole);
    // Five storeys that lose the same stand: their load finds the other columns.
    Grid low=Office({52,32,52},{128,128,128},{});
    for(std::int32_t y=1;y<5;++y)for(std::int32_t z=0;z<52;++z)for(std::int32_t x=0;x<26;++x)
        if(MaterialOf(low.At(x,y,z))==Material::column)Put(low,{x,y,z},Empty(Void::carved));
    Solved first;
    Resolve(low,{},nullptr,&first);
    Check(first.overloaded.empty(),"a low block is not overloaded");
    Check(waves>0 && waves<400 && crushed>0,"a chain that starts and ends");
    Check(Solve(g,{}).falling.empty(),"nothing floats after the chain");
}

void Moving() {
    Grid g=Office({40,61,40},{128,136,128},{-900,300,40});
    Dirty d;
    const Grid before=g;
    Apply(g,Event(CarveKind::blast,Centre(g,{4,40,4}),90,0,3),nullptr);
    std::vector<std::uint32_t> cells;
    for(std::uint32_t i=0;i<g.cells.size();++i)if(IsSolid(g.cells[i]) && i>g.Index(0,50,0))cells.push_back(i);
    const std::uint32_t solids=Solids(g),version=g.version;
    const Grid was=g;
    const Grid body=Extract(g,cells,&d);
    Check(Solids(body)==cells.size() && Solids(g)==solids-cells.size() && g.version==version+1 && body.version==1,"moved, not lost");
    bool still=true,rim=true,anchors=false,breaks=false;
    const Int3 shift{(body.origin.x-g.origin.x)/g.cell.x,(body.origin.y-g.origin.y)/g.cell.y,(body.origin.z-g.origin.z)/g.cell.z};
    for(std::int32_t y=0;y<body.size.y;++y)for(std::int32_t z=0;z<body.size.z;++z)for(std::int32_t x=0;x<body.size.x;++x) {
        const Cell c=body.At(x,y,z),old=was.At(x+shift.x,y+shift.y,z+shift.z);
        const bool edge=x==0||y==0||z==0||x==body.size.x-1||y==body.size.y-1||z==body.size.z-1;
        if(IsSolid(c)) {
            rim=rim && !edge;
            still=still && c==(old&~kAnchored) && body.health[body.Index(x,y,z)]==was.health[was.Index(x+shift.x,y+shift.y,z+shift.z)];
            anchors=anchors||(c&kAnchored);
        } else if(IsSolid(old))breaks=breaks||VoidOf(c)==Void::carved;
        else still=still && c==old;
    }
    Check(still,"a cell keeps its place, its kind and its health");
    Check(rim && !anchors && breaks,"a margin, no anchors, a break where it was held");
    Check(!d.cells.empty() && std::includes(d.faces.begin(),d.faces.end(),d.cells.begin(),d.cells.end()),"marked");
    Check(Split(body).size()>=1 && Split(before).size()==1,"lots");
    // Its foundation with it: a body has no ground to stand on.
    Grid all0=before;
    std::vector<std::uint32_t> every;
    for(std::uint32_t i=0;i<all0.cells.size();++i)if(IsSolid(all0.cells[i]))every.push_back(i);
    const Grid loose=Extract(all0,every,nullptr);
    Check(std::none_of(loose.cells.begin(),loose.cells.end(),[](Cell c){return (c&kAnchored)!=0;}) && Solve(loose,{}).standing==0,"no anchor leaves with it");
    // Nonsense in the list: no cell of it.
    Grid copy=g;
    const Grid none=Extract(copy,{0u,0xFFFFFFFFu,static_cast<std::uint32_t>(copy.cells.size())},nullptr);
    Check(none.cells.empty() && copy.cells==g.cells && copy.version==g.version+1,"nothing to take");
    // A body too wide for a margin still comes out whole.
    Grid flat=Blank({1024,1,1024});
    Fill(flat,{0,0,0},{1024,1,1024},Solid(Material::slab));
    std::vector<std::uint32_t> all(flat.cells.size());
    for(std::uint32_t i=0;i<all.size();++i)all[i]=i;
    const Grid wide=Extract(flat,all,nullptr);
    Check(wide.size==Int3{1024,1,1024} && Solids(wide)==all.size() && Solids(flat)==0,"the widest body");

    // Split: two lots, ordered by the lowest cell, touching at an edge only.
    Grid apart=Blank({6,4,3});
    Fill(apart,{3,0,1},{5,1,2},Solid(Material::slab));Fill(apart,{0,1,1},{3,2,2},Solid(Material::slab));
    const auto lots=Split(apart);
    Check(lots.size()==2 && lots[0].size()==2 && lots[1].size()==3 && lots[0][0]<lots[1][0],"an edge does not join");
}

void Rubble() {
    // Put back where it was, it fits to the last cell its rubble holds; turned a quarter it lies across.
    Grid g=Blank({24,12,24},{128,128,128},{-1536,0,-1536});
    Fill(g,{0,0,0},{24,1,24},Solid(Material::slab,true));
    Fill(g,{8,6,11},{14,8,13},Solid(Material::masonry));
    const auto island=Solve(g,{}).falling;
    Check(island.size()==1 && island[0].size()==24,"a piece in the air");
    const Grid body=Extract(g,island[0],nullptr);
    PackedPose down;
    down.position={0,-5*128,0};
    const Grid empty=g;
    Check(Fits(g,body,down,{},kNoGround)==24 && g.cells==empty.cells,"room for all of it");
    Dirty d;
    Check(Settle(g,body,down,{},kNoGround,&d)==24 && MaterialOf(g.At(8,1,11))==Material::rubble && MaterialOf(g.At(13,2,12))==Material::rubble &&
          !IsSolid(g.At(14,1,11)) && !d.cells.empty() && g.version==empty.version+1,"settled");
    Check(Fits(g,body,down,{},kNoGround)==0 && Solve(g,{}).falling.empty(),"no room twice; it lies");
    PackedPose turned=down;                                     // a quarter about y: (x, z) -> (z, -x)
    turned.rotation[1]=23170;turned.rotation[3]=23170;
    Grid across=empty;
    Check(Settle(across,body,turned,{},kNoGround,nullptr)==24,"turned");
    std::int32_t x0=99,x1=0,z0=99,z1=0;
    for(std::int32_t z=0;z<24;++z)for(std::int32_t x=0;x<24;++x)if(IsSolid(across.At(x,1,z))){x0=std::min(x0,x);x1=std::max(x1,x);z0=std::min(z0,z);z1=std::max(z1,z);}
    Check(x1-x0==1 && z1-z0==5,"it lies across");
    // In the air it does not stay: only what the building or the ground holds is rubble.
    PackedPose air;
    air.position={-4*128,0,0};
    Grid roof=empty;
    Fill(roof,{0,0,0},{24,1,24},Empty(Void::inside));
    Fill(roof,{4,0,11},{5,6,13},Solid(Material::concrete,true));
    Check(Fits(roof,body,air,{},kNoGround)==16 && Settle(roof,body,air,{},kNoGround,nullptr)>16,"over an edge: what lies on it and 3 cells more, some of the rest on top");
    Check(Solve(roof,{}).falling.empty(),"nothing of it hangs over too far");
    // On the bare ground beside the building: anchored, so it lies there for good.
    Grid yard=Blank({24,12,24},{128,128,128},{-1536,0,-1536});
    Check(Settle(yard,body,down,{},1,nullptr)==24 && Solve(yard,{}).falling.empty() && (yard.At(8,1,11)&kAnchored)!=0 && (yard.At(8,2,11)&kAnchored)==0,"on the ground");
    // Any rotation: a lone cell comes to lie where v + 2 q x (q x v + w v) takes its centre.
    Rng rng{3};
    int compared=0;
    for(int i=0;i<2000;++i) {
        double q[4],norm=0;
        for(double& c:q){c=rng.Below(20001)-10000;norm+=c*c;}
        norm=std::sqrt(norm);
        if(norm<100)continue;
        PackedPose at;
        for(int a=0;a<4;++a)at.rotation[a]=static_cast<std::int16_t>(std::lround(q[a]/norm*32767));
        at.position={rng.Below(1200)-600,1500+rng.Below(400),rng.Below(1200)-600};
        Grid field=Blank({48,24,48},{128,136,128},{-3072,0,-3072}),one=Blank({3,3,3},{128,136,128},{rng.Below(900)-450,rng.Below(900)-450,rng.Below(900)-450});
        Put(one,{1,1,1},Solid(Material::slab));
        double n2=0,u[4];
        for(int a=0;a<4;++a){u[a]=at.rotation[a];n2+=u[a]*u[a];}
        for(double& c:u)c/=std::sqrt(n2);
        const double v[3]{one.origin.x+192.0,one.origin.y+204.0,one.origin.z+192.0};
        const double t[3]{u[1]*v[2]-u[2]*v[1]+u[3]*v[0],u[2]*v[0]-u[0]*v[2]+u[3]*v[1],u[0]*v[1]-u[1]*v[0]+u[3]*v[2]};
        const double w[3]{v[0]+2*(u[1]*t[2]-u[2]*t[1])+at.position.x+3072,v[1]+2*(u[2]*t[0]-u[0]*t[2])+at.position.y,v[2]+2*(u[0]*t[1]-u[1]*t[0])+at.position.z+3072};
        const double cell[3]{w[0]/128,w[1]/136,w[2]/128};
        bool sure=true;
        for(const double c:cell)sure=sure && std::fabs(c-std::round(c))>1e-6;
        const Int3 to{static_cast<std::int32_t>(std::floor(cell[0])),static_cast<std::int32_t>(std::floor(cell[1])),static_cast<std::int32_t>(std::floor(cell[2]))};
        if(!sure || !field.Inside(to.x,to.y,to.z))continue;
        ++compared;
        Check(Fits(field,one,at,{},to.y+1)==0 && Fits(field,one,at,{},to.y-1)==0,"ground above or below it holds nothing");
        Check(Settle(field,one,at,{},to.y,nullptr)==1 && MaterialOf(field.At(to.x,to.y,to.z))==Material::rubble,"a turned cell lies where the rotation takes it");
    }
    Check(compared>1000,"enough rotations");

    // No quaternion, no place, a place at the ends of the numbers.
    PackedPose none;
    none.rotation[3]=0;
    Check(Fits(yard,body,none,{},1)==0,"no rotation");
    none.rotation[3]=32767;
    none.position={0x7FFFFFFF,static_cast<std::int32_t>(0x80000000),5};
    Check(Fits(yard,body,none,{},1)==0 && Fits(yard,Grid{},down,{},1)==0 && Fits(Grid{},body,down,{},1)==0,"out of the world");

    // Dropped: a third of it on what is under it, nothing where nothing is.
    Grid h=empty;
    Fill(h,{2,6,2},{8,9,8},Solid(Material::masonry));
    Fill(h,{2,0,2},{4,1,8},Empty(Void::carved));                // no floor under two rows of it
    const auto high=Solve(h,{}).falling;
    Check(high.size()==1 && high[0].size()==108,"a block in the air");
    const std::uint32_t under=Solids(h)-108;
    Grid earth=h;
    Check(Drop(h,high[0],{},kNoGround,nullptr)==24 && Solids(h)==under+24 && MaterialOf(h.At(5,1,5))==Material::rubble && !IsSolid(h.At(5,2,5)) && !IsSolid(h.At(2,1,2)),"a third");
    Check(Solve(h,{}).falling.empty(),"the heap lies");
    // With earth at the grid's foot, the two rows without a floor have a heap as well.
    Check(Drop(earth,high[0],{},0,nullptr)==36 && earth.At(2,0,2)==RubbleIn(Empty(Void::carved),true) && !IsSolid(earth.At(2,1,2)) &&
          (earth.At(5,1,5)&kAnchored)==0 && Solve(earth,{}).falling.empty(),"a third, on the ground too");
}

void Masses() {
    Grid g=Blank({6,4,5},{128,256,128},{256,512,-256});
    Fill(g,{1,1,1},{5,3,3},Solid(Material::concrete));          // 2 x 2 x 1 m of 1400 kg/m^3, from (1.5, 4, -0.5)
    const Mass m=MassOf(g);
    const auto near_=[](double a,double b){return std::fabs(a-b)<=1e-6*std::max(1.0,std::fabs(b));};
    Check(near_(m.kg,5600) && near_(m.centre[0],2.5) && near_(m.centre[1],4) && near_(m.centre[2],0),"mass and centre");
    Check(near_(m.inertia[0],5600*(4+1)/12.0) && near_(m.inertia[1],5600*(4+1)/12.0) && near_(m.inertia[2],5600*(4+4)/12.0) &&
          near_(m.inertia[3],0) && near_(m.inertia[4],0) && near_(m.inertia[5],0),"a box's inertia");
    Check(MassOf(Grid{}).kg==0 && MassOf(Blank({3,3,3})).kg==0,"nothing weighs nothing");
}

std::size_t HashCellOf(std::size_t i) { return i*2654435761u>>7; }

// Ten thousand events of every kind on buildings of several shapes. After each: every island taken out, then nothing falls
// (the rules agree, asked cell by cell every so often), and a second machine that heard the same is at the same bytes.
void Random() {
    const Int3 sizes[]{{28,37,28},{17,43,40},{33,25,22},{64,13,19}};
    const Int3 lengths[]{{128,136,128},{256,200,256},{128,128,128},{150,150,150}};
    Rng rng{20261222};
    int events=0,islands=0,agreed=0,buildings=0;
    std::uint64_t running=0;
    while(events<10000) {
        const auto shape=static_cast<std::size_t>(buildings++%4);
        Grid g=Office(sizes[shape],lengths[shape]),other=g;
        const std::uint32_t whole=Solids(g);
        const std::int32_t ground=buildings%3;      // up to two rows of foundation below it
        std::vector<std::uint32_t> lost,lostToo;
        while(events<10000 && Solids(g)>whole/5) {
            ++events;
            if(rng.Below(20)==0) {
                Carve dig=Event(CarveKind::undermine,Centre(g,{rng.Below(g.size.x),0,rng.Below(g.size.z)}),static_cast<std::uint16_t>(rng.Below(24)),0,0);
                LoseGround(g,dig,&lost);LoseGround(other,dig,&lostToo);
                Check(lost==lostToo,"two machines, the same ground");
            }
            const Carve e=RandomEvent(g,rng);
            Apply(g,e,nullptr);Apply(other,e,nullptr);
            if(events%16==0){Agrees(g,lost,Solve(g,lost));++agreed;}
            Solved s,t;
            std::vector<Grid> bodies,twins;
            const int rounds=Resolve(g,lost,nullptr,&s,&bodies,ground);
            Resolve(other,lostToo,nullptr,&t,&twins,ground);
            islands+=rounds;
            Check(rounds<200 && s.falling.empty(),"nothing floats");
            Check(s.standing==Solids(g),"all that is left is held");
            Check(OnGround(g,lost,ground),"all that is left reaches the ground");
            if(events%16==1){Agrees(g,lost,s);++agreed;}
            if(events%64==2) {      // hardly any strength left: cells near their limit everywhere, so a load a part off shows
                Grid weak=g;
                for(std::size_t i=0;i<weak.cells.size();++i)if(IsSolid(weak.cells[i]))weak.health[i]=static_cast<std::uint8_t>(1+HashCellOf(i)%4);
                Agrees(weak,lost,Solve(weak,lost));
                ++agreed;
            }
            Check(HashOf(g,lost)==HashOf(other,lostToo) && s.overloaded==t.overloaded && bodies.size()==twins.size(),"two machines, the same bytes");
            for(std::size_t i=0;i<bodies.size() && i<twins.size();++i) {
                Check(HashOf(bodies[i],{})==HashOf(twins[i],{}),"the same bodies");
                Check(Split(bodies[i]).size()==1,"a body is one piece");
            }
            running=(running^HashOf(g,{}))*0x100000001B3ull;
        }
    }
    std::printf("voxel_structure: %d events on %d buildings, %d rounds of falls, %d checked by the rules, hash %016llx\n",events,buildings,islands,agreed,
                static_cast<unsigned long long>(running));
    Check(islands>1000,"the events do bring things down");
    // As voxel_carve_test's: every build must get this.
    Check(running==0xc23e7d95d685d3c2ull,"the known hash");
}

double Best(int times,const std::function<void()>& set,const std::function<void()>& run) {
    double best=1e9;
    for(int i=0;i<times;++i) {
        set();
        const auto from=std::chrono::steady_clock::now();
        run();
        best=std::min(best,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-from).count());
    }
    return best;
}
double Median(int times,const std::function<void()>& set,const std::function<void()>& run) {
    std::vector<double> all;
    for(int i=0;i<times;++i)all.push_back(Best(1,set,run));
    std::sort(all.begin(),all.end());
    return all[all.size()/2];
}
void Bench() {
    for(const Int3 size:{Int3{28,62,28},Int3{64,92,64},Int3{96,106,96}}) {
        const Grid whole=Office(size);
        Grid g=whole;
        const Int3 wall=Centre(g,{kMargin,size.y/3,size.z/2}),middle=Centre(g,{size.x/2,size.y/3,size.z/2});
        const auto reset=[&]{g=whole;};
        const auto nothing=[]{};
        const auto row=[&](const char* what,const std::function<void()>& set,const std::function<void()>& run) {
            std::printf("  %-34s best %7.3f ms, median %7.3f ms\n",what,Best(15,set,run),Median(31,set,run));
        };
        std::printf("%d x %d x %d: %u cells, %u solid\n",size.x,size.y,size.z,CellCount(size),Solids(whole));
        // 5 m in every material: more than any one warhead gives concrete, so the most cells a 5 m hole can have.
        Carve five=Event(CarveKind::blast,wall,0,0,1),inside=five;
        for(std::size_t m=1;m<kMaterials;++m)five.reach[m]=80;
        inside=five;inside.centre=middle;
        Dirty d;
        CarveResult r;
        row("Apply, 5 m, at the wall",[&]{reset();d={};},[&]{r=Apply(g,five,&d);});
        std::printf("    (%u cells gone, %zu / %zu chunks)\n",r.removed,d.cells.size(),d.faces.size());
        row("Apply, 5 m, inside",[&]{reset();d={};},[&]{r=Apply(g,inside,&d);});
        std::printf("    (%u cells gone, %zu / %zu chunks)\n",r.removed,d.cells.size(),d.faces.size());
        Carve deep=inside;      // twice the reach: what is left of it behind the floors is a hole 5 m deep and more
        for(std::size_t m=1;m<kMaterials;++m)deep.reach[m]=160;
        row("Apply, 10 m, inside",[&]{reset();d={};},[&]{r=Apply(g,deep,&d);});
        std::printf("    (%u cells gone, %d x %d x %d, %zu / %zu chunks)\n",r.removed,r.high.x-r.low.x,r.high.y-r.low.y,r.high.z-r.low.z,d.cells.size(),d.faces.size());
        Solved s;
        reset();
        row("Solve, whole",nothing,[&]{s=Solve(g,{});});
        Check(s.falling.empty() && s.overloaded.empty(),"the building is sound");
        Apply(g,inside,nullptr);
        row("Solve, after the hole",nothing,[&]{s=Solve(g,{});});
        std::printf("    (%zu islands, %zu overloaded)\n",s.falling.size(),s.overloaded.size());
        g=whole;
        for(std::int32_t y=1;y<3;++y)Fill(g,{0,y,0},{size.x,y+1,size.z},Empty(Void::carved));
        row("Solve, all of it falling",nothing,[&]{s=Solve(g,{});});
        Check(!s.falling.empty(),"it falls");
        const auto falling=s.falling;
        Grid body;
        const Grid cut=g;
        row("Extract, all of it",[&]{g=cut;d={};},[&]{body=Extract(g,falling[0],&d);});
        g=whole;        // a floor's worth of slab come to lie on the roof: the building asked what it holds, twice
        Grid plate=Blank(size,whole.cell,whole.origin);
        Fill(plate,{4,size.y-1,4},{size.x/2,size.y,size.z/2},Solid(Material::slab));
        std::uint32_t fits=0;
        row("Fits, on the roof",nothing,[&]{fits=Fits(g,plate,{},{},0);});
        Check(fits==static_cast<std::uint32_t>((size.x/2-4)*(size.z/2-4)),"it lies on the roof");
        std::vector<Box> boxes;
        std::size_t count=0;
        const Int3 chunks=g.Chunks();
        const auto n=static_cast<ChunkId>(chunks.x*chunks.y*chunks.z);
        row("Boxes, every chunk",[&]{count=0;},[&]{for(ChunkId c=0;c<n;++c){Boxes(g,c,boxes);count+=boxes.size();}});
        std::vector<unsigned char> bytes;
        row("Encode",nothing,[&]{bytes=Encode(g);});
        std::printf("    (%zu boxes, %zu bytes)\n",count,bytes.size());
        row("Decode",nothing,[&]{Check(Decode(bytes.data(),bytes.size(),&body),"decoded");});
        std::uint64_t h=0;
        row("HashOf",nothing,[&]{h^=HashOf(g,{});});
        std::printf("    (%llx)\n",static_cast<unsigned long long>(h));
    }
}
}  // namespace

int main(int argc,char** argv) {
    if(argc>1 && std::strcmp(argv[1],"--bench")==0){Bench();return Done("voxel_structure --bench");}
    Spans();
    Girders();
    Tiers();
    Ground();
    Loads();
    Chain();
    Moving();
    Rubble();
    Masses();
    Random();
    return Done("voxel_structure");
}
