// Voxel buildings: a whole building's cells from its recipe, and whether a grid may be used (voxel_source.h;
// docs/plan-2026-12-22-voxel-buildings.md §4). Offline twin: pylib/voxel_recipe.py build, the same bytes; every rule here is
// there under the same name, and tests/test_voxel_bake.py compares them.
//
// The plan of a storey is the same all the way up, so columns, the core and the partitions stand on their own kind down to
// the footing. Every length is a whole number: a cell belongs to the building when its centre is within the rings.
//
//   rows, from below:  the footing (walls and columns down the skirt) | a slab whose top is the grade | a room, a slab, ...
//                      the last slab's top is the walls' top | the attic under a pitched roof | one empty row
#include "voxel_source.h"
#include "voxel_core_detail.h"
#include "voxel_forms.h"
#include <algorithm>
#include <map>
#include <cstdint>
#include <iterator>
#include <utility>

namespace crew::voxel {
namespace {

constexpr std::int32_t kPitch=6*kUnit;          // between columns, at most
constexpr std::int32_t kReach=kUnit*13/2;       // a floor's way to a column (Solve lets a slab span 7 m)
constexpr std::int32_t kEaves=kUnit*5/2;        // a pitched roof's way to a post under it (masonry spans 3 m)
constexpr std::int32_t kDoorWide=kUnit,kDoorHigh=kUnit*9/4;
constexpr std::int32_t kMostSide=kUnit*2048;    // a building's coordinates: products stay within 63 bits
// Of all rings together. The most any of the real places' 40 645 plans has: 211 corners, 7 rings, 68 roof triangles, whose
// bounds are 5 times the plan. More is no building, and would only keep whoever reads it busy.
constexpr std::size_t kMostRings=256,kMostCorners=4096,kMostPitches=4096;
constexpr std::int64_t kMostRoofing=64;
constexpr std::int32_t kMostRoom=kUnit*7;       // a room higher than this wants a floor (Sound)

std::int64_t FloorDiv(std::int64_t a,std::int64_t b) noexcept { const std::int64_t q=a/b;return a%b<0 ? q-1 : q; }   // b > 0
std::int32_t Round(std::int64_t a,std::int64_t b) noexcept { return static_cast<std::int32_t>(FloorDiv(2*a+b,2*b)); }

std::uint32_t Mix(std::uint32_t h,std::uint32_t v) noexcept {
    h=(h^v)*0x01000193u;
    h^=h>>15;
    h*=0x85EBCA6Bu;
    return h^h>>13;
}

// A cell for a side: the first from `base` up whose whole number comes within 1/64 m of it, else the closest.
std::int32_t FitSide(std::int32_t side,std::int32_t base) noexcept {
    std::int32_t best=base,least=INT32_MAX;
    for(std::int32_t c=base;c<=std::min(kMostCell,base+base/2);++c) {
        const std::int32_t n=std::max(1,Round(side,c)),off=std::abs(n*c-side);
        if(off<least){least=off;best=c;}
        if(off<=kUnit/64)break;
    }
    return best;
}
// A storey's rows: a slab and at least one of room; the number that leaves the storey's height the nearest to its own.
std::int32_t FitStorey(std::int32_t storey,std::int32_t base) noexcept {
    std::int32_t best=0,least=INT32_MAX;
    for(std::int32_t n=std::max(2,storey/base);n>=2 && (best==0 || storey/n<=base+base/4);--n) {
        const std::int32_t c=Round(storey,n),off=std::abs(n*c-storey);
        if(off<least){least=off;best=c;}
    }
    return best;
}

// The next base to try: a sixteenth more, kMostCell the last; 0 after it.
std::int32_t Coarser(std::int32_t base) noexcept { return base==kMostCell ? 0 : std::min(kMostCell,base+base/16); }
Int3 CellOf(Int3 extent,std::int32_t storey,std::int32_t base) noexcept {
    return {FitSide(extent.x,base),FitStorey(storey,base),FitSide(extent.z,base)};
}
std::int32_t Across(std::int32_t extent,std::int32_t cell) noexcept { return std::max(1,Round(extent,cell))+2*kMargin; }

// ---- The rings ----
std::int64_t Cross(Corner o,Corner a,Corner b) noexcept {
    return static_cast<std::int64_t>(a.x-o.x)*(b.z-o.z)-static_cast<std::int64_t>(a.z-o.z)*(b.x-o.x);
}
int Sign(std::int64_t v) noexcept { return v>0 ? 1 : v<0 ? -1 : 0; }
bool Crosses(Corner a,Corner b,Corner c,Corner d) noexcept {        // touching is not crossing
    return Sign(Cross(a,b,c))*Sign(Cross(a,b,d))<0 && Sign(Cross(c,d,a))*Sign(Cross(c,d,b))<0;
}
struct Edge { Corner a,b; };

bool RingsOk(const Recipe& r,std::vector<Edge>* edges) {
    if(r.rings.empty() || r.rings.size()>kMostRings)return false;
    for(std::size_t k=0;k<r.rings.size();++k) {
        const auto& ring=r.rings[k];
        if(ring.size()<3 || ring.size()>kMostCorners-edges->size())return false;
        std::int64_t area=0;
        for(std::size_t i=0;i<ring.size();++i) {
            const Corner a=ring[i],b=ring[(i+1)%ring.size()];
            if(a.x<-kMostSide || a.x>kMostSide || a.z<-kMostSide || a.z>kMostSide)return false;
            area+=static_cast<std::int64_t>(a.x)*b.z-static_cast<std::int64_t>(b.x)*a.z;
            edges->push_back({a,b});
        }
        if(area==0 || (area<0)!=(k==0))return false;
    }
    // From left to right: only what begins before an edge ends can cross it.
    std::vector<Edge> by=*edges;
    std::sort(by.begin(),by.end(),[](const Edge& p,const Edge& q) { return std::min(p.a.x,p.b.x)<std::min(q.a.x,q.b.x); });
    for(std::size_t i=0;i<by.size();++i) {
        const std::int32_t end=std::max(by[i].a.x,by[i].b.x);
        for(std::size_t j=i+1;j<by.size() && std::min(by[j].a.x,by[j].b.x)<end;++j)
            if(Crosses(by[i].a,by[i].b,by[j].a,by[j].b))return false;
    }
    return true;
}

// ---- The plan of a storey: what stands in a column of cells ----
enum class Use : std::uint8_t { outside, room, wall, column, core, door, partition, opening };   // opening: a partition's door
struct Plan {
    std::int32_t x=0,z=0;                       // the grid's sides
    std::vector<Use> use;
    std::size_t At(std::int32_t i,std::int32_t j) const noexcept { return static_cast<std::size_t>(j)*static_cast<std::size_t>(x)+static_cast<std::size_t>(i); }
    bool In(std::int32_t i,std::int32_t j) const noexcept { return use[At(i,j)]!=Use::outside; }
};

// Lines `pitch` apart at most over n cells, both ends on one: cell numbers.
std::vector<std::int32_t> Lines(std::int32_t n,std::int32_t pitch) {
    std::vector<std::int32_t> out{0};
    if(n<2)return out;
    const std::int32_t bays=(n-1+pitch-1)/pitch;
    for(std::int32_t k=1;k<=bays;++k)out.push_back((2*k*(n-1)+bays)/(2*bays));
    return out;
}

// The steps (sideways, through the plan) from the cells of `now`, `reach` at most. `may(from,to)`: whether a step can carry.
template<class May>
void Spread(const Plan& p,std::vector<std::size_t> now,std::vector<std::int32_t>* steps,std::int32_t reach,const May& may) {
    std::vector<std::size_t> next;
    const std::size_t row=static_cast<std::size_t>(p.x);
    for(const std::size_t i:now)(*steps)[i]=0;
    for(std::int32_t step=1;!now.empty() && step<=reach;++step) {
        next.clear();
        for(const std::size_t i:now)for(const std::size_t n:{i-1,i+1,i-row,i+row})         // the margin keeps them inside
            if(p.use[n]!=Use::outside && (*steps)[n]>step && may(i,n)){(*steps)[n]=step;next.push_back(n);}
        now.swap(next);
    }
}
// Cells the held ones do not reach: each, in order, is held itself and holds its own surroundings.
template<class May>
void Hold(const Plan& p,std::vector<std::uint8_t>* held,std::int32_t reach,const May& may) {
    std::vector<std::int32_t> steps(p.use.size(),INT32_MAX);
    std::vector<std::size_t> first;
    for(std::size_t i=0;i<p.use.size();++i)if((*held)[i])first.push_back(i);
    Spread(p,std::move(first),&steps,reach,may);
    for(std::size_t i=0;i<p.use.size();++i)if(p.use[i]!=Use::outside && steps[i]==INT32_MAX) {
        (*held)[i]=1;
        Spread(p,{i},&steps,reach,may);
    }
}

struct Look { Material wall;bool core;std::uint32_t partitions; };  // partitions: of a hundred bays
constexpr Look kLooks[5]{
    {Material::masonry,false,60},               // house
    {Material::concrete,true,70},               // apartment
    {Material::curtain,true,25},                // office
    {Material::curtain,true,20},                // tower
    {Material::masonry,false,0},                // hall
};

Plan PlanOf(const Recipe& r,const std::vector<Edge>& edges,const Grid& g) {
    Plan p;
    p.x=g.size.x;p.z=g.size.z;
    p.use.assign(static_cast<std::size_t>(p.x)*static_cast<std::size_t>(p.z),Use::outside);
    const std::int32_t m=kMargin,nx=p.x-2*m,nz=p.z-2*m;
    // Within a ring: an odd number of its edges to the right of the centre (doubled coordinates: the centre is a whole number).
    // Of the building: within the first and none of the others (the same hole may be there twice).
    std::vector<std::uint8_t> odd(static_cast<std::size_t>(p.x));
    std::vector<std::size_t> first(1,0);                        // each ring's edges are together
    for(const auto& ring:r.rings)first.push_back(first.back()+ring.size());
    for(std::size_t ring=0;ring<r.rings.size();++ring)for(std::int32_t j=m;j<m+nz;++j) {
        const std::int64_t cz=2*static_cast<std::int64_t>(g.origin.z)+(2*j+1)*static_cast<std::int64_t>(g.cell.z);
        std::fill(odd.begin(),odd.end(),std::uint8_t{0});
        for(std::size_t n=first[ring];n<first[ring+1];++n) {
            const Edge& e=edges[n];
            const std::int64_t az=2*static_cast<std::int64_t>(e.a.z),bz=2*static_cast<std::int64_t>(e.b.z);
            if((az>cz)==(bz>cz))continue;
            const std::int64_t ax=2*static_cast<std::int64_t>(e.a.x),bx=2*static_cast<std::int64_t>(e.b.x),up=bz>az ? 1 : -1;
            // cx < ax + (cz-az)(bx-ax)/(bz-az); the cells whose centre is left of the edge are turned over.
            const std::int64_t right=up*(ax*(bz-az)+(cz-az)*(bx-ax)),by=up*(bz-az);
            for(std::int32_t i=m;i<m+nx;++i) {
                const std::int64_t cx=2*static_cast<std::int64_t>(g.origin.x)+(2*i+1)*static_cast<std::int64_t>(g.cell.x);
                if(cx*by>=right)break;
                odd[static_cast<std::size_t>(i)]^=1;
            }
        }
        for(std::int32_t i=m;i<m+nx;++i)if(odd[static_cast<std::size_t>(i)])p.use[p.At(i,j)]=ring==0 ? Use::room : Use::outside;
    }
    // A wing or a wall thinner than a cell may pass between the centres: where nothing of the building is beside an edge, the
    // cells it runs through are building too. So may a slit between two wings: where all beside an edge is the building's, the
    // cells it runs through are wall.
    std::vector<std::size_t> thin,slit;
    for(const Edge& e:edges) {
        const std::int64_t dx=e.b.x-e.a.x,dz=e.b.z-e.a.z,n=std::max(std::abs(dx)*4/g.cell.x,std::abs(dz)*4/g.cell.z)+1;
        for(std::int64_t k=0;k<n;++k) {
            const auto at=[&](std::int32_t a,std::int64_t d,std::int32_t origin,std::int32_t cell) {
                return static_cast<std::int32_t>(FloorDiv(a+FloorDiv(d*k,n)-origin,cell));
            };
            // The plan is whole cells: up to half a cell of the outline may be past its last one, over the margin.
            const std::int32_t i=at(e.a.x,dx,g.origin.x,g.cell.x),j=at(e.a.z,dz,g.origin.z,g.cell.z);
            bool bare=true,whole=true;
            for(std::int32_t b=j-1;b<=j+1;++b)for(std::int32_t a=i-1;a<=i+1;++a){
                bare=bare && !p.In(a,b);
                whole=whole && p.In(a,b);
            }
            if(bare)thin.push_back(p.At(std::clamp(i,m,m+nx-1),std::clamp(j,m,m+nz-1)));
            if(whole)slit.push_back(p.At(i,j));
        }
    }
    for(const std::size_t i:thin)p.use[i]=Use::room;
    const auto each=[&](const auto& f) { for(std::int32_t j=m;j<m+nz;++j)for(std::int32_t i=m;i<m+nx;++i)if(p.In(i,j))f(i,j); };
    each([&](std::int32_t i,std::int32_t j) {
        if(!p.In(i-1,j) || !p.In(i+1,j) || !p.In(i,j-1) || !p.In(i,j+1))p.use[p.At(i,j)]=Use::wall;
    });
    for(const std::size_t i:slit)p.use[i]=Use::wall;
    const std::vector<std::int32_t> xs=Lines(nx,std::max(2,kPitch/g.cell.x)),zs=Lines(nz,std::max(2,kPitch/g.cell.z));
    std::vector<std::uint8_t> onX(static_cast<std::size_t>(p.x),0),onZ(static_cast<std::size_t>(p.z),0);
    for(const std::int32_t i:xs)onX[static_cast<std::size_t>(m+i)]=1;
    for(const std::int32_t j:zs)onZ[static_cast<std::size_t>(m+j)]=1;
    const Look& look=kLooks[static_cast<std::size_t>(r.style)];

    // The core: a concrete ring round the lifts, near the middle where the plan has room for it, with one door.
    if(look.core && r.storeys>=4 && nx*g.cell.x>=10*kUnit && nz*g.cell.z>=10*kUnit) {
        const std::int32_t w=std::max(3,5*kUnit/g.cell.x),d=std::max(3,4*kUnit/g.cell.z);
        const std::uint32_t across=static_cast<std::uint32_t>(nx-w+1),along=static_cast<std::uint32_t>(nz-d+1);
        std::uint32_t h=Mix(r.seed,0x636F7265u);
        for(int t=0;t<24;++t) {
            std::int32_t i0=m+(nx-w)/2,j0=m+(nz-d)/2;
            if(t!=0){h=Mix(h,1);i0=m+static_cast<std::int32_t>(h%across);h=Mix(h,2);j0=m+static_cast<std::int32_t>(h%along);}
            bool free=true;
            for(std::int32_t j=j0;j<j0+d && free;++j)for(std::int32_t i=i0;i<i0+w && free;++i)free=p.use[p.At(i,j)]==Use::room;
            if(!free)continue;
            for(std::int32_t j=j0;j<j0+d;++j)for(std::int32_t i=i0;i<i0+w;++i)
                if(i==i0 || i==i0+w-1 || j==j0 || j==j0+d-1)p.use[p.At(i,j)]=Use::core;
            const std::int32_t wide=std::min(w-2,std::max(1,Round(kDoorWide,g.cell.x))),side=(Mix(h,3)&1)!=0 ? j0 : j0+d-1;
            for(std::int32_t i=0;i<wide;++i)p.use[p.At(i0+(w-wide)/2+i,side)]=Use::door;
            break;
        }
    }

    // Columns: where the lines meet, and where one meets the outside wall. Thicker the more there is to carry.
    const std::int32_t thick=kUnit/2*(1+r.storeys/20),tx=std::max(1,Round(thick,g.cell.x)),tz=std::max(1,Round(thick,g.cell.z));
    std::vector<std::uint8_t> column(p.use.size(),0);
    each([&](std::int32_t i,std::int32_t j) {
        const bool x=onX[static_cast<std::size_t>(i)]!=0,z=onZ[static_cast<std::size_t>(j)]!=0;
        if((x && z) || (x && (!p.In(i,j-1) || !p.In(i,j+1))) || (z && (!p.In(i-1,j) || !p.In(i+1,j))))column[p.At(i,j)]=1;
    });
    // What the outline's corners leave too far from any of them gets its own.
    const auto frame=[&](std::size_t i) { return column[i]!=0 || p.use[i]==Use::core || (p.use[i]==Use::wall && look.wall==Material::concrete); };
    std::vector<std::uint8_t> held(p.use.size(),0);
    for(std::size_t i=0;i<held.size();++i)held[i]=p.use[i]!=Use::outside && frame(i) ? 1 : 0;
    const std::vector<std::uint8_t> before=held;
    Hold(p,&held,std::max(1,kReach/std::max(g.cell.x,g.cell.z)),[](std::size_t,std::size_t) { return true; });
    for(std::size_t i=0;i<held.size();++i)if(held[i] && !before[i])column[i]=1;
    each([&](std::int32_t i,std::int32_t j) {
        if(!column[p.At(i,j)])return;
        for(std::int32_t b=j;b<std::min(m+nz,j+tz);++b)for(std::int32_t a=i;a<std::min(m+nx,i+tx);++a) {
            Use& u=p.use[p.At(a,b)];
            if(u==Use::room || u==Use::wall)u=Use::column;
        }
    });

    // Partitions along the inner lines, a bay each, with a door.
    const auto partition=[&](const std::vector<std::int32_t>& lines,const std::vector<std::int32_t>& bays,std::int32_t cell,bool alongX) {
        for(std::size_t l=1;l+1<lines.size();++l)for(std::size_t b=0;b+1<bays.size();++b) {
            const std::uint32_t h=Mix(Mix(Mix(r.seed,alongX ? 1u : 2u),static_cast<std::uint32_t>(l)),static_cast<std::uint32_t>(b));
            if(h%100>=look.partitions)continue;
            const std::int32_t from=bays[b]+1,to=bays[b+1],wide=std::max(1,Round(kDoorWide,cell));
            const std::int32_t slack=to-from-wide,door=slack>0 ? from+static_cast<std::int32_t>(Mix(h,3)%static_cast<std::uint32_t>(slack+1)) : from;
            for(std::int32_t k=from;k<to;++k) {
                Use& u=p.use[alongX ? p.At(m+k,m+lines[l]) : p.At(m+lines[l],m+k)];
                if(u==Use::room)u=k>=door && k<door+wide ? Use::opening : Use::partition;
            }
        }
    };
    partition(zs,xs,g.cell.x,true);
    partition(xs,zs,g.cell.z,false);
    return p;
}

// The rows of the attic at each column of cells: where the roof the model draws passes over its centre.
// The row the highest corner or side of the roof's faces is in, by cell: a slope is the highest at one of its sides, and a side
// at its ends or where it goes into the next cell.
std::vector<std::int32_t> Peaks(const Recipe& r,const Plan& p,const Grid& g) {
    std::vector<std::int32_t> peaks(p.use.size(),0);
    const std::int64_t walls=static_cast<std::int64_t>(r.storey)*r.storeys;     // the first row is the one nearest to their top
    const auto put=[&](std::int64_t i,std::int64_t j,std::int64_t y) {
        if(i<0 || j<0 || i>=p.x || j>=p.z || !p.In(static_cast<std::int32_t>(i),static_cast<std::int32_t>(j)))return;
        std::int32_t& peak=peaks[p.At(static_cast<std::int32_t>(i),static_cast<std::int32_t>(j))];
        peak=std::max(peak,static_cast<std::int32_t>(FloorDiv(walls+y,g.cell.y))-Round(walls,g.cell.y));
    };
    for(const Pitch& f:r.pitches)for(std::size_t k=0;k<3;++k) {
        const Int3 a=f.corners[k],b=f.corners[(k+1)%3];
        put(FloorDiv(a.x-g.origin.x,g.cell.x),FloorDiv(a.z-g.origin.z,g.cell.z),a.y);
        // From (u,v,y) along the way over the lines `cell` apart across u.
        const auto lines=[&](std::int32_t u,std::int32_t du,std::int32_t v,std::int32_t dv,std::int32_t cell,std::int32_t other,const auto& at) {
            if(du<0)return at(u+du,-du,v+dv,-dv,b.y,a.y-b.y,cell,other);
            at(u,du,v,dv,a.y,b.y-a.y,cell,other);
        };
        const auto along=[&](bool turned) {
            return [&,turned](std::int64_t u,std::int64_t du,std::int64_t v,std::int64_t dv,std::int64_t y,std::int64_t dy,std::int64_t cell,std::int64_t other) {
                for(std::int64_t i=FloorDiv(u,cell)+1;i*cell<u+du;++i) {
                    const std::int64_t way=i*cell-u,j=FloorDiv(v+FloorDiv(dv*way,du),other),top=y+FloorDiv(dy*way,du);
                    for(const std::int64_t n:{i-1,i})turned ? put(j,n,top) : put(n,j,top);
                }
            };
        };
        lines(a.x-g.origin.x,b.x-a.x,a.z-g.origin.z,b.z-a.z,g.cell.x,g.cell.z,along(false));
        lines(a.z-g.origin.z,b.z-a.z,a.x-g.origin.x,b.x-a.x,g.cell.z,g.cell.x,along(true));
    }
    return peaks;
}
std::vector<std::int32_t> Tops(const Recipe& r,const Plan& p,const Grid& g) {
    std::vector<std::int32_t> tops(p.use.size(),0);
    for(const Pitch& f:r.pitches) {
        Int3 a=f.corners[0],b=f.corners[1],c=f.corners[2];
        std::int64_t whole=static_cast<std::int64_t>(b.x-a.x)*(c.z-a.z)-static_cast<std::int64_t>(b.z-a.z)*(c.x-a.x);
        if(whole==0)continue;                   // upright: it covers nothing
        if(whole<0){std::swap(b,c);whole=-whole;}
        const auto range=[](std::int32_t u,std::int32_t v,std::int32_t w,std::int32_t origin,std::int32_t cell,std::int32_t n) {
            const std::int32_t low=std::min({u,v,w}),high=std::max({u,v,w});
            return std::pair<std::int32_t,std::int32_t>{std::max(0,static_cast<std::int32_t>(FloorDiv(low-origin,cell))),
                                                        std::min(n-1,static_cast<std::int32_t>(FloorDiv(high-origin,cell)))};
        };
        const auto [i0,i1]=range(a.x,b.x,c.x,g.origin.x,g.cell.x,p.x);
        const auto [j0,j1]=range(a.z,b.z,c.z,g.origin.z,g.cell.z,p.z);
        for(std::int32_t j=j0;j<=j1;++j)for(std::int32_t i=i0;i<=i1;++i) {
            if(!p.In(i,j))continue;
            // Twice the areas over the sides, in doubled coordinates: 4 x whole in all.
            const std::int64_t x=2*static_cast<std::int64_t>(g.origin.x)+(2*i+1)*static_cast<std::int64_t>(g.cell.x);
            const std::int64_t z=2*static_cast<std::int64_t>(g.origin.z)+(2*j+1)*static_cast<std::int64_t>(g.cell.z);
            const auto over=[&](Int3 s,Int3 t) { return (t.x-s.x)*(z-2*static_cast<std::int64_t>(s.z))-(t.z-s.z)*(x-2*static_cast<std::int64_t>(s.x)); };
            const std::int64_t wc=over(a,b),wa=over(b,c),wb=over(c,a);
            if(wa<0 || wb<0 || wc<0)continue;
            const std::int64_t height=FloorDiv(wa*a.y+wb*b.y+wc*c.y,2*whole);
            std::int32_t& top=tops[p.At(i,j)];
            top=std::max(top,Round(height,g.cell.y));
        }
    }
    // The ridge of a steep roof between two centres is more than a row over both: matter goes up to within one of what is drawn.
    const std::vector<std::int32_t> round=tops,peaks=Peaks(r,p,g);
    for(std::int32_t j=kMargin;j<p.z-kMargin;++j)for(std::int32_t i=kMargin;i<p.x-kMargin;++i) {
        std::int32_t most=0;
        for(std::int32_t b=j-1;b<=j+1;++b)for(std::int32_t a=i-1;a<=i+1;++a)most=std::max(most,round[p.At(a,b)]);
        if(most<peaks[p.At(i,j)])tops[p.At(i,j)]=peaks[p.At(i,j)];
    }
    return tops;
}

// ---- What of the cells there is (voxel_forms.h): the outline, the walls' top and the roof the model draws ----
std::int32_t WallsOf(const Recipe& r) noexcept { return r.ground+r.storey*r.storeys+r.over; }
class Drawn final : public Matter {
public:
    Drawn(const Recipe& r,const std::vector<Edge>& edges) : r_(r),edges_(edges),walls_(WallsOf(r)) {}
    bool At(const Int3& p) const override {
        if(!In(p.x,p.z))return false;
        return p.y<2*walls_ || (p.y<2*(walls_+r_.roof) && Under(p));
    }
private:
    bool In(std::int64_t x,std::int64_t z) const {      // the rings neither cross nor lie within a hole: all of them at once
        bool in=false;
        for(const Edge& e:edges_) {
            const std::int64_t az=2*std::int64_t{e.a.z},bz=2*std::int64_t{e.b.z};
            if((az>z)==(bz>z))continue;
            const std::int64_t ax=2*std::int64_t{e.a.x},bx=2*std::int64_t{e.b.x},side=(x-ax)*(bz-az)-(z-az)*(bx-ax);
            in^=bz>az ? side<0 : side>0;
        }
        return in;
    }
    bool Under(const Int3& p) const {                   // a face of the roof is over it
        for(const Pitch& f:r_.pitches) {
            std::int64_t side[3],whole=0;
            for(std::size_t k=0;k<3;++k) {              // over the side across from corner k
                const Int3 s=f.corners[(k+1)%3],t=f.corners[(k+2)%3];
                side[k]=(std::int64_t{t.x}-s.x)*(p.z-2*std::int64_t{s.z})-(std::int64_t{t.z}-s.z)*(p.x-2*std::int64_t{s.x});
                whole+=side[k];
            }
            if(whole==0)continue;                       // upright
            const std::int64_t up=whole>0 ? 1 : -1;
            if(side[0]*up<0 || side[1]*up<0 || side[2]*up<0)continue;
            std::int64_t height=0;                      // times `whole`, not doubled
            for(std::size_t k=0;k<3;++k)height+=side[k]*f.corners[k].y;
            if((std::int64_t{p.y}-2*std::int64_t{walls_})*whole*up<2*height*up)return true;
        }
        return false;
    }
    const Recipe& r_;
    const std::vector<Edge>& edges_;
    std::int32_t walls_;
};
// What is within the rings, level: from side to side between two edges, as far as no corner ends one of them.
void Flat(const std::vector<Edge>& edges,std::int32_t y,std::vector<Triangle>* out) {
    std::vector<std::int32_t> rows;
    for(const Edge& e:edges)rows.push_back(e.a.z);
    std::sort(rows.begin(),rows.end());
    rows.erase(std::unique(rows.begin(),rows.end()),rows.end());
    const auto across=[&](std::size_t e,std::int64_t twice) noexcept {       // 256 times x at half a row
        const Edge& at=edges[e];
        return 256*std::int64_t{at.a.x}+128*(std::int64_t{at.b.x}-at.a.x)*(twice-2*std::int64_t{at.a.z})/(std::int64_t{at.b.z}-at.a.z);
    };
    const auto corner=[&](std::size_t e,std::int32_t z) noexcept { return Int3{static_cast<std::int32_t>(FloorDiv(across(e,2*std::int64_t{z})+128,256)),y,z}; };
    std::map<std::pair<std::size_t,std::size_t>,std::int32_t> open,next;    // two edges, from where
    const auto close=[&](const std::pair<std::size_t,std::size_t>& two,std::int32_t from,std::int32_t to) {
        const Int3 a=corner(two.first,from),b=corner(two.second,from),c=corner(two.second,to),d=corner(two.first,to);
        if(!(b==a))out->push_back({a,b,c});
        if(!(c==d))out->push_back({a,c,d});
    };
    std::vector<std::pair<std::int64_t,std::size_t>> met;
    for(std::size_t k=0;k+1<rows.size();++k) {
        met.clear();
        for(std::size_t e=0;e<edges.size();++e)if(std::min(edges[e].a.z,edges[e].b.z)<=rows[k] && std::max(edges[e].a.z,edges[e].b.z)>=rows[k+1])
            met.emplace_back(across(e,std::int64_t{rows[k]}+rows[k+1]),e);
        std::sort(met.begin(),met.end());
        next.clear();
        for(std::size_t n=0;n+1<met.size();n+=2) {
            const std::pair<std::size_t,std::size_t> two{met[n].second,met[n+1].second};
            const auto had=open.find(two);
            next.emplace(two,had==open.end() ? rows[k] : had->second);
            if(had!=open.end())open.erase(had);
        }
        for(const auto& [two,from]:open)close(two,from,rows[k]);
        open.swap(next);
    }
    if(!rows.empty())for(const auto& [two,from]:open)close(two,from,rows.back());
}
// Where the building ends, and nowhere else: along each of them matter is on one side.
std::vector<Triangle> SurfacesOf(const Recipe& r,const std::vector<Edge>& edges) {
    std::vector<Triangle> out;
    const std::int32_t walls=WallsOf(r);
    const auto quad=[&](const Int3& a,const Int3& b,const Int3& c,const Int3& d) { out.push_back({a,b,c});out.push_back({a,c,d}); };
    for(const Edge& e:edges)quad({e.a.x,r.bottom,e.a.z},{e.b.x,r.bottom,e.b.z},{e.b.x,walls,e.b.z},{e.a.x,walls,e.a.z});
    if(r.pitches.empty()) {
        Flat(edges,walls,&out);
        return out;
    }
    for(const Pitch& f:r.pitches) {
        Triangle t;
        for(std::size_t k=0;k<3;++k)t[k]={f.corners[k].x,f.corners[k].y+walls,f.corners[k].z};
        out.push_back(t);
        for(std::size_t k=0;k<3;++k) {                  // a side of it over an edge, higher than the eaves: a gable
            const Int3 &p=f.corners[k],&q=f.corners[(k+1)%3];
            if(p.y==0 && q.y==0)continue;
            for(const Edge& e:edges) {
                const std::int64_t x=std::int64_t{e.b.x}-e.a.x,z=std::int64_t{e.b.z}-e.a.z,length=std::max(x<0 ? -x : x,z<0 ? -z : z);
                const auto on=[&](const Int3& c) noexcept {
                    const std::int64_t dx=std::int64_t{c.x}-e.a.x,dz=std::int64_t{c.z}-e.a.z,off=dx*z-dz*x,along=dx*x+dz*z;
                    return off<=2*length && off>=-2*length && along>=-2*length && along<=x*x+z*z+2*length;
                };
                if(!on(p) || !on(q))continue;
                quad({p.x,walls,p.z},{q.x,walls,q.z},{q.x,walls+q.y,q.z},{p.x,walls+p.y,p.z});
                break;
            }
        }
    }
    return out;
}

}  // namespace

bool ReadRecipe(const unsigned char* bytes,std::size_t size,Recipe* out) {
    //   u8 1 | u8 style | u16 storeys | i32 bottom ground storey roof | u32 seed | u16 rings | u16 pitches
    //   a ring: u16 corners, x z each | a pitch: 3 x (x y z)          (every length i32)
    std::size_t at=0;
    bool ok=bytes!=nullptr && out!=nullptr;
    const auto number=[&](std::size_t n) {
        std::uint32_t v=0;
        if(!ok || size-at<n){ok=false;return v;}
        for(std::size_t b=0;b<n;++b)v|=static_cast<std::uint32_t>(bytes[at+b])<<(8*b);
        at+=n;
        return v;
    };
    const auto length=[&] { return static_cast<std::int32_t>(number(4)); };
    Recipe r;
    if(number(1)!=2)return false;
    const std::uint32_t style=number(1);
    if(style>static_cast<std::uint32_t>(Style::hall))return false;
    r.style=static_cast<Style>(style);
    r.storeys=static_cast<std::uint16_t>(number(2));
    r.bottom=length();r.ground=length();r.storey=length();r.over=length();r.roof=length();
    r.seed=number(4);
    const std::uint32_t rings=number(2),pitches=number(2);
    std::size_t corners=0;
    if(!ok || rings>kMostRings || pitches>kMostPitches)return false;
    for(std::uint32_t k=0;k<rings && ok;++k) {
        const std::uint32_t n=number(2);
        corners+=n;
        if(corners>kMostCorners || (size-at)/8<n)return false;
        auto& ring=r.rings.emplace_back(n);
        for(Corner& c:ring){c.x=length();c.z=length();}
    }
    if(!ok || size-at!=std::size_t{36}*pitches)return false;
    r.pitches.resize(pitches);
    for(Pitch& f:r.pitches)for(Int3& c:f.corners){c.x=length();c.y=length();c.z=length();}
    *out=std::move(r);
    return true;
}

Int3 CellFor(Int3 extent,std::int32_t storey) noexcept {
    if(extent.x<=0 || extent.y<=0 || extent.z<=0 || storey<kUnit || storey>kMostSide)return {};
    if(extent.x>2*kMostSide || extent.y>2*kMostSide || extent.z>2*kMostSide)return {};
    for(std::int32_t base=kLeastCell;base!=0;base=Coarser(base)) {
        const Int3 cell=CellOf(extent,storey,base);
        if(CellCount({Across(extent.x,cell.x),std::max(1,Round(extent.y,cell.y))+1,Across(extent.z,cell.z)})!=0)return cell;
    }
    return {};
}

bool Build(const Recipe& r,Grid* out) {
    std::vector<Edge> edges;
    if(out==nullptr || r.storeys==0 || static_cast<std::size_t>(r.style)>=std::size(kLooks) || !RingsOk(r,&edges))return false;
    if(r.over<-r.storeys || r.over>r.storeys)return false;
    if(r.bottom>=r.ground || r.roof<0 || r.pitches.size()>kMostPitches || (r.roof==0)!=r.pitches.empty())return false;
    if(r.bottom<-kMostSide || r.ground>kMostSide || r.storey<kUnit || r.storey>kMostSide || r.roof>kMostSide)return false;
    for(const Pitch& f:r.pitches)for(const Int3 c:f.corners)
        if(c.y<0 || c.y>r.roof || c.x<-kMostSide || c.x>kMostSide || c.z<-kMostSide || c.z>kMostSide)return false;
    const std::int64_t walls=static_cast<std::int64_t>(r.storey)*r.storeys;
    if(walls+r.roof>kMostSide)return false;
    Corner low=r.rings[0][0],high=low;
    for(const Corner c:r.rings[0]) {
        low={std::min(low.x,c.x),std::min(low.z,c.z)};
        high={std::max(high.x,c.x),std::max(high.z,c.z)};
    }
    const Int3 extent{high.x-low.x,static_cast<std::int32_t>(r.ground-r.bottom+walls+r.roof),high.z-low.z};
    Grid g;
    // CellFor's, or coarser yet: the footing, the walls and the roof are each rounded to whole rows, two more than it counts.
    std::int32_t under=0,base=kLeastCell;
    const auto floor=[&](std::int32_t k) { return under+Round(static_cast<std::int64_t>(k)*r.storey,g.cell.y); };   // the room's lowest row
    for(;base!=0;base=Coarser(base)) {
        g.cell=CellOf(extent,r.storey,base);
        under=std::max(1,Round(r.ground-r.bottom,g.cell.y));
        g.size={Across(extent.x,g.cell.x),floor(r.storeys)+(r.roof!=0 ? Round(r.roof,g.cell.y)+2 : 1),Across(extent.z,g.cell.z)};
        if(CellCount(g.size)!=0)break;
    }
    if(base==0 || extent.x==0 || extent.z==0)return false;
    const std::int32_t nx=g.size.x-2*kMargin,nz=g.size.z-2*kMargin,top=floor(r.storeys);
    // What the whole cells leave over or fall short of is shared between the two sides.
    g.origin={low.x-kMargin*g.cell.x-static_cast<std::int32_t>(FloorDiv(nx*g.cell.x-extent.x,2)),r.ground-under*g.cell.y,
              low.z-kMargin*g.cell.z-static_cast<std::int32_t>(FloorDiv(nz*g.cell.z-extent.z,2))};
    std::int64_t roofing=0;                             // the cells Tops looks at, one roof triangle after the other
    for(const Pitch& f:r.pitches) {
        const auto [x0,x1]=std::minmax({f.corners[0].x,f.corners[1].x,f.corners[2].x});
        const auto [z0,z1]=std::minmax({f.corners[0].z,f.corners[1].z,f.corners[2].z});
        roofing+=((static_cast<std::int64_t>(x1)-x0)/g.cell.x+1)*((static_cast<std::int64_t>(z1)-z0)/g.cell.z+1);
    }
    if(roofing>kMostRoofing*g.size.x*g.size.z)return false;
    const Plan p=PlanOf(r,edges,g);
    if(std::all_of(p.use.begin(),p.use.end(),[](Use u) { return u==Use::outside; }))return false;
    const std::vector<std::int32_t> tops=Tops(r,p,g);
    g.size.y=top+*std::max_element(tops.begin(),tops.end())+1;
    g.cells.assign(CellCount(g.size),Empty(Void::outside));

    const std::size_t layer=p.use.size(),row=static_cast<std::size_t>(p.x);
    const Material wall=kLooks[static_cast<std::size_t>(r.style)].wall;
    enum class Row { footing, cellar, slab, room, lintel };     // cellar: a footing's floor; room: as high as a door; lintel: over it
    const auto lay=[&](std::int32_t y,Row kind) {
        Cell* c=g.cells.data()+static_cast<std::size_t>(y)*layer;
        for(std::size_t i=0;i<layer;++i) {
            Material m=Material::none;
            switch(p.use[i]) {
            case Use::outside: continue;
            case Use::column: m=Material::column;break;
            case Use::core: m=Material::concrete;break;
            case Use::door: if(kind!=Row::room)m=Material::concrete;break;
            case Use::wall: m=kind==Row::footing || kind==Row::cellar ? Material::concrete : kind==Row::slab && wall!=Material::concrete ? Material::slab : wall;break;
            case Use::partition: if(kind==Row::room || kind==Row::lintel)m=Material::masonry;break;
            case Use::opening: if(kind==Row::lintel)m=Material::masonry;break;
            case Use::room: break;
            }
            if(m==Material::none && (kind==Row::slab || kind==Row::cellar))m=Material::slab;
            c[i]=m==Material::none ? Empty(Void::inside) : Solid(m,y==0);
        }
    };
    const std::int32_t apart=floor(1)-under;            // a deep skirt's floors, down from the grade
    for(std::int32_t y=0;y<under;++y)lay(y,(under-1-y)%apart==0 ? Row::cellar : Row::footing);
    const std::int32_t door=(kDoorHigh+g.cell.y-1)/g.cell.y;
    for(std::int32_t k=0;k<r.storeys;++k) {
        const std::int32_t from=floor(k),to=floor(k+1)-1;
        for(std::int32_t y=from;y<to;++y)lay(y,y-from<door ? Row::room : Row::lintel);
        lay(to,Row::slab);
    }

    // The attic: the roof one cell thick, as many more as join it to the next column's, and the posts that carry it. A high
    // one has its own floors, a storey apart.
    if(!r.pitches.empty()) {
        std::vector<std::uint8_t> posts(layer,0);
        const std::int32_t reach=std::max(1,kEaves/std::max(g.cell.x,g.cell.z));
        for(std::int32_t j=kMargin;j<kMargin+nz;++j)for(std::int32_t i=kMargin;i<kMargin+nx;++i)
            if(p.In(i,j) && ((i-kMargin)%(reach+1)==0 && (j-kMargin)%(reach+1)==0))posts[p.At(i,j)]=1;
        const auto stands=[&](std::size_t i) { return p.use[i]==Use::column || p.use[i]==Use::core; };     // from the ground up
        for(std::size_t i=0;i<layer;++i)if(p.use[i]!=Use::outside && (tops[i]==0 || stands(i)))posts[i]=1;     // tops 0: the slab itself
        Hold(p,&posts,reach,[&](std::size_t from,std::size_t to) { return posts[from]!=0 || tops[to]>=tops[from]; });
        std::vector<std::int32_t> from(layer,0);        // the roof's lowest row
        for(std::size_t i=0;i<layer;++i) {
            if(p.use[i]==Use::outside)continue;
            from[i]=posts[i] ? 0 : std::max(0,std::min({tops[i],tops[i-1],tops[i+1],tops[i-row],tops[i+row]})-1);
            for(std::int32_t y=0;y<tops[i];++y)g.cells[i+static_cast<std::size_t>(top+y)*layer]=
                y<from[i] ? Empty(Void::inside) : Solid(posts[i] ? Material::column : Material::masonry);
        }
        for(std::int32_t y=floor(r.storeys+1)-top-1;top+y<g.size.y;y+=floor(r.storeys+1)-top) {  // as far as the columns of that height reach
            std::vector<std::int32_t> steps(layer,INT32_MAX);
            std::vector<std::size_t> first;
            for(std::size_t i=0;i<layer;++i)if(stands(i) && y<tops[i])first.push_back(i);
            Spread(p,std::move(first),&steps,std::max(1,kReach/std::max(g.cell.x,g.cell.z)),[&](std::size_t,std::size_t to) { return y<from[to] || (posts[to] && y<tops[to]); });
            for(std::size_t i=0;i<layer;++i)if(steps[i]!=INT32_MAX && y<from[i])
                g.cells[i+static_cast<std::size_t>(top+y)*layer]=Solid(Material::slab);
        }
    }

    // What the model shows: a side or a top on the outside.
    g.health.assign(g.cells.size(),0);
    const auto outside=[&](std::size_t i) { return g.cells[i]==Empty(Void::outside); };
    for(std::size_t i=0;i<g.cells.size();++i)if(IsSolid(g.cells[i])) {
        g.health[i]=kWhole;
        if(outside(i+layer) || outside(i-1) || outside(i+1) || outside(i-row) || outside(i+row))g.cells[i]|=kShell;
    }
    std::shared_ptr<const Forms> forms=FormsOf(g,SurfacesOf(r,edges),Drawn(r,edges));
    if(forms==nullptr)return false;
    g.formsHash=forms->hash;
    g.forms=std::move(forms);
    *out=std::move(g);
    return true;
}

std::vector<std::uint32_t> Hollows(const Grid& g) {
    const std::size_t row=static_cast<std::size_t>(g.size.x),layer=row*static_cast<std::size_t>(g.size.z),count=g.cells.size();
    const std::int32_t person=std::max(2,(2*kUnit+g.cell.y-1)/g.cell.y),gap=person-1;
    std::vector<std::uint8_t> up(count,0),reached(count,0);     // the outside's cells from here up, over the grid without end
    for(std::size_t i=count;i-->0;)
        if(g.cells[i]==Empty(Void::outside))up[i]=i+layer>=count ? 255 : static_cast<std::uint8_t>(std::min(255,up[i+layer]+1));
    std::vector<std::size_t> now,next;
    const auto go=[&](std::size_t i) { if(up[i]>=gap && reached[i]==0){reached[i]=1;next.push_back(i);} };
    const auto spread=[&] {
        while(!next.empty()) {
            now.swap(next);
            next.clear();
            for(const std::size_t i:now) {
                const std::size_t x=i%row,z=i%layer/row;
                if(x>0)go(i-1);
                if(x+1<row)go(i+1);
                if(z>0)go(i-row);
                if(z+1<static_cast<std::size_t>(g.size.z))go(i+row);
                if(i>=layer)go(i-layer);
                if(i+layer<count)go(i+layer);
            }
        }
    };
    for(std::size_t i=0;i<count;++i) {
        const std::size_t x=i%row,z=i%layer/row;
        if(x==0 || x+1==row || z==0 || z+1==static_cast<std::size_t>(g.size.z) || i+layer>=count)go(i);
    }
    spread();
    std::vector<std::uint32_t> out;
    const std::vector<std::uint8_t> outside=reached;
    for(std::size_t i=0;i<count;++i)
        if(up[i]>=person && reached[i]==0 && i%row+1<row && i%layer+row<layer && up[i+1]>=person && up[i+row]>=person && up[i+row+1]>=person)go(i);
    if(next.empty())return out;
    spread();
    for(std::size_t i=0;i<count;++i) {                          // a place's cells are its own and those over it
        bool in=false;
        for(std::size_t k=0;k<static_cast<std::size_t>(gap) && !in && k*layer<=i;++k)in=reached[i-k*layer]!=0 && outside[i-k*layer]==0;
        if(in)out.push_back(static_cast<std::uint32_t>(i));
    }
    return out;
}

bool Sound(const Grid& g,const char** why) {
    if(detail::Usable(g))return Sound(g,Solve(g,{}),why);
    if(why!=nullptr)*why=CellCount(g.size)!=0 && g.cells.size()==CellCount(g.size) && g.health.size()==g.cells.size() ? "no cell size" : "no grid";
    return false;
}
bool Sound(const Grid& g,const Solved& s,const char** why) {
    const auto refuse=[&](const char* reason) { if(why!=nullptr)*why=reason;return false; };
    if(!detail::Usable(g))return refuse("no grid");
    const std::size_t row=static_cast<std::size_t>(g.size.x),layer=row*static_cast<std::size_t>(g.size.z);
    const std::int32_t high=kMostRoom/g.cell.y;
    std::vector<std::int32_t> open(layer,0);            // empty cells of the inside so far, up this column
    std::uint64_t solid=0,rooms=0,tall=0;
    std::int32_t highest=-1;                            // the last slab's row
    std::uint32_t widest=0;
    std::vector<std::pair<std::uint32_t,bool>> storeys(static_cast<std::size_t>(g.size.y));   // a row's rooms; a column in it
    std::size_t i=0;
    for(std::int32_t y=0;y<g.size.y;++y) {
        std::uint32_t room=0;
        bool frame=false;
        for(std::int32_t z=0;z<g.size.z;++z)for(std::int32_t x=0;x<g.size.x;++x,++i) {
            const Cell c=g.cells[i];
            std::int32_t& run=open[i%layer];
            if(IsSolid(c)) {
                ++solid;
                run=0;
                if(MaterialOf(c)==Material::slab)highest=y;
                frame|=MaterialOf(c)==Material::column || MaterialOf(c)==Material::concrete;
                const auto out=[&](std::int32_t a,std::int32_t b,std::int32_t d) { return g.At(a,b,d)==Empty(Void::outside); };
                const bool shown=out(x-1,y,z) || out(x+1,y,z) || out(x,y+1,z) || out(x,y,z-1) || out(x,y,z+1) || (!(c&kAnchored) && out(x,y-1,z));
                if(shown && !(c&kShell))return refuse("an outside face without its shell mark");
                continue;
            }
            if(VoidOf(c)!=Void::inside){run=0;continue;}
            ++rooms;
            ++room;
            if(++run>high)++tall;
        }
        storeys[static_cast<std::size_t>(y)]={room,frame};
        widest=std::max(widest,room);
    }
    if(solid==0)return refuse("nothing solid");
    if(!Hollows(g).empty())return refuse("a closed hollow marked outside");
    // A gap in a wall or between two floors is no storey. Under a ridge no post need reach: over the last floor, with a
    // storey under it, is an attic.
    std::int32_t bare=-1,first=-1;
    for(std::int32_t y=g.size.y-1;y>=0;--y) {
        const auto [room,frame]=storeys[static_cast<std::size_t>(y)];
        if(room==0 || room*std::uint64_t{16}<widest)continue;
        first=y;
        if(!frame)bare=y;
    }
    if(bare>=0 && (bare<highest || first>highest))return refuse("a storey without a column or a core");
    if(tall*20>rooms)return refuse("rooms without floors");
    if(!s.falling.empty())return refuse("a part that nothing holds");
    if(!s.overloaded.empty())return refuse("a part that carries too much");
    return true;
}

}  // namespace crew::voxel
