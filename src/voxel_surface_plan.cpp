// Voxel buildings: the surface's plan (voxel_surface.h, the pure half): the model laid over the cells, what the holes let one
// see, and the records each chunk is drawn from.
#include "voxel_surface.h"
#include "voxel_shaders.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <intrin.h>
#include <limits>
#include <unordered_map>
#include <utility>

namespace crew::voxel {
namespace {
constexpr std::uint32_t kNone=~0u;

std::uint32_t FormatBytes(std::uint8_t f) noexcept {
    switch(f){case 1:return 16;case 4:return 12;case 7:return 8;case 12:return 8;case 21:return 4;default:return 0;}
}

bool ReadPosition(const StockMesh& m,std::uint32_t v,float (&out)[3]) noexcept {
    const std::size_t at=static_cast<std::size_t>(v)*static_cast<std::size_t>(m.layout.stride)+static_cast<std::size_t>(m.layout.position);
    if(at+FormatBytes(m.layout.positionFormat)>m.vertices.size())return false;
    if(m.layout.positionFormat==7) {
        std::uint16_t h[3];
        std::memcpy(h,m.vertices.data()+at,sizeof(h));
        for(int k=0;k<3;++k) {
            const int e=(h[k]>>10)&31,f=h[k]&1023;
            if(e==31)return false;
            const double value=e ? std::ldexp(1024+f,e-25) : std::ldexp(f,-24);
            out[k]=static_cast<float>((h[k]&0x8000) ? -value : value);
        }
    } else std::memcpy(out,m.vertices.data()+at,sizeof(out));
    return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}

// `inline` is said wherever a sum is done a million times over: the build (/Ob1) takes in no function that does not say so, and the
// model of a large building took three times as long to cut.
struct Double3 { double x=0,y=0,z=0; };
inline double Axis(const Double3& v,int a) noexcept { return a==0 ? v.x : a==1 ? v.y : v.z; }
inline Double3 operator+(Double3 a,Double3 b) noexcept { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
inline Double3 operator-(Double3 a,Double3 b) noexcept { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
inline Double3 operator*(Double3 a,double s) noexcept { return {a.x*s,a.y*s,a.z*s}; }
inline double Dot(Double3 a,Double3 b) noexcept { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline Double3 Cross(Double3 a,Double3 b) noexcept { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
inline double Length(Double3 a) noexcept { return std::sqrt(Dot(a,a)); }
inline int Low(double v) noexcept { return static_cast<int>(std::floor(v)); }

// A corner of a cut polygon: where (cells of the grid) and its place on the face it was cut from.
struct Point { Double3 at;double u=0,v=0; };
using Polygon=std::vector<Point>;
constexpr double kThin=1e-6;   // cells: what lies this close to a plane is on it

// `in` on the side of a plane where `side(point)` (its distance, cells) is not below 0. An edge that crosses is cut at the same
// point whichever way round it is walked: what the neighbour gets there is the same.
template<class Side> inline void Keep(const Polygon& in,Side&& side,Polygon& to) {
    to.clear();
    for(std::size_t i=0;i<in.size();++i) {
        const Point& p=in[i];const Point& q=in[(i+1)%in.size()];
        const double dp=side(p.at),dq=side(q.at);
        if(dp>=-kThin)to.push_back(p);
        if((dp<-kThin && dq>kThin) || (dp>kThin && dq<-kThin)) {
            const bool forward=dp<dq;
            const Point& s=forward ? p : q;const Point& e=forward ? q : p;
            const double ds=forward ? dp : dq,de=forward ? dq : dp,t=ds/(ds-de);
            to.push_back({s.at+(e.at-s.at)*t,s.u+(e.u-s.u)*t,s.v+(e.v-s.v)*t});
        }
    }
}
inline Double3 Turn(const Polygon& p) noexcept {                // twice the area, along the normal
    Double3 n;
    for(std::size_t i=1;i+1<p.size();++i)n=n+Cross(p[i].at-p[0].at,p[i+1].at-p[0].at);
    return n;
}
inline double AreaOf(const Polygon& p) noexcept { return Length(Turn(p))*0.5; }
constexpr double kNothing=1e-8;                          // square cells: a piece this small is none

// The polygon by `step`-cell boxes; `each(box, part)`.
template<class Each> inline void Split(const Polygon& whole,int step,Each&& each) {
    const auto range=[step](const Polygon& p,int axis,int* first,int* last) {
        double low=std::numeric_limits<double>::max(),high=-low;
        for(const Point& q:p){low=(std::min)(low,Axis(q.at,axis));high=(std::max)(high,Axis(q.at,axis));}
        *first=Low((low+kThin)/step);
        *last=(std::max)(*first,static_cast<int>(std::ceil((high-kThin)/step))-1);
    };
    Polygon half;
    const auto between=[&](const Polygon& in,int axis,int box,Polygon& out) {
        Keep(in,[&](const Double3& p) { return Axis(p,axis)-double(box)*step; },half);
        Keep(half,[&](const Double3& p) { return double(box+1)*step-Axis(p,axis); },out);
    };
    Polygon x,y,z;
    int x0,x1,y0,y1,z0,z1;
    range(whole,0,&x0,&x1);
    for(int i=x0;i<=x1;++i) {
        if(x0==x1)x=whole;else between(whole,0,i,x);
        if(x.size()<3)continue;
        range(x,1,&y0,&y1);
        for(int j=y0;j<=y1;++j) {
            if(y0==y1)y=x;else between(x,1,j,y);
            if(y.size()<3)continue;
            range(y,2,&z0,&z1);
            for(int k=z0;k<=z1;++k) {
                if(z0==z1)z=y;else between(y,2,k,z);
                if(z.size()>=3 && AreaOf(z)>kNothing)each(Int3{i,j,k},z);
            }
        }
    }
}

// A stock triangle ready to cut with.
struct Cutter {
    Double3 p[3],normal,edge[3];                         // edge: the unit way in from each side
    double area=0;                                       // twice
};
inline Double3 Of(const double (&v)[3]) noexcept { return {v[0],v[1],v[2]}; }
inline Cutter CutterOf(const ShellTriangle& t) noexcept {
    Cutter c;
    for(int k=0;k<3;++k)c.p[k]=Of(t.at[k]);
    c.normal=Cross(c.p[1]-c.p[0],c.p[2]-c.p[0]);
    c.area=Length(c.normal);
    if(c.area>0)c.normal=c.normal*(1/c.area);
    for(int k=0;k<3;++k) {
        const Double3 e=c.p[(k+1)%3]-c.p[k];
        const double l=Length(e);
        c.edge[k]=Cross(c.normal,e)*(l>0 ? 1/l : 0);
    }
    return c;
}
inline double From(const Cutter& c,int side,const Double3& p) noexcept { return Dot(c.edge[side],p-c.p[side]); }
inline bool Holds(const Cutter& c,const Double3& p) noexcept { return From(c,0,p)>=-kThin && From(c,1,p)>=-kThin && From(c,2,p)>=-kThin; }
// `polygon`'s part on the triangle.
inline void Within(const Cutter& c,const Polygon& polygon,Polygon& work,Polygon& out) {
    out=polygon;
    for(int k=0;k<3 && out.size()>=3;++k){Keep(out,[&](const Double3& p) { return From(c,k,p); },work);out.swap(work);}
}
inline Double3 Closest(const Cutter& t,Double3 p) noexcept {
    const Double3 on=p-t.normal*Dot(p-t.p[0],t.normal);
    if(Holds(t,on))return on;
    Double3 best;double least=std::numeric_limits<double>::max();
    for(int k=0;k<3;++k) {
        const Double3 a=t.p[k],e=t.p[(k+1)%3]-a;
        const double l=Dot(e,e),s=l>0 ? std::clamp(Dot(p-a,e)/l,0.0,1.0) : 0;
        const Double3 q=a+e*s;
        const double d=Length(p-q);
        if(d<least){least=d;best=q;}
    }
    return best;
}

// No less than this far from it: to its box.
struct Around { Double3 low,high; };
inline Around AroundOf(const Cutter& t) noexcept {
    const auto least=[&](double Double3::*a) { return (std::min)((std::min)(t.p[0].*a,t.p[1].*a),t.p[2].*a); };
    const auto most=[&](double Double3::*a) { return (std::max)((std::max)(t.p[0].*a,t.p[1].*a),t.p[2].*a); };
    return {{least(&Double3::x),least(&Double3::y),least(&Double3::z)},{most(&Double3::x),most(&Double3::y),most(&Double3::z)}};
}
inline bool Farther(const Around& b,const Double3& p,double than) noexcept {
    const auto one=[](double v,double a,double c) { return (std::max)((std::max)(a-v,v-c),0.0); };
    const Double3 off{one(p.x,b.low.x,b.high.x),one(p.y,b.low.y,b.high.y),one(p.z,b.low.z,b.high.z)};
    than+=1e-6;
    return Dot(off,off)>than*than;
}

// The matter of a building by cells (voxel_forms.h), to find whose a piece of the picture is: what is seen has to go with what is met.
class Holders {
public:
    Holders(const Grid& g,const SurfaceMemory& forms) : grid_(g),forms_(forms),
        metres_{double(g.cell.x)/kUnit,double(g.cell.y)/kUnit,double(g.cell.z)/kUnit} {}
    // The cell whose matter lies nearest to all of `at` (in cells), `first` if its own does. None anywhere near: `first`.
    std::uint32_t Of(const Polygon& at,Int3 box,std::uint32_t first) const {
        if(grid_.formsHash==0 || first==kNone)return first;
        double least=Off(at,first);
        if(least<kClose)return first;
        std::uint32_t best=first;
        for(int y=box.y-1;y<=box.y+1;++y)for(int z=box.z-1;z<=box.z+1;++z)for(int x=box.x-1;x<=box.x+1;++x) {
            if(!IsSolid(grid_.At(x,y,z)))continue;
            const auto cell=static_cast<std::uint32_t>(grid_.Index(x,y,z));
            const double off=Off(at,cell);
            if(off<least-1e-6){least=off;best=cell;}
        }
        return best;
    }
    // Whether `at`, or some of it, is another cell's rather than `cell`'s: more than kApart nearer to its matter.
    bool Elsewhere(const Polygon& at,std::uint32_t cell,int halvings=kHalvings) const {
        if(grid_.formsHash==0)return false;
        const double mine=Off(at,cell);
        if(mine<kApart)return false;
        const std::uint32_t other=Of(at,BoxOf(at),cell);
        if(other!=cell && Off(at,other)<mine-kApart)return true;
        Polygon half[2];
        return halvings>0 && Halve(at,half) && (Elsewhere(half[0],cell,halvings-1) || Elsewhere(half[1],cell,halvings-1));
    }
    // `at` by whose it is, `each(piece, cell)`: no one's matter lies along all of a piece that is held by two, so it is parted between them.
    template<class Each> void Share(const Polygon& at,Int3 box,std::uint32_t first,Each&& each) const {
        std::vector<std::pair<Polygon,std::uint32_t>> parts;
        Part(at,box,first,kHalvings,&parts);
        for(const auto& p:parts)each(p.first,p.second);
    }
private:
    static constexpr double kClose=0.03,kApart=0.1;         // m
    static constexpr int kHalvings=4;                       // a cell's side by four, both ways
    static Int3 BoxOf(const Polygon& at) {
        Double3 middle;
        for(const Point& p:at)middle=middle+p.at*(1.0/static_cast<double>(at.size()));
        return {Low(middle.x),Low(middle.y),Low(middle.z)};
    }
    // Across its longest way. False: too small to.
    bool Halve(const Polygon& at,Polygon (&to)[2]) const {
        double least[3]={1e9,1e9,1e9},most[3]={-1e9,-1e9,-1e9};
        for(const Point& p:at)for(int a=0;a<3;++a){least[a]=(std::min)(least[a],Axis(p.at,a));most[a]=(std::max)(most[a],Axis(p.at,a));}
        int a=0;
        const auto length=[&](int k) { return (most[k]-least[k])*Axis(metres_,k); };
        for(int k=1;k<3;++k)if(length(k)>length(a))a=k;
        if(length(a)<2*kApart)return false;
        const double middle=(least[a]+most[a])*0.5;
        Keep(at,[&](const Double3& p) { return middle-Axis(p,a); },to[0]);
        Keep(at,[&](const Double3& p) { return Axis(p,a)-middle; },to[1]);
        return to[0].size()>=3 && to[1].size()>=3 && AreaOf(to[0])>1e-6 && AreaOf(to[1])>1e-6;
    }
    void Part(const Polygon& at,Int3 box,std::uint32_t first,int halvings,std::vector<std::pair<Polygon,std::uint32_t>>* to) const {
        const std::uint32_t whose=Of(at,box,first);
        Polygon half[2];
        if(grid_.formsHash!=0 && whose!=kNone && halvings>0 && Off(at,whose)>=kApart && Halve(at,half)) {
            const std::size_t from=to->size();
            for(const Polygon& h:half)Part(h,box,first,halvings-1,to);
            bool same=true;
            for(std::size_t i=from;i<to->size();++i)same=same && (*to)[i].second==(*to)[from].second;
            if(!same)return;
            const std::uint32_t one=(*to)[from].second;
            to->resize(from);
            to->emplace_back(at,one);
            return;
        }
        to->emplace_back(at,whose);
    }
    // How far the one of `at` that is furthest from the nearest piece of a cell's matter is from it, m.
    double Off(const Polygon& at,std::uint32_t cell) const {
        const Forms& f=*grid_.forms;
        const std::int32_t form=forms_.form[cell];
        const auto i=static_cast<std::int32_t>(cell);
        const Double3 corner{double(i%grid_.size.x),double(i/(grid_.size.x*grid_.size.z)),double((i/grid_.size.x)%grid_.size.z)};
        double least=1e9;
        const auto box=[&](const Double3& low,const Double3& high) {
            const auto one=[](double v,double a,double b) { return (std::max)((std::max)(a-v,v-b),0.0); };
            double worst=0;
            for(const Point& p:at) {
                const Double3 q=p.at-corner;
                worst=(std::max)(worst,Length({one(q.x,low.x,high.x)*metres_.x,one(q.y,low.y,high.y)*metres_.y,one(q.z,low.z,high.z)*metres_.z}));
            }
            least=(std::min)(least,worst);
        };
        if(form==-1){box({0,0,0},{1,1,1});return least;}
        if(form<0)return 1e9;                               // nothing of it is there
        const auto k=static_cast<std::size_t>(form);
        const auto cells=[&](const std::int16_t (&p)[3]) { return Double3{double(p[0])/grid_.cell.x,double(p[1])/grid_.cell.y,double(p[2])/grid_.cell.z}; };
        for(std::uint32_t n=f.first[k];n<f.first[k+1];++n)box(cells(f.parts[n].low),cells(f.parts[n].high));
        for(std::uint32_t n=f.firstStand[k];n<f.firstStand[k+1];++n) {
            const Stand& stand=f.stands[n];
            const Plate& plate=f.plates[stand.plate];
            const Double3 to=cells(stand.at)+corner;
            double worst=0;
            for(const Point& p:at) {
                double near_=1e9;
                for(int c=1;c+1<plate.corners;++c) {
                    ShellTriangle t;
                    const int three[3]={0,c,c+1};
                    for(int j=0;j<3;++j){const Double3 q=to+cells(plate.at[three[j]]);t.at[j][0]=q.x;t.at[j][1]=q.y;t.at[j][2]=q.z;}
                    const Double3 by=Closest(CutterOf(t),p.at)-p.at;
                    near_=(std::min)(near_,Length({by.x*metres_.x,by.y*metres_.y,by.z*metres_.z}));
                }
                worst=(std::max)(worst,near_);
                if(worst>=least)break;
            }
            least=(std::min)(least,worst);
        }
        return least;
    }
    const Grid& grid_;
    const SurfaceMemory& forms_;
    const Double3 metres_;
};

// The corners of cell c's face `dir`, counter-clockwise seen from outside; each one's u and v there.
struct Face4 { Int3 corner[4];double u[4],v[4]; };
Face4 FaceOf(Int3 c,int dir) noexcept {
    const int a=dir>>1;
    const Int3 u=a==0 ? Int3{0,0,1} : Int3{1,0,0},v=a==1 ? Int3{0,0,1} : Int3{0,1,0};
    if(dir&1)(a==0 ? c.x : a==1 ? c.y : c.z)+=1;
    const bool turned=((dir&1)==1)!=(a==2);
    Face4 f;
    for(int i=0;i<4;++i) {
        int s=i==1 || i==2,t=i>=2;
        if(turned)std::swap(s,t);
        f.corner[i]={c.x+u.x*s+v.x*t,c.y+u.y*s+v.y*t,c.z+u.z*s+v.z*t};
        f.u[i]=s;f.v[i]=t;
    }
    return f;
}
Int3 Beside(Int3 c,int dir) noexcept {
    ((dir>>1)==0 ? c.x : (dir>>1)==1 ? c.y : c.z)+=(dir&1) ? 1 : -1;
    return c;
}

// Which form each cell has: once.
void ReadForms(const Grid& g,SurfaceMemory* m) {
    if(g.formsHash==0 || !m->form.empty())return;
    const Forms& f=*g.forms;
    m->form.assign(g.cells.size(),-1);
    m->open.assign(g.cells.size(),0);
    m->airOf.assign(f.first.size()-1,-1);
    for(std::int32_t y=0;y<g.size.y;++y)for(std::int32_t z=0;z<g.size.z;++z) {
        const Int3 at{g.formsAt.x,y+g.formsAt.y,z+g.formsAt.z};
        if(at.y<0 || at.z<0 || at.y>=f.size.y || at.z>=f.size.z)continue;
        const std::size_t row=static_cast<std::size_t>(at.y)*static_cast<std::size_t>(f.size.z)+static_cast<std::size_t>(at.z);
        for(std::uint32_t i=f.rows[row];i<f.rows[row+1];++i) {
            const std::int32_t x=f.x[i]-at.x;
            const std::uint32_t k=f.form[i];
            if(x>=0 && x<g.size.x)m->form[g.Index(x,y,z)]=f.first[k]==f.first[k+1] && f.firstStand[k]==f.firstStand[k+1] ? -2 : static_cast<std::int32_t>(k);
        }
    }
}
// What is there to be seen: a solid cell whose form has nothing in it (voxel_forms.h) is air here as it is to whoever comes there
// (voxel_core.h Solids).
const Grid& Shown(const Grid& g,SurfaceMemory* m) {
    if(m->form.empty() || std::find(m->form.begin(),m->form.end(),-2)==m->form.end())return g;
    m->shown=g;
    for(std::size_t i=0;i<g.cells.size();++i)
        if(m->form[i]==-2 && IsSolid(g.cells[i]) && MaterialOf(g.cells[i])!=Material::rubble)m->shown.cells[i]=Empty(Void::inside);
    return m->shown;
}
// Every cell's nearest shell cell (over the six neighbours): for what hangs far from any wall. Made when first asked for.
class Nearest {
public:
    explicit Nearest(const Grid& g) : grid_(g) {}
    std::uint32_t At(Double3 p) {
        if(cells_.empty())Fill();
        const auto within=[](double v,std::int32_t n) { return std::clamp(Low(v),0,n-1); };
        return cells_[grid_.Index(within(p.x,grid_.size.x),within(p.y,grid_.size.y),within(p.z,grid_.size.z))];
    }
private:
    void Fill() {
        const std::size_t n=grid_.cells.size();
        cells_.assign(n,kNone);
        std::vector<std::uint32_t> queue;
        const auto seed=[&](bool shell) {
            for(std::size_t i=0;i<n;++i)
                if(IsSolid(grid_.cells[i]) && (!shell || (grid_.cells[i]&kShell))){cells_[i]=static_cast<std::uint32_t>(i);queue.push_back(cells_[i]);}
        };
        seed(true);
        if(queue.empty())seed(false);
        const std::int32_t sx=grid_.size.x,layer=sx*grid_.size.z;
        for(std::size_t at=0;at<queue.size();++at) {
            const std::uint32_t i=queue[at];
            const std::int32_t c=static_cast<std::int32_t>(i),x=c%sx,z=(c/sx)%grid_.size.z,y=c/layer;
            const auto go=[&](bool ok,std::int32_t to) {
                if(ok && cells_[static_cast<std::size_t>(to)]==kNone) {
                    cells_[static_cast<std::size_t>(to)]=cells_[i];queue.push_back(static_cast<std::uint32_t>(to));
                }
            };
            go(x>0,c-1);go(x+1<sx,c+1);go(z>0,c-sx);go(z+1<grid_.size.z,c+sx);go(y>0,c-layer);go(y+1<grid_.size.y,c+layer);
        }
    }
    const Grid& grid_;
    std::vector<std::uint32_t> cells_;
};

ChunkId ChunkOfCell(const Grid& g,std::uint32_t cell) noexcept {
    const auto i=static_cast<std::int32_t>(cell);
    return ChunkOf(g.Chunks(),{(i%g.size.x)/kChunk,(i/(g.size.x*g.size.z))/kChunk,((i/g.size.x)%g.size.z)/kChunk});
}
Int3 CellPlace(const Grid& g,std::uint32_t cell) noexcept {
    const auto i=static_cast<std::int32_t>(cell);
    return {i%g.size.x,i/(g.size.x*g.size.z),(i/g.size.x)%g.size.z};
}

std::int32_t FloorDiv(std::int32_t a,std::int32_t b) noexcept { return a/b-((a%b)<0 ? 1 : 0); }

// ---- The skin ----
std::uint32_t PackNormal(Double3 n) noexcept {
    const double l=std::fabs(n.x)+std::fabs(n.y)+std::fabs(n.z);
    if(!(l>0))return 0;
    double x=n.x/l,y=n.y/l;
    if(n.z<0){const double ox=x;x=(1-std::fabs(y))*(x>=0 ? 1.0 : -1.0);y=(1-std::fabs(ox))*(y>=0 ? 1.0 : -1.0);}
    const auto byte=[](double v) { return static_cast<std::uint32_t>(static_cast<std::uint8_t>(static_cast<std::int8_t>(std::lround(v*127)))); };
    return byte(x)|(byte(y)<<8);
}
std::uint32_t SkinSlot(std::uint32_t corner,std::uint32_t mask) noexcept { return ((corner*0x9E3779B1u)>>7)&mask; }
void FillSkin(const std::vector<std::pair<std::uint32_t,SkinCorner>>& found,std::vector<SkinCorner>* out) {
    out->clear();
    if(found.empty())return;
    std::size_t size=16;
    while(size<found.size()*2+16)size*=2;
    // The shader looks at 64 slots: a run longer than that takes a bigger table.
    for(;;size*=2) {
        out->assign(size,SkinCorner{});
        const auto mask=static_cast<std::uint32_t>(size-1);
        bool ok=true;
        for(const auto& f:found) {
            std::uint32_t i=SkinSlot(f.first,mask);int run=0;
            while((*out)[i].corner!=kNone && run<64){i=(i+1)&mask;++run;}
            if(run>=63){ok=false;break;}
            (*out)[i]=f.second;
        }
        if(ok)return;
    }
}

const SkinCorner* FindSkin(const std::vector<SkinCorner>& skin,std::uint32_t corner) noexcept {
    if(skin.empty())return nullptr;
    const auto mask=static_cast<std::uint32_t>(skin.size()-1);
    for(std::uint32_t i=SkinSlot(corner,mask),run=0;run<64;++run,i=(i+1)&mask) {
        if(skin[i].corner==corner)return &skin[i];
        if(skin[i].corner==kNone)return nullptr;
    }
    return nullptr;
}
std::uint32_t CornerOf(Int3 size,Int3 c) noexcept { return static_cast<std::uint32_t>(c.x+(size.x+1)*(c.z+(size.z+1)*c.y)); }
// Where the model has a corner: read back from the table, as the shader reads it, so both cut at the same place.
Double3 Laid(const Shell& shell,Int3 size,Int3 c) noexcept {
    Double3 p{double(c.x),double(c.y),double(c.z)};
    if(const SkinCorner* s=FindSkin(shell.skin,CornerOf(size,c))) {
        const auto part=[](std::uint32_t v) { return double(static_cast<std::int16_t>(static_cast<std::uint16_t>(v&0xffffu)))/4096; };
        p=p+Double3{part(s->xy),part(s->xy>>16),part(s->zn)};
    }
    return p;
}

// Everything by chunk, and the chunks each triangle is in.
void Order(std::vector<ShellFace>& faces,std::vector<LoosePiece>& loose,const Grid& g,Shell* out) {
    const Int3 chunks=g.Chunks();
    const auto count=static_cast<std::size_t>(chunks.x)*static_cast<std::size_t>(chunks.y)*static_cast<std::size_t>(chunks.z);
    const auto file=[&](auto& items,auto&& chunkOf,std::vector<std::uint32_t>* first) {
        std::vector<std::pair<ChunkId,std::uint32_t>> order;
        order.reserve(items.size());
        first->assign(count+1,0);
        for(std::uint32_t i=0;i<items.size();++i){order.emplace_back(chunkOf(items[i]),i);++(*first)[order.back().first+1];}
        for(std::size_t c=0;c<count;++c)(*first)[c+1]+=(*first)[c];
        std::sort(order.begin(),order.end());
        std::remove_reference_t<decltype(items)> sorted;
        sorted.reserve(items.size());
        for(const auto& o:order)sorted.push_back(items[o.second]);
        items=std::move(sorted);
    };
    file(faces,[&](const ShellFace& f) { return ChunkOfCell(g,f.cell); },&out->faceFirst);
    file(loose,[&](const LoosePiece& p) { return ChunkOfCell(g,p.support); },&out->looseFirst);
    std::vector<std::pair<std::uint32_t,std::uint32_t>> spans;
    const auto add=[&](std::uint32_t triangle,std::size_t chunk) {
        const std::pair<std::uint32_t,std::uint32_t> s(triangle,static_cast<std::uint32_t>(chunk));
        if(spans.empty() || spans.back()!=s)spans.push_back(s);
    };
    for(std::size_t c=0;c<count;++c) {
        for(std::uint32_t i=out->faceFirst[c];i<out->faceFirst[c+1];++i)
            for(std::uint32_t k=0;k<faces[i].count;++k)add(out->refs[faces[i].first+k],c);
        for(std::uint32_t i=out->looseFirst[c];i<out->looseFirst[c+1];++i)add(loose[i].triangle,c);
    }
    std::sort(spans.begin(),spans.end());
    spans.erase(std::unique(spans.begin(),spans.end()),spans.end());
    out->spanFirst.assign(out->triangles.size()+1,0);
    out->span.clear();
    for(const auto& v:spans){++out->spanFirst[v.first+1];out->span.push_back(v.second);}
    for(std::size_t t=0;t<out->triangles.size();++t)out->spanFirst[t+1]+=out->spanFirst[t];
    out->faces=std::move(faces);out->loose=std::move(loose);
}

// A polygon on a triangle as pieces of four points. `seal`: cells it is made larger by all round, over its neighbours in the
// same plane: a rectangle beside several smaller ones would else leave pinholes along the edge.
template<class Each> void SkinPieces(const Cutter& c,const ShellTriangle& t,std::uint32_t mesh,const Polygon& polygon,double seal,Each&& each) {
    if(polygon.size()<3 || AreaOf(polygon)<=kNothing)return;
    ShellPiece p;
    for(int k=0;k<3;++k)p.triangle[k]=t.corners[k];
    p.face=mesh<<24;
    Double3 middle;
    for(const Point& q:polygon)middle=middle+q.at;
    middle=middle*(1.0/static_cast<double>(polygon.size()));
    const auto put=[&](int slot,const Point& q) {
        Double3 at=q.at;
        const double l=Length(at-middle);
        if(seal>0 && l>1e-9)at=at+(at-middle)*(seal/l);
        // Twice the areas opposite the first two vertices, over the whole.
        p.weights[slot*2]=static_cast<float>(Dot(Cross(c.p[2]-c.p[1],at-c.p[1]),c.normal)/c.area);
        p.weights[slot*2+1]=static_cast<float>(Dot(Cross(c.p[0]-c.p[2],at-c.p[2]),c.normal)/c.area);
        const auto fixed=[](double v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v,0.0,1.0)*65535)); };
        p.at[slot]=fixed(q.u)|(fixed(q.v)<<16);
    };
    for(std::size_t i=1;i+1<polygon.size();i+=2) {
        put(0,polygon[0]);put(1,polygon[i]);put(2,polygon[i+1]);put(3,polygon[(std::min)(i+2,polygon.size()-1)]);
        each(p);
    }
}
constexpr double kHair=0.0003;                           // cells: a corner's rounding (SkinCorner, 1/4096)
constexpr double kSeal=0.001;                            // cells: half a millimetre

// ---- The faces ----
// A chunk's cells and one round it: as they are, and as three bits a cell.
struct Field {
    enum : std::uint8_t { solid=1,hollow=2,torn=4 };
    static constexpr std::size_t kCells=static_cast<std::size_t>(kApron)*kApron*kApron;
    Cell cells[kFieldWords*4];                               // the shaders' words
    std::uint8_t at[kCells];
    std::uint32_t solidRow[kApron*kApron],hollowRow[kApron*kApron],tornRow[kApron*kApron];     // bit x+1, by (y+1)*kApron+z+1
    bool anyTorn=false;
    std::uint8_t At(int x,int y,int z) const noexcept { return at[((y+1)*kApron+z+1)*kApron+x+1]; }
};
static_assert(sizeof(Cell)==1);
static_assert(Field::solid==1 && Field::hollow==2 && Field::torn==4);
struct Bits {
    std::uint8_t of[256];
    Bits() noexcept {
        for(int i=0;i<256;++i) {
            const Cell v=static_cast<Cell>(i);
            of[i]=static_cast<std::uint8_t>((IsSolid(v) ? Field::solid : VoidOf(v)!=Void::outside ? Field::hollow : 0)|(Torn(v) ? Field::torn : 0));
        }
    }
};
void Read(const Grid& g,ChunkId chunk,Field* f) noexcept {
    static const Bits bits;
    const Int3 c=ChunkAt(g.Chunks(),chunk);
    std::memset(f->cells,Empty(Void::outside),sizeof(f->cells));
    // The rows' part that lies in the grid.
    const int left=c.x*kChunk-1,x0=(std::max)(left,0),x1=(std::min)(left+kApron,g.size.x);
    for(int y=0;y<kApron;++y)for(int z=0;z<kApron;++z) {
        const int gy=c.y*kChunk-1+y,gz=c.z*kChunk-1+z;
        if(gy<0 || gz<0 || gy>=g.size.y || gz>=g.size.z)continue;
        std::memcpy(f->cells+(y*kApron+z)*kApron+(x0-left),g.cells.data()+g.Index(x0,gy,gz),static_cast<std::size_t>(x1-x0));
    }
    std::uint32_t torn=0;
    for(int row=0;row<kApron*kApron;++row) {
        std::uint32_t s=0,h=0,t=0;
        for(int x=0;x<kApron;++x) {
            const std::uint32_t v=f->at[row*kApron+x]=bits.of[f->cells[row*kApron+x]];
            s|=(v&1u)<<x;h|=((v>>1)&1u)<<x;t|=((v>>2)&1u)<<x;
        }
        f->solidRow[row]=s;f->hollowRow[row]=h;f->tornRow[row]=t;torn|=t;
    }
    f->anyTorn=torn!=0;
}
bool TornFace(const Field& f,Int3 c,int dir) noexcept {        // c: from the chunk's corner
    if(!f.anyTorn)return false;
    constexpr int kStride[3]={1,kApron*kApron,kApron};
    const int i=((c.y+1)*kApron+c.z+1)*kApron+c.x+1,a=dir>>1,step=(dir&1) ? kStride[a] : -kStride[a];
    const int u=kStride[a==0 ? 2 : 0],v=kStride[a==1 ? 2 : 1];
    for(int p=-1;p<=1;++p)for(int q=-1;q<=1;++q)if((f.at[i+p*u+q*v]|f.at[i+step+p*u+q*v])&Field::torn)return true;
    return false;
}
std::uint32_t What(Int3 c,int dir,bool broken,bool torn,int wide,int high,std::uint32_t bars) noexcept {
    return static_cast<std::uint32_t>(c.x)|(static_cast<std::uint32_t>(c.z)<<4)|(static_cast<std::uint32_t>(c.y)<<8)|
           (static_cast<std::uint32_t>(dir)<<12)|(broken ? 1u<<15 : 0u)|(torn ? 1u<<16 : 0u)|
           (static_cast<std::uint32_t>(wide-1)<<17)|(static_cast<std::uint32_t>(high-1)<<21)|(bars<<25);
}
int Lowest(std::uint32_t bits) noexcept { unsigned long i=0;_BitScanForward(&i,bits);return static_cast<int>(i); }
constexpr std::uint32_t kFormed=1u<<27;
std::uint32_t QuadsOf(std::uint32_t what) noexcept { return ((what>>16)&1 && !(what&kFormed) ? kTornFaceQuads : kFaceQuads)+((what>>25)&3)*kBarQuads; }

// ---- The air in a cell with a form ----
constexpr int kAir=FormAir::kSteps;
constexpr std::uint8_t kSeen=0x80;                           // SurfaceMemory::seen of an empty cell
constexpr int kStepX[6]={-1,1,0,0,0,0},kStepY[6]={0,0,-1,1,0,0},kStepZ[6]={0,0,0,0,-1,1};
FormAir AirOf(const Forms& f,std::size_t form,const std::int32_t (&cell)[3]) {
    FormAir air;
    bool matter[kAir][kAir][kAir]{};                         // y, z, x. Whatever has any matter in it: nothing is seen past a sheet
    const auto mark=[&](const int (&low)[3],const int (&high)[3]) {
        for(int y=(std::max)(low[1],0);y<=(std::min)(high[1],kAir-1);++y)for(int z=(std::max)(low[2],0);z<=(std::min)(high[2],kAir-1);++z)
            for(int x=(std::max)(low[0],0);x<=(std::min)(high[0],kAir-1);++x)matter[y][z][x]=true;
    };
    for(std::uint32_t k=f.first[form];k<f.first[form+1];++k) {
        int low[3],high[3];
        for(std::size_t a=0;a<3;++a){low[a]=FloorDiv(f.parts[k].low[a]*kAir,cell[a]);high[a]=FloorDiv(f.parts[k].high[a]*kAir-1,cell[a]);}
        mark(low,high);
    }
    for(std::uint32_t k=f.firstStand[form];k<f.firstStand[form+1];++k) {
        const Stand& stand=f.stands[k];const Plate& plate=f.plates[stand.plate];
        const std::size_t a=plate.axis,b=(a+1)%3,c=(a+2)%3,n=plate.corners;
        double p[kCorners][3];
        for(std::size_t i=0;i<n;++i)for(std::size_t q=0;q<3;++q)p[i][q]=stand.at[q]+plate.at[i][q];
        const Double3 e1=Of(p[1])-Of(p[0]),e2=Of(p[2])-Of(p[0]),normal=Cross(e1,e2);
        const double up=Axis(normal,static_cast<int>(a));
        if(up==0)continue;
        for(int i=0;i<kAir*4;++i)for(int j=0;j<kAir*4;++j) {
            const double u=(i+0.5)*cell[b]/(kAir*4),v=(j+0.5)*cell[c]/(kAir*4);
            bool in=true;
            for(std::size_t q=0;q<n && in;++q) {
                const double* const s=p[q];const double* const t=p[(q+1)%n];
                in=((t[b]-s[b])*(v-s[c])-(t[c]-s[c])*(u-s[b]))*(up>0 ? 1 : -1)>=-1e-6;
            }
            if(!in)continue;
            const double at=p[0][a]-(Axis(normal,static_cast<int>(b))*(u-p[0][b])+Axis(normal,static_cast<int>(c))*(v-p[0][c]))/up;
            int low[3],high[3];
            low[b]=high[b]=i/4;low[c]=high[c]=j/4;
            low[a]=Low((std::min)(at,at+plate.depth)*kAir/cell[a]);high[a]=Low((std::max)(at,at+plate.depth)*kAir/cell[a]-1e-6);
            mark(low,high);
        }
    }
    std::memset(air.of,FormAir::kMatter,sizeof air.of);
    std::vector<int> queue;
    for(int i=0;i<kAir*kAir*kAir;++i) {
        if(matter[i/(kAir*kAir)][i/kAir%kAir][i%kAir] || air.of[i]!=FormAir::kMatter)continue;
        const int me=(std::min)(air.count,FormAir::kMost-1);   // more of them than that: the last ones are one
        air.count=me+1;
        air.of[i]=static_cast<std::uint8_t>(me);
        queue.push_back(i);
        while(!queue.empty()) {
            const int q=queue.back();queue.pop_back();
            const int at[3]={q%kAir,q/(kAir*kAir),q/kAir%kAir};
            for(int dir=0;dir<6;++dir) {
                const int x=at[0]+kStepX[dir],y=at[1]+kStepY[dir],z=at[2]+kStepZ[dir],a=dir>>1;
                if(x<0 || y<0 || z<0 || x>=kAir || y>=kAir || z>=kAir) {
                    air.side[me][dir]|=std::uint64_t{1}<<(at[(a+1)%3]*kAir+at[(a+2)%3]);
                    continue;
                }
                const int to=(y*kAir+z)*kAir+x;
                if(matter[y][z][x] || air.of[to]!=FormAir::kMatter)continue;
                air.of[to]=static_cast<std::uint8_t>(me);
                queue.push_back(to);
            }
        }
    }
    return air;
}
// The building as it is seen: the cells (Shown), their forms, what is seen of them.
struct Sight {
    const Grid& grid;
    SurfaceMemory& m;
    const std::function<void(const Double3*,std::size_t,int)>* open=nullptr;       // Sides3: told of the sides that only open air lies at
    bool Formed(std::size_t i) const noexcept { return !m.form.empty() && m.form[i]>=0 && IsSolid(grid.cells[i]) && MaterialOf(grid.cells[i])!=Material::rubble; }
    const FormAir& Air(std::size_t i) const {
        const auto form=static_cast<std::size_t>(m.form[i]);
        if(m.airOf[form]<0) {
            m.airOf[form]=static_cast<std::int32_t>(m.airs.size());
            const std::int32_t cell[3]={grid.cell.x,grid.cell.y,grid.cell.z};
            m.airs.push_back(AirOf(*grid.forms,form,cell));
        }
        return m.airs[static_cast<std::size_t>(m.airOf[form])];
    }
    // The airs of the formed cell j that meet `mask` of its side `dir`.
    std::uint8_t Meets(std::size_t j,int dir,std::uint64_t mask) const {
        const FormAir& air=Air(j);
        unsigned bits=0;
        for(int k=0;k<air.count;++k)if(air.side[k][dir]&mask)bits|=1u<<k;
        return static_cast<std::uint8_t>(bits);
    }
    // Whether some seen air of the formed cell i lies against its side `dir`.
    bool Bares(std::size_t i,int dir) const {
        const int bits=m.seen[i]&~m.open[i]&~kSeen;
        return bits!=0 && (Meets(i,dir,~std::uint64_t{0})&bits)!=0;
    }
    // What lies at a place, 1/256 m from the low corner of cell `c`. 0: nothing that is seen; 1: seen air; 2: a break; 3: matter;
    // 4: too close to a form's matter to tell; 5: air open to the outside.
    int At(Int3 c,Int3 p) const {
        const auto into=[](std::int32_t& cell,std::int32_t& at,std::int32_t size) { const std::int32_t by=crew::voxel::FloorDiv(at,size);cell+=by;at-=by*size; };
        into(c.x,p.x,grid.cell.x);into(c.y,p.y,grid.cell.y);into(c.z,p.z,grid.cell.z);
        if(!grid.Inside(c.x,c.y,c.z))return 0;
        const std::size_t i=grid.Index(c.x,c.y,c.z);
        const Cell v=grid.cells[i];
        if(!IsSolid(v)) {
            if(VoidOf(v)==Void::carved)return 2;
            return m.open.empty() || !(m.open[i]&kSeen) ? (m.seen[i]&kSeen) ? 1 : 0 : 5;
        }
        if(!Formed(i))return 3;
        const std::uint8_t of=Air(i).of[(p.y*kAir/grid.cell.y*kAir+p.z*kAir/grid.cell.z)*kAir+p.x*kAir/grid.cell.x];
        return of==FormAir::kMatter ? 4 : (m.open[i]>>of)&1 ? 5 : (m.seen[i]>>of)&1;
    }
};

// The sides of a formed cell's matter that are seen: `each(points, how many, dir, broken, its part's number or -1)`, the points 1/256 m
// from the cell's low corner, round to the left as one looks at it.
template<class Each> void Sides3(const Sight& sight,Int3 cell,Each&& each) {
    const Grid& g=sight.grid;const Forms& f=*g.forms;
    const std::size_t number=g.Index(cell.x,cell.y,cell.z);
    const auto form=static_cast<std::size_t>(sight.m.form[number]);
    int count=0;                                             // of its sides
    const double step[3]={static_cast<double>(g.cell.x)/kAir,static_cast<double>(g.cell.y)/kAir,static_cast<double>(g.cell.z)/kAir};
    const auto side=[&](Double3* p,std::size_t n,const Double3& inner,std::int32_t part) {
        const int mine=count++;
        Double3 middle;
        for(std::size_t i=0;i<n;++i)middle=middle+p[i]*(1.0/static_cast<double>(n));
        Double3 normal;
        for(std::size_t i=1;i+1<n;++i)normal=normal+Cross(p[i]-p[0],p[i+1]-p[0]);
        const double length=Length(normal);
        if(!(length>1))return;                               // no area
        normal=normal*(1/length);
        if(Dot(normal,middle-inner)<0){normal=normal*-1.0;std::reverse(p,p+n);}
        const double far_=(std::max)({std::fabs(normal.x)/step[0],std::fabs(normal.y)/step[1],std::fabs(normal.z)/step[2]});
        bool any=false,broken=false,open=false;
        for(std::size_t i=0;i<=n;++i) {
            const Double3 from=i==n ? middle : p[i]+(middle-p[i])*0.2;
            for(int k=0;k<3;++k) {
                const Double3 q=from+normal*(1+k/far_);
                const int at=sight.At(cell,{Low(q.x),Low(q.y),Low(q.z)});
                if(at==4)continue;
                any|=at==1 || at==2;broken|=at==2;open|=at==5;
                break;
            }
        }
        if(open && sight.open)(*sight.open)(p,n,mine);
        if(!any && !(open && sight.m.bareSides.count(std::uint64_t{number}<<16|static_cast<std::uint64_t>(mine))))return;
        int a=0;
        for(int k=1;k<3;++k)if(std::fabs(Axis(normal,k))>std::fabs(Axis(normal,a)))a=k;
        each(p,n,a*2+(Axis(normal,a)>0 ? 1 : 0),broken,part);
    };
    for(std::uint32_t k=f.first[form];k<f.first[form+1];++k) {
        const Part& part=f.parts[k];
        const Double3 low{double(part.low[0]),double(part.low[1]),double(part.low[2])},high{double(part.high[0]),double(part.high[1]),double(part.high[2])};
        for(int dir=0;dir<6;++dir) {
            const int a=dir>>1;
            Double3 p[4];
            for(int i=0;i<4;++i) {
                const bool u=i==1 || i==2,v=i>=2;
                const auto of=[&](int axis) { return axis==a ? (dir&1)!=0 : axis==(a==0 ? 2 : 0) ? u : v; };
                p[i]={of(0) ? high.x : low.x,of(1) ? high.y : low.y,of(2) ? high.z : low.z};
            }
            side(p,4,(low+high)*0.5,static_cast<std::int32_t>(k-f.first[form]));
        }
    }
    for(std::uint32_t k=f.firstStand[form];k<f.firstStand[form+1];++k) {
        const Stand& stand=f.stands[k];const Plate& plate=f.plates[stand.plate];
        const std::size_t n=plate.corners;
        Double3 top[kCorners],under[kCorners],inner,deep;
        (plate.axis==0 ? deep.x : plate.axis==1 ? deep.y : deep.z)=plate.depth;
        for(std::size_t i=0;i<n;++i) {
            top[i]={double(stand.at[0]+plate.at[i][0]),double(stand.at[1]+plate.at[i][1]),double(stand.at[2]+plate.at[i][2])};
            under[i]=top[i]+deep;
            inner=inner+(top[i]+under[i])*(0.5/static_cast<double>(n));
        }
        for(std::size_t i=0;i<n;++i){Double3 p[4]={top[i],top[(i+1)%n],under[(i+1)%n],under[i]};side(p,4,inner,-1);}
        side(top,n,inner,-1);side(under,n,inner,-1);
    }
}

// The chunk's inside: the faces that look into a seen cell (or rubble's into the open). Level ones are joined within one
// repeat of the pattern (the atlas cannot repeat a tile across a quad). Returns the quads.
std::uint32_t Inside(const Sight& sight,ChunkId chunk,const Field& f,std::vector<InsideFace>* out) {
    const Grid& g=sight.grid;
    const std::vector<std::uint8_t>& seen=sight.m.seen;
    const Int3 at=ChunkAt(g.Chunks(),chunk);
    const Int3 lattice{FloorDiv(g.origin.x,g.cell.x)+at.x*kChunk,FloorDiv(g.origin.y,g.cell.y)+at.y*kChunk,
                       FloorDiv(g.origin.z,g.cell.z)+at.z*kChunk};
    std::uint32_t count=0;
    const auto put=[&](std::uint32_t what) { out->push_back({what,count});count+=QuadsOf(what); };
    // By direction and layer, the level faces. A row of cells (18 bits, the apron's at the ends) at a time.
    std::uint16_t level[6][kChunk][kChunk]{};
    bool any[6][kChunk]{};
    constexpr int kRows=kApron*kApron;
    constexpr std::uint32_t kOwn=((1u<<kChunk)-1u)<<1;
    const bool forms=!sight.m.form.empty();
    std::uint32_t open[kRows],near3[3][kRows];                // seen cells; what a break touches, a cell round in each axis' plane
    for(int row=0;row<kRows;++row) {
        open[row]=0;
        const int y=at.y*kChunk+row/kApron-1,z=at.z*kChunk+row%kApron-1;
        for(std::uint32_t h=f.hollowRow[row];h;h&=h-1) {     // none past the grid: it is outside there
            const int i=Lowest(h);
            const std::size_t cell=g.Index(at.x*kChunk+i-1,y,z);
            if((seen[cell]&kSeen) && (!forms || !(sight.m.open[cell]&kSeen)))open[row]|=1u<<i;
        }
    }
    // The cells with a form, and by direction those whose seen air lies against that side of theirs.
    std::uint32_t formed[kRows]{},bared[6][kRows]{};
    if(forms)for(int row=0;row<kRows;++row) {
        const int y=at.y*kChunk+row/kApron-1,z=at.z*kChunk+row%kApron-1;
        if(y<0 || z<0 || y>=g.size.y || z>=g.size.z)continue;
        for(std::uint32_t h=f.solidRow[row];h;h&=h-1) {
            const int i=Lowest(h);
            const std::size_t cell=g.Index(at.x*kChunk+i-1,y,z);
            if(!sight.Formed(cell))continue;
            formed[row]|=1u<<i;
            for(int dir=0;dir<6;++dir)if(sight.Bares(cell,dir))bared[dir][row]|=1u<<i;
        }
    }
    if(f.anyTorn) {
        std::uint32_t wide[kRows],up[kRows]{};
        for(int row=0;row<kRows;++row)wide[row]=f.tornRow[row]|(f.tornRow[row]<<1)|(f.tornRow[row]>>1);
        for(int y=1;y<=kChunk;++y)for(int z=0;z<kApron;++z){const int r=y*kApron+z;up[r]=f.tornRow[r-kApron]|f.tornRow[r]|f.tornRow[r+kApron];}
        for(int y=0;y<kApron;++y)for(int z=0;z<kApron;++z) {
            const int r=y*kApron+z;
            const bool sides=z>0 && z<=kChunk,rows=y>0 && y<=kChunk;      // those asked for below
            near3[0][r]=sides && rows ? up[r-1]|up[r]|up[r+1] : 0;
            near3[1][r]=sides ? wide[r-1]|wide[r]|wide[r+1] : 0;
            near3[2][r]=rows ? wide[r-kApron]|wide[r]|wide[r+kApron] : 0;
        }
    }
    constexpr int kNext[6]={0,0,-kApron,kApron,-1,1};
    for(int y=0;y<kChunk;++y)for(int z=0;z<kChunk;++z) {
        const int row=(y+1)*kApron+z+1;
        const std::uint32_t mine=f.solidRow[row]&~formed[row]&kOwn;
        if(!mine)continue;
        std::uint32_t bare[6]{};
        if(!sight.m.bare.empty())for(std::uint32_t h=mine;h;h&=h-1) {
            const int i=Lowest(h);
            for(std::uint32_t b=sight.m.bare[g.Index(at.x*kChunk+i-1,at.y*kChunk+y,at.z*kChunk+z)]&0x3fu;b;b&=b-1)bare[Lowest(b)]|=1u<<i;
        }
        for(int dir=0;dir<6;++dir) {
            const int other=row+kNext[dir],a=dir>>1;
            const auto next=[&](const std::uint32_t* of) { return dir==0 ? of[row]<<1 : dir==1 ? of[row]>>1 : of[other]; };
            // Rubble has no model's wall: it shows itself against the outside too.
            const std::uint32_t faces=mine&(next(open)|next(bared[dir^1])|(bare[dir]&~next(f.solidRow))|(bare[dir]&next(formed))|(f.tornRow[row]&~next(f.solidRow)&~next(f.hollowRow)));
            if(!faces)continue;
            const std::uint32_t torn=f.anyTorn ? faces&(near3[a][row]|next(near3[a])) : 0u;
            for(std::uint32_t t=torn;t;t&=t-1) {
                const int x=Lowest(t)-1;
                const bool broken=((next(f.tornRow)>>(x+1))&1u)!=0;
                const std::uint32_t bars=broken ? Bars(MaterialOf(g.At(at.x*kChunk+x,at.y*kChunk+y,at.z*kChunk+z)),dir,{lattice.x+x,lattice.y+y,lattice.z+z}) : 0u;
                put(What({x,y,z},dir,broken,true,1,1,bars));
            }
            const std::uint32_t flat=(faces&~torn)>>1;
            if(!flat)continue;
            if(a==1){level[dir][y][z]=static_cast<std::uint16_t>(flat);any[dir][y]=true;}
            else if(a==2){level[dir][z][y]=static_cast<std::uint16_t>(flat);any[dir][z]=true;}
            else for(std::uint32_t t=flat;t;t&=t-1) {
                const int x=Lowest(t);
                level[dir][x][y]=static_cast<std::uint16_t>(level[dir][x][y]|(1u<<z));any[dir][x]=true;
            }
        }
    }
    const auto repeat=[](std::int32_t cell) { return (std::max)(1,static_cast<int>(std::lround(kTilePeriod*kUnit/static_cast<float>(cell)))); };
    for(int dir=0;dir<6;++dir) {
        const int a=dir>>1,nu=repeat(a==0 ? g.cell.z : g.cell.x),nv=repeat(a==1 ? g.cell.z : g.cell.y);
        const int lu=a==0 ? lattice.z : lattice.x,lv=a==1 ? lattice.z : lattice.y;
        const auto ends=[](int from,int first,int n) { return (std::min)(kChunk,(FloorDiv(first+from,n)+1)*n-first); };    // of the repeat
        for(int layer=0;layer<kChunk;++layer) {
            if(!any[dir][layer])continue;
            auto& rows=level[dir][layer];
            for(int v=0;v<kChunk;++v)while(rows[v]) {
                const int u=Lowest(rows[v]);
                int wide=1,high=1;
                for(const int end=ends(u,lu,nu);u+wide<end && ((rows[v]>>(u+wide))&1);)++wide;
                const auto run=static_cast<std::uint16_t>(((1u<<wide)-1u)<<u);
                for(const int end=ends(v,lv,nv);v+high<end && (rows[v+high]&run)==run;)++high;
                for(int k=0;k<high;++k)rows[v+k]=static_cast<std::uint16_t>(rows[v+k]&~run);
                put(What(a==0 ? Int3{layer,v,u} : a==1 ? Int3{u,layer,v} : Int3{u,v,layer},dir,false,false,wide,high,0));
            }
        }
    }
    if(!forms)return count;
    // ---- What has a form: its own sides. Level ones that lie flush are joined, within a repeat ----
    const std::int32_t size[3]={g.cell.x,g.cell.y,g.cell.z};
    struct Rect { int dir,plane,block[2],low[2],high[2];Int3 cell; };
    std::vector<Rect> rects;
    const auto shaped=[&](const Double3 (&p)[4],std::uint32_t what) {
        InsideFace face{what|kFormed,count};
        for(int i=0;i<4;++i)for(int k=0;k<3;++k)face.at[i][k]=static_cast<std::int16_t>(std::lround(Axis(p[i],k)));
        out->push_back(face);
        count+=QuadsOf(face.what);
    };
    for(int y=0;y<kChunk;++y)for(int z=0;z<kChunk;++z)for(std::uint32_t t=formed[(y+1)*kApron+z+1]&kOwn;t;t&=t-1) {
        const Int3 c{Lowest(t)-1,y,z},cell{at.x*kChunk+c.x,at.y*kChunk+y,at.z*kChunk+z};
        const int row=(y+1)*kApron+z+1;
        const std::uint32_t round=open[row]<<1|open[row]>>1|open[row-1]|open[row+1]|open[row-kApron]|open[row+kApron]|
            bared[1][row]<<1|bared[0][row]>>1|bared[5][row-1]|bared[4][row+1]|bared[3][row-kApron]|bared[2][row+kApron];
        if(!((round>>(c.x+1))&1) && !(seen[g.Index(cell.x,cell.y,cell.z)]&~kSeen) &&
           (sight.m.bare.empty() || !sight.m.bare[g.Index(cell.x,cell.y,cell.z)]))continue;
        bool moves=false;
        if(f.anyTorn)for(int i=0;i<27 && !moves;++i)moves=(f.At(c.x+i%3-1,c.y+i/3%3-1,c.z+i/9-1)&Field::torn)!=0;
        const Double3 corner{double(c.x)*size[0],double(c.y)*size[1],double(c.z)*size[2]};
        const Material material=MaterialOf(g.At(cell.x,cell.y,cell.z));
        std::uint32_t barred=0;                              // the directions that have theirs
        Sides3(sight,cell,[&](const Double3* p,std::size_t n,int dir,bool broken,std::int32_t part) {
            const int a=dir>>1,u=a==0 ? 2 : 0,v=a==1 ? 2 : 1;
            if(part>=0 && !moves) {
                Rect r;
                r.dir=dir;r.cell=c;
                r.plane=static_cast<int>(Axis(p[0]+corner,a));
                const int cells[3]={lattice.x+c.x,lattice.y+c.y,lattice.z+c.z};
                const int axes[2]={u,v};
                for(int k=0;k<2;++k) {
                    r.block[k]=FloorDiv(cells[axes[k]],repeat(size[axes[k]]));
                    r.low[k]=r.high[k]=static_cast<int>(Axis(p[0]+corner,axes[k]));
                    for(int i=1;i<4;++i){const int w=static_cast<int>(Axis(p[i]+corner,axes[k]));r.low[k]=(std::min)(r.low[k],w);r.high[k]=(std::max)(r.high[k],w);}
                }
                rects.push_back(r);
                return;
            }
            std::uint32_t bars=0;
            if(broken && part>=0 && moves && !((barred>>dir)&1) && Length(p[1]-p[0])>=24 && Length(p[2]-p[1])>=24) {
                bars=Bars(material,dir,{lattice.x+c.x,lattice.y+c.y,lattice.z+c.z});
                barred|=1u<<dir;
            }
            for(std::size_t i=1;i+1<n;i+=2) {
                const Double3 four[4]={p[0]+corner,p[i]+corner,p[i+1]+corner,p[(std::min)(i+2,n-1)]+corner};
                shaped(four,What(c,dir,broken,moves,1,1,i==1 ? bars : 0));
            }
        });
    }
    const auto join=[&](int k) {                             // along axis k of the two
        const int o=1-k;
        const auto key=[&](const Rect& r) { return std::array<int,7>{r.dir,r.plane,r.block[0],r.block[1],r.low[o],r.high[o],r.low[k]}; };
        std::sort(rects.begin(),rects.end(),[&](const Rect& p,const Rect& q) { return key(p)<key(q); });
        std::size_t kept=0;
        for(std::size_t i=1;i<rects.size();++i) {
            Rect& last=rects[kept];const Rect& next=rects[i];
            auto p=key(last),q=key(next);
            p[6]=q[6]=0;
            if(p==q && next.low[k]<=last.high[k]) {
                last.high[k]=(std::max)(last.high[k],next.high[k]);
                last.cell={(std::min)(last.cell.x,next.cell.x),(std::min)(last.cell.y,next.cell.y),(std::min)(last.cell.z,next.cell.z)};
            } else rects[++kept]=next;
        }
        if(!rects.empty())rects.resize(kept+1);
    };
    join(0);join(1);
    for(const Rect& r:rects) {
        const int a=r.dir>>1,u=a==0 ? 2 : 0,v=a==1 ? 2 : 1;
        Double3 p[4];
        const bool turned=((r.dir&1)==1)!=(a==2);
        for(int i=0;i<4;++i) {
            const int k=turned ? (4-i)&3 : i;
            const auto of=[&](int axis) { return static_cast<double>(axis==a ? r.plane : axis==u ? (k==1 || k==2 ? r.high : r.low)[0] : (k>=2 ? r.high : r.low)[1]); };
            p[i]={of(0),of(1),of(2)};
        }
        const auto cells=[&](int axis,int k,int first) { return std::clamp((r.high[k]+size[axis]-1)/size[axis]-first,1,kChunk); };
        shaped(p,What(r.cell,r.dir,false,false,cells(u,0,u==0 ? r.cell.x : r.cell.z),cells(v,1,v==1 ? r.cell.y : r.cell.z),0));
    }
    return count;
}

// ---- The walls ----
// What of the model a face, or several joined, stand for: a polygon of lattice corners and the triangles under it.
struct Image { std::uint32_t corner[4];Double3 at[4];std::uint32_t plane=0,first=0,count=0;bool gone=false; };   // its triangles: list[first ..]
// The faces' sides by their two corners: the last to claim one has it.
class Sides {
public:
    void Clear(std::size_t faces) {                          // a face's four, and as many again for one it is joined into
        std::size_t size=64;
        while(size<faces*16)size*=2;
        if(slots_.size()<size)slots_.resize(size);
        mask_=size-1;
        std::fill(slots_.begin(),slots_.begin()+static_cast<std::ptrdiff_t>(size),Slot{});
    }
    void Set(std::uint32_t a,std::uint32_t b,std::uint32_t face) noexcept { Slot& s=slots_[Find(a,b)];s={a,b,face,1}; }
    std::uint32_t Of(std::uint32_t a,std::uint32_t b) const noexcept { const Slot& s=slots_[Find(a,b)];return s.used ? s.face : kNone; }
private:
    struct Slot { std::uint32_t a=0,b=0,face=0,used=0; };
    std::size_t Find(std::uint32_t a,std::uint32_t b) const noexcept {
        std::size_t i=((a*0x9E3779B1u)^(b*0x85EBCA6Bu));
        i^=i>>15;
        for(i&=mask_;slots_[i].used && !(slots_[i].a==a && slots_[i].b==b);)i=(i+1)&mask_;
        return i;
    }
    std::vector<Slot> slots_;
    std::size_t mask_=0;
};
// What Walls works in, kept over a plan's chunks.
struct WallWork {
    std::vector<Image> level;
    std::vector<std::uint32_t> list,cutterOf;                // cutterOf: by the shell's triangle, its place among `cutters`
    std::vector<Cutter> cutters;
    Sides sides;
    Polygon work,part;
};
// Faces side by side whose outline stays a quadrangle become one: first along x, z, then up, round again until none does.
void Join(std::vector<Image>& images,std::vector<std::uint32_t>& list,Sides& sides,Int3 size) {
    sides.Clear(images.size());
    for(std::uint32_t i=0;i<images.size();++i)for(int k=0;k<4;++k)sides.Set(images[i].corner[k],images[i].corner[(k+1)&3],i);
    const auto place=[&](std::uint32_t c) {
        const auto i=static_cast<std::int32_t>(c);
        return Int3{i%(size.x+1),i/((size.x+1)*(size.z+1)),(i/(size.x+1))%(size.z+1)};
    };
    const auto way=[&](std::uint32_t a,std::uint32_t b) {
        const Int3 p=place(a),q=place(b);
        return p.y==q.y && p.z==q.z ? 0 : p.y==q.y && p.x==q.x ? 1 : 2;
    };
    // b on the straight line from a to c, between them.
    const auto straight=[](Double3 a,Double3 b,Double3 c) {
        const Double3 e=c-a;const double l=Length(e),t=l>0 ? Dot(b-a,e)/l : -1;
        return t>-1e-6 && t<l+1e-6 && Length(a+e*(t/(l>0 ? l : 1))-b)<1e-3;
    };
    for(bool changed=true;changed;) {
        changed=false;
        for(int pass=0;pass<3;++pass)for(std::uint32_t i=0;i<images.size();++i) {
            Image& a=images[i];
            if(a.gone)continue;
            for(int k=0;k<4;++k) {
                const int k1=(k+1)&3,k2=(k+2)&3,k3=(k+3)&3;
                if(way(a.corner[k],a.corner[k1])!=pass)continue;
                const std::uint32_t found=sides.Of(a.corner[k1],a.corner[k]);
                if(found==kNone || found==i)continue;
                Image& b=images[found];
                if(b.gone || b.plane!=a.plane)continue;
                int j=0;
                while(j<4 && !(b.corner[j]==a.corner[k1] && b.corner[(j+1)&3]==a.corner[k]))++j;
                if(j==4)continue;
                const int j2=(j+2)&3,j3=(j+3)&3;
                if(!straight(a.at[k3],a.at[k],b.at[j2]) || !straight(a.at[k2],a.at[k1],b.at[j3]))continue;
                b.gone=true;
                a.corner[k]=b.corner[j2];a.at[k]=b.at[j2];a.corner[k1]=b.corner[j3];a.at[k1]=b.at[j3];
                for(std::uint32_t t=0;t<b.count;++t) {
                    const std::uint32_t triangle=list[b.first+t];
                    if(std::find(list.begin()+a.first,list.begin()+a.first+a.count,triangle)!=list.begin()+a.first+a.count)continue;
                    if(a.first+a.count!=list.size()) {       // to the end, where there is room behind it
                        const std::uint32_t from=a.first;
                        a.first=static_cast<std::uint32_t>(list.size());
                        for(std::uint32_t c=0;c<a.count;++c){const std::uint32_t old=list[from+c];list.push_back(old);}
                    }
                    list.push_back(triangle);++a.count;
                }
                for(int e=0;e<4;++e)sides.Set(a.corner[e],a.corner[(e+1)&3],i);
                changed=true;
                k=-1;                                    // from its new sides
            }
        }
    }
}
// A quadrangle in the triangle's plane on it: whole if it is convex, else its two halves.
template<class Each> inline void Cut(const Cutter& c,const Polygon& quad,Polygon& work,Polygon& part,Each&& each) {
    bool convex=true;
    for(int k=0;k<4;++k)convex=convex && Dot(Cross(quad[(k+1)&3].at-quad[k].at,quad[(k+2)&3].at-quad[(k+1)&3].at),c.normal)>=-1e-9;
    if(convex){Within(c,quad,work,part);if(part.size()>=3 && Dot(Turn(part),c.normal)>kNothing)each(part);return;}
    for(int half=0;half<2;++half) {
        const Polygon three={quad[0],quad[half+1],quad[half+2]};
        if(Dot(Turn(three),c.normal)<=kNothing)continue;
        Within(c,three,work,part);
        if(part.size()>=3 && AreaOf(part)>kNothing)each(part);
    }
}
}  // namespace

bool MeshBounds(const std::vector<StockMesh>& meshes,float low[3],float high[3]) noexcept {
    bool any=false;
    for(const StockMesh& m:meshes) {
        if(m.layout.stride<=0)return false;
        const float* const t=m.toBuilding;
        for(const std::uint32_t v:m.indices) {
            float p[3];
            if(!ReadPosition(m,v,p))return false;
            for(int a=0;a<3;++a) {
                const float x=p[0]*t[a]+p[1]*t[3+a]+p[2]*t[6+a]+t[9+a];
                low[a]=any ? std::min(low[a],x) : x;high[a]=any ? std::max(high[a],x) : x;
            }
            any=true;
        }
    }
    return any;
}

bool Writable(const VertexLayout& l) noexcept {
    if(l.stride<=0 || l.stride>128 || l.stride%4 || l.position<0)return false;
    const auto fits=[&](std::int32_t at,std::uint8_t f,std::initializer_list<int> ok) {
        if(at<0)return true;
        return at%4==0 && std::find(ok.begin(),ok.end(),static_cast<int>(f))!=ok.end() &&
               at+static_cast<std::int32_t>(FormatBytes(f))<=l.stride;
    };
    return fits(l.position,l.positionFormat,{1,4,7}) && fits(l.normal,l.normalFormat,{1,4,7}) &&
           fits(l.tangent,l.tangentFormat,{1,4,7}) && fits(l.binormal,l.binormalFormat,{1,4,7}) &&
           fits(l.uv,l.uvFormat,{1,7,12}) && fits(l.uv1,l.uv1Format,{1,7,12}) && fits(l.uv2,l.uv2Format,{1,7,12}) &&
           fits(l.colour,l.colourFormat,{1,7,21}) && fits(l.weight,l.weightFormat,{1,21});
}

bool CutShell(const Grid& real,const std::vector<StockMesh>& meshes,Shell* out) {
    // What of the model lies in a cell with nothing in it hangs on what there is: it goes with that, not with the cell.
    SurfaceMemory forms;
    ReadForms(real,&forms);
    const Grid& whole=Shown(real,&forms);
    *out=Shell{};
    if(whole.cells.empty() || std::none_of(whole.cells.begin(),whole.cells.end(),[](Cell c) { return IsSolid(c); }))return false;
    // ---- The model in cells of the grid ----
    // By their numbers: Shell::triangles ascends, whatever order the meshes came in.
    std::vector<const StockMesh*> order;
    for(const StockMesh& m:meshes)order.push_back(&m);
    std::sort(order.begin(),order.end(),[](const StockMesh* a,const StockMesh* b) { return a->mesh<b->mesh; });
    for(std::size_t i=1;i<order.size();++i)if(order[i]->mesh==order[i-1]->mesh)return false;
    const Double3 size{double(whole.cell.x)/kUnit,double(whole.cell.y)/kUnit,double(whole.cell.z)/kUnit};
    std::vector<Cutter> cutters;
    std::vector<Double3> normals;                            // in metres: what light and the planes' tilt are reckoned by
    std::vector<std::uint8_t> halves;                        // by triangle: its mesh has half positions
    for(const StockMesh* each:order) {
        const StockMesh& mesh=*each;
        if(mesh.mesh>255 || !Writable(mesh.layout) || mesh.indices.size()/3>=(1u<<24))return false;
        const std::size_t vertices=mesh.vertices.size()/static_cast<std::size_t>(mesh.layout.stride);
        const float* m=mesh.toBuilding;
        for(std::size_t t=0;t+2<mesh.indices.size();t+=3) {
            ShellTriangle shape;
            for(int k=0;k<3;++k) {
                const std::uint32_t v=mesh.indices[t+static_cast<std::size_t>(k)];
                float p[3]{};
                if(v>=vertices || !ReadPosition(mesh,v,p))return false;
                shape.corners[k]=v;
                const std::int32_t origin[3]={whole.origin.x,whole.origin.y,whole.origin.z},cell[3]={whole.cell.x,whole.cell.y,whole.cell.z};
                for(int a=0;a<3;++a) {
                    shape.at[k][a]=((double(p[0])*m[a]+double(p[1])*m[3+a]+double(p[2])*m[6+a]+m[9+a])*kUnit-origin[a])/cell[a];
                    if(!(std::fabs(shape.at[k][a])<1e5))return false;
                }
            }
            const Cutter c=CutterOf(shape);
            if(!(c.area>1e-9))continue;                      // nothing to see
            const Double3 n{c.normal.x/size.x,c.normal.y/size.y,c.normal.z/size.z};
            out->triangles.push_back(mesh.mesh<<24|static_cast<std::uint32_t>(t/3));
            out->shape.push_back(shape);
            cutters.push_back(c);normals.push_back(n*(1/Length(n)));halves.push_back(mesh.layout.positionFormat==7);
        }
    }
    if(cutters.empty())return false;
    const auto triangles=static_cast<std::uint32_t>(cutters.size());
    std::vector<Around> boxOfOne;
    boxOfOne.reserve(triangles);
    for(const Cutter& c:cutters)boxOfOne.push_back(AroundOf(c));

    // ---- The planes they lie in ----
    std::vector<std::uint32_t> planeOf(triangles,kNone),first;  // first: by plane, its first triangle
    {
        std::unordered_map<std::uint64_t,std::vector<std::uint32_t>> byNormal;
        const auto key=[](int x,int y,int z) { return static_cast<std::uint64_t>((x+64)|((y+64)<<8)|((z+64)<<16)); };
        for(std::uint32_t t=0;t<triangles;++t) {
            const Cutter& c=cutters[t];
            const double k[3]={c.normal.x*16,c.normal.y*16,c.normal.z*16};
            for(int i=0;i<8 && planeOf[t]==kNone;++i) {
                const auto found=byNormal.find(key(Low(k[0])+(i&1),Low(k[1])+((i>>1)&1),Low(k[2])+(i>>2)));
                if(found==byNormal.end())continue;
                for(const std::uint32_t p:found->second) {
                    const Cutter& o=cutters[first[p]];
                    if(Dot(o.normal,c.normal)<0.9999)continue;
                    bool on=true;
                    for(const Double3& q:c.p)on=on && std::fabs(Dot(q-o.p[0],o.normal))<2e-3;
                    if(on){planeOf[t]=p;break;}
                }
            }
            if(planeOf[t]!=kNone)continue;
            planeOf[t]=static_cast<std::uint32_t>(first.size());first.push_back(t);
            for(int i=0;i<8;++i)byNormal[key(Low(k[0])+(i&1),Low(k[1])+((i>>1)&1),Low(k[2])+(i>>2))].push_back(planeOf[t]);
        }
    }

    // ---- The triangles by boxes of kBox cells ----
    constexpr int kBox=4;
    const Int3 boxes{whole.size.x/kBox+3,whole.size.y/kBox+3,whole.size.z/kBox+3};       // one more all round
    const auto boxOf=[&](int x,int y,int z) -> std::ptrdiff_t {                          // of a box's numbers
        if(x<-1 || y<-1 || z<-1 || x>=boxes.x-1 || y>=boxes.y-1 || z>=boxes.z-1)return -1;
        return (static_cast<std::ptrdiff_t>(y+1)*boxes.z+z+1)*boxes.x+x+1;
    };
    std::vector<std::vector<std::uint32_t>> trianglesAt(static_cast<std::size_t>(boxes.x)*static_cast<std::size_t>(boxes.y)*static_cast<std::size_t>(boxes.z));
    for(std::uint32_t t=0;t<triangles;++t) {
        const Polygon p={{cutters[t].p[0]},{cutters[t].p[1]},{cutters[t].p[2]}};
        Split(p,kBox,[&](Int3 b,const Polygon&) {
            const std::ptrdiff_t at=boxOf(b.x,b.y,b.z);
            if(at>=0)trianglesAt[static_cast<std::size_t>(at)].push_back(t);
        });
    }
    std::vector<std::uint32_t> stamp(triangles,0);std::uint32_t round=0;
    const auto around=[&](const Double3& low,const Double3& high,double pad,auto&& each) {
        ++round;
        const auto box=[&](double v) { return Low(v/kBox); };
        for(int y=box(low.y-pad);y<=box(high.y+pad);++y)for(int z=box(low.z-pad);z<=box(high.z+pad);++z)for(int x=box(low.x-pad);x<=box(high.x+pad);++x) {
            const std::ptrdiff_t at=boxOf(x,y,z);
            if(at<0)continue;
            for(const std::uint32_t t:trianglesAt[static_cast<std::size_t>(at)])if(stamp[t]!=round){stamp[t]=round;each(t);}
        }
    };

    // ---- Each outer face's wall: the nearest that looks its way ----
    constexpr double kNear=1.3;                              // cells
    std::vector<ShellFace> faces;
    for(int y=0;y<whole.size.y;++y)for(int z=0;z<whole.size.z;++z)for(int x=0;x<whole.size.x;++x) {
        if(!IsSolid(whole.At(x,y,z)))continue;
        for(int dir=0;dir<6;++dir) {
            const Int3 n=Beside({x,y,z},dir);
            const Cell next=whole.At(n.x,n.y,n.z);
            if(IsSolid(next) || VoidOf(next)!=Void::outside)continue;
            const Double3 middle{x+0.5+0.5*(n.x-x),y+0.5+0.5*(n.y-y),z+0.5+0.5*(n.z-z)},way{double(n.x-x),double(n.y-y),double(n.z-z)};
            double least=std::numeric_limits<double>::max();
            std::uint32_t plane=kNone;
            around(middle,middle,kNear,[&](std::uint32_t t) {
                const double along=Dot(normals[t],way);
                if(along<1e-3 || Farther(boxOfOne[t],middle,(std::min)(kNear,least-0.5*(1-along))))return;
                const double gap=Length(Closest(cutters[t],middle)-middle),cost=gap+0.5*(1-along);
                if(gap<kNear && cost<least){least=cost;plane=planeOf[t];}
            });
            if(plane==kNone)continue;
            ShellFace f;
            f.cell=static_cast<std::uint32_t>(whole.Index(x,y,z));f.plane=plane;f.dir=static_cast<std::uint8_t>(dir);
            faces.push_back(f);
        }
    }

    // ---- Where their corners lie on the model ----
    struct Meet { Int3 corner;std::vector<std::uint32_t> planes; };
    std::vector<Meet> meets;
    {
        std::unordered_map<std::uint32_t,std::uint32_t> of;
        of.reserve(faces.size()*2);
        for(const ShellFace& f:faces) {
            const Face4 four=FaceOf(CellPlace(whole,f.cell),f.dir);
            for(const Int3 c:four.corner) {
                const auto made=of.emplace(CornerOf(whole.size,c),static_cast<std::uint32_t>(meets.size()));
                if(made.second)meets.push_back({c,{}});
                auto& planes=meets[made.first->second].planes;
                if(std::find(planes.begin(),planes.end(),f.plane)==planes.end())planes.push_back(f.plane);
            }
        }
    }
    std::vector<std::pair<std::uint32_t,SkinCorner>> found;
    found.reserve(meets.size());
    for(const Meet& m:meets) {
        const Double3 corner{double(m.corner.x),double(m.corner.y),double(m.corner.z)};
        std::vector<std::uint32_t> close;
        around(corner,corner,kNear+0.2,[&](std::uint32_t t) { if(std::find(m.planes.begin(),m.planes.end(),planeOf[t])!=m.planes.end())close.push_back(t); });
        const auto onto=[&](std::uint32_t plane,const Double3& p) {
            Double3 best=p;double least=std::numeric_limits<double>::max();
            for(const std::uint32_t t:close)if(planeOf[t]==plane && !Farther(boxOfOne[t],p,(std::min)(least,1e9))) {
                const Double3 q=Closest(cutters[t],p);
                const double d=Length(q-p);
                if(d<least){least=d;best=q;}
            }
            return best;
        };
        // The walls that differ in their tilt; those that do not (a pilaster's step) share the place between them.
        struct Wall { Double3 normal,metric;double at=0;int many=0; };
        std::vector<Wall> walls;
        for(const std::uint32_t p:m.planes) {
            const Cutter& c=cutters[first[p]];
            const double at=Dot(c.p[0]-corner,c.normal);
            bool known=false;
            for(Wall& w:walls)if(Dot(w.normal,c.normal)>0.999){w.at=(w.at*w.many+at)/(w.many+1);++w.many;known=true;break;}
            if(!known)walls.push_back({c.normal,normals[first[p]],at,1});
        }
        std::sort(walls.begin(),walls.end(),[](const Wall& a,const Wall& b) { return std::fabs(a.at)<std::fabs(b.at); });
        // The nearest point on up to three of them: along each one's normal, square to those before it.
        Double3 to,square[3];int used=0;
        for(const Wall& w:walls) {
            if(used==3)break;
            Double3 n=w.normal;
            for(int k=0;k<used;++k)n=n-square[k]*Dot(n,square[k]);
            const double l=Length(n);
            if(l<0.03)continue;
            n=n*(1/l);
            to=to+n*((w.at-Dot(to,w.normal))/l);
            square[used++]=n;
        }
        // On the walls themselves, not only their planes: a wall ends where the model ends it.
        for(int k=0;k<24;++k) {
            double moved=0;
            for(const std::uint32_t p:m.planes){const Double3 q=onto(p,corner+to)-corner;moved=(std::max)(moved,Length(q-to));to=q;}
            if(moved<1e-7)break;
        }
        if(Length(to)>kNear+0.4)to=onto(m.planes[0],corner)-corner;
        if(Length(to)>7.9)continue;
        SkinCorner s;
        const auto part=[](double v) { return static_cast<std::uint32_t>(static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(v*4096)))); };
        s.corner=CornerOf(whole.size,m.corner);
        s.xy=part(to.x)|(part(to.y)<<16);
        s.zn=part(to.z)|(PackNormal(walls[0].metric)<<16);
        s.second=(walls.size()>1 ? PackNormal(walls[1].metric) : 0u)|(static_cast<std::uint32_t>((std::min)(walls.size(),std::size_t{3}))<<16);
        for(const std::uint32_t t:close)if(halves[t]){s.second|=(1u<<18)|(out->triangles[t]&0xff000000u);break;}
        found.emplace_back(s.corner,s);
    }
    FillSkin(found,&out->skin);

