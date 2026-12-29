// Voxel buildings: what one event takes out of a grid (voxel_core.h Apply; docs/plan-2026-12-22-voxel-buildings.md §3).
//
// Lengths here are doubled (1/512 m), so that a cell's centre is a whole number whatever its size. An event's centre is in
// the frame Grid::origin is given in: the building's, for a fallen body the one it had when it left.
//
// Every cell is judged on the grid as it was before the event: the cells to go are collected first. So neither the order of
// the walk nor another cell's fate decides anything.
#include "voxel_core.h"
#include "voxel_core_detail.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <utility>

namespace crew::voxel {
namespace {

using detail::FloorDiv;
using detail::HashCell;

constexpr std::int64_t kMostReach=1024*16;      // 1/16 m: past any building; keeps the squares below 2^63
constexpr std::int32_t kSixteenth=kUnit/16*2;   // 1/16 m, doubled lengths

struct Range { std::int32_t low=0,high=-1; };   // cells, both in
Range Clip(std::int64_t low,std::int64_t high,std::int32_t size) noexcept {
    return {static_cast<std::int32_t>(std::clamp<std::int64_t>(low,0,size)),
            static_cast<std::int32_t>(std::clamp<std::int64_t>(high,-1,size-1))};
}

struct Change { std::uint32_t index;std::int32_t x,y,z;std::uint8_t health; };

// What stands between the centre's cell and this one: twice the sum of the shields of the solid cells crossed (the centre's
// own cell counts half), over a walk of `steps` steps along the longest axis. Such a walk passes every flat layer it
// crosses in a cell of that layer, so a wall one cell thick is never slipped through.
struct Walk { std::int64_t shields=0,steps=0; };
Walk Between(const Grid& g,Int3 from,Int3 to) noexcept {
    const Int3 d{to.x-from.x,to.y-from.y,to.z-from.z};
    const std::int32_t n=std::max({std::abs(d.x),std::abs(d.y),std::abs(d.z)});
    if(n==0)return {};
    Walk out{0,n};
    const auto shield=[&](std::int32_t x,std::int32_t y,std::int32_t z) noexcept -> std::int64_t {
        if(!g.Inside(x,y,z))return 0;
        const Cell c=g.cells[g.Index(x,y,z)];
        return IsSolid(c) ? StrengthOf(MaterialOf(c)).shield : 0;
    };
    out.shields=shield(from.x,from.y,from.z);
    // 16 fraction bits; n is below 2^15 (kMostReach over the least cell), so the last step is less than half a cell off.
    const std::int64_t ix=static_cast<std::int64_t>(d.x)*65536/n,iy=static_cast<std::int64_t>(d.y)*65536/n,
                       iz=static_cast<std::int64_t>(d.z)*65536/n;
    // On the line between two cells it is still in the one it comes from, whichever way it goes: a wall shields its two faces alike.
    const auto begin=[](std::int32_t cell,std::int32_t way) noexcept { return static_cast<std::int64_t>(cell)*65536+(way>0 ? 32767 : 32768); };
    std::int64_t x=begin(from.x,d.x),y=begin(from.y,d.y),z=begin(from.z,d.z);
    for(std::int32_t i=1;i<n;++i) {
        x+=ix;y+=iy;z+=iz;
        out.shields+=2*shield(static_cast<std::int32_t>(x>>16),static_cast<std::int32_t>(y>>16),static_cast<std::int32_t>(z>>16));
    }
    return out;
}

// The cell a blast goes off in. What hits a wall goes off on its face, which is the wall's own cell or the one before it as the rounding
// has it, and from inside the wall the wall itself would shield its every cell. So: in the open cell nearest to the point, of those that
// share a face with a solid one it lies in; with none open, in that one. `centre`: doubled, from the grid's origin.
Int3 Open(const Grid& g,const std::int64_t centre[3]) noexcept {
    const std::int32_t cell[3]{g.cell.x,g.cell.y,g.cell.z};
    std::int32_t at[3];
    for(int a=0;a<3;++a)at[a]=static_cast<std::int32_t>(FloorDiv(centre[a],2*cell[a]));
    const auto solid=[&](const std::int32_t c[3]) noexcept { return g.Inside(c[0],c[1],c[2]) && IsSolid(g.cells[g.Index(c[0],c[1],c[2])]); };
    Int3 best{at[0],at[1],at[2]};
    if(!solid(at))return best;
    std::int64_t least=-1;
    for(int a=0;a<3;++a)for(const int way:{-1,1}) {
        const std::int64_t in=centre[a]-static_cast<std::int64_t>(2*at[a])*cell[a],away=way<0 ? in : 2*static_cast<std::int64_t>(cell[a])-in;
        std::int32_t n[3]{at[0],at[1],at[2]};
        n[a]+=way;
        if((least<0 || away<least) && !solid(n)){least=away;best={n[0],n[1],n[2]};}
    }
    return best;
}

void Blast(const Grid& g,const Carve& e,std::vector<Change>* out) {
    std::int64_t reach[kMaterials]{},most=0;
    for(std::size_t m=1;m<kMaterials;++m) {
        reach[m]=std::min<std::int64_t>(e.reach[m],kMostReach)*kSixteenth;
        most=std::max(most,reach[m]);
    }
    if(most==0)return;
    const std::int32_t size[3]{g.size.x,g.size.y,g.size.z},cell[3]{g.cell.x,g.cell.y,g.cell.z};
    const std::int32_t ragged=std::min({cell[0],cell[1],cell[2]})/2;       // a quarter of a cell, doubled
    most+=ragged;
    const std::int64_t centre[3]{2*(static_cast<std::int64_t>(e.centre.x)-g.origin.x),2*(static_cast<std::int64_t>(e.centre.y)-g.origin.y),
                                 2*(static_cast<std::int64_t>(e.centre.z)-g.origin.z)};
    Range r[3];
    for(int a=0;a<3;++a) {
        r[a]=Clip(FloorDiv(centre[a]-most,2*cell[a]),FloorDiv(centre[a]+most,2*cell[a]),size[a]);
        if(r[a].low>r[a].high)return;                                      // so |centre - a cell| is at most `most`, plus a cell
    }
    const Int3 from=Open(g,centre);
    for(std::int32_t y=r[1].low;y<=r[1].high;++y) {
        const std::int64_t dy=static_cast<std::int64_t>(2*y+1)*cell[1]-centre[1];
        for(std::int32_t z=r[2].low;z<=r[2].high;++z) {
            const std::int64_t dz=static_cast<std::int64_t>(2*z+1)*cell[2]-centre[2],dyz=dy*dy+dz*dz;
            if(dyz>most*most)continue;
            for(std::int32_t x=r[0].low;x<=r[0].high;++x) {
                const std::size_t i=g.Index(x,y,z);
                if(!IsSolid(g.cells[i]))continue;
                const std::int64_t own=reach[static_cast<std::size_t>(MaterialOf(g.cells[i]))];
                if(own==0)continue;
                const std::int64_t dx=static_cast<std::int64_t>(2*x+1)*cell[0]-centre[0],far2=dyz+dx*dx;
                const std::int64_t edge=own+static_cast<std::int64_t>(HashCell(e.seed,x,y,z)%static_cast<std::uint32_t>(2*ragged+1))-ragged;
                if(edge<=0 || far2>edge*edge)continue;
                // The way is `distance` long and shields/2 of its `steps` cells took shield/16 of their share off the reach:
                //   distance <= edge - distance * shields / (32 steps)   <=>   distance * (1 + shields / (32 steps)) <= edge.
                // The factor in 1/256, rounded up: below 16 * 256, so its square times far2 (< 2^39) stays below 2^63.
                const Walk w=Between(g,from,{x,y,z});
                const std::int64_t f=w.steps==0 ? 256 : 256+(w.shields*256+32*w.steps-1)/(32*w.steps);
                if(far2*f*f<=edge*256*edge*256)out->push_back({static_cast<std::uint32_t>(i),x,y,z,0});
            }
        }
    }
}

// round, impact, crush. The distance is to the cell's nearest point, 0 in the cell struck: a round a hand's breadth wide
// hits what it touches, however far that cell's centre is. Crush names cells by their centres (the overloaded ones), so it
// goes by the centre, and by the cell the point lies in.
void Strike(const Grid& g,const Carve& e,std::vector<Change>* out) {
    const bool crush=e.kind==CarveKind::crush;
    if(!crush && e.damage==0)return;
    const std::int64_t reach=std::min<std::int64_t>(e.reach[0],kMostReach)*kSixteenth;
    const std::int32_t size[3]{g.size.x,g.size.y,g.size.z},cell[3]{g.cell.x,g.cell.y,g.cell.z};
    const std::int64_t centre[3]{2*(static_cast<std::int64_t>(e.centre.x)-g.origin.x),2*(static_cast<std::int64_t>(e.centre.y)-g.origin.y),
                                 2*(static_cast<std::int64_t>(e.centre.z)-g.origin.z)};
    Range r[3];
    for(int a=0;a<3;++a) {      // the cell that only touches the reach from below too: a hit lies on a face as often as not
        r[a]=Clip(-FloorDiv(reach-centre[a],2*cell[a])-1,FloorDiv(centre[a]+reach,2*cell[a]),size[a]);
        if(r[a].low>r[a].high)return;
    }
    const std::int64_t volume=static_cast<std::int64_t>(cell[0])*cell[1]*cell[2];
    const auto away=[&](int a,std::int32_t i) noexcept -> std::int64_t {
        const std::int64_t low=static_cast<std::int64_t>(2*i)*cell[a],high=low+2*cell[a];
        return centre[a]<low ? low-centre[a] : centre[a]>high ? centre[a]-high : 0;
    };
    const auto middle=[&](int a,std::int32_t i) noexcept -> std::int64_t { return static_cast<std::int64_t>(2*i+1)*cell[a]-centre[a]; };
    for(std::int32_t y=r[1].low;y<=r[1].high;++y)for(std::int32_t z=r[2].low;z<=r[2].high;++z)for(std::int32_t x=r[0].low;x<=r[0].high;++x) {
        const std::size_t i=g.Index(x,y,z);
        if(!IsSolid(g.cells[i]))continue;
        const std::int64_t ax=away(0,x),ay=away(1,y),az=away(2,z),near2=ax*ax+ay*ay+az*az;
        if(crush) {
            const std::int64_t mx=middle(0,x),my=middle(1,y),mz=middle(2,z);
            if(mx*mx+my*my+mz*mz<=reach*reach || near2==0)out->push_back({static_cast<std::uint32_t>(i),x,y,z,0});
            continue;
        }
        if(near2>reach*reach)continue;
        // Full at the centre, none at the edge of the reach.
        const std::int64_t points=reach==0 ? e.damage : static_cast<std::int64_t>(e.damage)*(reach*reach-near2)/(reach*reach);
        std::int64_t loss=points;
        if(e.kind==CarveKind::round) {
            // A cell is worth its material's toughness for each 0.5 m cube of it. The rest of the division is not lost: the
            // cell loses one point more as often as the rest is large, so many small hits add up to what they are.
            const std::int64_t worth=StrengthOf(MaterialOf(g.cells[i])).toughness*volume;
            const std::int64_t scaled=points*kWhole*(static_cast<std::int64_t>(kLeastCell)*kLeastCell*kLeastCell);
            loss=scaled/worth;
            if((scaled%worth)*256/worth>static_cast<std::int64_t>(HashCell(e.seed,x,y,z)&255u))++loss;
        }
        if(loss<=0)continue;
        const std::int64_t left=g.health[i]-loss;
        out->push_back({static_cast<std::uint32_t>(i),x,y,z,static_cast<std::uint8_t>(std::max<std::int64_t>(left,0))});
    }
}

}  // namespace

CarveResult Apply(Grid& grid,const Carve& event,Dirty* dirty) {
    CarveResult result;
    if(!detail::Usable(grid)){++grid.version;return result;}
    std::vector<Change> changes;
    switch(event.kind) {
    case CarveKind::blast: Blast(grid,event,&changes);break;
    case CarveKind::round:
    case CarveKind::impact:
    case CarveKind::crush: Strike(grid,event,&changes);break;
    case CarveKind::settle:             // Settle's, or the body let go
    case CarveKind::undermine: break;   // LoseGround's
    }
    detail::Marks marks(grid,dirty);
    for(const Change& c:changes) {
        Cell& cell=grid.cells[c.index];
        if(c.health!=0){grid.health[c.index]=c.health;++result.damaged;continue;}
        ++result.removedBy[static_cast<std::size_t>(MaterialOf(cell))];
        cell=Emptied(cell);
        grid.health[c.index]=0;
        if(result.removed++==0){result.low={c.x,c.y,c.z};result.high={c.x+1,c.y+1,c.z+1};}
        else {
            result.low={std::min(result.low.x,c.x),std::min(result.low.y,c.y),std::min(result.low.z,c.z)};
            result.high={std::max(result.high.x,c.x+1),std::max(result.high.y,c.y+1),std::max(result.high.z,c.z+1)};
        }
        marks.Add(c.x,c.y,c.z);
    }
    marks.Finish();
    ++grid.version;
    return result;
}

void LoseGround(const Grid& standing,const Carve& event,std::vector<std::uint32_t>* lostGround) {
    if(event.kind!=CarveKind::undermine || lostGround==nullptr || !detail::Usable(standing))return;
    const std::int64_t reach=std::min<std::int64_t>(event.reach[0],kMostReach)*kSixteenth;
    const std::int64_t cx=2*(static_cast<std::int64_t>(event.centre.x)-standing.origin.x),cz=2*(static_cast<std::int64_t>(event.centre.z)-standing.origin.z);
    const std::int32_t sx=2*standing.cell.x,sz=2*standing.cell.z;       // a cell, doubled
    const Range x=Clip(FloorDiv(cx-reach,sx),FloorDiv(cx+reach,sx),standing.size.x),z=Clip(FloorDiv(cz-reach,sz),FloorDiv(cz+reach,sz),standing.size.z);
    const std::int64_t ownX=FloorDiv(cx,sx),ownZ=FloorDiv(cz,sz);
    for(std::int32_t j=z.low;j<=z.high;++j)for(std::int32_t i=x.low;i<=x.high;++i) {
        const std::int64_t dx=static_cast<std::int64_t>(2*i+1)*standing.cell.x-cx,dz=static_cast<std::int64_t>(2*j+1)*standing.cell.z-cz;
        if(dx*dx+dz*dz<=reach*reach || (i==ownX && j==ownZ))lostGround->push_back(static_cast<std::uint32_t>(i+j*standing.size.x));
    }
    std::sort(lostGround->begin(),lostGround->end());
    lostGround->erase(std::unique(lostGround->begin(),lostGround->end()),lostGround->end());
}

bool Buckle(Grid& standing,const Carve& event,Dirty* dirty) {
    if(event.kind!=CarveKind::undermine || !detail::Usable(standing))return false;
    std::vector<std::uint32_t> columns;
    LoseGround(standing,event,&columns);
    const std::size_t row=static_cast<std::size_t>(standing.size.x),layer=row*static_cast<std::size_t>(standing.size.z);
    if(columns.size()!=layer)return false;
    // A floor's: matter all round it, level, and no thicker than a floor is. What goes on up, a pillar or where walls cross, is one only where
    // a floor goes through it. All eight round it are the floor's with it.
    constexpr std::uint8_t kLevel=1,kFloor=2;
    std::vector<std::uint8_t> kind(standing.cells.size(),0),floor(standing.cells.size(),0);
    const auto solid=[&](std::size_t i) { return IsSolid(standing.cells[i]); };
    const auto round=[&](std::size_t i,auto&& each) { for(const std::size_t r:{i-row,i,i+row})for(const std::size_t n:{r-1,r,r+1})each(n); };
    for(std::int32_t y=0;y<standing.size.y;++y)for(std::int32_t z=1;z+1<standing.size.z;++z)for(std::int32_t x=1;x+1<standing.size.x;++x) {
        const std::size_t i=standing.Index(x,y,z);
        bool all=true;
        round(i,[&](std::size_t n) { all=all && solid(n); });
        if(all)kind[i]=kLevel;
    }
    const std::int32_t thick=std::max(1,3*128/standing.cell.y);         // 1.5 m
    std::vector<std::size_t> open;
    for(std::size_t c=0;c<layer;++c)for(std::int32_t y=0;y<standing.size.y;) {
        std::int32_t to=y;
        while(to<standing.size.y && kind[c+static_cast<std::size_t>(to)*layer]!=0)++to;
        if(to-y<=thick)for(std::int32_t k=y;k<to;++k){const std::size_t i=c+static_cast<std::size_t>(k)*layer;kind[i]=kFloor;open.push_back(i);}
        y=to+1;
    }
    while(!open.empty()) {
        const std::size_t i=open.back();open.pop_back();
        for(const std::size_t n:{i-1,i+1,i-row,i+row})if(kind[n]==kLevel){kind[n]=kFloor;open.push_back(n);}
        round(i,[&](std::size_t n) { floor[n]=1; });
    }
    const std::int32_t storey=std::max(2,3*256/standing.cell.y);
    detail::Marks marks(standing,dirty);
    for(std::int32_t z=0;z<standing.size.z;++z)for(std::int32_t x=0;x<standing.size.x;++x) {
        std::int32_t over=0;                    // cells above the last that stays
        for(std::int32_t y=0;y<standing.size.y;++y) {
            const std::size_t i=standing.Index(x,y,z);
            if(floor[i]){over=0;continue;}
            if(++over==1 || !solid(i))continue;
            if(over>storey){over=1;continue;}
            standing.cells[i]=Emptied(standing.cells[i]);
            standing.health[i]=0;
            marks.Add(x,y,z);
        }
    }
    marks.Finish();
    return true;
}

}  // namespace crew::voxel
