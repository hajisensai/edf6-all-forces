// The installer's voxel baking: until the game's Solve holds a building (pylib/voxel_bake.py _Bake._hold calls it, once a
// building). Nearly half of the baking was this in numpy, a pass over the whole grid for each of a dozen rules a go, for a few
// cells that hang; here a rule looks at those and what is beside them. Its reference, rule by rule: tests/voxel_hold_ref.py
// (tests/test_voxel_bake.py: the same cells of random buildings).
#include "voxel_bake.h"
#include "voxel_source.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <new>
#include <utility>

using namespace crew::voxel;

namespace voxelbake {

Verdict Judge(const Grid& grid) {
    Verdict out;
    const Solved solved=Solve(grid,{});
    for(const auto& island:solved.falling)out.weak.insert(out.weak.end(),island.begin(),island.end());
    out.held=solved.falling.empty();
    if(!out.held)out.why="a part that nothing holds";       // that comes first: the bake asks for the rest when all of it is held
    else {
        out.weak=solved.overloaded;
        if(Sound(grid,solved,&out.why))out.why=nullptr;
    }
    return out;
}

namespace {

using Index=std::uint32_t;
using List=std::vector<Index>;
constexpr int kGoes=120,kProps=5,kMasonrySpan=7,kSpan=14;       // voxel_bake.py GOES, PROPS, MASONRY_SPAN, SPAN
constexpr std::int32_t kMargin=2;

constexpr Cell Of(Material m) noexcept { return static_cast<Cell>(m); }
Material Kind(Cell c) noexcept { return static_cast<Material>(c&kMaterialBits); }

class Holding {
public:
    // Each by cell: `solid`: the model's own matter; `inside`: a room; `free`: where somebody passes; `drawn`: the model has a
    // surface there. The first three are the bake's to go on with, as `cells` is.
    Holding(std::uint8_t* cells,std::uint8_t* solid,std::uint8_t* inside,const std::uint8_t* free,const std::uint8_t* drawn,
            const std::int32_t* size,const std::int32_t* cell,std::int32_t row,bool building,bool tips)
        : cells_(cells),solid_(solid),inside_(inside),free_(free),drawn_(drawn),x_(size[0]),y_(size[1]),z_(size[2]),row_(row),
          side_(std::max(cell[0],cell[2])),building_(building),tips_(tips),layer_(static_cast<Index>(x_)*static_cast<Index>(z_)),
          all_(layer_*static_cast<Index>(y_)),mark_(all_,0),steel_(all_,0),narrowed_(all_,0) {
        grid_.size={size[0],size[1],size[2]};
        grid_.cell={cell[0],cell[1],cell[2]};
        grid_.cells.resize(all_);
        grid_.health.resize(all_);
    }