    // ---- What of the model each face covers ----
    struct Lying { Polygon quad;Double3 low,high;std::uint32_t plane=0; };
    std::vector<Lying> images;
    std::vector<std::vector<std::uint32_t>> imagesAt(trianglesAt.size());
    std::vector<double> covered(triangles,0);
    Polygon work,part;
    std::vector<ShellFace> kept;
    std::vector<std::pair<std::uint32_t,double>> some;       // the triangles a face covers, and how much of each
    const Holders holders(whole,forms);
    for(ShellFace& f:faces) {
        const Face4 four=FaceOf(CellPlace(whole,f.cell),f.dir);
        Lying l;l.plane=f.plane;
        l.low={1e9,1e9,1e9};l.high={-1e9,-1e9,-1e9};
        for(int k=0;k<4;++k) {
            const Double3 p=Laid(*out,whole.size,four.corner[k]);
            l.quad.push_back({p,four.u[k],four.v[k]});
            l.low={(std::min)(l.low.x,p.x),(std::min)(l.low.y,p.y),(std::min)(l.low.z,p.z)};
            l.high={(std::max)(l.high.x,p.x),(std::max)(l.high.y,p.y),(std::max)(l.high.z,p.z)};
        }
        f.first=static_cast<std::uint32_t>(out->refs.size());
        bool held=true;
        some.clear();
        around(l.low,l.high,0.01,[&](std::uint32_t t) {
            if(planeOf[t]!=f.plane)return;
            double area=0;
            Cut(cutters[t],l.quad,work,part,[&](const Polygon& p) { area+=AreaOf(p);held=held && (AreaOf(p)<1e-3 || !holders.Elsewhere(p,f.cell)); });
            if(area<=0 || !held)return;
            some.emplace_back(t,area);
        });
        // A face whose wall is what another cell holds covers none of it: it would stand when that is gone, and go when it stands.
        if(held)for(const auto& [t,area]:some){covered[t]+=area;out->refs.push_back(t);}
        f.count=static_cast<std::uint16_t>(out->refs.size()-f.first);
        // One that covers nothing stays: its corners bound the broken faces, and whether it stands says what breaks.
        kept.push_back(f);
        if(!f.count)continue;
        const auto number=static_cast<std::uint32_t>(images.size());
        for(int y=Low(l.low.y/kBox);y<=Low(l.high.y/kBox);++y)for(int z=Low(l.low.z/kBox);z<=Low(l.high.z/kBox);++z)for(int x=Low(l.low.x/kBox);x<=Low(l.high.x/kBox);++x) {
            const std::ptrdiff_t at=boxOf(x,y,z);
            if(at>=0)imagesAt[static_cast<std::size_t>(at)].push_back(number);
        }
        images.push_back(std::move(l));
    }

