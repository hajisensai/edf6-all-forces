// Voxel buildings: the forms of a building's cells from the surfaces of its model (voxel_forms.h; docs/plan-2026-12-22-voxel-
// buildings.md §6.4).
//
// Each cell a surface is in is divided where the surfaces lie, by up to kCuts planes a side; the pieces are then air or matter
// as a whole. Lengths are from the grid's origin; a piece's middle is a whole number of halves, so tests take twice the length.
#include "voxel_forms.h"
#include "voxel_core.h"
#include "voxel_core_detail.h"
#include <algorithm>
#include <unordered_set>
#include <cstdint>
#include <initializer_list>
#include <intrin.h>
#include <iterator>
#include <map>
#include <utility>

namespace crew::voxel {
namespace {

using Vec=std::array<std::int64_t,3>;
using At3=std::array<std::int32_t,3>;

constexpr std::int32_t kFarthest=1<<18;         // products of three lengths then fit
constexpr std::size_t kCuts=10,kPieces=kCuts+1; // planes across a cell, by an axis
constexpr std::int32_t kFlat=6;                 // a surface that drifts less than this within a cell lies along the axes
constexpr std::int32_t kSlack=2;                // a piece a surface only touches is not cut by it (rounding)
constexpr std::uint8_t kAir=1,kCut=4,kFull=8,kBack=16;  // reached past every surface | on a surface that lies askew | in the
                                                        // end: matter | behind a face
constexpr std::uint8_t kSolid=32,kRoom=64;              // of a solid cell | of the inside's
constexpr std::int32_t kSlim=12;                // what is no wider and no higher than that is a box, however it lies
constexpr std::int32_t kBar=25;                 // and what lies along the axes and is no wider and no higher than that: a bar of a rail
constexpr std::int64_t kBy=20;                  // a surface no further than that from some matter is met there

Vec Minus(const Vec& a,const Vec& b) noexcept { return {a[0]-b[0],a[1]-b[1],a[2]-b[2]}; }
Vec Cross(const Vec& a,const Vec& b) noexcept { return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]}; }
std::int64_t Dot(const Vec& a,const Vec& b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
std::int64_t Size(std::int64_t v) noexcept { return v<0 ? -v : v; }

// How closely the surfaces are followed. The first is for all; where a chunk of it takes too long to make (voxel_core.h
// kMakingMost: rocks, stacks of containers) the next, all of the building. What each comes to is held to the same measure
// (tools/voxel_check.py).
struct Detail {
    std::int32_t step,broad;                    // the steps along what lies askew one way, both ways
    std::int32_t even;                          // surfaces within so much of a plane are one plate
    std::int64_t nook;                          // that much more than they (twice its area) may a plate cover
    bool shown;                                 // the boxes nobody sees while the building is whole: the largest of a cell alone
    std::int32_t relief;                        // surfaces along the axes no further apart than that are one (corrugations)
    std::int32_t apart;                         // the least between two planes a cell is divided by
};
constexpr Detail kDetails[]{
    {kUnit/4,kUnit/2,6,128,false,0,kSheet},
    {kUnit/2,kUnit/2,8,128,true,0,kSheet},
    {kUnit,kUnit,16,2048,true,0,kSheet},
    {kUnit/2,kUnit/2,8,128,true,16,4},
};

struct Face {
    std::array<Vec,3> at;
    Vec normal,low,high;
    std::size_t axis;                           // the one it lies most across
};

// Whether a triangle meets a closed box, for one triangle and many boxes: the separating axes (the box's three, the plane, the
// edges' nine crossings, each across two of the three).
class Meeting {
public:
    explicit Meeting(const Face& f) noexcept : f_(f) {
        const std::int64_t at=Dot(f.normal,f.at[0]);
        plane_=at;
        for(std::size_t e=0;e<3;++e) {
            const Vec d=Minus(f.at[(e+1)%3],f.at[e]);
            for(std::size_t k=0;k<3;++k) {              // the one with nothing along k
                const std::size_t b=(k+1)%3,c=(k+2)%3;
                if(d[b]==0 || d[c]==0)continue;         // it is one of the box's
                Side& s=sides_[count_++];
                s.k=k;s.b=d[c];s.c=-d[b];
                const std::int64_t one=s.b*f.at[e][b]+s.c*f.at[e][c],other=s.b*f.at[(e+2)%3][b]+s.c*f.at[(e+2)%3][c];    // the edge's ends are one
                s.low=std::min(one,other);s.high=std::max(one,other);
            }
        }
    }
    bool operator()(const Vec& low,const Vec& high) const noexcept {
        for(std::size_t k=0;k<3;++k)if(f_.high[k]<low[k] || f_.low[k]>high[k])return false;
        std::int64_t from=0,to=0;
        for(std::size_t k=0;k<3;++k) {
            const std::int64_t n=f_.normal[k];
            from+=n*(n>0 ? low[k] : high[k]);
            to+=n*(n>0 ? high[k] : low[k]);
        }
        if(plane_<from || plane_>to)return false;
        for(std::size_t i=0;i<count_;++i) {
            const Side& s=sides_[i];
            const std::size_t b=s.k==2 ? 0 : s.k+1,c=s.k==0 ? 2 : s.k-1;
            if(s.high<s.b*(s.b>0 ? low[b] : high[b])+s.c*(s.c>0 ? low[c] : high[c]))return false;
            if(s.low>s.b*(s.b>0 ? high[b] : low[b])+s.c*(s.c>0 ? high[c] : low[c]))return false;
        }
        return true;
    }
private:
    struct Side { std::size_t k;std::int64_t b,c,low,high; };
    const Face& f_;
    std::int64_t plane_;
    std::size_t count_=0;
    std::array<Side,9> sides_;
};

// Whether a way along `axis` from `from` to `to` at (u, v), the next two axes', passes through the triangle; all doubled.
// One along the triangle's plane does not.
bool Stops(const Face& f,std::size_t axis,std::int64_t u,std::int64_t v,std::int64_t from,std::int64_t to) noexcept {
    const std::size_t b=(axis+1)%3,c=(axis+2)%3;
    if(f.normal[axis]==0 || 2*f.low[b]>u || 2*f.high[b]<u || 2*f.low[c]>v || 2*f.high[c]<v || 2*f.low[axis]>to || 2*f.high[axis]<from)return false;
    bool left=false,right=false;
    for(std::size_t e=0;e<3;++e) {
        const Vec &p=f.at[e],&q=f.at[(e+1)%3];
        const std::int64_t side=(q[b]-p[b])*(v-2*p[c])-(q[c]-p[c])*(u-2*p[b]);
        left|=side>0;
        right|=side<0;
    }
    if(left && right)return false;
    const std::int64_t n=f.normal[axis],at=2*Dot(f.normal,f.at[0])-f.normal[b]*u-f.normal[c]*v;
    return n>0 ? from*n<=at && at<=to*n : from*n>=at && at>=to*n;
}
// Where it does (not doubled), rounded down.
std::int32_t Where(const Face& f,std::size_t axis,std::int64_t u,std::int64_t v) noexcept {
    const std::int64_t n=f.normal[axis],at=2*Dot(f.normal,f.at[0])-f.normal[(axis+1)%3]*u-f.normal[(axis+2)%3]*v;
    return static_cast<std::int32_t>(n>0 ? detail::FloorDiv(at,2*n) : detail::FloorDiv(-at,-2*n));
}

// What of a triangle is in a box, in 1/kFine of a length; no corners: nothing is.
constexpr std::int64_t kFine=16;
struct Clip {
    std::array<Vec,12> at;                      // a plane adds one corner at the most
    std::size_t count=3;
    Clip(const Face& f,const Vec& low,const Vec& high) noexcept {
        for(std::size_t i=0;i<3;++i)for(std::size_t k=0;k<3;++k)at[i][k]=f.at[i][k]*kFine;
        std::array<Vec,12> was;
        for(std::size_t a=0;a<3 && count!=0;++a)for(const bool up:{false,true}) {
            const std::int64_t edge=(up ? high[a] : low[a])*kFine;
            if(up ? f.high[a]<=high[a] : f.low[a]>=low[a])continue;
            const auto in=[&](const Vec& p) noexcept { return up ? p[a]<=edge : p[a]>=edge; };
            std::copy(at.begin(),at.begin()+static_cast<std::ptrdiff_t>(count),was.begin());
            const std::size_t n=count;
            count=0;
            for(std::size_t i=0;i<n;++i) {
                const Vec &p=was[i],&q=was[i+1==n ? 0 : i+1];
                if(in(p))at[count++]=p;
                if(in(p)==in(q))continue;
                Vec cross;
                for(std::size_t k=0;k<3;++k)cross[k]=k==a ? edge : p[k]+(q[k]-p[k])*(edge-p[a])/(q[a]-p[a]);
                at[count++]=cross;
            }
        }
    }
};
// Its bounds; false: nothing is.
bool Within(const Face& f,const Vec& low,const Vec& high,std::array<std::int64_t,6>* out) noexcept {
    const Clip clip(f,low,high);
    if(clip.count==0)return false;
    for(std::size_t k=0;k<3;++k) {
        std::int64_t from=clip.at[0][k],to=from;
        for(std::size_t i=1;i<clip.count;++i){from=std::min(from,clip.at[i][k]);to=std::max(to,clip.at[i][k]);}
        (*out)[k]=std::min((*out)[k],detail::FloorDiv(from,kFine));
        (*out)[k+3]=std::max((*out)[k+3],detail::FloorDiv(to+kFine-1,kFine));
    }
    return true;
}

constexpr std::array<std::int64_t,6> kNothing{1ll<<40,1ll<<40,1ll<<40,-(1ll<<40),-(1ll<<40),-(1ll<<40)};
// To a sheet's thickness at least; downwards, so that nobody stands higher.
void Thicken(std::array<std::int64_t,6>* box) noexcept {
    for(std::size_t a=0;a<3;++a)if(const std::int64_t lack=kSheet-((*box)[a+3]-(*box)[a]);lack>0) {
        const std::int64_t up=a==1 ? 0 : lack/2;
        (*box)[a]-=lack-up;
        (*box)[a+3]+=up;
    }
}

struct Divided {                                // a cell a surface is in
    std::uint32_t cell=0,first=0;               // its first piece
    std::uint8_t count[3]{};                    // pieces a side
    bool solid=false,own=false,room=false;      // room: of the inside; what of it no air reaches is empty all the same
    std::int16_t cuts[3][kPieces+1]{};          // from its low corner; both its sides are among them

    std::size_t Pieces() const noexcept { return std::size_t{count[0]}*count[1]*count[2]; }
    std::size_t Index(const At3& p) const noexcept {
        return first+(static_cast<std::size_t>(p[1])*count[2]+static_cast<std::size_t>(p[2]))*count[0]+static_cast<std::size_t>(p[0]);
    }
    At3 Place(std::size_t i) const noexcept {
        const auto n=static_cast<std::int32_t>(i-first);
        return {n%count[0],n/(count[0]*count[2]),n/count[0]%count[2]};
    }
};

using Box6=std::array<std::int16_t,6>;          // a Part to be sorted
constexpr std::uint32_t kNone=UINT32_MAX;
struct Link {                                   // two pieces side by side, the second further along the axis
    std::uint32_t one,other,face;               // a surface between their middles, or none
    std::uint8_t axis,way;                      // 1: some face there looks up the axis; 2: down it
    bool second;                                // the face is one of the second's cell
};
struct Side { std::uint32_t piece,face;std::uint8_t axis;bool up,air; };   // a piece at a cell that is not divided: air's, or a room's
struct Bounds { std::int32_t low[3],high[3];std::uint32_t across; };       // of a face, doubled; the axes a way along may pass it

using Row=std::array<std::int16_t,27>;          // of a plate: axis, corners, depth, the corners
struct Own { std::uint32_t cell=0;bool bare=false;std::vector<Box6> parts;std::vector<Row> plates; };       // what is not just a whole cell

// What voxel_forms.h FormsOf `known` is about: the detail it came to; cells one sees that have no surface (bare_); pieces that one sees
// (Seen); of the faces cell by cell (in_) those with nothing to meet by them (Complete); all in order.
struct Known { std::uint8_t detail=0;std::vector<std::uint32_t> bare,seen,lacks;std::uint64_t hash=0; };

// What is found out anew for each detail.
struct Work {
    std::vector<std::uint32_t> of_;
    std::vector<std::pair<std::int32_t,std::int64_t>> wide_[3];     // Divide's: where a surface lies, how much of it
    std::vector<std::int32_t> steps_[3],ends_[3];
    std::vector<Link> links_;                               // by the first one's cell of divided_
    std::vector<Side> sides_;
    std::vector<std::size_t> linkAt_,sideAt_;
    std::vector<Divided> divided_;
    std::vector<std::uint8_t> state_;
    std::uint32_t pieces_=0;
    static constexpr int kUnknown=2,kNeither=3;
    bool bars_=false;                                       // Slim: of bars too (Complete)
    int side_=kUnknown;                                     // which way the faces look (Backs)
    std::vector<Own> own_;
    std::vector<bool> met_;                                 // by piece
    std::vector<std::pair<std::uint32_t,std::uint32_t>> drawn_;     // a cell, a face with air on both sides: a sheet
    std::vector<bool> shown_;                               // by piece
    std::vector<bool> plated_;                              // as in_: a plate is there
    std::vector<std::pair<std::uint32_t,std::array<std::int16_t,27>>> plates_;     // by the cell they are given to
    std::vector<std::pair<std::uint32_t,Box6>> more_;       // parts by the cell they are given to
    std::vector<std::uint32_t> seen_,lacks_;                // Known's
};

class Maker : private Work {
public:
    Maker(const Grid& grid,const Matter* matter,const Detail& detail) : grid_(grid),matter_(matter),detail_(&detail),cell_{grid.cell.x,grid.cell.y,grid.cell.z},
        size_{grid.size.x,grid.size.y,grid.size.z} {}

    bool Take(const std::vector<Triangle>& triangles) {
        for(const Triangle& t:detail_->relief!=0 ? Evened(triangles,detail_->relief) : triangles) {
            Face f;
            for(std::size_t k=0;k<3;++k) {
                f.at[k]={std::int64_t{t[k].x}-grid_.origin.x,std::int64_t{t[k].y}-grid_.origin.y,std::int64_t{t[k].z}-grid_.origin.z};
                for(const std::int64_t v:f.at[k])if(Size(v)>kFarthest)return false;
            }
            f.normal=Cross(Minus(f.at[1],f.at[0]),Minus(f.at[2],f.at[0]));
            if(f.normal==Vec{})continue;
            for(std::size_t k=0;k<3;++k) {
                f.low[k]=std::min({f.at[0][k],f.at[1][k],f.at[2][k]});
                f.high[k]=std::max({f.at[0][k],f.at[1][k],f.at[2][k]});
            }
            f.axis=0;
            for(std::size_t k=1;k<3;++k)if(Size(f.normal[k])>Size(f.normal[f.axis]))f.axis=k;
            faces_.push_back(f);
        }
        return true;
    }

    // Of what is known already (`from`), or found out. After one that came to nothing, with the next detail: what one sees from outside is
    // the same as long as the surfaces are where they were.
    std::shared_ptr<const Forms> Make(const Known* from=nullptr) {
        known_=from;
        open_.clear();looked_.clear();
        std::vector<Pieces> before;
        std::vector<std::vector<bool>> stood;
        for(int round=0;;++round) {                 // each time with less of what stands in sight with nothing drawn near
            std::shared_ptr<const Forms> forms=Once(from);
            if(forms==nullptr || from!=nullptr)return forms;
            Grid whole=grid_;
            whole.formsAt={};
            whole.formsHash=forms->hash;
            whole.forms=forms;
            bool found=again_;                      // Connect did not know of a cell that Strip found
            again_=false;
            const Int3 many=grid_.Chunks();
            const auto count=static_cast<std::uint32_t>(CellCount(many));
            std::vector<Pieces> all(count);
            for(std::uint32_t c=0;c<count;++c)              // in the time there is for a chunk, or there are none
                if(!Solids(whole,static_cast<ChunkId>(c),all[c]) || MakingOf(all[c])>kMakingMost)return nullptr;
            if(matter_!=nullptr || round==kRounds)return forms;
            if(outside_.empty())Outside();
            // Where neither the boxes nor what stands is other than the time before, nor beside there, there is nothing new to find.
            std::vector<std::vector<bool>> stand(count);
            for(std::uint32_t i=0;i<grid_.cells.size();++i) {
                const At3 at=Cell(i);
                std::vector<bool>& of=stand[ChunkOf(many,{at[0]/kChunk,at[1]/kChunk,at[2]/kChunk})];
                const Divided* const d=Of(i);
                if(d==nullptr)of.push_back(Stands(i,kNone)); else for(std::uint32_t p=d->first;p<d->first+d->Pieces();++p)of.push_back(Stands(i,p));
            }
            std::vector<bool> stirred(count,round==0);
            if(round>0)for(std::uint32_t c=0;c<count;++c)if(!Same(all[c],before[c]) || stand[c]!=stood[c]) {
                const Int3 at=ChunkAt(many,static_cast<ChunkId>(c));
                for(int k=0;k<27;++k) {
                    const Int3 n{at.x+k%3-1,at.y+k/9-1,at.z+k/3%3-1};
                    if(n.x>=0 && n.y>=0 && n.z>=0 && n.x<many.x && n.y<many.y && n.z<many.z)stirred[ChunkOf(many,n)]=true;
                }
            }
            for(std::uint32_t c=0;c<count;++c)if(stirred[c])found|=Undrawn(all[c]);
            if(!found)return forms;
            before=std::move(all);stood=std::move(stand);
        }
    }
    static bool Same(const Pieces& p,const Pieces& q) noexcept {
        return std::equal(p.bricks.begin(),p.bricks.end(),q.bricks.begin(),q.bricks.end(),[](const Brick& a,const Brick& b) { return a.low==b.low && a.high==b.high; });
    }
    std::shared_ptr<const Forms> Once(const Known* from) {
        static_cast<Work&>(*this)=Work{};
        if(begin_.empty()) {
            List();
            if(from!=nullptr) {
                bare_.assign(grid_.cells.size(),false);
                for(const std::uint32_t i:from->bare){if(i>=bare_.size())return nullptr;bare_[i]=true;}
            } else if(matter_==nullptr)Bare();
        }
        Divide();
        if(known_!=nullptr && ((!known_->seen.empty() && known_->seen.back()>=pieces_) || (!known_->lacks.empty() && known_->lacks.back()>=in_.size())))return nullptr;
        const std::vector<std::uint8_t> state=state_;    // Collect takes it apart
        Collect();
        state_=state;
        Complete();
        std::shared_ptr<const Forms> forms=Write();
        return from==nullptr || forms->hash==from->hash ? forms : nullptr;
    }
    void Next(const Detail& detail) noexcept { detail_=&detail; }
    Known Found(std::uint8_t detail,std::uint64_t hash) {
        Known k;
        k.detail=detail;k.hash=hash;
        for(std::uint32_t i=0;i<bare_.size();++i)if(bare_[i])k.bare.push_back(i);
        std::sort(seen_.begin(),seen_.end());
        k.seen=std::move(seen_);k.lacks=std::move(lacks_);
        return k;
    }

private:
    // The corners moved along each axis: the surfaces across it that lie within `relief` of each other and look the same way are
    // one, beginning with the widest: where, as the cells are divided (Divide), no more than kSheet off any of them, most of them
    // are off the least. (The two sides of a rod look apart: it stays.)
    std::vector<Triangle> Evened(std::vector<Triangle> all,std::int32_t relief) const {
        for(int a=0;a<3;++a) {
            const std::int32_t side=cell_[static_cast<std::size_t>(a)],origin=a==0 ? grid_.origin.x : a==1 ? grid_.origin.y : grid_.origin.z;
            const auto made=[&](std::int32_t from) {
                const std::int32_t in=from-origin-side*static_cast<std::int32_t>(detail::FloorDiv(from-origin,side));
                return from-in+Cut(in,side);
            };
            const auto of=[a](Int3& p) -> std::int32_t& { return a==0 ? p.x : a==1 ? p.y : p.z; };
            struct Much { std::int64_t area=0;bool up=false,down=false; };  // surface that lies there, doubled
            std::map<std::int32_t,Much> lies;
            for(Triangle& t:all) {
                const Vec e{t[1].x-t[0].x,t[1].y-t[0].y,t[1].z-t[0].z},f{t[2].x-t[0].x,t[2].y-t[0].y,t[2].z-t[0].z};
                const Vec n=Cross(e,f);
                const bool flat=of(t[0])==of(t[1]) && of(t[1])==of(t[2]);
                for(Int3& p:t) {
                    Much& much=lies[of(p)];
                    const std::int64_t area=flat ? n[static_cast<std::size_t>(a)] : 0;
                    much.area+=Size(area);
                    much.up|=area>0;
                    much.down|=area<0;
                }
            }
            std::vector<std::pair<std::int64_t,std::int32_t>> order;
            for(const auto& [at,much]:lies)order.emplace_back(-much.area,at);
            std::sort(order.begin(),order.end());
            std::map<std::int32_t,std::int32_t> to;
            for(const auto& [much,at]:order) {
                if(to.count(at)!=0)continue;
                auto first=lies.find(at),last=first;
                Much ways=first->second;
                const auto apart=[&](const Much& m) { return (m.up || ways.up) && (m.down || ways.down); };
                for(;;) {                       // the nearer neighbour, as long as there is one
                    const auto before=first==lies.begin() || to.count(std::prev(first)->first)!=0 ? lies.end() : std::prev(first);
                    const auto after=std::next(last)==lies.end() || to.count(std::next(last)->first)!=0 ? lies.end() : std::next(last);
                    const std::int32_t down=before==lies.end() || apart(before->second) ? relief+1 : last->first-before->first;
                    const std::int32_t up=after==lies.end() || apart(after->second) ? relief+1 : after->first-first->first;
                    if(std::min(down,up)>relief)break;
                    if(down<=up)first=before; else last=after;
                    const Much& next=(down<=up ? first : last)->second;
                    ways.up|=next.up;ways.down|=next.down;
                }
                std::int32_t place=at;
                std::pair<std::int64_t,std::int64_t> least{INT64_MAX,0};
                for(std::int32_t p=first->first;p<=last->first;++p) {
                    const std::int32_t is=made(p);
                    std::pair<std::int64_t,std::int64_t> off{std::max({kSheet,std::abs(is-first->first),std::abs(is-last->first)}),0};
                    for(auto i=first;i!=std::next(last);++i)off.second+=i->second.area*std::abs(is-i->first);
                    if(off<least){least=off;place=p;}
                }
                for(auto i=first;i!=std::next(last);++i)to[i->first]=place;
            }
            for(Triangle& t:all)for(Int3& p:t)of(p)=to[of(p)];
        }
        return all;
    }
    // Where a cell is cut for a surface so far in, which may be too near to its side: there, or at the least that may be cut off,
    // whichever is nearer.
    std::int32_t Cut(std::int32_t in,std::int32_t side) const noexcept {
        const std::int32_t least=detail_->apart;
        return in<least ? (2*in<=least ? 0 : least) : in>side-least ? (2*(side-in)<=least ? side : side-least) : in;
    }
    void Divide() {
        for(std::uint32_t i=0;i<grid_.cells.size();++i)if(begin_[i]!=begin_[i+1] || (!IsSolid(grid_.cells[i]) && VoidOf(grid_.cells[i])!=Void::outside))Divide(i);
        state_.assign(pieces_,0);
        for(const Divided& d:divided_)Mark(d);
        Connect();
        if(matter_!=nullptr)Ask(); else {
            Flood();
            if(Backs()) {
                for(std::uint8_t& s:state_)s&=static_cast<std::uint8_t>(~kAir);
                Flood();
            }
            Seen();
        }
        Settle();
        plated_.assign(in_.size(),false);
        Reach();
        for(const Divided& d:divided_)Askew(d);
        Sheets();
        LayDrawn();
    }
    // How far one sees in from outside, straight along an axis (not from below), kRays by kRays ways a cell: by cell and direction,
    // which of them get to it. The solid cells without a surface where any does: nothing is drawn there, so
    // nothing may stand in the way there either.
    static constexpr std::int64_t kRays=3;
    static constexpr int kWays=5;                       // x down, x up, y down, z down, z up: where they go
    static constexpr std::array<std::pair<std::size_t,bool>,kWays> kDirections{{{0,false},{0,true},{1,false},{2,false},{2,true}}};
    void Bare() {
        bare_.assign(grid_.cells.size(),false);
        reached_.assign(grid_.cells.size(),0);
        for(int way=0;way<kWays;++way) {
            const auto [a,up]=kDirections[static_cast<std::size_t>(way)];
            const std::size_t b=(a+1)%3,c=(a+2)%3;
            At3 at;
            for(at[b]=0;at[b]<size_[b];++at[b])for(at[c]=0;at[c]<size_[c];++at[c]) {
                std::uint64_t live=(1u<<kRays*kRays)-1;         // the ways not stopped yet
                for(std::int32_t k=0;k<size_[a] && live!=0;++k) {
                    at[a]=up ? k : size_[a]-1-k;
                    const std::uint32_t i=Number(at);
                    reached_[i]|=live<<(way*kRays*kRays);
                    if(begin_[i]!=begin_[i+1])for(std::int64_t r=0;r<kRays*kRays;++r) {
                        if((live>>r&1)==0)continue;
                        const std::int64_t u=2*at[b]*cell_[b]+cell_[b]*(2*(r%kRays)+1)/kRays,v=2*at[c]*cell_[c]+cell_[c]*(2*(r/kRays)+1)/kRays;
                        if(On(i,a,u,v,std::int64_t{2}*at[a]*cell_[a],std::int64_t{2}*(at[a]+1)*cell_[a])!=nullptr)live&=~(std::uint64_t{1}<<r);
                    }
                }
            }
        }
        // And beside the open air itself, with a way there that nothing drawn is in: whoever is there sees it.
        const auto aired=[&](std::uint32_t i) {
            const At3 c=Cell(i);
            for(std::size_t a=0;a<3;++a)for(const std::int32_t by:{-1,1}) {
                At3 n=c;
                n[a]+=by;
                if(!In(n))continue;
                const std::uint32_t k=Number(n);
                if(grid_.cells[k]!=Empty(Void::outside))continue;
                if(begin_[k]==begin_[k+1])return true;
                const std::size_t b=(a+1)%3,e=(a+2)%3;
                for(std::int64_t r=0;r<kRays*kRays;++r) {
                    const std::int64_t u=2*n[b]*cell_[b]+cell_[b]*(2*(r%kRays)+1)/kRays,v=2*n[e]*cell_[e]+cell_[e]*(2*(r/kRays)+1)/kRays;
                    if(On(k,a,u,v,std::int64_t{2}*n[a]*cell_[a],std::int64_t{2}*(n[a]+1)*cell_[a])==nullptr)return true;
                }
            }
            return false;
        };
        for(std::uint32_t i=0;i<grid_.cells.size();++i)bare_[i]=begin_[i]==begin_[i+1] && IsSolid(grid_.cells[i]) && (reached_[i]!=0 || aired(i));
        Clear();
        Lit();
        // and those one sees at a slant alone, over a parapet or past a jamb: from sixteen places a side, some of them near its edges.
        const auto hidden=[&](std::uint32_t i) { return begin_[i]==begin_[i+1] && IsSolid(grid_.cells[i]) && !bare_[i]; };
        std::vector<std::uint32_t> left;                // first in, first out: each, and again those beside one that is bare now
        for(std::uint32_t i=0;i<grid_.cells.size();++i)if(hidden(i))left.push_back(i);
        const auto dark=[&](std::uint32_t i) { return begin_[i]==begin_[i+1] && ways_[i]==0; };
        const auto shows=[&](const At3& c) {
            for(int way=0;way<kWays;++way) {
                const auto [a,down]=kDirections[static_cast<std::size_t>(way)];         // on the side it is seen from
                At3 next=c;
                next[a]+=down ? -1 : 1;
                if(!In(next) || hidden(Number(next)) || dark(Number(next)))continue;
                const std::size_t e=(a+1)%3,f=(a+2)%3;
                for(std::size_t q=0;q<16;++q) {
                    static constexpr std::int64_t kIn[4]{6,10,1,15};       // sixteenths
                    Vec at;
                    at[a]=std::int64_t{2}*(c[a]+(down ? 0 : 1))*cell_[a]+(down ? -1 : 1);
                    at[e]=std::int64_t{2}*c[e]*cell_[e]+cell_[e]*kIn[q%4]/8;
                    at[f]=std::int64_t{2}*c[f]*cell_[f]+cell_[f]*kIn[q/4]/8;
                    if(Open(ways_[Number(c)],at,a,down ? -1 : 1))return true;
                }
            }
            return false;
        };
        for(std::size_t n=0;n<left.size();++n) {
            const At3 c=Cell(left[n]);
            if(!hidden(left[n]) || !shows(c))continue;
            bare_[left[n]]=true;
            for(std::size_t a=0;a<3;++a)for(const std::int32_t by:{-1,1}) {
                At3 next=c;
                next[a]+=by;
                if(In(next) && hidden(Number(next)))left.push_back(Number(next));
            }
        }
    }
    // How many cells one can go from each, any way, before one with a surface in it.
    void Clear() {
        clear_.assign(grid_.cells.size(),255);
        for(std::size_t i=0;i<clear_.size();++i)if(begin_[i]!=begin_[i+1])clear_[i]=0;
        for(const std::int32_t by:{-1,1})for(std::int32_t y=0;y<size_[1];++y)for(std::int32_t z=0;z<size_[2];++z)for(std::int32_t x=0;x<size_[0];++x) {
            const At3 c=by<0 ? At3{x,y,z} : At3{size_[0]-1-x,size_[1]-1-y,size_[2]-1-z};
            int least=clear_[Number(c)];
            for(int k=0;k<13 && least>0;++k) {          // those that came before it
                const At3 q{c[0]+(k<12 ? k%3-1 : by),c[1]+(k<9 ? by : 0),c[2]+(k<9 ? k/3-1 : k<12 ? by : 0)};
                if(In(q))least=std::min(least,clear_[Number(q)]+1);
            }
            clear_[Number(c)]=static_cast<std::uint8_t>(least);
        }
    }
    // The ways one looks: level or from above, at some slant.
    static constexpr std::size_t kLooks=58;
    static constexpr std::array<Vec,kLooks> kLook=[] {
        std::array<Vec,kLooks> all{};
        std::size_t n=0;
        for(std::int64_t y=0;y<=2;++y)for(std::int64_t x=-2;x<=2;++x)for(std::int64_t z=-2;z<=2;++z)
            if(y==2 || x==2 || x==-2 || z==2 || z==-2 || (y==1 && x==0 && z==0))all[n++]={x,y,z};
        return all;
    }();
    // As one looks along them: none exactly along what the model is laid by, where it is a matter of an edge met or missed.
    static constexpr std::array<Vec,kLooks> kSlant=[] {
        std::array<Vec,kLooks> all{};
        for(std::size_t k=0;k<kLooks;++k)all[k]={460*kLook[k][0]+6,460*kLook[k][1]+8,460*kLook[k][2]+5};
        return all;
    }();
    // Which of them a surface stops from a place (doubled), as Before tells of one: one wall does most of those that go its way.
    std::uint64_t Stopped(const Face& f,const Vec& at,std::uint64_t of) const noexcept {
        std::array<Vec,3> from;
        for(std::size_t k=0;k<3;++k)from[k]={2*f.at[k][0]-at[0],2*f.at[k][1]-at[1],2*f.at[k][2]-at[2]};
        const std::int64_t off=Dot(f.normal,from[0]);
        if(off==0)return 0;
        for(std::size_t a=0;a<3;++a)of&=(2*f.low[a]>at[a] ? kGoes[a][1] : ~std::uint64_t{0})&(2*f.high[a]<at[a] ? kGoes[a][0] : ~std::uint64_t{0});
        // Each of the three sides, and the plane, is passed on the one side: whole numbers under 2^60 all.
        std::array<Vec,4> by{f.normal,Cross(from[0],from[1]),Cross(from[1],from[2]),Cross(from[2],from[0])};
        if(off<0)for(Vec& v:by)for(std::int64_t& n:v)n=-n;
        for(std::uint64_t left=of;left!=0;left&=left-1) {
            const std::size_t k=Lowest(left);
            const Vec& d=kSlant[k];
            if(Dot(by[0],d)<=0 || Dot(by[1],d)<0 || Dot(by[2],d)<0 || Dot(by[3],d)<0)of&=~(std::uint64_t{1}<<k);
        }
        return of;
    }
    static std::size_t Lowest(std::uint64_t v) noexcept { unsigned long n=0;_BitScanForward64(&n,v);return n; }
    // The ways that go up an axis, and down it.
    static constexpr std::array<std::array<std::uint64_t,2>,3> kGoes=[] {
        std::array<std::array<std::uint64_t,2>,3> goes{};
        for(std::size_t k=0;k<kLooks;++k)for(std::size_t a=0;a<3;++a)goes[a][kSlant[k][a]>0 ? 1 : 0]|=std::uint64_t{1}<<k;
        return goes;
    }();
    // From which ways one sees the middle of each cell: from the ones that the middle of the cell a step further that way is seen
    // from, with nothing between the two. Then with those of the 26 round it: nothing of a cell is seen from any other.
    void Lit() {
        ways_.assign(grid_.cells.size(),0);
        for(std::size_t k=0;k<kLooks;++k) {
            const Vec& d=kLook[k];
            const std::uint64_t bit=std::uint64_t{1}<<k;
            const Vec by{d[0]*cell_[0],d[1]*cell_[1],d[2]*cell_[2]};
            const auto turned=[&](std::size_t a,std::int32_t i) { return d[a]>0 ? size_[a]-1-i : i; };
            for(std::int32_t y=0;y<size_[1];++y)for(std::int32_t z=0;z<size_[2];++z)for(std::int32_t x=0;x<size_[0];++x) {
                const At3 c{turned(0,x),turned(1,y),turned(2,z)};
                const At3 n{c[0]+static_cast<std::int32_t>(d[0]),c[1]+static_cast<std::int32_t>(d[1]),c[2]+static_cast<std::int32_t>(d[2])};
                const bool in=In(n);
                const std::uint32_t i=Number(c),next=in ? Number(n) : i;
                if(in && (ways_[next]&bit)==0)continue;
                // each cell between the two is beside one of them
                if((clear_[i]>1 && clear_[next]>1) || Passes(c,d,by))ways_[i]|=bit;
            }
        }
        const std::size_t step[3]{1,static_cast<std::size_t>(size_[0])*static_cast<std::size_t>(size_[2]),static_cast<std::size_t>(size_[0])};
        for(std::size_t a=0;a<3;++a) {
            const std::vector<std::uint64_t> was=ways_;
            for(std::uint32_t i=0;i<ways_.size();++i) {
                const std::int32_t at=Cell(i)[a];
                if(at>0)ways_[i]|=was[i-step[a]];
                if(at+1<size_[a])ways_[i]|=was[i+step[a]];
            }
        }
    }
    // Whether nothing is between the middle of a cell and that of the one `d` further (`by`: in lengths), from which on nothing is.
    bool Passes(At3 c,const Vec& d,const Vec& by) const noexcept {
        Vec at;
        std::int64_t to[3],step[3];                     // sixtieths of the way to the next cell along each
        for(std::size_t a=0;a<3;++a) {
            at[a]=(std::int64_t{2}*c[a]+1)*cell_[a];
            step[a]=d[a]==0 ? INT64_MAX/4 : 60/Size(d[a]);
            to[a]=step[a]/2;
        }
        for(std::int64_t gone=-1;;) {
            const std::uint32_t i=Number(c);
            for(std::uint32_t k=begin_[i];k<begin_[i+1];++k)if(Before(faces_[in_[k]],at,by))return false;
            const std::int64_t next=std::min({to[0],to[1],to[2]});
            if(next>60 || next==gone)return true;
            for(std::size_t a=0;a<3;++a)if(to[a]==next){to[a]+=step[a];c[a]+=d[a]>0 ? 1 : -1;}
            if(!In(c))return true;
        }
    }
    // Whether one sees a place (doubled) from outside, of the ways `left`: on the side `side` of it along `axis`, or any (0).
    bool Open(std::uint64_t left,const Vec& at,std::size_t axis,std::int64_t side) noexcept {
        left&=(side==0 ? ~std::uint64_t{0} : kGoes[axis][side>0 ? 1 : 0]);
        // What stopped the last ones stops most of those beside them.
        for(std::size_t i=0;i<walls_.size() && left!=0;++i)if(walls_[i]!=kNone)if(const std::uint64_t some=Stopped(faces_[walls_[i]],at,left);some!=0) {
            left&=~some;
            if(i!=0)std::swap(walls_[i],walls_[i-1]);
        }
        while(left!=0) {
            const std::size_t k=(left>>last_&1)!=0 ? last_ : Lowest(left);      // most see what the one before did
            std::uint32_t by=kNone;
            if(Free(at,kSlant[k],&by)){last_=k;return true;}
            left&=~Stopped(faces_[by],at,left);
            std::copy_backward(walls_.begin(),walls_.end()-1,walls_.end());
            walls_[0]=by;
        }
        return false;
    }
    bool Free(const Vec& at,const Vec& d,std::uint32_t* by) const noexcept {
        At3 c;
        Vec step{};
        Vec to;                                         // to the next cell along each axis, in parts of a step of `d`
        constexpr std::int64_t kParts=2048;
        for(std::size_t a=0;a<3;++a) {
            c[a]=static_cast<std::int32_t>(detail::FloorDiv(at[a],std::int64_t{2}*cell_[a]));
            const std::int64_t low=std::int64_t{2}*c[a]*cell_[a];
            to[a]=d[a]==0 ? INT64_MAX : (d[a]>0 ? low+2*cell_[a]-at[a] : at[a]-low)*kParts/Size(d[a]);
            if(d[a]!=0)step[a]=2*kParts*cell_[a]/Size(d[a]);
        }
        std::int64_t gone=0;                            // in such parts too
        while(In(c)) {
            const std::uint32_t i=Number(c);
            if(clear_[i]>1) {                           // over all of them at once, to the first that may have a surface in it
                std::int64_t out=INT64_MAX;
                std::size_t first=0;
                for(std::size_t k=0;k<3;++k)if(d[k]!=0)if(const std::int64_t t=to[k]+(clear_[i]-1)*step[k];t<out){out=t;first=k;}
                for(std::size_t k=0;k<3;++k) {
                    const std::int64_t n=k==first ? clear_[i] : d[k]!=0 && to[k]<out ? (out-1-to[k])/step[k]+1 : 0;
                    to[k]+=n*step[k];c[k]+=static_cast<std::int32_t>(d[k]>0 ? n : -n);
                }
                gone=out;
                continue;
            }
            const std::size_t a=to[0]<=to[1] ? (to[0]<=to[2] ? 0u : 2u) : to[1]<=to[2] ? 1u : 2u;
            if(begin_[i]!=begin_[i+1]) {
                std::int32_t low[3],high[3];            // what of the way is in this cell
                for(std::size_t k=0;k<3;++k) {
                    const std::int64_t one=at[k]+d[k]*gone/kParts,other=at[k]+d[k]*to[a]/kParts;
                    low[k]=static_cast<std::int32_t>(std::min(one,other)-1);high[k]=static_cast<std::int32_t>(std::max(one,other)+1);
                }
                for(std::uint32_t k=begin_[i];k<begin_[i+1];++k) {
                    const Bounds& f=bounds_[k];
                    if(f.low[0]>high[0] || f.high[0]<low[0] || f.low[1]>high[1] || f.high[1]<low[1] || f.low[2]>high[2] || f.high[2]<low[2])continue;
                    if(Before(faces_[in_[k]],at,d)){*by=in_[k];return false;}
                }
            }
            gone=to[a];
            to[a]+=step[a];
            c[a]+=d[a]>0 ? 1 : -1;
        }
        return true;
    }
    // Whether a surface is met from `at` (doubled) on along `d`.
    static bool Before(const Face& f,const Vec& at,const Vec& d) noexcept {
        for(std::size_t a=0;a<3;++a)if((d[a]<=0 && 2*f.low[a]>at[a]) || (d[a]>=0 && 2*f.high[a]<at[a]))return false;
        const std::int64_t across=Dot(f.normal,d);
        if(across==0)return false;
        std::array<Vec,3> from;
        for(std::size_t k=0;k<3;++k)from[k]={2*f.at[k][0]-at[0],2*f.at[k][1]-at[1],2*f.at[k][2]-at[2]};
        const std::int64_t off=Dot(f.normal,from[0]);
        if(off==0 || (off>0)!=(across>0))return false;
        bool left=false,right=false;
        for(std::size_t e=0;e<3;++e) {
            const std::int64_t turn=Dot(d,Cross(from[e],from[(e+1)%3]));
            left|=turn>0;right|=turn<0;
        }
        return !(left && right);
    }
    // Of the boxes there came to be, places on their sides that one sees from outside with nothing drawn within kOff: the piece that
    // stands there, or the cell with no surface, is none the next time. The ways in between other pieces are too narrow for `look`.
    static constexpr std::int64_t kOff=51;              // .2 m along each axis: up to .35 m
    static constexpr int kRounds=12;
    // Cells with the open air no more than two away: what one sees of a room through its window is the room's own, and nothing of that is
    // drawn while the building stands whole.
    void Outside() {
        outside_.assign(grid_.cells.size(),false);
        for(std::uint32_t i=0;i<grid_.cells.size();++i) {
            const At3 c=Cell(i);
            const bool edge=c[0]<2 || c[1]<2 || c[2]<2 || c[0]+2>=size_[0] || c[1]+2>=size_[1] || c[2]+2>=size_[2];
            if(edge)outside_[i]=true;
            if(grid_.cells[i]!=Empty(Void::outside))continue;
            for(int k=0;k<125;++k){const At3 n{c[0]+k%5-2,c[1]+k/25-2,c[2]+k/5%5-2};if(In(n))outside_[Number(n)]=true;}
        }
    }
    bool Undrawn(const Pieces& pieces) {
        bool some=false;
        for(const Brick& brick:pieces.bricks) {
            const Vec low{std::int64_t{brick.low.x}-grid_.origin.x,std::int64_t{brick.low.y}-grid_.origin.y,std::int64_t{brick.low.z}-grid_.origin.z};
            const Vec high{std::int64_t{brick.high.x}-grid_.origin.x,std::int64_t{brick.high.y}-grid_.origin.y,std::int64_t{brick.high.z}-grid_.origin.z};
            some|=Undrawn(low,high,false);
        }
        return some;
    }
    bool Undrawn(const Vec& low,const Vec& high,bool once) {
        bool some=false;
        for(std::size_t a=0;a<3;++a)for(const bool up:{false,true}) {
            const std::size_t b=(a+1)%3,c=(a+2)%3;
            const std::int64_t wide=high[b]-low[b],deep=high[c]-low[c],n=once && wide<=24 ? 0 : (wide+47)/48,m=once && deep<=24 ? 0 : (deep+47)/48;
            for(std::int64_t u=0;u<=n;++u)for(std::int64_t v=0;v<=m;++v) {
                Vec at;                             // doubled
                at[a]=2*(up ? high[a] : low[a])+(up ? 1 : -1);
                at[b]=2*low[b]+(n==0 ? wide : 1+(2*wide-2)*u/n);
                at[c]=2*low[c]+(m==0 ? deep : 1+(2*deep-2)*v/m);
                some|=Undrawn(at,a,up);
                if(some && once)return true;
            }
        }
        return some;
    }
    // The piece a place (doubled) is in, or of a cell that is not divided kNone.
    std::uint32_t PieceAt(std::uint32_t cell,const Vec& at) const noexcept {
        const Divided* const d=Of(cell);
        if(d==nullptr)return kNone;
        const Vec corner=Corner(cell);
        At3 p{};
        for(std::size_t a=0;a<3;++a)while(p[a]+1<d->count[a] && at[a]>=2*(corner[a]+d->cuts[a][p[a]+1]))++p[a];
        return static_cast<std::uint32_t>(d->Index(p));
    }
    bool Undrawn(const Vec& at,std::size_t a,bool up) {
        const auto cell=[&](const Vec& p) {
            const At3 c{static_cast<std::int32_t>(detail::FloorDiv(p[0],std::int64_t{2}*cell_[0])),static_cast<std::int32_t>(detail::FloorDiv(p[1],std::int64_t{2}*cell_[1])),
                        static_cast<std::int32_t>(detail::FloorDiv(p[2],std::int64_t{2}*cell_[2]))};
            return In(c) ? Number(c) : kNone;
        };
        if(const std::uint32_t next=cell(at);next!=kNone && Stands(next,PieceAt(next,at)))return false;
        Vec in=at;
        in[a]+=up ? -2 : 2;
        const std::uint32_t i=cell(in);
        if(i==kNone)return false;
        const std::uint32_t piece=PieceAt(i,in);
        if(piece!=kNone ? (state_[piece]&(kAir|kCut))!=0 : !Stands(i,piece))return false;
        if(!outside_[i])return false;
        std::uint64_t place=static_cast<std::uint64_t>(a*2+(up ? 1 : 0));
        for(const std::int64_t v:at)place=place<<20|static_cast<std::uint64_t>(v+2);
        if(shut_.count(place)!=0)return false;
        Vec low,high;
        for(std::size_t k=0;k<3;++k){low[k]=at[k]/2-kOff;high[k]=at[k]/2+kOff;}
        if(Drawn(low,high)){shut_.insert(place);return false;}
        if(!Open((std::uint64_t{1}<<kLooks)-1,at,a,up ? 1 : -1)){shut_.insert(place);return false;}
        fresh_.push_back(i);
        if(piece==kNone)bare_[i]=again_=true; else {
            state_[piece]=static_cast<std::uint8_t>((state_[piece]&~kBack)|kAir);       // once
            open_.push_back(piece);
        }
        return true;
    }
    // Whether any surface is in there.
    bool Drawn(const Vec& low,const Vec& high) noexcept {
        if(near_!=kNone && Meeting(faces_[near_])(low,high))return true;        // of the one before most often
        At3 from,to,c;
        for(std::size_t k=0;k<3;++k) {
            from[k]=static_cast<std::int32_t>(std::max<std::int64_t>(0,detail::FloorDiv(low[k],cell_[k])));
            to[k]=static_cast<std::int32_t>(std::min<std::int64_t>(size_[k]-1,detail::FloorDiv(high[k],cell_[k])));
        }
        for(c[1]=from[1];c[1]<=to[1];++c[1])for(c[2]=from[2];c[2]<=to[2];++c[2])for(c[0]=from[0];c[0]<=to[0];++c[0]) {
            const std::uint32_t by=Number(c);
            for(std::uint32_t k=begin_[by];k<begin_[by+1];++k) {
                const Bounds& f=bounds_[k];
                bool apart=false;
                for(std::size_t s=0;s<3;++s)apart=apart || f.low[s]>2*high[s] || f.high[s]<2*low[s];
                if(!apart && Meeting(faces_[in_[k]])(low,high)){near_=in_[k];return true;}
            }
        }
        return false;
    }
    // Whether a piece, or a cell with none, will be matter: what Settle says of it.
    bool Stands(std::uint32_t cell,std::uint32_t piece) const noexcept {
        if(piece==kNone)return IsSolid(grid_.cells[cell]) && !IsBare(cell);
        const Divided& d=divided_[of_[cell]];
        return !d.room && (state_[piece]&kCut)==0 && (d.own ? (state_[piece]&kAir)==0 : d.solid && !IsBare(cell));
    }
    bool Undrawn(std::uint32_t cell,std::uint32_t piece) {
        const Vec corner=Corner(cell);
        Vec low=corner,high{corner[0]+cell_[0],corner[1]+cell_[1],corner[2]+cell_[2]};
        if(piece!=kNone) {
            const Divided& d=divided_[of_[cell]];
            const At3 p=d.Place(piece);
            for(std::size_t a=0;a<3;++a){low[a]=corner[a]+d.cuts[a][p[a]];high[a]=corner[a]+d.cuts[a][p[a]+1];}
        }
        bool small=true;                                // then what is in here is near to all its sides
        Vec least,most;
        for(std::size_t a=0;a<3;++a) {
            least[a]=high[a]-kOff+1;most[a]=low[a]+kOff-1;
            small=small && least[a]<=most[a];
        }
        return !(small && Drawn(least,most)) && Undrawn(low,high,true);
    }
    // What is behind the ones that went the time before, one after the other, at once: Undrawn of the boxes finds the first of them alone.
    void Strip() {
        std::vector<std::uint32_t> left;
        std::vector<bool> waits(grid_.cells.size(),false);
        const auto beside=[&](std::uint32_t i) {
            const At3 c=Cell(i);
            for(std::size_t a=0;a<3;++a)for(const std::int32_t by:{-1,0,1}) {
                At3 next=c;
                next[a]+=by;
                if(In(next) && !waits[Number(next)]){waits[Number(next)]=true;left.push_back(Number(next));}
            }
        };
        for(const std::uint32_t i:fresh_)beside(i);
        fresh_.clear();
        for(std::size_t n=0;n<left.size();++n) {
            const std::uint32_t i=left[n];
            waits[i]=false;
            const Divided* const d=Of(i);
            bool gone=false;
            if(d==nullptr)gone=Stands(i,kNone) && Undrawn(i,kNone);
            else for(bool again=true;again;) {
                again=false;
                for(std::uint32_t p=d->first;p<d->first+d->Pieces();++p)if(Stands(i,p) && Undrawn(i,p))again=gone=true;
            }
            if(gone)beside(i);
        }
    }
    // The pieces one sees from outside so: nothing is drawn before them, so they are air.
    void Seen() {
        if(known_!=nullptr) {
            for(const std::uint32_t i:known_->seen)if(i<pieces_)state_[i]=static_cast<std::uint8_t>((state_[i]&~kBack)|kAir);
            return;
        }
        for(const Divided& d:divided_) {
            const std::uint64_t reached=reached_[d.cell];
            if(reached==0)continue;
            const Vec corner=Corner(d.cell);
            Each(d,[&](const At3& p) {
                std::uint8_t& s=state_[d.Index(p)];
                if(s&(kAir|kCut))return;
                std::int64_t at[3];
                for(std::size_t a=0;a<3;++a)at[a]=d.cuts[a][p[a]]+d.cuts[a][p[a]+1];     // doubled
                for(int way=0;way<kWays;++way) {
                    const auto [a,up]=kDirections[static_cast<std::size_t>(way)];
                    const std::size_t b=(a+1)%3,c=(a+2)%3;
                    const std::int64_t r=at[b]*kRays/(2*cell_[b])+at[c]*kRays/(2*cell_[c])*kRays;
                    if((reached>>(way*kRays*kRays+r)&1)==0)continue;
                    const std::int64_t here=2*corner[a]+at[a],edge=2*(corner[a]+(up ? 0 : cell_[a]));
                    if(On(d.cell,a,2*corner[b]+at[b],2*corner[c]+at[c],std::min(here,edge),std::max(here,edge))!=nullptr)continue;
                    s=static_cast<std::uint8_t>((s&~kBack)|kAir);
                    seen_.push_back(static_cast<std::uint32_t>(d.Index(p)));
                    return;
                }
            });
        }
        for(const std::uint32_t i:open_) {
            state_[i]=static_cast<std::uint8_t>((state_[i]&~kBack)|kAir);
            seen_.push_back(i);
        }
        // and at a slant: those next to one that is air already, with nothing drawn between (behind a parapet that has one side).
        // What was found out the round before still holds: it goes by the surfaces, not by the matter.
        looked_.resize(pieces_,kNot);
        std::vector<bool> tried(pieces_,false);
        const auto look=[&](std::uint32_t i) {
            if((state_[i]&(kAir|kCut))!=0 || tried[i])return false;
            tried[i]=true;
            if(looked_[i]==kNotSeen)return false;
            const Divided& d=*std::prev(std::upper_bound(divided_.begin(),divided_.end(),i,[](std::uint32_t v,const Divided& e) noexcept { return v<e.first; }));
            const Vec corner=Corner(d.cell);
            const At3 p=d.Place(i);
            // Its middle, and a place in each of its corners: past a post, over the edge of what it is behind.
            static constexpr unsigned kOf[9]{0,7,2,1,4,3,6,5,0};
            bool open=looked_[i]==kIsSeen;
            for(int k=0;k<9 && !open;++k) {
                Vec at;
                for(std::size_t a=0;a<3;++a) {
                    const std::int64_t low=d.cuts[a][p[a]],high=d.cuts[a][p[a]+1],in=std::max<std::int64_t>(1,(high-low)/8);
                    at[a]=2*corner[a]+(k==0 ? low+high : (kOf[k]>>a&1)!=0 ? 2*high-in : 2*low+in);
                }
                open=Open(ways_[d.cell],at,0,0);
            }
            looked_[i]=open ? kIsSeen : kNotSeen;
            if(!open)return false;
            state_[i]=static_cast<std::uint8_t>((state_[i]&~kBack)|kAir);
            seen_.push_back(i);
            return true;
        };
        for(const Side& s:sides_)if(s.air && s.face==kNone)look(s.piece);
        for(bool again=true;again;) {
            again=false;
            for(const Link& l:links_)if(l.face==kNone && ((state_[l.one]^state_[l.other])&kAir)!=0)again|=look((state_[l.one]&kAir)!=0 ? l.other : l.one);
        }
        const std::size_t before=open_.size();
        Strip();
        fresh_.clear();
        seen_.insert(seen_.end(),open_.begin()+static_cast<std::ptrdiff_t>(before),open_.end());
    }
    bool IsBare(std::uint32_t i) const noexcept { return !bare_.empty() && bare_[i]; }
    At3 Cell(std::uint32_t i) const noexcept {
        const auto n=static_cast<std::int32_t>(i);
        return {n%size_[0],n/(size_[0]*size_[2]),n/size_[0]%size_[2]};
    }
    bool In(const At3& c) const noexcept { return grid_.Inside(c[0],c[1],c[2]); }
    std::uint32_t Number(const At3& c) const noexcept { return static_cast<std::uint32_t>(grid_.Index(c[0],c[1],c[2])); }
    Vec Corner(std::uint32_t i) const noexcept {
        const At3 c=Cell(i);
        return {std::int64_t{c[0]}*cell_[0],std::int64_t{c[1]}*cell_[1],std::int64_t{c[2]}*cell_[2]};
    }

    // Which faces are in which cell (what lies between two is in both).
    void List() {
        std::vector<std::pair<std::uint32_t,std::uint32_t>> found;
        for(std::uint32_t f=0;f<faces_.size();++f) {
            At3 low,high;
            bool some=true;
            for(std::size_t k=0;k<3;++k) {
                low[k]=static_cast<std::int32_t>(std::max<std::int64_t>(0,detail::FloorDiv(faces_[f].low[k]-1,cell_[k])));
                high[k]=static_cast<std::int32_t>(std::min<std::int64_t>(size_[k]-1,detail::FloorDiv(faces_[f].high[k],cell_[k])));
                some&=low[k]<=high[k];
            }
            if(some)Halve(f,Meeting(faces_[f]),low,high,&found);
        }
        begin_.assign(grid_.cells.size()+1,0);
        for(const auto& [cell,face]:found)++begin_[cell+1];
        for(std::size_t i=1;i<begin_.size();++i)begin_[i]+=begin_[i-1];
        in_.resize(found.size());
        std::vector<std::uint32_t> next(begin_.begin(),begin_.end()-1);
        for(const auto& [cell,face]:found)in_[next[cell]++]=face;
        bounds_.resize(in_.size());
        for(std::size_t i=0;i<in_.size();++i) {
            const Face& f=faces_[in_[i]];
            Bounds& b=bounds_[i];
            b.across=0;
            for(std::size_t k=0;k<3;++k) {
                b.low[k]=static_cast<std::int32_t>(2*f.low[k]);b.high[k]=static_cast<std::int32_t>(2*f.high[k]);
                if(f.normal[k]!=0)b.across|=1u<<k;
            }
        }
    }
    void Halve(std::uint32_t f,const Meeting& meets,const At3& low,const At3& high,std::vector<std::pair<std::uint32_t,std::uint32_t>>* found) const {
        Vec from,to;
        std::size_t most=0;
        for(std::size_t k=0;k<3;++k) {
            from[k]=std::int64_t{low[k]}*cell_[k];
            to[k]=std::int64_t{high[k]+1}*cell_[k];
            if(high[k]-low[k]>high[most]-low[most])most=k;
        }
        if(!meets(from,to))return;
        if(high[most]==low[most]){found->emplace_back(Number(low),f);return;}
        At3 half=high,rest=low;
        half[most]=(low[most]+high[most])/2;
        rest[most]=half[most]+1;
        Halve(f,meets,low,half,found);
        Halve(f,meets,rest,high,found);
    }

    // Where a cell is divided: at the surfaces that lie along the axes, the widest first; along the others in steps; at the
    // ends of the first.
    void Divide(std::uint32_t i) {
        Divided d;
        d.cell=i;
        d.solid=IsSolid(grid_.cells[i]);
        d.room=!d.solid && VoidOf(grid_.cells[i])!=Void::outside;
        const Vec corner=Corner(i);
        for(std::size_t a=0;a<3;++a){wide_[a].clear();steps_[a].clear();ends_[a].clear();}
        for(std::uint32_t k=begin_[i];k<begin_[i+1];++k) {
            const Face& f=faces_[in_[k]];
            d.own=true;
            const std::size_t a=f.axis,b=(a+1)%3,c=(a+2)%3;
            std::int64_t low[3],high[3];
            for(std::size_t s=0;s<3;++s) {
                low[s]=std::max<std::int64_t>(0,f.low[s]-corner[s]);
                high[s]=std::min<std::int64_t>(cell_[s],f.high[s]-corner[s]);
            }
            const std::int64_t n=Size(f.normal[a]),db=Size(f.normal[b])*(high[b]-low[b]),dc=Size(f.normal[c])*(high[c]-low[c]);
            const auto at=[&](std::int64_t p,std::int64_t q) noexcept { return Where(f,a,2*corner[b]+p,2*corner[c]+q)-static_cast<std::int32_t>(corner[a]); };
            if(db+dc<=kFlat*n) {
                wide_[a].emplace_back(at(low[b]+high[b],low[c]+high[c]),(high[b]-low[b])*(high[c]-low[c]));
                for(const std::size_t s:{b,c}){ends_[s].push_back(static_cast<std::int32_t>(low[s]));ends_[s].push_back(static_cast<std::int32_t>(high[s]));}
                continue;
            }
            const bool askew[2]{db>kFlat*n/2,dc>kFlat*n/2};
            const std::int32_t step=askew[0] && askew[1] ? detail_->broad : detail_->step;
            std::int32_t along[2][9];
            std::int32_t count[2];
            for(std::size_t s=0;s<2;++s) {
                const std::int32_t length=cell_[s==0 ? b : c];
                const std::int32_t parts=askew[s] ? std::min(8,(length+step-1)/step) : 1;
                for(std::int32_t q=0;q<=parts;++q)along[s][q]=length*q/parts;
                count[s]=parts+1;
                if(askew[s])steps_[s==0 ? b : c].insert(steps_[s==0 ? b : c].end(),along[s],along[s]+count[s]);
            }
            for(std::int32_t p=0;p<count[0];++p)for(std::int32_t q=0;q<count[1];++q)steps_[a].push_back(at(2*along[0][p],2*along[1][q]));
        }
        for(std::size_t a=0;a<3;++a) {
            std::array<std::int32_t,kCuts+2> cuts{0,cell_[a]};
            std::size_t n=2;
            const auto add=[&](std::int32_t at) {
                if(n>=cuts.size() || at<=0 || at>=cell_[a])return;
                for(std::size_t k=0;k<n;++k)if(at<cuts[k]+detail_->apart && at>cuts[k]-detail_->apart)return;
                cuts[n++]=at;
            };
            auto& wide=wide_[a];                        // how much surface lies at a place, the most first
            std::sort(wide.begin(),wide.end());
            std::size_t places=0;
            for(std::size_t k=0;k<wide.size();++k)if(places!=0 && wide[places-1].first==wide[k].first)wide[places-1].second+=wide[k].second; else wide[places++]=wide[k];
            wide.resize(places);
            std::sort(wide.begin(),wide.end(),[](const auto& p,const auto& q) noexcept { return p.second!=q.second ? p.second>q.second : p.first<q.first; });
            for(const auto& [at,area]:wide)add(Cut(at,cell_[a]));
            std::sort(ends_[a].begin(),ends_[a].end());
            for(const std::int32_t v:ends_[a])add(v);
            // more steps than there is room for: as many as there is, evenly
            std::vector<std::int32_t>& some=steps_[a];
            some.erase(std::remove_if(some.begin(),some.end(),[&](std::int32_t v) { return v<=0 || v>=cell_[a]; }),some.end());
            std::sort(some.begin(),some.end());
            some.erase(std::unique(some.begin(),some.end()),some.end());
            std::size_t apart=0;
            for(const std::int32_t v:some)if(apart==0 || v>=some[apart-1]+kSheet)some[apart++]=v;
            const std::size_t room=cuts.size()-n;
            for(std::size_t k=0;k<std::min(room,apart);++k)add(some[apart<=room ? k : (2*k+1)*apart/(2*room)]);
            std::sort(cuts.begin(),cuts.begin()+static_cast<std::ptrdiff_t>(n));
            for(std::size_t k=0;k<n;++k)d.cuts[a][k]=static_cast<std::int16_t>(cuts[k]);
            d.count[a]=static_cast<std::uint8_t>(n-1);
        }
        d.first=pieces_;
        pieces_+=static_cast<std::uint32_t>(d.Pieces());
        of_.resize(grid_.cells.size(),kNone);
        of_[i]=static_cast<std::uint32_t>(divided_.size());
        divided_.push_back(d);
    }
    const Divided* Of(std::uint32_t cell) const noexcept { return cell<of_.size() && of_[cell]!=kNone ? &divided_[of_[cell]] : nullptr; }
    template<class Do> static void Each(const Divided& d,const Do& f) {
        for(std::int32_t y=0;y<d.count[1];++y)for(std::int32_t z=0;z<d.count[2];++z)for(std::int32_t x=0;x<d.count[0];++x)f(At3{x,y,z});
    }

    // The pieces a surface that lies askew goes through.
    void Mark(const Divided& d) {
        const Vec corner=Corner(d.cell);
        for(std::uint32_t k=begin_[d.cell];k<begin_[d.cell+1];++k) {
            const Face& f=faces_[in_[k]];
            if(Lies(f,corner))continue;
            const Meeting meets(f);
            Each(d,[&](const At3& p) {
                std::uint8_t& s=state_[d.Index(p)];
                if(s&kCut)return;
                Vec low,high;
                for(std::size_t a=0;a<3;++a) {
                    low[a]=corner[a]+d.cuts[a][p[a]]+kSlack;
                    high[a]=corner[a]+d.cuts[a][p[a]+1]-kSlack;
                }
                if(meets(low,high))s|=kCut;
            });
        }
    }
    bool Lies(const Face& f,const Vec& corner) const noexcept {     // along the axes, within this cell
        const std::size_t a=f.axis;
        std::int64_t drift=0;
        for(const std::size_t s:{(a+1)%3,(a+2)%3})
            drift+=Size(f.normal[s])*(std::min(f.high[s],corner[s]+cell_[s])-std::max(f.low[s],corner[s]));
        return drift<=kFlat*Size(f.normal[a]);
    }

    // Each face in a cell on a way (doubled lengths): met(its number); true: no more of them.
    template<class Met> void Along(std::uint32_t cell,std::size_t axis,std::int64_t u,std::int64_t v,std::int64_t from,std::int64_t to,const Met& met) const noexcept {
        const std::size_t b=(axis+1)%3,c=(axis+2)%3;
        for(std::uint32_t k=begin_[cell];k<begin_[cell+1];++k) {
            const Bounds& f=bounds_[k];
            if((f.across>>axis&1)==0 || f.low[b]>u || f.high[b]<u || f.low[c]>v || f.high[c]<v || f.low[axis]>to || f.high[axis]<from)continue;
            if(Stops(faces_[in_[k]],axis,u,v,from,to) && met(in_[k]))return;
        }
    }
    // The first of them, or none.
    const Face* On(std::uint32_t cell,std::size_t axis,std::int64_t u,std::int64_t v,std::int64_t from,std::int64_t to) const noexcept {
        const Face* first=nullptr;
        Along(cell,axis,u,v,from,to,[&](std::uint32_t f) { first=&faces_[f];return true; });
        return first;
    }
    // What is beside each piece: the others of its cell and of the next one, and the cells that are not divided. (Under the
    // building: matter, a model has no face there.)
    void Connect() {
        for(const Divided& d:divided_) {
            const std::uint8_t kind=(d.solid ? kSolid : 0)|(d.room ? kRoom : 0);
            for(std::size_t i=d.first;i<d.first+d.Pieces();++i)state_[i]|=kind;
        }
        links_.clear();
        linkAt_.assign(1,0);
        sideAt_.assign(1,0);
        for(const Divided& d:divided_) {
            const Vec corner=Corner(d.cell);
            const At3 at=Cell(d.cell);
            for(std::size_t a=0;a<3;++a) {
                const std::size_t b=(a+1)%3,c=(a+2)%3;
                const std::uint32_t stride=a==0 ? 1u : a==2 ? d.count[0] : std::uint32_t{d.count[0]}*d.count[2];
                At3 n=at;
                ++n[a];
                const std::uint32_t over=In(n) ? Number(n) : kNone;
                n[a]-=2;
                const std::uint32_t under=In(n) ? Number(n) : kNone;
                const Divided* const e=over==kNone ? nullptr : Of(over);
                const bool open=under==kNone || Of(under)==nullptr;     // nobody else has the pair
                Each(d,[&](const At3& p) {
                    const auto i=static_cast<std::uint32_t>(d.Index(p));
                    const std::int64_t u=2*corner[b]+d.cuts[b][p[b]]+d.cuts[b][p[b]+1],v=2*corner[c]+d.cuts[c][p[c]]+d.cuts[c][p[c]+1];
                    const std::int64_t here=2*corner[a]+d.cuts[a][p[a]]+d.cuts[a][p[a]+1];
                    if(p[a]==0 && open)Beside(d,i,a,false,under,at,u,v,here,2*corner[a]);
                    if(p[a]+1<d.count[a]) {
                        Link link{i,i+stride,kNone,static_cast<std::uint8_t>(a),0,false};
                        Along(d.cell,a,u,v,here,2*corner[a]+d.cuts[a][p[a]+1]+d.cuts[a][p[a]+2],[&](std::uint32_t f) { Pass(&link,f);return link.way==3; });
                        links_.push_back(link);
                        return;
                    }
                    if(e==nullptr){Beside(d,i,a,true,over,at,u,v,here,2*(corner[a]+cell_[a]));return;}
                    At3 q;
                    q[a]=0;
                    const std::int64_t there=2*(corner[a]+cell_[a])+e->cuts[a][0]+e->cuts[a][1];
                    for(q[b]=0;q[b]<e->count[b];++q[b]) {
                        const std::int32_t b0=std::max(d.cuts[b][p[b]],e->cuts[b][q[b]]),b1=std::min(d.cuts[b][p[b]+1],e->cuts[b][q[b]+1]);
                        if(b0>=b1)continue;
                        for(q[c]=0;q[c]<e->count[c];++q[c]) {
                            const std::int32_t c0=std::max(d.cuts[c][p[c]],e->cuts[c][q[c]]),c1=std::min(d.cuts[c][p[c]+1],e->cuts[c][q[c]+1]);
                            if(c0>=c1)continue;
                            const std::int64_t s=2*corner[b]+b0+b1,t=2*corner[c]+c0+c1;
                            Link link{i,static_cast<std::uint32_t>(e->Index(q)),kNone,static_cast<std::uint8_t>(a),0,false};
                            Along(d.cell,a,s,t,here,there,[&](std::uint32_t f) { Pass(&link,f);return link.way==3; });
                            const bool mine=link.face!=kNone;
                            if(link.way!=3)Along(e->cell,a,s,t,here,there,[&](std::uint32_t f) { Pass(&link,f);return link.way==3; });
                            link.second=!mine;
                            links_.push_back(link);
                        }
                    }
                });
            }
            linkAt_.push_back(links_.size());
            sideAt_.push_back(sides_.size());
        }
    }
    void Pass(Link* link,std::uint32_t f) const noexcept {
        if(link->face==kNone)link->face=f;
        link->way|=faces_[f].normal[link->axis]>0 ? 1 : 2;
    }
    void Beside(const Divided& d,std::uint32_t i,std::size_t a,bool up,std::uint32_t cell,const At3& at,std::int64_t u,std::int64_t v,std::int64_t here,std::int64_t edge) {
        if(a==1 && !up && at[1]==0)return;
        const bool air=cell==kNone || grid_.cells[cell]==Empty(Void::outside) || IsBare(cell);
        if(!air && IsSolid(grid_.cells[cell]))return;
        const Face* const f=On(d.cell,a,u,v,std::min(here,edge),std::max(here,edge));
        sides_.push_back({i,f==nullptr ? kNone : static_cast<std::uint32_t>(f-faces_.data()),static_cast<std::uint8_t>(a),up,air});
    }

    // The pieces that are one with each other: Join, then Root.
    struct Sets {
        std::vector<std::uint32_t> up;
        explicit Sets(std::uint32_t n) : up(n) { for(std::uint32_t i=0;i<n;++i)up[i]=i; }
        std::uint32_t Root(std::uint32_t i) noexcept {
            while(up[i]!=i)i=up[i]=up[up[i]];
            return i;
        }
        void Join(std::uint32_t a,std::uint32_t b) noexcept {
            a=Root(a);b=Root(b);
            if(a<b)up[b]=a; else up[a]=b;
        }
    };
    // Air: what is reached from outside past no surface.
    void Flood() {
        constexpr std::uint8_t kShut=kCut|kBack;
        Sets sets(pieces_);
        for(const Link& l:links_)if(l.face==kNone && ((state_[l.one]|state_[l.other])&kShut)==0)sets.Join(l.one,l.other);
        std::vector<bool> open(pieces_,false);
        for(const Side& s:sides_)if(s.air && s.face==kNone)open[sets.Root(s.piece)]=true;
        for(std::uint32_t i=0;i<pieces_;++i)if((state_[i]&kShut)==0 && open[sets.Root(i)])state_[i]|=kAir;
    }
    // A model is a shell with gaps in it, and what gets in there is behind the walls' faces, where nobody sees anything: no air,
    // where it is known which side of a face is seen. That is told by the faces that have air on one side alone; three of four
    // have to agree. True: some pieces are marked.
    bool Backs() {
        std::int64_t seen[2]{};
        const auto each=[&](const auto& f) { for(const Link& l:links_)if((l.way==1 || l.way==2) && ((state_[l.one]|state_[l.other])&kCut)==0)f(l); };
        each([&](const Link& l) {
            const bool low=(state_[l.one]&kAir)!=0,high=(state_[l.other]&kAir)!=0;
            if(low!=high)++seen[high==(l.way==1) ? 0 : 1];
        });
        const int way=seen[0]>=seen[1] ? 0 : 1;
        side_=seen[way]==0 || seen[way]<3*seen[1-way] ? kNeither : way;
        if(side_==kNeither)return false;
        bool some=false;
        each([&](const Link& l) {
            const std::uint32_t behind=(l.way==1)==(side_==0) ? l.one : l.other;
            if((state_[behind]&kSolid)==0)return;
            state_[behind]|=kBack;
            some=true;
        });
        // and all that is behind that in its cell, as far as the next surface
        for(std::size_t k=0;k<divided_.size();++k)if(const Divided& d=divided_[k];d.solid) {
            const std::uint32_t end=d.first+static_cast<std::uint32_t>(d.Pieces());
            for(bool again=std::any_of(state_.begin()+d.first,state_.begin()+end,[](std::uint8_t s) { return (s&kBack)!=0; });again;) {
                again=false;
                for(std::size_t n=linkAt_[k];n<linkAt_[k+1];++n) {
                    const Link& l=links_[n];
                    if(l.face!=kNone || l.other>=end || l.other<d.first)continue;
                    std::uint8_t &one=state_[l.one],&other=state_[l.other];
                    if(((one^other)&kBack)==0 || ((one&kBack)!=0 ? other : one)&kCut)continue;
                    one|=kBack;other|=kBack;
                    again=true;
                }
            }
        }
        return some;
    }
    void Ask() {
        for(const Divided& d:divided_) {
            const Vec corner=Corner(d.cell);
            Each(d,[&](const At3& p) {
                std::int32_t at[3];
                for(std::size_t a=0;a<3;++a)at[a]=static_cast<std::int32_t>(2*corner[a]+d.cuts[a][p[a]]+d.cuts[a][p[a]+1]);
                if(!matter_->At({at[0]+2*grid_.origin.x,at[1]+2*grid_.origin.y,at[2]+2*grid_.origin.z}))state_[d.Index(p)]|=kAir;
            });
        }
    }

    // Matter is what air did not reach, but for the pieces on a surface that lies askew: there the plates are.
    void Settle() {
        for(const Divided& d:divided_)for(std::size_t i=d.first;i<d.first+d.Pieces();++i)
            if(!d.room && (state_[i]&kCut)==0 && (d.own ? (state_[i]&kAir)==0 : d.solid && !IsBare(d.cell)))state_[i]|=kFull;
    }
    // The pieces a surface askew is in that anybody gets next to, and what of them is beside those: it may go through two before
    // there is one with nothing in it.
    void Reach() {
        Sets sets(pieces_);
        std::vector<bool> next(pieces_,false);
        met_.assign(pieces_,false);
        for(const Link& l:links_) {
            const std::uint8_t one=state_[l.one],other=state_[l.other];
            if(one&other&kCut)sets.Join(l.one,l.other);
            if((one&kCut) && (other&kAir))next[l.one]=true;
            if((other&kCut) && (one&kAir))next[l.other]=true;
        }
        for(const Side& s:sides_)if(s.air && (state_[s.piece]&kCut))next[s.piece]=true;
        for(std::uint32_t i=0;i<pieces_;++i)if(next[i])met_[sets.Root(i)]=true;
        for(std::uint32_t i=0;i<pieces_;++i)if((state_[i]&kCut) && met_[sets.Root(i)])met_[i]=true;
    }
    bool Met(const Divided& d) const {
        for(std::size_t i=d.first;i<d.first+d.Pieces();++i)if(met_[i])return true;
        return false;
    }
    // The solid cell a part is given to: its own, one at a side, one at an edge or a corner. None: kNone.
    std::uint32_t Owner(std::uint32_t cell) const noexcept {
        if(IsSolid(grid_.cells[cell]))return cell;
        const At3 c=Cell(cell);
        static constexpr At3 kSides[]{{0,-1,0},{-1,0,0},{1,0,0},{0,0,-1},{0,0,1},{0,1,0}};
        for(const At3& s:kSides)if(const At3 n{c[0]+s[0],c[1]+s[1],c[2]+s[2]};In(n) && IsSolid(grid_.cells[Number(n)]))return Number(n);
        for(std::int32_t y=-1;y<=1;++y)for(std::int32_t z=-1;z<=1;++z)for(std::int32_t x=-1;x<=1;++x)
            if(const At3 n{c[0]+x,c[1]+y,c[2]+z};In(n) && IsSolid(grid_.cells[Number(n)]))return Number(n);
        return kNone;
    }
    void Give(std::uint32_t cell,std::array<std::int64_t,6> box) {      // from the grid's origin
        const std::uint32_t owner=Owner(cell);
        if(owner==kNone)return;
        const Vec corner=Corner(owner);
        Box6 part;
        for(std::size_t k=0;k<6;++k)part[k]=static_cast<std::int16_t>(box[k]-corner[k%3]);
        more_.emplace_back(owner,part);
    }
    struct Shape {                              // of one or more surfaces of a cell; from its low corner
        std::vector<At3> at;                    // a convex polygon seen along `axis`
        std::size_t axis=0;
        int behind=0;                           // where its unseen side is
        bool up=false;
        std::int64_t area=0,slope[2]{};         // doubled, seen along the axis; how much it falls along the next two, 1/4096
        At3 low{},high{};
        void Bound() noexcept {
            low=high=at[0];
            for(const At3& p:at)for(std::size_t a=0;a<3;++a){low[a]=std::min(low[a],p[a]);high[a]=std::max(high[a],p[a]);}
        }
    };
    // Seen along `axis`, the corners on the outside of `at`, going round; no three in line.
    static std::vector<At3> Round(std::vector<At3> at,std::size_t axis) {
        const std::size_t b=(axis+1)%3,c=(axis+2)%3;
        std::sort(at.begin(),at.end(),[&](const At3& p,const At3& q) noexcept { return p[b]!=q[b] ? p[b]<q[b] : p[c]!=q[c] ? p[c]<q[c] : p[axis]<q[axis]; });
        at.erase(std::unique(at.begin(),at.end(),[&](const At3& p,const At3& q) noexcept { return p[b]==q[b] && p[c]==q[c]; }),at.end());
        if(at.size()<3)return {};
        const auto left=[&](const At3& o,const At3& p,const At3& q) noexcept {
            return std::int64_t{p[b]-o[b]}*(q[c]-o[c])-std::int64_t{p[c]-o[c]}*(q[b]-o[b]);
        };
        std::vector<At3> out;
        for(const bool back:{false,true}) {
            const std::size_t base=out.size();
            for(std::size_t i=0;i<at.size();++i) {
                const At3& p=at[back ? at.size()-1-i : i];
                while(out.size()>=base+2 && left(out[out.size()-2],out.back(),p)<=0)out.pop_back();
                out.push_back(p);
            }
            out.pop_back();
        }
        return out.size()<3 ? std::vector<At3>{} : out;
    }
    static std::int64_t Area(const std::vector<At3>& at,std::size_t axis) noexcept {     // doubled
        const std::size_t b=(axis+1)%3,c=(axis+2)%3;
        std::int64_t sum=0;
        for(std::size_t i=0;i<at.size();++i) {
            const At3 &p=at[i],&q=at[(i+1)%at.size()];
            sum+=std::int64_t{p[b]}*q[c]-std::int64_t{p[c]}*q[b];
        }
        return Size(sum);
    }
    // Two of them as one, if that lies as they do and covers hardly more.
    bool Join(Shape* one,const Shape& other) const {
        if(one->axis!=other.axis || one->up!=other.up)return false;
        const std::size_t a=one->axis,b=(a+1)%3,c=(a+2)%3;
        for(std::size_t k=0;k<3;++k)if(one->low[k]>other.high[k]+detail_->even || other.low[k]>one->high[k]+detail_->even)return false;
        const std::int64_t area=one->area+other.area;
        std::int64_t slope[2],least=INT64_MAX,most=INT64_MIN;
        for(int k=0;k<2;++k)slope[k]=(one->slope[k]*one->area+other.slope[k]*other.area)/std::max<std::int64_t>(1,area);
        for(const Shape* const shape:std::initializer_list<const Shape*>{one,&other})for(const At3& p:shape->at) {
            const std::int64_t off=std::int64_t{p[a]}*4096+slope[0]*p[b]+slope[1]*p[c];
            least=std::min(least,off);most=std::max(most,off);
            if(most-least>std::int64_t{detail_->even}*4096)return false;
        }
        std::vector<At3> all=one->at;
        all.insert(all.end(),other.at.begin(),other.at.end());
        all=Round(std::move(all),a);
        const std::int64_t whole=Area(all,a);
        if(whole>area+area/32+detail_->nook)return false;
        one->at=std::move(all);
        one->Bound();
        one->area=std::max(std::min(area,whole),std::int64_t{1});
        one->slope[0]=slope[0];one->slope[1]=slope[1];
        return true;
    }
    // What of a face is in its cell, from the cell's low corner; false: next to nothing.
    bool Clipped(const Face& f,const Vec& corner,Shape* out,std::array<std::int64_t,6>* box) const {
        const Clip clip(f,corner,{corner[0]+cell_[0],corner[1]+cell_[1],corner[2]+cell_[2]});
        if(clip.count==0)return false;
        out->at.clear();
        *box=kNothing;
        for(std::size_t i=0;i<clip.count;++i) {
            At3 at;
            for(std::size_t k=0;k<3;++k) {
                at[k]=static_cast<std::int32_t>(detail::FloorDiv(clip.at[i][k]+kFine/2,kFine)-corner[k]);
                (*box)[k]=std::min<std::int64_t>((*box)[k],at[k]);
                (*box)[k+3]=std::max<std::int64_t>((*box)[k+3],at[k]);
            }
            out->at.push_back(at);
        }
        out->axis=f.axis;
        out->up=f.normal[f.axis]>0;
        out->behind=Behind(f,f.axis);
        const std::int64_t n=f.normal[f.axis];
        for(std::size_t k=0;k<2;++k)out->slope[k]=f.normal[(f.axis+1+k)%3]*4096/n;
        out->at=Round(std::move(out->at),f.axis);
        out->area=Area(out->at,f.axis);
        return true;
    }
    bool Slim(const std::array<std::int64_t,6>& box) const noexcept {
        int narrow=0,bar=0;
        for(std::size_t a=0;a<3;++a){narrow+=box[a+3]-box[a]<=kSlim;bar+=box[a+3]-box[a]<=kBar;}
        return narrow>=2 || (bars_ && bar>=2);
    }
    // Where air meets what lies askew: the surfaces themselves, a plate each, those that lie as one together; and those along
    // the axes that end there. A bar, a pipe, an ornament: a box.
    void Askew(const Divided& d) {
        if(!d.own)return;
        bool some=false;
        for(std::size_t i=d.first;i<d.first+d.Pieces() && !some;++i)some=(state_[i]&kCut)!=0;
        if(!some || !Met(d))return;
        const Vec corner=Corner(d.cell);
        std::vector<Shape> shapes;
        std::vector<std::array<std::int64_t,6>> boxes;
        for(std::uint32_t k=begin_[d.cell];k<begin_[d.cell+1];++k) {
            const Face& f=faces_[in_[k]];
            if(Lies(f,corner)) {
                bool ends=false;
                const Meeting meets(f);
                Each(d,[&](const At3& p) {
                    if(ends || (state_[d.Index(p)]&kCut)==0)return;
                    Vec low,high;
                    for(std::size_t a=0;a<3;++a){low[a]=corner[a]+d.cuts[a][p[a]]-1;high[a]=corner[a]+d.cuts[a][p[a]+1]+1;}
                    ends=meets(low,high);
                });
                if(!ends)continue;
            }
            if(Take(f,corner,&shapes,&boxes))plated_[k]=true;
        }
        Lay(d.cell,corner,&shapes,&boxes);
    }
    bool Take(const Face& f,const Vec& corner,std::vector<Shape>* shapes,std::vector<std::array<std::int64_t,6>>* boxes) const {
        Shape shape;
        std::array<std::int64_t,6> box;
        if(!Clipped(f,corner,&shape,&box))return false;
        if(Slim(box))boxes->push_back(box); else if(shape.area>0){shape.Bound();shapes->push_back(std::move(shape));}
        return true;
    }
    void Lay(std::uint32_t cell,const Vec& corner,std::vector<Shape>* some,std::vector<std::array<std::int64_t,6>>* slim) {
        std::vector<Shape>& shapes=*some;
        std::vector<std::array<std::int64_t,6>>& boxes=*slim;
        for(bool again=true;again;) {
            again=false;
            for(std::size_t i=0;i<boxes.size();++i)for(std::size_t j=boxes.size()-1;j>i;--j) {
                std::array<std::int64_t,6> both=boxes[i];
                for(std::size_t a=0;a<3;++a){both[a]=std::min(both[a],boxes[j][a]);both[a+3]=std::max(both[a+3],boxes[j][a+3]);}
                if(!Slim(both))continue;
                bool apart=false;                   // not over a gap
                for(std::size_t a=0;a<3;++a)apart|=boxes[j][a]>boxes[i][a+3]+kSheet || boxes[i][a]>boxes[j][a+3]+kSheet;
                if(apart)continue;
                boxes[i]=both;
                boxes.erase(boxes.begin()+static_cast<std::ptrdiff_t>(j));
                again=true;
            }
        }
        for(std::array<std::int64_t,6> box:boxes) {
            Thicken(&box);
            for(std::size_t a=0;a<6;++a)box[a]+=corner[a%3];
            Give(cell,box);
        }
        std::sort(shapes.begin(),shapes.end(),[](const Shape& p,const Shape& q) noexcept {
            return p.axis!=q.axis ? p.axis<q.axis : p.up!=q.up ? p.up<q.up : p.area!=q.area ? p.area>q.area : p.at<q.at;
        });
        for(bool again=true;again;) {
            again=false;
            for(std::size_t i=0;i<shapes.size();++i)for(std::size_t j=shapes.size()-1;j>i;--j)if(Join(&shapes[i],shapes[j])) {
                shapes.erase(shapes.begin()+static_cast<std::ptrdiff_t>(j));
                again=true;
            }
        }
        for(Shape& s:shapes)if(!Even(s,cell,corner))Give(cell,s,corner);
    }
    // One that lies along the axes, sides and all: a box, which costs a twentieth of a plate. False: it is none.
    bool Even(const Shape& s,std::uint32_t cell,const Vec& corner) {
        if(s.at.size()!=4)return false;
        const std::size_t a=s.axis,b=(a+1)%3,c=(a+2)%3;
        std::array<std::int64_t,6> box=kNothing;
        for(const At3& p:s.at)for(std::size_t k=0;k<3;++k){box[k]=std::min<std::int64_t>(box[k],p[k]);box[k+3]=std::max<std::int64_t>(box[k+3],p[k]);}
        if(box[a+3]-box[a]>1)return false;
        unsigned corners=0;             // each of the four has to have one: a triangle's tip cut off a hair before its end is two at one
        for(const At3& p:s.at) {
            for(const std::size_t k:{b,c})if(p[k]>box[k]+1 && p[k]<box[k+3]-1)return false;
            corners|=1u<<((2*p[b]>box[b]+box[b+3] ? 1 : 0)+(2*p[c]>box[c]+box[c+3] ? 2 : 0));
        }
        if(corners!=15)return false;
        const std::int64_t at=s.up ? box[a+3] : box[a];
        const int behind=s.behind!=0 ? s.behind : a==1 ? -1 : 0;
        box[a]=behind<0 ? at-kSheet : behind>0 ? at : at-kSheet/2;
        box[a+3]=box[a]+kSheet;
        Thicken(&box);
        for(std::size_t k=0;k<6;++k)box[k]+=corner[k%3];
        Give(cell,box);
        return true;
    }
    void Give(std::uint32_t cell,Shape& s,const Vec& corner) {
        const std::uint32_t owner=Owner(cell);
        if(owner==kNone)return;
        const std::size_t b=(s.axis+1)%3,c=(s.axis+2)%3;
        while(s.at.size()>kCorners) {           // without the one that matters least
            std::size_t least=0;
            std::int64_t lost=INT64_MAX;
            for(std::size_t i=0;i<s.at.size();++i) {
                const At3 &p=s.at[(i+s.at.size()-1)%s.at.size()],&q=s.at[i],&r=s.at[(i+1)%s.at.size()];
                const std::int64_t area=Size(std::int64_t{q[b]-p[b]}*(r[c]-p[c])-std::int64_t{q[c]-p[c]}*(r[b]-p[b]));
                if(area<lost){lost=area;least=i;}
            }
            s.at.erase(s.at.begin()+static_cast<std::ptrdiff_t>(least));
        }
        const Vec to=Corner(owner);
        std::array<std::int16_t,27> plate{};    // axis, corners, depth, the corners
        plate[0]=static_cast<std::int16_t>(s.axis);
        plate[1]=static_cast<std::int16_t>(s.at.size());
        const int behind=s.behind!=0 ? s.behind : s.axis==1 ? -1 : 0;
        plate[2]=static_cast<std::int16_t>(behind<0 ? -kSheet : kSheet);
        for(std::size_t i=0;i<s.at.size();++i)for(std::size_t a=0;a<3;++a)
            plate[3+3*i+a]=static_cast<std::int16_t>(s.at[i][a]+corner[a]-to[a]-(a==s.axis && behind==0 ? kSheet/2 : 0));
        plates_.emplace_back(owner,plate);
    }
    // Which way along an axis a face's unseen side is: -1, 1, or 0 when nobody knows.
    int Behind(const Face& f,std::size_t axis) const noexcept {
        if(side_==kUnknown || side_==kNeither || f.normal[axis]==0)return 0;
        return (f.normal[axis]>0)==(side_==0) ? -1 : 1;
    }
    // In this cell: the next one may have no more than its edge.
    bool Plated(std::uint32_t f,std::uint32_t cell) const noexcept {
        for(std::uint32_t k=begin_[cell];k<begin_[cell+1];++k)if(in_[k]==f)return plated_[k];
        return false;
    }
    // Between air and air a surface; between air and a room anything.
    void Sheets() {
        for(std::size_t k=0;k<divided_.size();++k) {
            const Divided& d=divided_[k];
            const Vec corner=Corner(d.cell);
            // `in`: the cell it is given to; `w`: where the matter begins, behind (`up`) or before
            const auto close=[&](std::uint32_t in,std::size_t a,bool up,std::int64_t w,const std::array<std::int64_t,4>& at) {      // b0 b1 c0 c1
                std::array<std::int64_t,6> box;
                box[a]=up ? w : w-kSheet;box[a+3]=box[a]+kSheet;
                box[(a+1)%3]=at[0];box[(a+1)%3+3]=at[1];
                box[(a+2)%3]=at[2];box[(a+2)%3+3]=at[3];
                Give(in,box);
            };
            const auto across=[](const Divided& e,const Vec& low,const At3& p,std::size_t a) -> std::array<std::int64_t,4> {
                const std::size_t b=(a+1)%3,c=(a+2)%3;
                return {low[b]+e.cuts[b][p[b]],low[b]+e.cuts[b][p[b]+1],low[c]+e.cuts[c][p[c]],low[c]+e.cuts[c][p[c]+1]};
            };
            const auto shut=[](std::uint8_t s) { return (s&kRoom)!=0 && (s&kAir)==0; };      // a room's, that no air gets to
            for(std::size_t n=linkAt_[k];n<linkAt_[k+1];++n) {
                const Link& l=links_[n];
                const std::uint8_t one=state_[l.one],other=state_[l.other];
                if(((one|other)&kFull)!=0 || (shut(one) && shut(other)))continue;
                const Divided& e=l.other<d.first+d.Pieces() && l.other>=d.first ? d : *Of(d.cell+(l.axis==0 ? 1u : l.axis==2 ? static_cast<std::uint32_t>(size_[0]) : static_cast<std::uint32_t>(size_[0]*size_[2])));
                const At3 p=d.Place(l.one);
                std::array<std::int64_t,4> at=across(d,corner,p,l.axis);
                if(&e!=&d) {                            // as much as the two have in common
                    const std::array<std::int64_t,4> there=across(e,Corner(e.cell),e.Place(l.other),l.axis);
                    for(std::size_t s=0;s<4;s+=2){at[s]=std::max(at[s],there[s]);at[s+1]=std::min(at[s+1],there[s+1]);}
                }
                const std::int64_t drawn=l.face==kNone ? 0 : Where(faces_[l.face],l.axis,at[0]+at[1],at[2]+at[3]);
                std::uint32_t in=l.second ? e.cell : d.cell;     // where the face is met: both cells may have some of it
                if(const std::int64_t edge=corner[l.axis]+cell_[l.axis];&e!=&d && l.face!=kNone && faces_[l.face].low[l.axis]!=faces_[l.face].high[l.axis])
                    in=drawn>=edge ? e.cell : d.cell;
                if(l.face!=kNone && Plated(l.face,in))continue;
                if(!shut(one) && !shut(other)) {
                    if(l.face!=kNone)drawn_.emplace_back(in,l.face);
                    continue;
                }
                const bool up=shut(other);              // towards the room
                if(l.face==kNone && (((up ? other : one)&kCut)!=0 || ((up ? one : other)&(kSolid|kRoom))==0))continue;
                close(up ? d.cell : e.cell,l.axis,up,l.face!=kNone ? drawn : corner[l.axis]+d.cuts[l.axis][p[l.axis]+1],at);
            }
            for(std::size_t n=sideAt_[k];n<sideAt_[k+1];++n) {
                const Side& s=sides_[n];
                const std::uint8_t mine=state_[s.piece];
                if((mine&kFull)!=0 || shut(mine))continue;
                if(!s.air) {
                    if((mine&(kSolid|kRoom))!=0)close(d.cell,s.axis,s.up,corner[s.axis]+(s.up ? cell_[s.axis] : 0),across(d,corner,d.Place(s.piece),s.axis));
                } else if(s.face!=kNone && !Plated(s.face,d.cell))drawn_.emplace_back(d.cell,s.face);
            }
        }
    }
    // Both along one axis' plane as far as the cell goes, looking the same way.
    bool Flush(const Face& f,const Face& g,const Vec& corner) const noexcept {
        const std::size_t a=f.axis,b=(a+1)%3,c=(a+2)%3;
        if(g.axis!=a || (f.normal[a]>0)!=(g.normal[a]>0) || !Lies(f,corner) || !Lies(g,corner))return false;
        const std::int64_t u=2*corner[b]+cell_[b],v=2*corner[c]+cell_[c];
        return std::abs(Where(f,a,u,v)-Where(g,a,u,v))<=detail_->even;
    }
    void LayDrawn() {
        std::sort(drawn_.begin(),drawn_.end());
        drawn_.erase(std::unique(drawn_.begin(),drawn_.end()),drawn_.end());
        std::vector<Shape> shapes;
        std::vector<std::array<std::int64_t,6>> boxes;
        for(std::size_t i=0;i<drawn_.size();) {
            const std::uint32_t cell=drawn_[i].first;
            const Vec corner=Corner(cell);
            shapes.clear();
            boxes.clear();
            const std::size_t first=i;
            while(i<drawn_.size() && drawn_[i].first==cell)++i;
            // and what lies in one plane with them there: no piece's middle may be on a narrow one
            for(std::uint32_t k=begin_[cell];k<begin_[cell+1];++k)if(const Face& f=faces_[in_[k]];std::any_of(
                    drawn_.begin()+static_cast<std::ptrdiff_t>(first),drawn_.begin()+static_cast<std::ptrdiff_t>(i),
                    [&](const auto& one) { return one.second==in_[k] || Flush(faces_[one.second],f,corner); }))
                if(Take(f,corner,&shapes,&boxes))plated_[k]=true;
            Lay(cell,corner,&shapes,&boxes);
        }
    }

    // The matter that air or a room is next to: no plate is before it.
    void Shown() {
        shown_.assign(pieces_,false);
        const auto empty=[](std::uint8_t s) { return (s&kFull)==0 && (s&(kAir|kCut))!=kCut; };
        for(const Link& l:links_) {
            const std::uint8_t one=state_[l.one],other=state_[l.other];
            if((one&kFull) && empty(other))shown_[l.one]=true;
            if((other&kFull) && empty(one))shown_[l.other]=true;
        }
        for(const Side& s:sides_)shown_[s.piece]=true;
    }
    // A cell's matter as boxes: runs along x, joined along z, then y (as Boxes does with whole cells).
    void Cover(const Divided& d,std::vector<Box6>* out) {
        const auto full=[&](std::int32_t x,std::int32_t y,std::int32_t z) -> std::uint8_t& { return state_[d.Index({x,y,z})]; };
        std::int64_t most=0,kept=0;
        Box6 hidden{};
        Each(d,[&](const At3& p) {
            if(!(full(p[0],p[1],p[2])&kFull))return;
            At3 to{p[0]+1,p[1]+1,p[2]+1};
            const auto all=[&](std::int32_t y0,std::int32_t y1,std::int32_t z0,std::int32_t z1) {
                for(std::int32_t y=y0;y<y1;++y)for(std::int32_t z=z0;z<z1;++z)for(std::int32_t x=p[0];x<to[0];++x)if(!(full(x,y,z)&kFull))return false;
                return true;
            };
            while(to[0]<d.count[0] && (full(to[0],p[1],p[2])&kFull))++to[0];
            while(to[2]<d.count[2] && all(p[1],p[1]+1,to[2],to[2]+1))++to[2];
            while(to[1]<d.count[1] && all(to[1],to[1]+1,p[2],to[2]))++to[1];
            for(std::int32_t y=p[1];y<to[1];++y)for(std::int32_t z=p[2];z<to[2];++z)for(std::int32_t x=p[0];x<to[0];++x)
                full(x,y,z)&=static_cast<std::uint8_t>(~kFull);
            Box6 box;
            for(std::size_t a=0;a<3;++a){box[a]=d.cuts[a][p[a]];box[a+3]=d.cuts[a][to[a]];}
            if(detail_->shown) {
                bool keep=false;
                for(std::int32_t y=p[1];y<to[1];++y)for(std::int32_t z=p[2];z<to[2];++z)for(std::int32_t x=p[0];x<to[0];++x)keep=keep || shown_[d.Index({x,y,z})];
                const std::int64_t size=std::int64_t{box[3]-box[0]}*(box[4]-box[1])*(box[5]-box[2]);
                if(!keep) {                     // the largest, if it is larger than those that are kept
                    if(size>most){most=size;hidden=box;}
                    return;
                }
                kept=std::max(kept,size);
            }
            out->push_back(box);
        });
        if(most>kept)out->push_back(hidden);
    }
    // What is drawn in a cell where all pieces were left empty: its larger faces, as they lie (Lay); of one that is only touched, the
    // same as its neighbour has. Nothing for a cell that has no more of any than an edge: whose face it is has it.
    void Least(const Divided& d,std::vector<Box6>* parts,std::vector<std::array<std::int16_t,27>>* plates) {
        const Vec corner=Corner(d.cell);
        const Vec top{corner[0]+cell_[0],corner[1]+cell_[1],corner[2]+cell_[2]};
        std::vector<std::pair<std::int64_t,std::uint32_t>> found;       // its width across, the face
        std::int64_t most=0;
        for(std::uint32_t k=begin_[d.cell];k<begin_[d.cell+1];++k) {
            const Face& f=faces_[in_[k]];
            std::array<std::int64_t,6> box=kNothing;
            if(!Within(f,corner,top,&box))continue;
            const std::size_t b=(f.axis+1)%3,c=(f.axis+2)%3;
            const std::int64_t wide=(box[b+3]-box[b])*(box[c+3]-box[c]);
            found.emplace_back(wide,in_[k]);
            most=std::max(most,wide);
        }
        std::vector<Shape> shapes;
        std::vector<std::array<std::int64_t,6>> boxes;
        for(const auto& [wide,f]:found)if(4*wide>=most)Take(faces_[f],corner,&shapes,&boxes);
        decltype(more_) more;
        decltype(plates_) flat;
        more.swap(more_);flat.swap(plates_);    // those of all cells are sorted already: this one's by themselves
        Lay(d.cell,corner,&shapes,&boxes);
        more.swap(more_);flat.swap(plates_);
        for(const auto& [cell,part]:more)parts->push_back(part);
        for(const auto& [cell,plate]:flat)plates->push_back(plate);
        std::sort(parts->begin(),parts->end());
        parts->erase(std::unique(parts->begin(),parts->end()),parts->end());
        std::sort(plates->begin(),plates->end());
        plates->erase(std::unique(plates->begin(),plates->end()),plates->end());
    }

    void Collect() {
        if(detail_->shown)Shown();
        for(const Divided& d:divided_)if(!d.solid && !d.room && d.own) {
            std::vector<Box6> boxes;
            Cover(d,&boxes);
            const Vec corner=Corner(d.cell);
            for(const Box6& b:boxes)Give(d.cell,{corner[0]+b[0],corner[1]+b[1],corner[2]+b[2],corner[0]+b[3],corner[1]+b[4],corner[2]+b[5]});
        }
        std::sort(more_.begin(),more_.end());
        more_.erase(std::unique(more_.begin(),more_.end()),more_.end());
        std::sort(plates_.begin(),plates_.end());
        plates_.erase(std::unique(plates_.begin(),plates_.end()),plates_.end());
        const Box6 whole=Whole();
        std::size_t next=0,after=0;
        for(std::uint32_t i=0;i<grid_.cells.size();++i) {
            if(!IsSolid(grid_.cells[i]))continue;
            Own own{i,IsBare(i),{},{}};
            const Divided* const d=Of(i);
            if(d!=nullptr && d->own)Cover(*d,&own.parts); else if(!own.bare)own.parts.push_back(whole);
            const bool all=own.parts.size()==1 && own.parts[0]==whole;
            for(;next<more_.size() && more_[next].first==i;++next)if(!all || Past(more_[next].second))own.parts.push_back(more_[next].second);
            for(;after<plates_.size() && plates_[after].first==i;++after)own.plates.push_back(plates_[after].second);
            if(own.parts.empty() && own.plates.empty() && !own.bare)Least(*d,&own.parts,&own.plates);
            if(own.parts.size()==1 && own.parts[0]==whole && own.plates.empty())continue;
            std::sort(own.parts.begin(),own.parts.end());
            own_.push_back(std::move(own));
        }
    }
    // What is drawn with nothing to meet by it: more bars in a cell than it can be divided for, or none of the pieces' middles behind
    // them (a rail, a ladder, a grating, a thin sign). Each is laid as it is, a bar with all its sides one box.
    void Complete() {
        constexpr std::uint32_t kAll=UINT32_MAX-1;          // a whole cell: that much of it is there
        std::vector<std::uint32_t> of(grid_.cells.size(),kNone);
        for(std::uint32_t i=0;i<grid_.cells.size();++i)if(IsSolid(grid_.cells[i]))of[i]=kAll;
        for(std::uint32_t i=0;i<own_.size();++i)of[own_[i].cell]=i;
        // The parts that reach into a cell, or as far as counts beside it.
        std::vector<std::pair<std::uint32_t,std::array<std::int64_t,6>>> by;
        for(const Own& own:own_)for(const Box6& part:own.parts) {
            const Vec corner=Corner(own.cell);
            std::array<std::int64_t,6> box;
            At3 low,high;
            for(std::size_t a=0;a<3;++a) {
                box[a]=corner[a]+part[a]-kBy;box[a+3]=corner[a]+part[a+3]+kBy;
                low[a]=static_cast<std::int32_t>(std::max<std::int64_t>(0,detail::FloorDiv(box[a],cell_[a])));
                high[a]=static_cast<std::int32_t>(std::min<std::int64_t>(size_[a]-1,detail::FloorDiv(box[a+3],cell_[a])));
            }
            At3 at;
            for(at[1]=low[1];at[1]<=high[1];++at[1])for(at[2]=low[2];at[2]<=high[2];++at[2])for(at[0]=low[0];at[0]<=high[0];++at[0])
                if(const Divided* const d=Of(Number(at));d!=nullptr && d->own)by.emplace_back(Number(at),box);
        }
        if(known_!=nullptr)by.clear();
        std::stable_sort(by.begin(),by.end(),[](const auto& p,const auto& q) noexcept { return p.first<q.first; });
        more_.clear();
        plates_.clear();
        bars_=true;
        std::size_t next=0;
        std::vector<Shape> shapes;
        std::vector<std::array<std::int64_t,6>> boxes;
        for(const Divided& d:divided_) {
            if(!d.own)continue;
            while(next<by.size() && by[next].first<d.cell)++next;
            std::size_t last=next;
            while(last<by.size() && by[last].first==d.cell)++last;
            const Vec corner=Corner(d.cell);
            const At3 here=Cell(d.cell);
            const auto met=[&](const Vec& p) {
                for(std::size_t i=next;i<last;++i) {
                    const auto& b=by[i].second;
                    if(p[0]>=b[0] && p[0]<=b[3] && p[1]>=b[1] && p[1]<=b[4] && p[2]>=b[2] && p[2]<=b[5])return true;
                }
                At3 low,high,at;
                for(std::size_t a=0;a<3;++a) {
                    low[a]=static_cast<std::int32_t>(detail::FloorDiv(p[a]-kBy,cell_[a]));
                    high[a]=static_cast<std::int32_t>(detail::FloorDiv(p[a]+kBy,cell_[a]));
                }
                for(at[1]=low[1];at[1]<=high[1];++at[1])for(at[2]=low[2];at[2]<=high[2];++at[2])for(at[0]=low[0];at[0]<=high[0];++at[0])
                    if(In(at) && of[Number(at)]==kAll)return true;
                return false;
            };
            shapes.clear();
            boxes.clear();
            for(std::uint32_t k=begin_[d.cell];k<begin_[d.cell+1];++k) {
                if(plated_[k])continue;
                const Face& f=faces_[in_[k]];
                if(known_!=nullptr) {
                    if(std::binary_search(known_->lacks.begin(),known_->lacks.end(),k))Take(f,corner,&shapes,&boxes);
                    continue;
                }
                const Clip clip(f,corner,{corner[0]+cell_[0],corner[1]+cell_[1],corner[2]+cell_[2]});
                if(clip.count<3)continue;
                // One that lies between two cells is in both: it is the further one's.
                bool mine=true;
                for(std::size_t a=0;a<3 && mine;++a) {
                    bool all=here[a]+1<size_[a];
                    for(std::size_t i=0;i<clip.count && all;++i)all=clip.at[i][a]==(corner[a]+cell_[a])*kFine;
                    mine=!all;
                }
                if(!mine)continue;
                bool lacks=false;
                for(std::size_t i=1;i+1<clip.count && !lacks;++i) {
                    const Vec &p=clip.at[0],&q=clip.at[i],&r=clip.at[i+1];
                    std::int64_t wide=0;
                    for(std::size_t a=0;a<3;++a)wide=std::max(wide,std::max({p[a],q[a],r[a]})-std::min({p[a],q[a],r[a]}));
                    const std::int64_t n=wide/(2*kBy*kFine)+1;
                    for(std::int64_t u=0;u<n && !lacks;++u)for(std::int64_t v=0;u+v<n && !lacks;++v) {     // the middles of so many by so many
                        Vec at;
                        for(std::size_t a=0;a<3;++a)at[a]=detail::FloorDiv(p[a]*3*n+(q[a]-p[a])*(3*u+1)+(r[a]-p[a])*(3*v+1),3*n*kFine);
                        lacks=!met(at);
                    }
                }
                if(lacks){lacks_.push_back(k);Take(f,corner,&shapes,&boxes);}
            }
            next=last;
            if(!shapes.empty() || !boxes.empty())Lay(d.cell,corner,&shapes,&boxes);
        }
        bars_=false;
        const auto to=[&](std::uint32_t cell) -> Own& {
            if(of[cell]==kAll) {
                of[cell]=static_cast<std::uint32_t>(own_.size());
                own_.push_back({cell,false,{Whole()},{}});
            }
            return own_[of[cell]];
        };
        for(const auto& [cell,part]:more_)to(cell).parts.push_back(part);
        for(const auto& [cell,plate]:plates_)to(cell).plates.push_back(plate);
        const auto once=[](auto* some) { std::sort(some->begin(),some->end());some->erase(std::unique(some->begin(),some->end()),some->end()); };
        if(!more_.empty() || !plates_.empty())for(Own& own:own_){once(&own.parts);once(&own.plates);}
        std::sort(own_.begin(),own_.end(),[](const Own& p,const Own& q) noexcept { return p.cell<q.cell; });
    }
    Box6 Whole() const noexcept { return {0,0,0,static_cast<std::int16_t>(cell_[0]),static_cast<std::int16_t>(cell_[1]),static_cast<std::int16_t>(cell_[2])}; }
    std::shared_ptr<const Forms> Write() const {
        auto out=std::make_shared<Forms>();
        out->size=grid_.size;
        out->first.push_back(0);
        out->firstStand.push_back(0);
        std::map<std::pair<std::vector<Box6>,std::vector<Row>>,std::uint32_t> known;
        std::map<Row,std::uint32_t> plates;
        std::int32_t row=0;
        out->rows.push_back(0);
        for(const Own& own:own_) {
            const At3 at=Cell(own.cell);
            for(;row<at[1]*size_[2]+at[2];++row)out->rows.push_back(static_cast<std::uint32_t>(out->x.size()));
            const auto [form,fresh]=known.try_emplace({own.parts,own.plates},static_cast<std::uint32_t>(known.size()));
            if(fresh) {
                for(const Box6& b:own.parts)out->parts.push_back({{b[0],b[1],b[2]},{b[3],b[4],b[5]}});
                out->first.push_back(static_cast<std::uint32_t>(out->parts.size()));
                for(const Row& r:own.plates) {
                    Row shape=r;
                    for(std::size_t c=0;c<static_cast<std::size_t>(r[1]);++c)for(std::size_t a=0;a<3;++a)shape[3+3*c+a]=static_cast<std::int16_t>(r[3+3*c+a]-r[3+a]);
                    const auto [plate,other]=plates.try_emplace(shape,static_cast<std::uint32_t>(plates.size()));
                    if(other) {
                        Plate p;
                        p.axis=static_cast<std::uint8_t>(r[0]);p.corners=static_cast<std::uint8_t>(r[1]);p.depth=r[2];
                        for(std::size_t c=0;c<p.corners;++c)for(std::size_t a=0;a<3;++a)p.at[c][a]=shape[3+3*c+a];
                        out->plates.push_back(p);
                    }
                    out->stands.push_back({plate->second,{r[3],r[4],r[5]}});
                }
                out->firstStand.push_back(static_cast<std::uint32_t>(out->stands.size()));
            }
            out->x.push_back(static_cast<std::uint16_t>(at[0]));
            out->form.push_back(form->second);
        }
        for(;row<size_[1]*size_[2];++row)out->rows.push_back(static_cast<std::uint32_t>(out->x.size()));
        const std::vector<unsigned char> bytes=EncodeForms(*out);
        out->hash=HashBytes(bytes.data(),bytes.size());
        return out;
    }
    bool Past(const Box6& b) const noexcept {
        for(std::size_t a=0;a<3;++a)if(b[a]<0 || b[a+3]>cell_[a])return true;
        return false;
    }

public:
    static std::uint64_t HashBytes(const unsigned char* bytes,std::size_t size) noexcept {
        std::uint64_t h=0xCBF29CE484222325ull;
        for(std::size_t i=0;i<size;++i)h=(h^bytes[i])*0x100000001B3ull;
        return h!=0 ? h : 1;
    }

private:
    const Grid& grid_;
    const Matter* matter_;
    const Detail* detail_;
    const Known* known_=nullptr;
    At3 cell_,size_;
    std::vector<Face> faces_;
    std::vector<std::uint32_t> begin_,in_;
    std::vector<Bounds> bounds_;                            // as in_
    std::array<std::uint32_t,16> walls_=[] { std::array<std::uint32_t,16> none;none.fill(kNone);return none; }();     // Open's: the last faces that stopped some
    std::size_t last_=0;                                    // the way the last one was seen
    std::vector<std::uint8_t> clear_;                       // by cell: Clear
    std::vector<std::uint64_t> ways_;                       // by cell: Lit
    std::vector<bool> bare_;
    bool again_=false;
    std::vector<std::uint32_t> fresh_;                  // the cells of what it found since
    std::uint32_t near_=kNone;                          // Drawn's last
    std::unordered_set<std::uint64_t> shut_;            // places Undrawn found out of sight, or with something drawn near
    std::vector<bool> outside_;                         // by cell: Outside
    static constexpr std::uint8_t kNot=0,kNotSeen=1,kIsSeen=2;
    std::vector<std::uint8_t> looked_;                  // by piece: whether Seen found that one sees it at a slant
    std::vector<std::uint32_t> open_;                   // pieces that Undrawn found
    std::vector<std::uint64_t> reached_;                // by cell (Bare)
};

constexpr std::uint32_t kMagic=0x32465856u;     // 'VXF2'
constexpr std::int32_t kWidest=kUnit*16;        // no part reaches further from its cell's corner

void Number(std::vector<unsigned char>* out,std::uint32_t n) {
    for(;n>=0x80;n>>=7)out->push_back(static_cast<unsigned char>(n|0x80));
    out->push_back(static_cast<unsigned char>(n));
}
// Every corner a turn the same way, once round.
bool Convex(const Plate& p) noexcept {
    const std::size_t b=(p.axis+1u)%3,c=(p.axis+2u)%3;
    for(std::size_t i=0;i<p.corners;++i) {
        const auto &o=p.at[i],&q=p.at[(i+1)%p.corners];
        for(std::size_t k=2;k<p.corners;++k) {
            const auto& r=p.at[(i+k)%p.corners];
            if(std::int64_t{q[b]-o[b]}*(r[c]-o[c])-std::int64_t{q[c]-o[c]}*(r[b]-o[b])<=0)return false;
        }
    }
    return true;
}
std::uint32_t Folded(std::int32_t v) noexcept { return v<0 ? static_cast<std::uint32_t>(-v)*2-1 : static_cast<std::uint32_t>(v)*2; }

}  // namespace