    // Null: all of it is held. Else the reason; `loose`: the model's own cells nothing holds, if it is that.
    const char* Run(List* loose) {
        const char* why="";
        for(int go=0;go<kGoes;++go) {
            const Verdict v=Settle();
            if(v.why==nullptr)return nullptr;
            why=v.why;
            if(v.weak.empty())break;
            if(v.held) {
                if(!Thicken(v.weak) && !Relieve(v.weak))break;
                continue;
            }
            if(Step(v.weak))continue;                       // each only ever adds or stiffens: this ends
            for(const Index i:v.weak)if(solid_[i]!=0)loose->push_back(i);
            if(!loose->empty())return why;
            for(const Index i:v.weak)cells_[i]=Empty(inside_[i]!=0 ? Void::inside : Void::outside);     // furnishing
        }
        return why;
    }
    // The marks of the cells for what is in them now, and what the game says of them.
    Verdict Settle() {
        std::vector<Cell>& c=grid_.cells;
        for(Index i=0;i<all_;++i)c[i]=cells_[i]&static_cast<Cell>(~(kShell|kAnchored));
        bool moved=outside_.empty();                            // most goes change nothing of the outside, and then no hollow
        outside_.resize(all_);
        for(Index i=0;i<all_;++i) {
            const std::uint8_t is=c[i]==Empty(Void::outside) ? 1 : 0;
            moved|=is!=outside_[i];
            outside_[i]=is;
        }
        if(moved)for(const Index i:Hollows(grid_)) { c[i]=Empty(Void::inside);outside_.clear(); }   // had it some: asked again
        const Index foot=std::min(all_,(static_cast<Index>(row_)+1)*layer_);
        for(Index i=0;i<foot;++i)if(IsSolid(c[i]) && (i<layer_ || !IsSolid(c[i-layer_])))c[i]|=kAnchored;
        const auto open=[&](Index i) { return c[i]==Empty(Void::outside); };
        Index i=0;
        for(std::int32_t y=0;y<y_;++y)for(std::int32_t z=0;z<z_;++z)for(std::int32_t x=0;x<x_;++x,++i) {
            grid_.health[i]=IsSolid(c[i]) ? kWhole : std::uint8_t{0};
            if(!IsSolid(c[i]))continue;
            if(x==0 || open(i-1) || x+1==x_ || open(i+1) || z==0 || open(i-Row()) || z+1==z_ || open(i+Row()) || y+1==y_ || open(i+layer_) ||
               ((c[i]&kAnchored)==0 && (y==0 || open(i-layer_))))c[i]|=kShell;
        }
        std::copy(c.begin(),c.end(),cells_);
        return Judge(grid_);
    }
    std::size_t Steel() const { return Still(steel_); }
    std::size_t Narrowed() const { return Still(narrowed_); }

private:
    Index Row() const noexcept { return static_cast<Index>(x_); }
    bool Solid(Index i) const noexcept { return IsSolid(cells_[i]); }
    std::size_t Still(const std::vector<std::uint8_t>& at) const {
        std::size_t n=0;
        for(Index i=0;i<all_;++i)n+=at[i]!=0 && Solid(i);
        return n;
    }
    // f(cell beside i), its six sides.
    template<class F> void Beside(Index i,const F& f) const {
        const Index x=i%Row(),b=i%layer_;
        if(x>0)f(i-1);
        if(x+1<Row())f(i+1);
        if(b>=Row())f(i-Row());
        if(b+Row()<layer_)f(i+Row());
        if(i>=layer_)f(i-layer_);
        if(i+layer_<all_)f(i+layer_);
    }
    // f(cell), i and the 26 round it.
    template<class F> void Around(Index i,const F& f) const {
        const std::int32_t x=static_cast<std::int32_t>(i%Row()),z=static_cast<std::int32_t>(i/Row()%static_cast<Index>(z_)),y=static_cast<std::int32_t>(i/layer_);
        for(std::int32_t v=std::max(0,y-1);v<=std::min(y_-1,y+1);++v)for(std::int32_t w=std::max(0,z-1);w<=std::min(z_-1,z+1);++w)
            for(std::int32_t u=std::max(0,x-1);u<=std::min(x_-1,x+1);++u)
                f((static_cast<Index>(v)*static_cast<Index>(z_)+static_cast<Index>(w))*Row()+static_cast<Index>(u));
    }
    // `from` and what is reached from it through cells that pass `may`, `reach` cells on.
    template<class May> List Grown(const List& from,int reach,const May& may) {
        List out=from;
        for(const Index i:out)mark_[i]=1;
        for(std::size_t next=0;reach>0;--reach) {
            const std::size_t end=out.size();
            for(;next<end;++next)Beside(out[next],[&](Index n) { if(mark_[n]==0 && may(n)) { mark_[n]=1;out.push_back(n); } });
        }
        for(const Index i:out)mark_[i]=0;
        return out;
    }

    bool Step(const List& weak) {
        if(Join() || Bear(weak))return true;
        for(int turn=1;turn<kProps;++turn)if(Prop(weak,turn))return true;
        if(Stiffen(weak) || Beam(weak,building_ ? Material::column : Material::girder))return true;
        for(const bool way:{false,true})for(const int reach:{0,2,6,kSpan})if(Fill(weak,reach,way))return true;
        return tips_ && Beam(weak,Material::girder);
    }

