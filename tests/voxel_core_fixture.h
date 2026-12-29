// What the voxel core's tests share (tests/voxel_{carve,structure,rubble,boxes,codec}_test.cpp): a made-up office building, a random
// number generator that is the same everywhere, and the runtime's way of taking an event to its end.
#pragma once
#include "voxel_core.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace voxeltest {
using namespace crew::voxel;

inline int failures=0;
inline void Check(bool ok,const char* what) {
    if(ok)return;
    if(++failures<=20)std::printf("FAIL: %s\n",what);
}
inline int Done(const char* name) {
    if(failures!=0)std::printf("%s: %d failed\n",name,failures);
    else std::printf("%s: ok\n",name);
    return failures!=0 ? 1 : 0;
}

struct Rng {
    std::uint64_t state;
    std::uint32_t Next() noexcept {
        std::uint64_t z=(state+=0x9E3779B97F4A7C15ull);
        z=(z^(z>>30))*0xBF58476D1CE4E5B9ull;
        z=(z^(z>>27))*0x94D049BB133111EBull;
        return static_cast<std::uint32_t>((z^(z>>31))>>32);
    }
    std::int32_t Below(std::int32_t n) noexcept { return static_cast<std::int32_t>(Next()%static_cast<std::uint32_t>(n)); }
};

inline Grid Blank(Int3 size,Int3 cell={128,128,128},Int3 origin={}) {
    Grid g;
    g.size=size;g.cell=cell;g.origin=origin;
    g.cells.assign(CellCount(size),Empty(Void::outside));
    g.health.assign(g.cells.size(),0);
    return g;
}
inline void Put(Grid& g,Int3 at,Cell c) {
    const auto i=g.Index(at.x,at.y,at.z);
    g.cells[i]=c;
    g.health[i]=IsSolid(c) ? kWhole : 0;
}
inline void Fill(Grid& g,Int3 low,Int3 high,Cell c) {      // high exclusive
    for(std::int32_t y=low.y;y<high.y;++y)for(std::int32_t z=low.z;z<high.z;++z)for(std::int32_t x=low.x;x<high.x;++x)Put(g,{x,y,z},c);
}
inline Int3 Centre(const Grid& g,Int3 c) {
    return {g.origin.x+c.x*g.cell.x+g.cell.x/2,g.origin.y+c.y*g.cell.y+g.cell.y/2,g.origin.z+c.z*g.cell.z+g.cell.z/2};
}
inline std::uint32_t Solids(const Grid& g) {
    return static_cast<std::uint32_t>(std::count_if(g.cells.begin(),g.cells.end(),[](Cell c){return IsSolid(c);}));
}

// Floors every 6 cells, columns every 12, a concrete core, brick and glass outside, brick partitions. Margins as Build's.
inline Grid Office(Int3 size,Int3 cell={128,136,128},Int3 origin={-256,-512,768}) {
    Grid g=Blank(size,cell,origin);
    const std::int32_t x0=kMargin,z0=kMargin,x1=size.x-kMargin-1,z1=size.z-kMargin-1,top=size.y-2;
    const std::int32_t cx=(x0+x1)/2,cz=(z0+z1)/2;
    for(std::int32_t y=0;y<=top;++y)for(std::int32_t z=z0;z<=z1;++z)for(std::int32_t x=x0;x<=x1;++x) {
        const std::int32_t dx=x-x0,dz=z-z0,up=y%6;
        const bool shell=x==x0||x==x1||z==z0||z==z1;
        Material m=Material::none;
        // From one cell inside the wall to the other side, evenly, no more than 12 cells apart.
        const auto on=[](std::int32_t d,std::int32_t last) {
            const std::int32_t bays=std::max(1,(last-2+11)/12);
            for(std::int32_t k=0;k<=bays;++k)if(d==1+k*(last-2)/bays)return true;
            return false;
        };
        const std::int32_t ax=std::abs(x-cx),az=std::abs(z-cz);
        if(on(dx,x1-x0) && on(dz,z1-z0))m=Material::column;
        else if(ax<=4 && az<=4 && (ax==4 || az==4) && !(ax==0 && up>0 && up<5))m=Material::concrete;
        else if(shell)m=up==0||up==1 ? Material::masonry : Material::curtain;
        else if(up==0||y==top)m=Material::slab;
        else if((dx%12==7 && dz%6!=3) || (dz%12==7 && dx%6!=3))m=Material::masonry;
        Put(g,{x,y,z},m==Material::none ? Empty(Void::inside) : Solid(m,y==0,shell||y==top));
    }
    return g;
}