    // ---- What none covers, by the cells ----
    Nearest nearest(whole);
    // A piece's owner: the solid cell it lies in or, going in from it, behind it.
    const auto owner=[&](Double3 p,Double3 out3) {
        for(const double back:{0.01,0.5,1.0}) {
            const Double3 q=p-out3*back;
            const Int3 c{Low(q.x),Low(q.y),Low(q.z)};
            if(IsSolid(whole.At(c.x,c.y,c.z)))return static_cast<std::uint32_t>(whole.Index(c.x,c.y,c.z));
        }
        return nearest.At(p);
    };
    std::vector<LoosePiece> loose;
    std::vector<Polygon> rest,left;
    for(std::uint32_t t=0;t<triangles;++t) {
        const Cutter& c=cutters[t];
        if(c.area*0.5-covered[t]<1e-4)continue;
        Split({{c.p[0]},{c.p[1]},{c.p[2]}},1,[&](Int3 box,const Polygon& whole1) {
            rest.assign(1,whole1);
            const std::ptrdiff_t at=covered[t]>0 ? boxOf(FloorDiv(box.x,kBox),FloorDiv(box.y,kBox),FloorDiv(box.z,kBox)) : -1;
            if(at>=0)for(const std::uint32_t i:imagesAt[static_cast<std::size_t>(at)]) {
                const Lying& l=images[i];
                if(l.plane!=planeOf[t] || l.low.x>box.x+1 || l.low.y>box.y+1 || l.low.z>box.z+1 || l.high.x<box.x || l.high.y<box.y || l.high.z<box.z)continue;
                for(int half=0;half<2 && !rest.empty();++half) {
                    const Polygon three={l.quad[0],l.quad[static_cast<std::size_t>(half)+1],l.quad[static_cast<std::size_t>(half)+2]};
                    const Double3 turn=Turn(three);
                    if(Dot(turn,c.normal)<=kNothing)continue;
                    left.clear();
                    for(Polygon& r:rest) {
                        // The part beyond each side in turn is left over; what is within all three is covered.
                        for(std::size_t k=0;k<3 && r.size()>=3;++k) {
                            const Double3 a=three[k].at,e=three[(k+1)%3].at-a;
                            const double n=Length(e);
                            if(n<1e-9)continue;
                            const Double3 in=Cross(c.normal,e)*(1/n);
                            Keep(r,[&](const Double3& p) { return -Dot(in,p-a); },part);
                            if(part.size()>=3 && AreaOf(part)>1e-6)left.push_back(part);
                            Keep(r,[&](const Double3& p) { return Dot(in,p-a); },work);
                            r.swap(work);
                        }
                    }
                    rest.swap(left);
                }
            }
            for(const Polygon& r:rest) {
                // Not the hair the corners' rounding leaves along an image's edge: the seal laps over it.
                double round_=0;
                for(std::size_t k=0;k<r.size();++k)round_+=Length(r[(k+1)%r.size()].at-r[k].at);
                if(r.size()<3 || AreaOf(r)<(std::max)(1e-6,round_*0.5*kHair))continue;
                Double3 middle;
                for(const Point& p:r)middle=middle+p.at;
                middle=middle*(1.0/static_cast<double>(r.size()));
                holders.Share(r,box,owner(middle,c.normal),[&](const Polygon& one,std::uint32_t support) {
                    SkinPieces(c,out->shape[t],out->triangles[t]>>24,one,0,[&](const ShellPiece& p) { loose.push_back({p,t,support}); });
                });
            }
        });
    }
    out->parted.assign(triangles,0);
    Order(kept,loose,whole,out);
    return true;
}