    // What stands apart (no way from face to face leads there from the ground) is joined to it where they are a cell apart, or
    // else two; a corner that only touches a corner too: matter, where the model draws something or nobody gets to.
    bool Join() {
        std::vector<std::uint8_t>& side=side_of_;               // 1: a way leads there from the ground; 2: it does not
        side.assign(all_,0);
        List open;
        for(Index i=0;i<all_;++i)if((cells_[i]&kAnchored)!=0 && Solid(i)) { side[i]=1;open.push_back(i); }
        while(!open.empty()) {
            const Index i=open.back();
            open.pop_back();
            Beside(i,[&](Index n) { if(side[n]==0 && Solid(n)) { side[n]=1;open.push_back(n); } });
        }
        List alone;
        for(Index i=0;i<all_;++i)if(side[i]==0 && Solid(i)) { side[i]=2;alone.push_back(i); }
        if(alone.empty())return false;
        const auto may=[&](Index i) {
            const std::int32_t x=static_cast<std::int32_t>(i%Row()),z=static_cast<std::int32_t>(i/Row()%static_cast<Index>(z_));
            return !Solid(i) && (drawn_[i]!=0 || free_[i]==0) && x>=kMargin && x<x_-kMargin && z>=kMargin && z<z_-kMargin && i<all_-layer_;     // the margin stays empty
        };
        const auto by=[&](Index i,std::uint8_t which) { bool any=false;Beside(i,[&](Index n) { any|=side[n]==which; });return any; };
        List other,seam;                                        // may be matter, beside what stands apart
        for(const Index i:alone)Beside(i,[&](Index n) { if(mark_[n]==0 && may(n)) { mark_[n]=1;other.push_back(n); } });
        for(const Index i:other)mark_[i]=0;
        for(const Index i:other)if(by(i,1))seam.push_back(i);
        if(seam.empty())for(const Index i:other)Beside(i,[&](Index n) { if(may(n) && by(n,1)) { seam.push_back(i);seam.push_back(n); } });
        for(const Index i:seam)cells_[i]=Of(Material::concrete);
        return !seam.empty();
    }
    // What carries floors is no infill: the walls the model has under what hangs, from the ground up to it, bear.
    bool Bear(const List& weak) {
        const auto wall=[&](Index i) { return solid_[i]!=0 && Kind(cells_[i])==Material::masonry && mark_[i]==0; };
        for(const Index i:weak)mark_[i]=1;
        Index top=0;
        bool met=false,any=false;
        for(const Index i:weak)Around(i,[&](Index n) { if(wall(n)) { met=true;top=std::max(top,n/layer_); } });
        if(met)for(Index i=0;i<(top+1)*layer_;++i)if(wall(i)) { cells_[i]=Of(Material::concrete);any=true; }
        for(const Index i:weak)mark_[i]=0;
        return any;
    }
    // A wall no floor reaches in masonry's span is a slab's edge, and so is what of the wall lies between it and the frame.
    bool Stiffen(const List& weak) {
        const auto fill=[&](Index i) { return Kind(cells_[i])==Material::masonry; };
        bool any=false;
        for(const Index i:Grown(weak,kMasonrySpan,fill))if(fill(i)) { cells_[i]=Of(Material::concrete);any=true; }
        return any;
    }
    // What is still loose at the end of a floor's span is steel: a building's beams reach a metre further, a bridge's go from
    // pier to pier; the tips of a ruin's slabs hang on by their bars, further out than a floor goes (`tips`).
    bool Beam(const List& weak,Material steel) {
        bool any=false;
        for(const Index i:weak)if(solid_[i]!=0 && Kind(cells_[i])!=steel && Kind(cells_[i])!=Material::girder) { cells_[i]=Of(steel);steel_[i]=1;any=true; }
        return any;
    }
    // What is loose yet leans on the rest of what the model draws there, round it and round what it hangs on `reach` cells on:
    // a surface in less than half a cell is matter as well; `way`: also where somebody passes by it, which narrows the place.
    bool Fill(const List& weak,int reach,bool way) {
        List from,put;
        for(const Index i:weak)if(solid_[i]!=0)from.push_back(i);
        for(const Index i:Grown(from,reach,[&](Index n) { return solid_[n]!=0; }))Around(i,[&](Index n) {
            if(mark_[n]==0 && drawn_[n]!=0 && !Solid(n) && (way || free_[n]==0) && n<all_-layer_) { mark_[n]=1;put.push_back(n); }
        });
        for(const Index i:put) {
            mark_[i]=0;
            cells_[i]=Of(Material::concrete);
            solid_[i]=1;
            inside_[i]=0;
            narrowed_[i]|=free_[i]!=0 ? 1 : 0;
        }
        return !put.empty();
    }
    // The columns that carry too much one cell wider on every side, from the ground up to there; whether any was.
    bool Thicken(const List& weak) {
        std::vector<std::int32_t> top(layer_,-1);
        for(const Index i:weak)top[i%layer_]=std::max(top[i%layer_],static_cast<std::int32_t>(i/layer_));
        bool changed=false;
        for(std::int32_t z=0;z<z_;++z)for(std::int32_t x=0;x<x_;++x) {
            std::int32_t high=-1;
            for(std::int32_t w=std::max(0,z-1);w<=std::min(z_-1,z+1);++w)for(std::int32_t u=std::max(0,x-1);u<=std::min(x_-1,x+1);++u)high=std::max(high,top[Plan(w,u)]);
            for(std::int32_t y=0;y<=high;++y) {
                const Index i=static_cast<Index>(y)*layer_+Plan(z,x);
                if(inside_[i]==0 && !Solid(i))continue;
                changed|=Kind(cells_[i])!=Material::column;
                cells_[i]=Of(Material::column);
            }
        }
        return changed;
    }
    Index Plan(std::int32_t z,std::int32_t x) const noexcept { return static_cast<Index>(z)*Row()+static_cast<Index>(x); }