namespace {

// Their bytes: 'VXK1', the detail, the hash, then each list as runs of numbers one after another: how many runs, and of each how far
// after the end of the last one it begins and how long it is, 7 bits a byte.
constexpr unsigned char kKnown[4]{'V','X','K','1'};
std::vector<unsigned char> Bytes(const Known& k) {
    std::vector<unsigned char> out(kKnown,kKnown+4);
    out.push_back(k.detail);
    for(int i=0;i<8;++i)out.push_back(static_cast<unsigned char>(k.hash>>8*i));
    for(const auto* const list:{&k.bare,&k.seen,&k.lacks}) {
        std::vector<std::pair<std::uint32_t,std::uint32_t>> runs;
        for(const std::uint32_t v:*list)if(!runs.empty() && runs.back().second==v)++runs.back().second; else runs.emplace_back(v,v+1);
        Number(&out,static_cast<std::uint32_t>(runs.size()));
        std::uint32_t end=0;
        for(const auto& [first,last]:runs){Number(&out,first-end);Number(&out,last-first);end=last;}
    }
    return out;
}
// `most`: more numbers than that no building has.
bool Of(const unsigned char* bytes,std::size_t size,Known* k) {
    constexpr std::uint64_t kMost=1u<<28;
    if(size<13 || !std::equal(kKnown,kKnown+4,bytes))return false;
    k->detail=bytes[4];
    k->hash=0;
    for(int i=0;i<8;++i)k->hash|=std::uint64_t{bytes[5+i]}<<8*i;
    std::size_t at=13;
    const auto number=[&](std::uint64_t* n) {
        *n=0;
        for(int shift=0;shift<35;shift+=7) {
            if(at>=size)return false;
            const unsigned char b=bytes[at++];
            *n|=std::uint64_t{b&0x7Fu}<<shift;
            if(b<0x80)return true;
        }
        return false;
    };
    std::uint64_t all=0;
    for(auto* const list:{&k->bare,&k->seen,&k->lacks}) {
        std::uint64_t runs=0,end=0;
        if(!number(&runs))return false;
        for(;runs!=0;--runs) {
            std::uint64_t gap=0,length=0;
            if(!number(&gap) || !number(&length) || length==0 || (all+=length)>kMost || end+gap+length>UINT32_MAX)return false;
            for(std::uint64_t v=end+gap;v<end+gap+length;++v)list->push_back(static_cast<std::uint32_t>(v));
            end+=gap+length;
        }
    }
    return at==size && k->detail<std::size(kDetails);
}
std::shared_ptr<const Forms> Found(const Grid& grid,const std::vector<Triangle>& surfaces,const Matter* matter,std::vector<unsigned char>* known) {
    if(!detail::Usable(grid))return nullptr;
    std::unique_ptr<Maker> maker;
    std::int32_t relief=0;
    for(std::uint8_t i=0;i<std::size(kDetails);++i) {
        const Detail& detail=kDetails[i];
        if(detail.relief!=0 && matter!=nullptr)return nullptr;          // what is matter is told of the places as they are
        if(maker!=nullptr && detail.relief==relief)maker->Next(detail); else {
            maker=std::make_unique<Maker>(grid,matter,detail);
            relief=detail.relief;
            if(!maker->Take(surfaces))return nullptr;
        }
        if(auto forms=maker->Make()) {
            if(known!=nullptr)*known=Bytes(maker->Found(i,forms->hash));
            return forms;
        }
    }
    return nullptr;
}

}  // namespace

