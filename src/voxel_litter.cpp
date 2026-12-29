// voxel_litter.h.
#include "voxel_litter.h"
#include "voxel_core_detail.h"
#include "voxel_work.h"
#include <algorithm>
#include <cmath>

namespace crew::voxel {
namespace {
using detail::FloorDiv;

constexpr std::uint32_t kLitterCells=1u<<19;    // of its grid
constexpr std::int32_t kMostRows=24,kOver=8;    // of a band; of the lowest one's, over the highest ground
constexpr std::int32_t kSunk=16;                // 1/256 m a piece sits in what it lies on
constexpr std::size_t kLeastPieces=250,kMostPieces=1800;

struct Dice {
    std::uint32_t h;
    std::uint32_t Next() noexcept { h+=0x9E3779B9u;std::uint32_t v=h;v^=v>>16;v*=0x7FEB352Du;v^=v>>15;v*=0x846CA68Bu;v^=v>>16;return v; }
    float One() noexcept { return static_cast<float>(Next()>>8)/16777216.0f; }
};

// How high the matter of a solid cell reaches: its form's, or all of it.
std::int32_t TopOf(const Grid& g,Int3 c) noexcept {
    const std::int32_t low=g.origin.y+c.y*g.cell.y;
    const std::int32_t form=detail::FormOf(g,c,g.At(c.x,c.y,c.z));
    if(form<0 || !g.forms)return low+g.cell.y;
    const Forms& f=*g.forms;
    std::int32_t top=0;
    for(std::uint32_t k=f.first[static_cast<std::size_t>(form)];k<f.first[static_cast<std::size_t>(form)+1];++k)top=(std::max)(top,std::int32_t{f.parts[k].high[1]});
    if(!f.firstStand.empty())for(std::uint32_t k=f.firstStand[static_cast<std::size_t>(form)];k<f.firstStand[static_cast<std::size_t>(form)+1];++k) {
        const Stand& s=f.stands[k];
        const Plate& p=f.plates[s.plate];
        for(int i=0;i<p.corners;++i)top=(std::max)(top,s.at[1]+p.at[i][1]+(std::max)(0,p.axis==1 ? std::int32_t{p.depth} : 0));
    }
    return low+(std::min)(top,g.cell.y);
}

// Where something let go of at `at` comes to lie. False: nowhere (in a wall, under the ground, no ground known).
bool Land(const Grid& standing,const Heights& ground,Int3 at,std::int32_t* y,bool* onGround) noexcept {
    const std::int32_t earth=ground.At(at.x,at.z);
    if(earth==kNoHeight || at.y<earth-kUnit)return false;
    *y=earth;*onGround=true;
    const std::int32_t x=static_cast<std::int32_t>(FloorDiv(at.x-standing.origin.x,standing.cell.x)),z=static_cast<std::int32_t>(FloorDiv(at.z-standing.origin.z,standing.cell.z));
    if(x<0 || z<0 || x>=standing.size.x || z>=standing.size.z)return true;
    std::int32_t row=static_cast<std::int32_t>(FloorDiv(at.y-standing.origin.y,standing.cell.y));
    if(row<standing.size.y && IsSolid(standing.At(x,row,z)) && TopOf(standing,{x,row,z})>at.y)return false;
    for(row=(std::min)(row,standing.size.y-1);row>=0 && standing.origin.y+(row+1)*standing.cell.y>earth;--row)
        if(IsSolid(standing.At(x,row,z))) {
            const std::int32_t top=TopOf(standing,{x,row,z});
            if(top>earth){*y=top;*onGround=false;}
            return true;
        }
    return true;
}

// The lattice: the ground asked for, from a little under the lowest of it that counts to a little over the highest.
bool Lattice(const Heights& ground,Grid* out) {
    std::vector<std::int32_t> known;
    for(const std::int32_t y:ground.rows)if(y!=kNoHeight)known.push_back(y);
    if(known.empty())return false;
    std::sort(known.begin(),known.end());
    const std::int32_t low=known[known.size()/20],high=known[known.size()-1-known.size()/20];
    const std::int32_t wide=(ground.wide-1)*ground.step,deep=(ground.deep-1)*ground.step;
    if(wide<=0 || deep<=0)return false;
    Grid g;
    g.cell={kLitterCell,kLitterRow,kLitterCell};
    for(;;g.cell.x*=2,g.cell.z*=2) {
        g.size={wide/g.cell.x,1,deep/g.cell.z};
        if(g.size.x<1 || g.size.z<1)return false;
        const std::int32_t rows=(std::min)(kMostRows,(high-low)/kLitterRow+kOver+2);
        if(static_cast<std::int64_t>(g.size.x)*g.size.z*rows<=kLitterCells){g.size.y=rows;break;}
    }
    // On multiples of its own cells, so that ground asked for again gives the same lattice.
    g.origin={static_cast<std::int32_t>(FloorDiv(ground.x,g.cell.x)+1)*g.cell.x,static_cast<std::int32_t>(FloorDiv(low,kLitterRow)-1)*kLitterRow,static_cast<std::int32_t>(FloorDiv(ground.z,g.cell.z)+1)*g.cell.z};
    g.cells.assign(CellCount(g.size),Empty(Void::outside));
    g.health.assign(g.cells.size(),0);
    *out=std::move(g);
    return !out->cells.empty();
}
bool Alike(const Grid& a,const Grid& b) noexcept { return a.size==b.size && a.cell==b.cell && a.origin==b.origin; }

// The `n`th band (from 1) over the lowest: on its columns, those over the building's own plan. Nothing lies that high beside it.
Grid Higher(const Grid& low,const Grid& standing,int n) {
    Grid g;
    g.cell=low.cell;
    const auto across=[&](std::int32_t from,std::int32_t size,std::int32_t cell,std::int32_t many,std::int32_t at,std::int32_t* origin) {
        const std::int32_t first=(std::max)(0,static_cast<std::int32_t>(FloorDiv(at-from,cell))),end=(std::min)(many,static_cast<std::int32_t>(FloorDiv(at+size-from-1,cell))+1);
        *origin=from+first*cell;
        return (std::max)(0,end-first);
    };
    g.size.x=across(low.origin.x,standing.size.x*standing.cell.x,g.cell.x,low.size.x,standing.origin.x,&g.origin.x);
    g.size.z=across(low.origin.z,standing.size.z*standing.cell.z,g.cell.z,low.size.z,standing.origin.z,&g.origin.z);
    g.size.y=kMostRows;
    g.origin.y=low.origin.y+(low.size.y+(n-1)*kMostRows)*g.cell.y;
    g.cells.assign(CellCount(g.size),Empty(Void::outside));
    g.health.assign(g.cells.size(),0);
    return g;
}
}  // namespace

bool Strew(Litter* litter,const std::vector<Int3>& lost,std::uint32_t seed,const Grid& standing,const Heights& ground) {
    for(auto& [n,b]:litter->bands){b.dirty.clear();b.anew=b.other=false;}
    if(lost.empty() && litter->pieces.empty())return false;
    Grid g;
    if(!Lattice(ground,&g))return false;
    const Grid* const was=litter->bands.empty() ? nullptr : litter->bands.at(0).grid.get();
    if(was!=nullptr && !Alike(*was,g))for(Litter::Piece& p:litter->pieces) {
        p.x=static_cast<std::int32_t>(FloorDiv(was->origin.x+p.x*was->cell.x+was->cell.x/2-g.origin.x,g.cell.x));
        p.z=static_cast<std::int32_t>(FloorDiv(was->origin.z+p.z*was->cell.z+was->cell.z/2-g.origin.z,g.cell.z));
    }
    std::map<int,Grid> bands;
    bands.emplace(0,g);
    const auto band=[&](int n) -> Grid& {
        const auto at=bands.find(n);
        return at!=bands.end() ? at->second : bands.emplace(n,Higher(g,standing,n)).first->second;
    };
    for(const auto& [n,b]:litter->bands)band(n);
    std::size_t lie=0;
    // Where a piece let go of from `from` comes to be. False: nowhere.
    const auto lay=[&](std::int32_t x,std::int32_t z,std::int32_t from,Litter::Piece* out) {
        if(x<0 || z<0 || x>=g.size.x || z>=g.size.z)return false;
        std::int32_t y=0;
        bool on=false;
        if(!Land(standing,ground,{g.origin.x+x*g.cell.x+g.cell.x/2,from,g.origin.z+z*g.cell.z+g.cell.z/2},&y,&on))return false;
        const std::int32_t row=static_cast<std::int32_t>(FloorDiv(y-kSunk-g.origin.y+kLitterRow/2,kLitterRow));
        const int n=row<g.size.y ? 0 : 1+(row-g.size.y)/kMostRows;
        if(row<0 || n>=kLitterBands)return false;
        Grid& to=band(n);
        const Int3 c{x-(to.origin.x-g.origin.x)/g.cell.x,row-(to.origin.y-g.origin.y)/g.cell.y,z-(to.origin.z-g.origin.z)/g.cell.z};
        if(!to.Inside(c.x,c.y,c.z) || IsSolid(to.At(c.x,c.y,c.z)))return false;
        const std::size_t i=to.Index(c.x,c.y,c.z);
        to.cells[i]=RubbleIn(to.cells[i],false);to.health[i]=kWhole;
        *out={x,z,y,on};
        ++lie;
        return true;
    };
    std::vector<Litter::Piece> now;
    for(const Litter::Piece& p:litter->pieces) {
        Litter::Piece n;
        // What came to stand where it lies hides it; ground that rose (it never does by itself) takes it along.
        const std::int32_t rose=p.ground ? ground.At(g.origin.x+p.x*g.cell.x+g.cell.x/2,g.origin.z+p.z*g.cell.z+g.cell.z/2) : kNoHeight;
        if(lay(p.x,p.z,(std::max)(p.y,rose)+kLitterRow/4,&n))now.push_back(n);
    }
    const std::size_t most=(std::min)(kMostPieces,(std::max)(kLeastPieces,static_cast<std::size_t>(standing.size.x)*static_cast<std::size_t>(standing.size.z)*static_cast<std::size_t>(standing.cell.x)*
                                                             static_cast<std::size_t>(standing.cell.z)/static_cast<std::size_t>(g.cell.x*g.cell.z)/3));
    for(const Int3& at:lost) {
        if(lie>=most)break;
        Dice d{seed^(static_cast<std::uint32_t>(at.x)*0x8DA6B343u)^(static_cast<std::uint32_t>(at.y)*0xD8163841u)^(static_cast<std::uint32_t>(at.z)*0xCB1AB31Fu)};
        if(d.One()*3>1-static_cast<float>(lie)/static_cast<float>(most))continue;
        const std::int32_t earth=ground.At(at.x,at.z);
        const float high=earth==kNoHeight ? 0.0f : static_cast<float>((std::max)(at.y-earth,0))/kUnit;
        const float way=(0.3f+(std::min)(0.25f*high,2.2f))*std::sqrt(d.One()),round=d.One()*6.2831853f;
        std::int32_t x=static_cast<std::int32_t>(FloorDiv(at.x+static_cast<std::int32_t>(way*std::cos(round)*kUnit)-g.origin.x,g.cell.x));
        std::int32_t z=static_cast<std::int32_t>(FloorDiv(at.z+static_cast<std::int32_t>(way*std::sin(round)*kUnit)-g.origin.z,g.cell.z));
        for(std::uint32_t n=1+d.Next()%4;n!=0 && lie<most;--n) {
            Litter::Piece p;
            if(lay(x,z,at.y,&p))now.push_back(p);
            const std::uint32_t to=d.Next()%4;
            x+=to==0 ? 1 : to==1 ? -1 : 0;z+=to==2 ? 1 : to==3 ? -1 : 0;
        }
    }
    litter->pieces=std::move(now);
    if(litter->pieces.empty() && was==nullptr)return false;
    bool other=false;
    for(auto& [n,to]:bands) {
        Litter::Band& b=litter->bands[n];
        const std::shared_ptr<const Grid> had=b.grid;
        const bool same=had!=nullptr && Alike(*had,to);
        if(same && had->cells==to.cells)continue;
        other=b.other=true;b.anew=!same;
        to.version=same ? had->version+1 : 1;
        if(same) {
            Dirty changed;
            detail::Marks marks(to,&changed);
            std::size_t i=0;
            for(std::int32_t y=0;y<to.size.y;++y)for(std::int32_t z=0;z<to.size.z;++z)for(std::int32_t x=0;x<to.size.x;++x,++i)if(had->cells[i]!=to.cells[i])marks.Add(x,y,z);
            marks.Finish();
            b.dirty=std::move(changed.faces);
        }
        b.grid=std::make_shared<const Grid>(std::move(to));
    }
    return other;
}

}  // namespace crew::voxel