    // Of each column of cells how far up from `row_` one may stand from the ground, rooms and matter without a break (one that
    // stops on a floor loads its middle), through a slit too: the empty cells nobody gets to with matter close over and under
    // them, between two roofs, a parapet's foot and the deck. How many cells. And which of them are matter now.
    void Look() {
        clear_.assign(layer_,0);
        was_.assign(cells_,cells_+all_);
        for(Index p=0;p<layer_;++p) {
            Index i=static_cast<Index>(row_)*layer_+p;
            for(std::int32_t y=row_;y<y_ && (inside_[i]!=0 || Solid(i) || (y>row_ && Slit(i)));++y,i+=layer_)++clear_[p];
        }
    }
    bool Slit(Index i) const noexcept {
        const auto gap=[&](Index n) { return !Solid(n) && free_[n]==0 && inside_[n]==0; };
        if(!gap(i))return false;
        const bool over=i+layer_<all_ && (Solid(i+layer_) || (gap(i+layer_) && i+2*layer_<all_ && Solid(i+2*layer_)));
        return over && i>=layer_ && (Solid(i-layer_) || (gap(i-layer_) && i>=2*layer_ && Solid(i-2*layer_)));
    }
    bool Was(Index plan,std::int32_t over) const noexcept { return IsSolid(was_[static_cast<Index>(row_+over)*layer_+plan]); }