bool TakeShell(const Shell& from,const Grid& standing,const Grid& body,Shell* out) {
    *out=Shell{};
    if(from.triangles.empty() || body.cells.empty() || body.cell!=standing.cell)return false;
    const Int3 gap{body.origin.x-standing.origin.x,body.origin.y-standing.origin.y,body.origin.z-standing.origin.z};
    if(gap.x%body.cell.x || gap.y%body.cell.y || gap.z%body.cell.z)return false;
    const Int3 by{gap.x/body.cell.x,gap.y/body.cell.y,gap.z/body.cell.z};
    constexpr std::uint8_t kSome=1,kMissing=2;
    std::vector<std::uint8_t> share(from.triangles.size(),0);
    std::vector<ShellFace> faces;std::vector<LoosePiece> loose;
    const auto mine=[&](std::uint32_t cell) {
        const Int3 c=CellPlace(standing,cell),b{c.x-by.x,c.y-by.y,c.z-by.z};
        const Cell v=body.At(b.x,b.y,b.z);
        return IsSolid(v) && !Torn(v) ? static_cast<std::uint32_t>(body.Index(b.x,b.y,b.z)) : kNone;
    };
    for(ShellFace f:from.faces) {
        const std::uint32_t cell=mine(f.cell);
        for(std::uint32_t k=0;k<f.count;++k)share[from.refs[f.first+k]]|=cell==kNone ? kMissing : kSome;
        if(cell==kNone)continue;
        f.cell=cell;faces.push_back(f);
    }
    const Double3 metres{double(standing.cell.x)/kUnit,double(standing.cell.y)/kUnit,double(standing.cell.z)/kUnit};
    // How far a point (in cells) is from a box of them, m.
    const auto off=[&](const Double3& p,const Double3& low,const Double3& high) {
        const auto one=[](double v,double a,double b) { return (std::max)((std::max)(a-v,v-b),0.0); };
        return Length({one(p.x,low.x,high.x)*metres.x,one(p.y,low.y,high.y)*metres.y,one(p.z,low.z,high.z)*metres.z});
    };
    const auto corner=[&](const LoosePiece& p,int k) {
        const auto& at=from.shape[p.triangle].at;
        const double a=double(p.piece.weights[k*2]),b=double(p.piece.weights[k*2+1]),c=1-a-b;
        return Double3{at[0][0]*a+at[1][0]*b+at[2][0]*c,at[0][1]*a+at[1][1]*b+at[2][1]*c,at[0][2]*a+at[1][2]*b+at[2][2]*c};
    };
    struct Box { Double3 low{1e9,1e9,1e9},high{-1e9,-1e9,-1e9}; };
    std::vector<Box> hangs(from.triangles.size());         // by triangle: round the cells it is drawn for
    const auto grow=[&](std::uint32_t t,Int3 c) {
        Box& b=hangs[t];
        b.low={(std::min)(b.low.x,double(c.x)),(std::min)(b.low.y,double(c.y)),(std::min)(b.low.z,double(c.z))};
        b.high={(std::max)(b.high.x,c.x+1.0),(std::max)(b.high.y,c.y+1.0),(std::max)(b.high.z,c.z+1.0)};
    };
    for(const ShellFace& f:from.faces)if(mine(f.cell)!=kNone)for(std::uint32_t k=0;k<f.count;++k)grow(from.refs[f.first+k],CellPlace(standing,f.cell));
    double stray=0;
    for(LoosePiece p:from.loose) {
        std::uint32_t cell=mine(p.support);
        if(cell!=kNone) {
            const Int3 c=CellPlace(standing,p.support);
            const Double3 low{double(c.x),double(c.y),double(c.z)},high{c.x+1.0,c.y+1.0,c.z+1.0};
            double most=0;
            for(int k=0;k<4;++k)most=(std::max)(most,off(corner(p,k),low,high));
            if(most>double(kStrayMost))cell=kNone;
            else {stray=(std::max)(stray,most);grow(p.triangle,c);}
        }
        share[p.triangle]|=cell==kNone ? kMissing : kSome;
        if(cell==kNone)continue;
        p.support=cell;loose.push_back(p);
    }
    std::vector<std::uint32_t> number(from.triangles.size(),kNone);
    for(std::size_t t=0;t<share.size();++t)if(share[t]&kSome) {
        number[t]=static_cast<std::uint32_t>(out->triangles.size());
        out->triangles.push_back(from.triangles[t]);
        ShellTriangle s=from.shape[t];
        for(auto& p:s.at){p[0]-=by.x;p[1]-=by.y;p[2]-=by.z;}
        out->shape.push_back(s);
        out->parted.push_back(from.parted[t] || (share[t]&kMissing) ? std::uint8_t{1} : std::uint8_t{0});
    }
    if(out->triangles.empty()){*out=Shell{};return false;}
    // One that is drawn whole ends where the cells do that it is drawn for.
    for(std::size_t t=0;t<share.size();++t)if(share[t]==kSome && !from.parted[t])for(const auto& p:from.shape[t].at)
        stray=(std::max)(stray,off({p[0],p[1],p[2]},hangs[t].low,hangs[t].high));
    for(ShellFace& f:faces) {
        const std::uint32_t first=f.first;
        f.first=static_cast<std::uint32_t>(out->refs.size());
        for(std::uint32_t k=0;k<f.count;++k)out->refs.push_back(number[from.refs[first+k]]);
    }
    for(LoosePiece& p:loose)p.triangle=number[p.triangle];
    Order(faces,loose,body,out);
    std::vector<std::pair<std::uint32_t,SkinCorner>> found;
    for(SkinCorner s:from.skin) {
        if(s.corner==kNone)continue;
        const auto k=static_cast<std::int32_t>(s.corner);
        const std::int32_t sx=standing.size.x+1,sz=standing.size.z+1;
        const Int3 c{k%sx-by.x,k/(sx*sz)-by.y,(k/sx)%sz-by.z};
        if(c.x<0 || c.y<0 || c.z<0 || c.x>body.size.x || c.y>body.size.y || c.z>body.size.z)continue;
        bool used=false;
        for(int i=0;i<8;++i)used=used || IsSolid(body.At(c.x-(i&1),c.y-((i>>1)&1),c.z-(i>>2)));
        if(!used)continue;
        s.corner=CornerOf(body.size,c);
        found.emplace_back(s.corner,s);
    }
    FillSkin(found,&out->skin);
    out->stray=static_cast<float>(stray);
    return true;
}