inline Carve Event(CarveKind kind,Int3 centre,std::uint16_t reach,std::uint16_t damage,std::uint32_t seed) {
    Carve e;
    e.kind=kind;e.centre=centre;e.damage=damage;e.seed=seed;
    e.reach[0]=reach;
    // What a blast breaks, by material: glass furthest, a column least.
    const std::uint32_t part[kMaterials]{0,20,16,12,10,8,14,8};
    if(kind==CarveKind::blast)for(std::size_t m=1;m<kMaterials;++m)e.reach[m]=static_cast<std::uint16_t>(reach*part[m]/16);
    return e;
}
inline Carve RandomEvent(const Grid& g,Rng& rng) {
    const Int3 at=Centre(g,{rng.Below(g.size.x+4)-2,rng.Below(g.size.y),rng.Below(g.size.z+4)-2});
    const auto seed=rng.Next();
    switch(rng.Below(8)) {
    case 0: case 1: case 2: return Event(CarveKind::blast,at,static_cast<std::uint16_t>(8+rng.Below(72)),0,seed);
    case 3: case 4: return Event(CarveKind::round,at,static_cast<std::uint16_t>(rng.Below(16)),static_cast<std::uint16_t>(rng.Below(3000)),seed);
    case 5: return Event(CarveKind::impact,at,static_cast<std::uint16_t>(rng.Below(48)),static_cast<std::uint16_t>(rng.Below(500)),seed);
    case 6: return Event(CarveKind::crush,at,static_cast<std::uint16_t>(rng.Below(16)),0,seed);
    default: return Event(CarveKind::settle,at,0,0,seed);
    }
}

// Whether anything floats, from the picture alone and not from any rule of the core's: what is on the ground is known (a
// foundation cell in the lowest row, rubble in the ground's row, over a column that has its ground), and every solid cell
// touches it face to face through others. An anchor anywhere else is a lie, whatever hangs on it.
inline bool OnGround(const Grid& g,const std::vector<std::uint32_t>& lost,std::int32_t ground) {
    std::vector<std::uint32_t> way;
    std::vector<std::uint8_t> seen(g.cells.size(),0);
    std::uint32_t solids=0;
    for(std::int32_t y=0;y<g.size.y;++y)for(std::int32_t z=0;z<g.size.z;++z)for(std::int32_t x=0;x<g.size.x;++x) {
        const std::size_t i=g.Index(x,y,z);
        const Cell c=g.cells[i];
        solids+=IsSolid(c);
        if((c&kAnchored)==0)continue;
        if(y!=(MaterialOf(c)==Material::rubble ? ground : 0))return false;
        if(std::find(lost.begin(),lost.end(),static_cast<std::uint32_t>(x+z*g.size.x))!=lost.end())continue;
        seen[i]=1;way.push_back(static_cast<std::uint32_t>(i));
    }
    for(std::size_t at=0;at<way.size();++at) {
        const auto i=static_cast<std::int32_t>(way[at]);
        const Int3 p{i%g.size.x,i/(g.size.x*g.size.z),i/g.size.x%g.size.z};
        for(const Int3 d:{Int3{1,0,0},Int3{-1,0,0},Int3{0,1,0},Int3{0,-1,0},Int3{0,0,1},Int3{0,0,-1}}) {
            const Int3 q{p.x+d.x,p.y+d.y,p.z+d.z};
            if(!IsSolid(g.At(q.x,q.y,q.z)) || seen[g.Index(q.x,q.y,q.z)])continue;
            seen[g.Index(q.x,q.y,q.z)]=1;
            way.push_back(static_cast<std::uint32_t>(g.Index(q.x,q.y,q.z)));
        }
    }
    return way.size()==solids;
}

// The islands taken out until none is left: some fall as bodies, some go down as rubble, some settle straight below.
// The order is the contract's (voxel_core.h Solve). Returns the rounds.
inline int Resolve(Grid& g,const std::vector<std::uint32_t>& lost,Dirty* dirty,Solved* last,std::vector<Grid>* bodies=nullptr,std::int32_t ground=0) {
    for(int round=0;;++round) {
        *last=Solve(g,lost);
        if(last->falling.empty() || round>200)return round;
        std::vector<Grid> settling;
        for(std::size_t i=0;i<last->falling.size();++i)if(i%3!=1) {
            Grid body=Extract(g,last->falling[i],dirty);
            if(i%3==2 && round==0)settling.push_back(std::move(body));
            else if(bodies!=nullptr)bodies->push_back(std::move(body));
        }
        for(std::size_t i=1;i<last->falling.size();i+=3)Drop(g,last->falling[i],lost,ground,dirty);
        for(const Grid& body:settling) {
            PackedPose pose;
            pose.position.y=-3*g.cell.y;
            Settle(g,body,pose,lost,ground,dirty);
        }
    }
}
}  // namespace voxeltest