    // Something under the cells nothing holds, or near them, down to the ground (`row_` or lower): columns, in the rooms and in
    // what is solid. Whether anything was changed.
    bool Prop(const List& weak,int turn) {
        const std::int32_t pitch=std::max(2,kUnit*4/side_),reach=kUnit*6/side_;       // (Solve lets a slab span 7 m)
        std::vector<std::int32_t> first(layer_,std::numeric_limits<std::int32_t>::max()),last(layer_,-1);
        for(const Index i:weak) {
            const std::int32_t y=static_cast<std::int32_t>(i/layer_);
            first[i%layer_]=std::min(first[i%layer_],y);
            last[i%layer_]=std::max(last[i%layer_],y);
        }
        // the places: on a grid, and wherever none of those is near by any way through what hangs
        std::vector<std::int32_t> steps(layer_,std::numeric_limits<std::int32_t>::max());
        std::vector<std::uint8_t> held(layer_,0);
        List now,after;
        const auto spread=[&] {
            for(const Index p:now)steps[p]=0;
            for(std::int32_t step=1;!now.empty() && step<=pitch;++step) {
                after.clear();
                for(const Index p:now) {
                    const auto go=[&](Index n) { if(last[n]>=0 && steps[n]>step) { steps[n]=step;after.push_back(n); } };
                    if(p%Row()>0)go(p-1);
                    if(p%Row()+1<Row())go(p+1);
                    if(p>=Row())go(p-Row());
                    if(p+Row()<layer_)go(p+Row());
                }
                now.swap(after);
            }
            now.clear();
        };
        for(std::int32_t z=kMargin+turn%pitch;z<z_;z+=pitch)for(std::int32_t x=kMargin+turn%pitch;x<x_;x+=pitch) {
            const Index p=Plan(z,x);
            if(last[p]>=0) { held[p]=1;now.push_back(p); }
        }
        spread();
        for(Index p=0;p<layer_;++p)if(last[p]>=0 && steps[p]==std::numeric_limits<std::int32_t>::max()) {
            held[p]=1;
            now.push_back(p);
            spread();
        }
        Look();
        bool changed=false;
        for(std::int32_t z=0;z<z_;++z)for(std::int32_t x=0;x<x_;++x) {
            const Index p=Plan(z,x);
            if(held[p]==0 || last[p]<row_)continue;
            const std::int32_t low=std::max(0,first[p]-row_-1),high=last[p]-row_;
            if(clear_[p]>high) { changed|=Column(p,high);continue; }
            // not here: the nearest place whose column meets a floor there
            std::int64_t best=std::numeric_limits<std::int64_t>::max();
            Index at=0;
            std::int32_t top=0;
            for(std::int32_t w=std::max(0,z-reach);w<=std::min(z_-1,z+reach);++w)for(std::int32_t u=std::max(0,x-reach);u<=std::min(x_-1,x+reach);++u) {
                const std::int64_t away=std::int64_t{w-z}*(w-z)+std::int64_t{u-x}*(u-x);
                if(away>=best)continue;
                const Index q=Plan(w,u);
                for(std::int32_t t=std::min(high,clear_[q]-1);t>=low;--t)if(Was(q,t)) { best=away;at=q;top=t;break; }
            }
            if(best!=std::numeric_limits<std::int64_t>::max())changed|=Column(at,top);
        }
        return changed;
    }
    // A column up to `last` over `row_`, down as far as it goes; whether there was none.
    bool Column(Index plan,std::int32_t last) {
        std::int32_t low=row_;
        const auto at=[&](std::int32_t y) { return static_cast<Index>(y)*layer_+plan; };
        while(low>0 && (inside_[at(low-1)]!=0 || Solid(at(low-1))))--low;
        bool fresh=false;
        for(std::int32_t y=low;y<=row_+last;++y)fresh|=Kind(cells_[at(y)])!=Material::column;
        if(fresh)for(std::int32_t y=low;y<=row_+last;++y)cells_[at(y)]=Of(Material::column);
        return fresh;
    }
    // Where a column is as wide as it can be and still carries too much (a pier of a shop's front): four more round it, in the
    // rooms, 4 m away or about that, as high as they go. Whether there was room for one.
    bool Relieve(const List& weak) {
        Look();
        std::vector<std::int32_t> high(layer_,0);
        for(Index p=0;p<layer_;++p)for(std::int32_t t=clear_[p]-1;t>0 && high[p]==0;--t)if(Was(p,t))high[p]=t;
        std::vector<std::uint8_t> may(layer_,0);
        for(std::int32_t z=0;z<z_;++z)for(std::int32_t x=0;x<x_;++x) {
            const Index p=Plan(z,x);
            may[p]=high[p]>1;
            if(may[p]==0 || z==0 || x==0 || z+1==z_ || x+1==x_)continue;
            for(std::int32_t w=z-1;w<=z+1;++w)for(std::int32_t u=x-1;u<=x+1;++u)
                if(Kind(cells_[static_cast<Index>(row_)*layer_+Plan(w,u)])==Material::column)may[p]=0;
        }
        List at;
        for(const Index i:weak)at.push_back(i%layer_);
        std::sort(at.begin(),at.end());
        at.erase(std::unique(at.begin(),at.end()),at.end());
        const std::int32_t want=kUnit*4/side_,reach=kUnit*6/side_;
        bool changed=false;
        for(const Index p:at) {
            const std::int32_t z=static_cast<std::int32_t>(p/Row()),x=static_cast<std::int32_t>(p%Row());
            for(const auto [sz,sx]:{std::pair{-1,-1},std::pair{-1,1},std::pair{1,-1},std::pair{1,1}}) {
                std::int32_t best=std::numeric_limits<std::int32_t>::max(),w=0,u=0;
                for(std::int32_t dz=0;dz<=reach;++dz)for(std::int32_t dx=0;dx<=reach-dz;++dx) {
                    const std::int32_t a=z+sz*dz,b=x+sx*dx,off=std::abs(dz+dx-want);
                    if(dz+dx>1 && off<best && a>=0 && a<z_ && b>=0 && b<x_ && may[Plan(a,b)]!=0) { best=off;w=a;u=b; }
                }
                if(best==std::numeric_limits<std::int32_t>::max())continue;
                changed|=Column(Plan(w,u),high[Plan(w,u)]);
                for(std::int32_t a=std::max(0,w-1);a<=std::min(z_-1,w+1);++a)for(std::int32_t b=std::max(0,u-1);b<=std::min(x_-1,u+1);++b)may[Plan(a,b)]=0;
            }
        }
        return changed;
    }