std::shared_ptr<const Forms> FormsOf(const Grid& grid,const std::vector<Triangle>& surfaces,std::vector<unsigned char>* known) { return Found(grid,surfaces,nullptr,known); }
std::shared_ptr<const Forms> FormsOf(const Grid& grid,const std::vector<Triangle>& surfaces,const Matter& matter) { return Found(grid,surfaces,&matter,nullptr); }
std::shared_ptr<const Forms> FormsKnown(const Grid& grid,const std::vector<Triangle>& surfaces,const unsigned char* bytes,std::size_t size) {
    Known known;
    if(!detail::Usable(grid) || !Of(bytes,size,&known))return nullptr;
    Maker maker(grid,nullptr,kDetails[known.detail]);
    return maker.Take(surfaces) ? maker.Make(&known) : nullptr;
}

bool Attach(Grid* grid,std::shared_ptr<const Forms> forms) noexcept {
    if(grid->formsHash!=(forms ? forms->hash : 0))return false;
    grid->forms=std::move(forms);
    return true;
}

//   u32 magic 'VXF2', then numbers of 7 bits a byte (the lowest first, bit 7: more follow; one with a sign: 0 -1 1 -2 2 ... as
//   0 1 2 3 4 ...): size x y z | cells | forms | plates, then
//   a plate: its axis and 3 times its corners over three, depth, x y z of the corners but the first
//   a form: how many parts, each low x y z, high x y z; how many stands, each its plate, x y z
//   a cell: how many after the last one, its form
std::vector<unsigned char> EncodeForms(const Forms& forms) {
    std::vector<unsigned char> out{kMagic&0xFF,kMagic>>8&0xFF,kMagic>>16&0xFF,kMagic>>24};
    const auto count=static_cast<std::uint32_t>(forms.first.size()-1);
    for(const std::int32_t v:{forms.size.x,forms.size.y,forms.size.z})Number(&out,static_cast<std::uint32_t>(v));
    Number(&out,static_cast<std::uint32_t>(forms.x.size()));
    Number(&out,count);
    Number(&out,static_cast<std::uint32_t>(forms.plates.size()));
    for(const Plate& p:forms.plates) {
        Number(&out,p.axis+std::uint32_t{3}*(p.corners-3u));
        Number(&out,Folded(p.depth));
        for(std::size_t c=1;c<p.corners;++c)for(const std::int16_t v:p.at[c])Number(&out,Folded(v));
    }
    for(std::uint32_t f=0;f<count;++f) {
        Number(&out,forms.first[f+1]-forms.first[f]);
        for(std::uint32_t k=forms.first[f];k<forms.first[f+1];++k) {
            for(const std::int16_t v:forms.parts[k].low)Number(&out,Folded(v));
            for(const std::int16_t v:forms.parts[k].high)Number(&out,Folded(v));
        }
        Number(&out,forms.firstStand[f+1]-forms.firstStand[f]);
        for(std::uint32_t k=forms.firstStand[f];k<forms.firstStand[f+1];++k) {
            Number(&out,forms.stands[k].plate);
            for(const std::int16_t v:forms.stands[k].at)Number(&out,Folded(v));
        }
    }
    std::uint32_t last=0;
    for(std::size_t row=0;row+1<forms.rows.size();++row)for(std::uint32_t k=forms.rows[row];k<forms.rows[row+1];++k) {
        const std::uint32_t at=static_cast<std::uint32_t>(row)*static_cast<std::uint32_t>(forms.size.x)+forms.x[k]+1;
        Number(&out,at-last-1);
        Number(&out,forms.form[k]);
        last=at;
    }
    return out;
}