namespace {
bool Stands(const Grid& g,std::uint32_t cell) noexcept { return IsSolid(g.cells[cell]) && !Torn(g.cells[cell]); }
Int3 InChunk(Int3 cell) noexcept { return {cell.x%kChunk,cell.y%kChunk,cell.z%kChunk}; }

// The air of the forms (and the cells that are nothing but air) that the outside's comes to: what is there the model shows, broken or not.
void Outer(const Sight& s) {
    const Grid& g=s.grid;
    std::vector<std::pair<std::uint32_t,std::uint8_t>> queue;
    const auto reach=[&](Int3 c,int from,std::uint64_t mask) {        // through its side `from`
        if(!g.Inside(c.x,c.y,c.z))return;
        const std::size_t i=g.Index(c.x,c.y,c.z);
        std::uint8_t fresh=0;
        if(s.Formed(i))fresh=s.Meets(i,from,mask);
        else if(s.m.form[i]==-2 && VoidOf(g.cells[i])==Void::inside && !IsSolid(g.cells[i]))fresh=kSeen;
        fresh=static_cast<std::uint8_t>(fresh&~s.m.open[i]);
        if(!fresh)return;
        s.m.open[i]=static_cast<std::uint8_t>(s.m.open[i]|fresh);
        queue.push_back({static_cast<std::uint32_t>(i),fresh});
    };
    for(std::size_t i=0;i<g.cells.size();++i) {
        if(s.m.form[i]==-1 || (!s.Formed(i) && IsSolid(g.cells[i])))continue;
        const Int3 c=CellPlace(g,static_cast<std::uint32_t>(i));
        for(int dir=0;dir<6;++dir) {
            const Int3 n{c.x+kStepX[dir],c.y+kStepY[dir],c.z+kStepZ[dir]};
            const Cell v=g.Inside(n.x,n.y,n.z) ? g.At(n.x,n.y,n.z) : Empty(Void::outside);
            if(!IsSolid(v) && VoidOf(v)==Void::outside)reach(c,dir,~std::uint64_t{0});
        }
    }
    while(!queue.empty()) {
        const auto [i,bits]=queue.back();queue.pop_back();
        const Int3 c=CellPlace(g,i);
        for(int dir=0;dir<6;++dir) {
            std::uint64_t mask=bits&kSeen ? ~std::uint64_t{0} : 0;
            if(!(bits&kSeen)){const FormAir& air=s.Air(i);for(int k=0;k<air.count;++k)if((bits>>k)&1)mask|=air.side[k][dir];}
            if(mask)reach({c.x+kStepX[dir],c.y+kStepY[dir],c.z+kStepZ[dir]},dir^1,mask);
        }
    }
}

// SurfaceMemory::bare. What of the building nobody sees from outside has no matter where the model has nothing (voxel_forms.h): that air
// is open to the outside, and yet no model shows what stands behind it. A hole lets one see it, and walk up to it.
void Unshown(const Sight& s,const Shell* shell) {
    constexpr int kBox=4;
    constexpr double kNear=0.2;                              // m along each axis, as voxel_forms.cpp has it
    const Grid& g=s.grid;SurfaceMemory& m=s.m;
    const double reach[3]={kNear*kUnit/g.cell.x,kNear*kUnit/g.cell.y,kNear*kUnit/g.cell.z};
    const Int3 boxes{g.size.x/kBox+1,g.size.y/kBox+1,g.size.z/kBox+1};
    std::vector<std::vector<std::uint32_t>> binned;
    std::vector<Cutter> cutters;
    const auto box=[&](int x,int y,int z) { return static_cast<std::size_t>(x+boxes.x*(z+boxes.z*y)); };
    const auto within=[](int v,int n) { return std::clamp(v,0,n-1); };
    const auto bin=[&] {
        binned.resize(static_cast<std::size_t>(boxes.x)*static_cast<std::size_t>(boxes.y)*static_cast<std::size_t>(boxes.z));
        if(shell)for(const ShellTriangle& t:shell->shape) {
            const auto number=static_cast<std::uint32_t>(cutters.size());
            cutters.push_back(CutterOf(t));
            Split({{cutters.back().p[0]},{cutters.back().p[1]},{cutters.back().p[2]}},kBox,[&](Int3 b,const Polygon&) {
                std::vector<std::uint32_t>& to=binned[box(within(b.x,boxes.x),within(b.y,boxes.y),within(b.z,boxes.z))];
                if(to.empty() || to.back()!=number)to.push_back(number);
            });
        }
    };
    const auto modelled=[&](const Double3& p) {
        if(binned.empty())bin();
        const auto low=[&](int a,int n) { return within(Low((Axis(p,a)-reach[a])/kBox),n); };
        const auto high=[&](int a,int n) { return within(Low((Axis(p,a)+reach[a])/kBox),n); };
        for(int y=low(1,boxes.y);y<=high(1,boxes.y);++y)for(int z=low(2,boxes.z);z<=high(2,boxes.z);++z)for(int x=low(0,boxes.x);x<=high(0,boxes.x);++x)
            for(const std::uint32_t t:binned[box(x,y,z)]) {
                const Double3 off=Closest(cutters[t],p)-p;
                if(std::fabs(off.x)<=reach[0] && std::fabs(off.y)<=reach[1] && std::fabs(off.z)<=reach[2])return true;
            }
        return false;
    };
    const auto mark=[&](std::size_t i,unsigned bits) {
        if(m.bare.empty())m.bare.assign(g.cells.size(),0);
        m.bare[i]=static_cast<std::uint8_t>(m.bare[i]|bits);
    };
    for(std::size_t i=0;i<g.cells.size();++i) {
        if(!m.open[i])continue;
        const Int3 c=CellPlace(g,static_cast<std::uint32_t>(i));
        for(int dir=0;dir<6;++dir) {
            const Int3 n=Beside(c,dir);
            if(!g.Inside(n.x,n.y,n.z))continue;
            const std::size_t j=g.Index(n.x,n.y,n.z);
            if(!IsSolid(g.cells[j]) || m.form[j]!=-1)continue;
            if(!(m.open[i]&kSeen) && !(s.Meets(i,dir,~std::uint64_t{0})&m.open[i]))continue;
            const int a=dir>>1;
            int bare=0;
            for(int k=0;k<5;++k) {
                const double u=k==4 ? 0.5 : k&1 ? 0.8 : 0.2,v=k==4 ? 0.5 : k&2 ? 0.8 : 0.2,on=(dir&1) ? 1 : 0;
                bare+=!modelled({c.x+(a==0 ? on : u),c.y+(a==1 ? on : a==0 ? u : v),c.z+(a==2 ? on : v)});
            }
            if(bare<3)continue;
            mark(j,1u<<(dir^1));
        }
    }
    // The forms' own sides, the same.
    for(std::size_t i=0;i<g.cells.size();++i) {
        if(!s.Formed(i))continue;
        const Int3 c=CellPlace(g,static_cast<std::uint32_t>(i));
        bool open=m.open[i]!=0;
        for(int dir=0;dir<6 && !open;++dir){const Int3 n=Beside(c,dir);open=g.Inside(n.x,n.y,n.z) && m.open[g.Index(n.x,n.y,n.z)]!=0;}
        if(!open)continue;
        const std::function<void(const Double3*,std::size_t,int)> each=[&](const Double3* p,std::size_t n,int number) {
            const auto cells=[&](const Double3& q) { return Double3{c.x+q.x/g.cell.x,c.y+q.y/g.cell.y,c.z+q.z/g.cell.z}; };
            Double3 middle;
            for(std::size_t k=0;k<n;++k)middle=middle+p[k]*(1.0/static_cast<double>(n));
            std::size_t bare=modelled(cells(middle)) ? 0 : 1;
            for(std::size_t k=0;k<n;++k)bare+=!modelled(cells(p[k]+(middle-p[k])*0.2));
            if(bare*2<=n+1)return;
            m.bareSides.insert(std::uint64_t{i}<<16|static_cast<std::uint64_t>(number));
            mark(i,0x40);
        };
        const Sight asks{g,m,&each};
        Sides3(asks,c,[](const Double3*,std::size_t,int,bool,std::int32_t) {});
    }
}

// The chunk's pieces of the broken triangles, ordered by mesh.
void Walls(const Grid& g,const Shell& shell,ChunkId chunk,const Field& field,const std::vector<std::uint8_t>& broken,WallWork& w,std::vector<ShellPiece>* out) {
    const std::size_t from=out->size();
    std::vector<Image>& level=w.level;
    Polygon& work=w.work;Polygon& part=w.part;
    level.clear();w.list.clear();
    w.cutterOf.resize(shell.triangles.size(),kNone);
    const auto cutter=[&](std::uint32_t t) -> const Cutter& {
        if(w.cutterOf[t]==kNone){w.cutterOf[t]=static_cast<std::uint32_t>(w.cutters.size());w.cutters.push_back(CutterOf(shell.shape[t]));}
        return w.cutters[w.cutterOf[t]];
    };
    const auto cut=[&](std::uint32_t t,const Polygon& quad,double seal,std::uint32_t face,bool halves) {
        const Cutter& c=cutter(t);
        const auto add=[&](const Polygon& p) {
            SkinPieces(c,shell.shape[t],shell.triangles[t]>>24,p,seal,[&](ShellPiece piece) { piece.face|=face;out->push_back(piece); });
        };
        if(!halves){Cut(c,quad,work,part,add);return;}
        // Four points of the ragged edge, folded along 0-2: whole where the triangle covers it, else each half by itself.
        if(Holds(c,quad[0].at) && Holds(c,quad[1].at) && Holds(c,quad[2].at) && Holds(c,quad[3].at)) {
            if(Dot(Turn(quad),c.normal)>kNothing)add(quad);
            return;
        }
        for(std::size_t h=0;h<2;++h) {
            const Polygon three={quad[0],quad[h+1],quad[h+2]};
            if(Dot(Turn(three),c.normal)<=kNothing)continue;
            Within(c,three,work,part);
            add(part);
        }
    };
    for(std::uint32_t i=shell.faceFirst[chunk];i<shell.faceFirst[chunk+1];++i) {
        const ShellFace& f=shell.faces[i];
        if(!f.count || !Stands(g,f.cell))continue;
        const auto first=static_cast<std::uint32_t>(w.list.size());
        for(std::uint32_t k=0;k<f.count;++k)if(broken[shell.refs[f.first+k]])w.list.push_back(shell.refs[f.first+k]);
        const auto mine=static_cast<std::uint32_t>(w.list.size())-first;
        if(!mine)continue;
        const Int3 cell=CellPlace(g,f.cell);
        const Face4 four=FaceOf(cell,f.dir);
        Double3 p[4];
        for(int k=0;k<4;++k)p[k]=Laid(shell,g.size,four.corner[k]);
        if(!TornFace(field,InChunk(cell),f.dir)) {
            Image m;m.plane=f.plane;m.first=first;m.count=mine;
            for(int k=0;k<4;++k){m.corner[k]=CornerOf(g.size,four.corner[k]);m.at[k]=p[k];}
            level.push_back(m);
            continue;
        }
        const std::uint32_t face=What(InChunk(cell),f.dir,true,false,1,1,0);        // bit 15: it moves
        // Its four quarters, each from the corner it has, round the same way.
        Point points[4],mids[4],centre;
        for(int k=0;k<4;++k)points[k]={p[k],four.u[k],four.v[k]};
        const auto mean=[](const Point& a,const Point& b) { return Point{(a.at+b.at)*0.5,(a.u+b.u)*0.5,(a.v+b.v)*0.5}; };
        for(int k=0;k<4;++k)mids[k]=mean(points[k],points[(k+1)&3]);
        centre=mean(mean(points[0],points[1]),mean(points[2],points[3]));
        for(int k=0;k<4;++k) {
            // From the point with the lowest u and v: the fold runs along u = v, as Any() in the shader has it.
            Polygon quad={points[k],mids[k],centre,mids[(k+3)&3]};
            std::size_t low=0;
            for(std::size_t j=1;j<4;++j)if(quad[j].u+quad[j].v<quad[low].u+quad[low].v)low=j;
            std::rotate(quad.begin(),quad.begin()+static_cast<std::ptrdiff_t>(low),quad.end());
            for(std::uint32_t t=0;t<mine;++t)cut(w.list[first+t],quad,0,face,true);
        }
        w.list.resize(first);
    }
    Join(level,w.list,w.sides,g.size);
    Polygon quad;
    for(const Image& m:level) {
        if(m.gone)continue;
        quad.clear();
        for(const Double3& q:m.at)quad.push_back({q});
        for(std::uint32_t t=0;t<m.count;++t)cut(w.list[m.first+t],quad,kSeal,0,false);
    }
    for(std::uint32_t i=shell.looseFirst[chunk];i<shell.looseFirst[chunk+1];++i)
        if(broken[shell.loose[i].triangle] && Stands(g,shell.loose[i].support))out->push_back(shell.loose[i].piece);
    std::stable_sort(out->begin()+static_cast<std::ptrdiff_t>(from),out->end(),[](const ShellPiece& a,const ShellPiece& b) { return (a.face>>24)<(b.face>>24); });
}
}  // namespace