    std::uint8_t *cells_,*solid_,*inside_;
    const std::uint8_t *free_,*drawn_;
    std::int32_t x_,y_,z_,row_,side_;
    bool building_,tips_;
    Index layer_,all_;
    std::vector<std::uint8_t> mark_,steel_,narrowed_,side_of_,was_;     // mark_: none between two rules
    std::vector<std::uint8_t> outside_;                     // the outside's cells, last known to have no hollow
    std::vector<std::int32_t> clear_;
    Grid grid_;
};

}  // namespace
}  // namespace voxelbake

// All of them by cell, x fastest, then z, then y (`size`: x y z; `cell`: a cell's sides, 1/256 m); see Holding. `row`: the last one
// that may stand on the ground. 1: all of it is held, `cells` are what the game takes, marks and all; 0: it is not, `why` (64
// bytes) says what; `loose`: 1 for the model's own cells nothing holds, if it is that (*some: how many). `tips`: for a building,
// what is loose at last is a girder's steel. `steel`, `narrowed`:
// how many cells were made steel at a floor's end, or put where somebody passes. -1: no memory.
extern "C" __declspec(dllexport) int edf6_voxel_hold(std::uint8_t* cells,std::uint8_t* solid,std::uint8_t* inside,const std::uint8_t* free,const std::uint8_t* drawn,
                                                     const std::int32_t* size,const std::int32_t* cell,std::int32_t row,int building,int tips,
                                                     std::uint8_t* loose,std::size_t* some,std::size_t* steel,std::size_t* narrowed,char* why) {
    *some=*steel=*narrowed=0;
    why[0]=0;
    try {
        voxelbake::Holding h(cells,solid,inside,free,drawn,size,cell,row,building!=0,tips!=0);
        std::vector<std::uint32_t> hangs;
        const char* reason=h.Run(&hangs);
        for(const std::uint32_t i:hangs)loose[i]=1;
        *some=hangs.size();
        *steel=h.Steel();
        *narrowed=h.Narrowed();
        if(reason!=nullptr)strncpy_s(why,64,reason,_TRUNCATE);
        return reason==nullptr ? 1 : 0;
    } catch(const std::bad_alloc&) { return -1; }
}
// The marks of a grid the bake is at, and what the game says of it (the reference's, a go at a time). `cells` get: the hollows
// nobody gets into said to be inside (voxel_source.h Hollows), what stands on the ground in the rows up to `row` anchored, the
// shell (kShell). Then as edf6_voxel_sound.
extern "C" __declspec(dllexport) int edf6_voxel_settle(std::uint8_t* cells,const std::int32_t* size,const std::int32_t* cell,std::int32_t row,
                                                       std::uint32_t* weak,std::size_t cap,std::size_t* count,int* held,char* why) {
    *count=0;
    *held=0;
    why[0]=0;
    try {
        voxelbake::Holding h(cells,nullptr,nullptr,nullptr,nullptr,size,cell,row,true,false);
        const voxelbake::Verdict v=h.Settle();
        std::copy_n(v.weak.begin(),std::min(cap,v.weak.size()),weak);
        *count=v.weak.size();
        *held=v.held ? 1 : 0;
        if(v.why!=nullptr)strncpy_s(why,64,v.why,_TRUNCATE);
        return v.why==nullptr ? 1 : 0;
    } catch(const std::bad_alloc&) { return -1; }
}