std::shared_ptr<const Forms> DecodeForms(const unsigned char* bytes,std::size_t size) {
    std::size_t at=4;
    if(bytes==nullptr || size<4 || (bytes[0]|bytes[1]<<8|bytes[2]<<16|static_cast<std::uint32_t>(bytes[3])<<24)!=kMagic)return nullptr;
    bool ok=true;
    const auto number=[&](std::uint32_t most) -> std::uint32_t {
        std::uint32_t n=0;
        for(unsigned shift=0;ok;shift+=7) {
            if(at==size || shift>21){ok=false;break;}
            const unsigned char b=bytes[at++];
            n|=static_cast<std::uint32_t>(b&0x7Fu)<<shift;
            if((b&0x80u)==0){if(b==0 && shift!=0)ok=false;break;}
        }
        if(n>most)ok=false;
        return ok ? n : 0;
    };
    const auto place=[&]() -> std::int16_t {
        const std::uint32_t n=number(2*kWidest);
        return static_cast<std::int16_t>(n&1 ? -static_cast<std::int32_t>((n+1)/2) : static_cast<std::int32_t>(n/2));
    };
    auto out=std::make_shared<Forms>();
    out->size.x=static_cast<std::int32_t>(number(4096));
    out->size.y=static_cast<std::int32_t>(number(4096));
    out->size.z=static_cast<std::int32_t>(number(4096));
    const std::uint32_t total=CellCount(out->size),cells=number(total),count=number(cells);
    if(!ok || total==0)return nullptr;
    out->first.push_back(0);
    out->firstStand.push_back(0);
    const std::uint32_t plates=number(1<<24);
    for(std::uint32_t k=0;k<plates && ok;++k) {
        Plate p;
        const std::uint32_t kind=number(3*(kCorners-2)-1);
        p.axis=static_cast<std::uint8_t>(kind%3);
        p.corners=static_cast<std::uint8_t>(3+kind/3);
        p.depth=place();
        for(std::size_t c=1;c<p.corners;++c)for(std::int16_t& v:p.at[c])v=place();
        ok=ok && p.depth!=0 && Convex(p);
        out->plates.push_back(p);
    }
    for(std::uint32_t f=0;f<count && ok;++f) {
        const std::uint32_t parts=number(4096);
        for(std::uint32_t k=0;k<parts && ok;++k) {
            Part p;
            for(std::int16_t& v:p.low)v=place();
            for(std::int16_t& v:p.high)v=place();
            for(int a=0;a<3;++a)ok=ok && p.low[a]<p.high[a];
            out->parts.push_back(p);
        }
        out->first.push_back(static_cast<std::uint32_t>(out->parts.size()));
        const std::uint32_t stands=number(4096);
        for(std::uint32_t k=0;k<stands && ok;++k) {
            Stand stand;
            stand.plate=number(plates);
            for(std::int16_t& v:stand.at)v=place();
            ok=ok && stand.plate<plates;
            out->stands.push_back(stand);
        }
        out->firstStand.push_back(static_cast<std::uint32_t>(out->stands.size()));
    }
    const auto wide=static_cast<std::uint32_t>(out->size.x);
    const std::size_t rows=total/wide;
    std::uint32_t next=0;
    for(std::uint32_t k=0;k<cells && ok;++k) {
        const std::uint32_t i=next+number(total);
        const std::uint32_t form=number(count);
        ok=ok && i<total && form<count;
        if(!ok)break;
        while(out->rows.size()<=i/wide)out->rows.push_back(static_cast<std::uint32_t>(out->x.size()));
        out->x.push_back(static_cast<std::uint16_t>(i%wide));
        out->form.push_back(form);
        next=i+1;
    }
    if(!ok || at!=size)return nullptr;
    while(out->rows.size()<=rows)out->rows.push_back(static_cast<std::uint32_t>(out->x.size()));
    out->hash=Maker::HashBytes(bytes,size);
    return out;
}

}  // namespace crew::voxel