void PlanSurface(const Grid& real,const Shell* shell,const std::vector<ChunkId>& faces,SurfaceMemory* memory,SurfacePlan* out) {
    *out=SurfacePlan{};
    out->version=real.version;
    const Int3 chunks=real.Chunks(),size=real.size;
    const auto count=static_cast<std::size_t>(chunks.x)*static_cast<std::size_t>(chunks.y)*static_cast<std::size_t>(chunks.z);
    SurfaceMemory& m=*memory;
    if(m.quads.size()!=count){m=SurfaceMemory{};m.quads.assign(count,0);}
    ReadForms(real,&m);
    const Grid& grid=Shown(real,&m);
    const Sight sight{grid,m};
    m.broken.resize(shell ? shell->triangles.size() : 0,0);
    const bool begun=!m.seen.empty();
    if(!begun){m.seen.assign(grid.cells.size(),0);if(!m.form.empty()){Outer(sight);Unshown(sight,shell);}}
    std::vector<std::uint8_t> planned(count,0),dirty(count,begun ? std::uint8_t{0} : std::uint8_t{1});
    for(const ChunkId c:faces)if(c<count)planned[c]=dirty[c]=1;

    // Chunks across an edge or a corner of a dirty one, where the cells they read of it are torn.
    for(const ChunkId id:faces) {
        if(id>=count)continue;
        const Int3 c=ChunkAt(chunks,id);
        for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x) {
            if((x!=0)+(y!=0)+(z!=0)<2)continue;
            const Int3 n{c.x+x,c.y+y,c.z+z};
            if(n.x<0 || n.y<0 || n.z<0 || n.x>=chunks.x || n.y>=chunks.y || n.z>=chunks.z || planned[ChunkOf(chunks,n)])continue;
            // The dirty chunk's layer that faces n.
            const auto range=[](int d,int* from,int* to) { *from=d>0 ? kChunk-1 : 0;*to=d<0 ? 0 : kChunk-1; };
            int x0,x1,y0,y1,z0,z1;
            range(x,&x0,&x1);range(y,&y0,&y1);range(z,&z0,&z1);
            bool torn=false;
            for(int j=y0;j<=y1 && !torn;++j)for(int k=z0;k<=z1 && !torn;++k)for(int i=x0;i<=x1 && !torn;++i)
                torn=Torn(grid.At(c.x*kChunk+i,c.y*kChunk+j,c.z*kChunk+k));
            if(torn)planned[ChunkOf(chunks,n)]=1;
        }
    }

    // ---- What the holes let one see: air from the carved cells on, through cells side by side ----
    // All of it, however far: what is out of sight from the street is in it from the hole, or from the room behind. Row by row:
    // a run of air is seen at once, and the chunks of the solid cells beside it have something new to draw.
    std::vector<std::uint8_t> look=planned;
    if(!begun)for(std::size_t i=0;i<m.bare.size();++i)if(m.bare[i])look[ChunkOfCell(grid,static_cast<std::uint32_t>(i))]=1;
    {
        const std::size_t row=static_cast<std::size_t>(size.x),layer=row*static_cast<std::size_t>(size.z);
        std::vector<std::uint32_t> queue;                    // a cell of each run found
        const auto open=[&](std::size_t i) {
            const Cell v=grid.cells[i];
            return !(m.seen[i]&kSeen) && !IsSolid(v) && VoidOf(v)!=Void::outside;
        };
        std::vector<std::pair<std::uint32_t,std::uint8_t>> airs; // of a form, newly seen
        const auto formed=[&](std::size_t i,int side,std::uint64_t mask) {
            if(m.form.empty() || !sight.Formed(i))return;
            const auto fresh=static_cast<std::uint8_t>(sight.Meets(i,side,mask)&~m.seen[i]);
            if(!fresh)return;
            m.seen[i]=static_cast<std::uint8_t>(m.seen[i]|fresh);
            airs.push_back({static_cast<std::uint32_t>(i),fresh});
        };
        // Cells x0 .. x1 of a row beside seen ones.
        const auto beside=[&](int x0,int x1,int y,int z,int dir) {       // `dir`: from those to these
            if(x0<0 || y<0 || z<0 || x1>=size.x || y>=size.y || z>=size.z)return;
            const std::size_t first=grid.Index(0,y,z);
            const ChunkId chunk=ChunkOf(chunks,{0,y/kChunk,z/kChunk});
            bool run=false;
            for(int x=x0;x<=x1;++x) {
                const std::size_t i=first+static_cast<std::size_t>(x);
                if(IsSolid(grid.cells[i])){look[chunk+static_cast<ChunkId>(x/kChunk)]=1;run=false;formed(i,dir^1,~std::uint64_t{0});}
                else if(!open(i))run=false;
                else if(!run){queue.push_back(static_cast<std::uint32_t>(i));run=true;}
            }
        };
        const auto spread=[&](std::uint32_t from) {
            if(!open(from))return;                           // another run took it
            const Int3 c=CellPlace(grid,from);
            const std::size_t first=grid.Index(0,c.y,c.z);
            int x0=c.x,x1=c.x;
            while(x0>0 && open(first+static_cast<std::size_t>(x0-1)))--x0;
            while(x1+1<size.x && open(first+static_cast<std::size_t>(x1+1)))++x1;
            std::memset(m.seen.data()+first+static_cast<std::size_t>(x0),kSeen,static_cast<std::size_t>(x1-x0+1));
            beside(x0-1,x0-1,c.y,c.z,0);beside(x1+1,x1+1,c.y,c.z,1);
            beside(x0,x1,c.y,c.z-1,4);beside(x0,x1,c.y,c.z+1,5);beside(x0,x1,c.y-1,c.z,2);beside(x0,x1,c.y+1,c.z,3);
        };
        const auto through=[&](std::uint32_t i,std::uint8_t bits) {    // out of a form's airs into what lies beside it
            const Int3 c=CellPlace(grid,i);
            look[ChunkOfCell(grid,i)]=1;
            for(int dir=0;dir<6;++dir) {
                std::uint64_t mask=0;
                {const FormAir& air=sight.Air(i);for(int k=0;k<air.count;++k)if((bits>>k)&1)mask|=air.side[k][dir];}
                const Int3 n{c.x+kStepX[dir],c.y+kStepY[dir],c.z+kStepZ[dir]};
                if(!mask || !grid.Inside(n.x,n.y,n.z))continue;
                const auto j=static_cast<std::uint32_t>(grid.Index(n.x,n.y,n.z));
                if(open(j))queue.push_back(j);
                else if(IsSolid(grid.cells[j])){look[ChunkOfCell(grid,j)]=1;formed(j,dir^1,mask);}
            }
        };
        // From the outside too, once: what a gap of the model leads to is looked into from there, and come into.
        if(!begun)for(std::size_t i=0;i<grid.cells.size();++i) {
            const Cell v=grid.cells[i];
            if(IsSolid(v)) {
                if(m.form.empty() || !m.open[i])continue;
                m.seen[i]=static_cast<std::uint8_t>(m.seen[i]|m.open[i]);
                airs.push_back({static_cast<std::uint32_t>(i),m.open[i]});
                continue;
            }
            if(VoidOf(v)!=Void::inside)continue;
            const Int3 c=CellPlace(grid,static_cast<std::uint32_t>(i));
            bool out_=!m.form.empty() && (m.open[i]&kSeen);
            for(int dir=0;dir<6 && !out_;++dir) {
                const Int3 n{c.x+kStepX[dir],c.y+kStepY[dir],c.z+kStepZ[dir]};
                const Cell w=grid.Inside(n.x,n.y,n.z) ? grid.At(n.x,n.y,n.z) : Empty(Void::outside);
                out_=!IsSolid(w) && VoidOf(w)==Void::outside;
            }
            if(out_)queue.push_back(static_cast<std::uint32_t>(i));
        }
        for(ChunkId id=0;id<count;++id) {
            if(!dirty[id])continue;
            const Int3 c=ChunkAt(chunks,id);
            for(int y=c.y*kChunk;y<(std::min)(size.y,(c.y+1)*kChunk);++y)for(int z=c.z*kChunk;z<(std::min)(size.z,(c.z+1)*kChunk);++z)
                for(int x=c.x*kChunk;x<(std::min)(size.x,(c.x+1)*kChunk);++x) {
                    const std::size_t i=grid.Index(x,y,z);
                    const Cell v=grid.cells[i];
                    if(!Torn(v) && (IsSolid(v) || !(m.seen[i]&kSeen)))continue;
                    if(open(i))queue.push_back(static_cast<std::uint32_t>(i));
                    const auto from=[&](bool in,std::size_t j,int dir) {
                        if(!in)return;
                        if(open(j))queue.push_back(static_cast<std::uint32_t>(j));
                        else formed(j,dir^1,~std::uint64_t{0});
                    };
                    from(x>0,i-1,0);from(x+1<size.x,i+1,1);from(z>0,i-row,4);from(z+1<size.z,i+row,5);from(y>0,i-layer,2);from(y+1<size.y,i+layer,3);
                }
        }
        while(!queue.empty() || !airs.empty()) {
            if(!queue.empty()){const std::uint32_t i=queue.back();queue.pop_back();spread(i);continue;}
            const auto [i,bits]=airs.back();airs.pop_back();
            through(i,bits);
        }
    }
    std::vector<Field> fields;
    std::vector<std::uint32_t> fieldOf(count,kNone);
    const auto field=[&](ChunkId c) -> const Field& {
        if(fieldOf[c]==kNone){fieldOf[c]=static_cast<std::uint32_t>(fields.size());fields.emplace_back();Read(grid,c,&fields.back());}
        return fields[fieldOf[c]];
    };
    std::vector<std::vector<InsideFace>> listed(count);          // by chunk
    std::vector<std::uint8_t> counted(count,0);
    for(ChunkId c=0;c<count;++c)if(look[c]) {
        const std::uint32_t quads=Inside(sight,c,field(c),&listed[c]);
        counted[c]=1;
        if(quads || m.quads[c])planned[c]=1;
        m.total+=quads-m.quads[c];m.quads[c]=quads;
    }
    out->insideQuads=m.total;

    // ---- The walls a hole touches are drawn in pieces from now on, wherever they reach ----
    if(shell) {
        const auto breaks=[&](std::uint32_t t) {
            if(m.broken[t])return;
            m.broken[t]=1;out->broken.push_back(t);
        };
        for(std::uint32_t t=0;t<shell->triangles.size();++t)if(shell->parted[t])breaks(t);
        for(ChunkId c=0;c<count;++c) {
            if(!planned[c] || !field(c).anyTorn)continue;
            for(std::uint32_t i=shell->faceFirst[c];i<shell->faceFirst[c+1];++i) {
                const ShellFace& f=shell->faces[i];
                if(Stands(real,f.cell) && !TornFace(field(c),InChunk(CellPlace(grid,f.cell)),f.dir))continue;
                for(std::uint32_t k=0;k<f.count;++k)breaks(shell->refs[f.first+k]);
            }
            for(std::uint32_t i=shell->looseFirst[c];i<shell->looseFirst[c+1];++i)
                if(!Stands(real,shell->loose[i].support))breaks(shell->loose[i].triangle);
        }
        for(const std::uint32_t t:out->broken)for(std::uint32_t i=shell->spanFirst[t];i<shell->spanFirst[t+1];++i)planned[shell->span[i]]=1;
        std::sort(out->broken.begin(),out->broken.end());
    }

    WallWork walls;
    for(ChunkId c=0;c<count;++c) {
        if(!planned[c])continue;
        ChunkDraw d;
        d.chunk=c;
        d.firstFace=static_cast<std::uint32_t>(out->faces.size());
        if(!counted[c])d.insideFaces=Inside(sight,c,field(c),&out->faces);
        else {d.insideFaces=m.quads[c];out->faces.insert(out->faces.end(),listed[c].begin(),listed[c].end());}
        d.faces=static_cast<std::uint32_t>(out->faces.size())-d.firstFace;
        d.firstPiece=static_cast<std::uint32_t>(out->pieces.size());
        if(shell)Walls(real,*shell,c,field(c),m.broken,walls,&out->pieces);
        d.shellPieces=static_cast<std::uint32_t>(out->pieces.size())-d.firstPiece;
        const std::size_t words=out->fields.size();
        out->fields.resize(words+kFieldWords);
        std::memcpy(out->fields.data()+words,field(c).cells,kFieldWords*4);
        out->chunks.push_back(d);
    }
}

}  // namespace crew::voxel
