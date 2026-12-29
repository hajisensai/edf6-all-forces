// The measures of tools/voxel_check.py: whether a building's cells and collision are where its model is drawn. By other means than
// the baker's, so that both cannot be wrong alike: points on the triangles, heights seen along an axis, distances. Of the
// game's own there is only what is measured (src/voxel_core.h Decode, Solids). In numpy: tests/voxel_measure_ref.py.
#include "voxel_core.h"
#include "voxel_forms.h"
#include <immintrin.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <vector>

using namespace crew::voxel;

namespace {

using Index=std::ptrdiff_t;
using Point=std::array<double,3>;
using Corners=std::array<Point,3>;
constexpr double kNone=std::numeric_limits<double>::infinity();
constexpr double kUnit=256;
constexpr int kOff=256;                 // tools/voxel_check.py OFF: further than that is one lot, what is missed another
constexpr int kLots=2*kOff+2;
constexpr double kNear=.05*kUnit;       // the plan's §11
constexpr double kSpare=24;             // 1/256 m a nick between two points may be

double Floor(double v) noexcept { const __m128d a=_mm_set_sd(v);return _mm_cvtsd_f64(_mm_floor_sd(a,a)); }
double Ceil(double v) noexcept { const __m128d a=_mm_set_sd(v);return _mm_cvtsd_f64(_mm_ceil_sd(a,a)); }
double Nearest(double v) noexcept { const __m128d a=_mm_set_sd(v);return _mm_cvtsd_f64(_mm_round_sd(a,a,_MM_FROUND_TO_NEAREST_INT|_MM_FROUND_NO_EXC)); }
double Widest(const Point& a,const Point& b) noexcept { return std::max({std::abs(a[0]-b[0]),std::abs(a[1]-b[1]),std::abs(a[2]-b[2])}); }

// Four points, x y z.
struct Four { __m256d at[3]; };

// Points on the triangles, none further than `step` along two sides from the next; four at a time, the last ones of a row
// more than once. (AVX2: this is for the machines the mod is made on.)
template<class Each>
void Points(const std::vector<Corners>& all,double step,Each&& each) {
    const __m256d one=_mm256_set1_pd(1),fine=_mm256_set1_pd(1e6);
    for(const Corners& t:all) {
        const double sides[3]{Widest(t[1],t[2]),Widest(t[2],t[0]),Widest(t[0],t[1])};
        const int first=static_cast<int>(std::max_element(sides,sides+3)-sides);    // the corner between the two shorter ones
        const Point &p=t[static_cast<std::size_t>(first)],&q=t[static_cast<std::size_t>((first+1)%3)],&r=t[static_cast<std::size_t>((first+2)%3)];
        const int n=std::max(1,static_cast<int>(Ceil(Widest(q,p)/step))),m=std::max(1,static_cast<int>(Ceil(Widest(r,p)/step)));
        __m256d from[3],pq[3],pr[3];
        for(std::size_t a=0;a<3;++a) { from[a]=_mm256_set1_pd(p[a]);pq[a]=_mm256_set1_pd(q[a]-p[a]);pr[a]=_mm256_set1_pd(r[a]-p[a]); }
        const __m256d rows=_mm256_set1_pd(m);
        const __m128i last=_mm_set1_epi32(m);
        for(int i=0;i<=n;++i) {
            const __m256d wide=_mm256_set1_pd(static_cast<double>(i)/static_cast<double>(n));
            for(int j=0;j<=m;j+=4) {
                __m256d u=wide,v=_mm256_div_pd(_mm256_cvtepi32_pd(_mm_min_epi32(_mm_add_epi32(_mm_set1_epi32(j),_mm_setr_epi32(0,1,2,3)),last)),rows);
                const __m256d over=_mm256_max_pd(_mm256_add_pd(u,v),one);       // past the third side: on it
                u=_mm256_div_pd(u,over);
                v=_mm256_div_pd(v,over);
                Four out;
                // a corner on the plane between two cells stays on it: floats leave it a hair short of the cell it is in
                for(int a=0;a<3;++a) {
                    const __m256d at=_mm256_add_pd(_mm256_add_pd(from[a],_mm256_mul_pd(pq[a],u)),_mm256_mul_pd(pr[a],v));
                    out.at[a]=_mm256_div_pd(_mm256_round_pd(_mm256_mul_pd(at,fine),_MM_FROUND_TO_NEAREST_INT|_MM_FROUND_NO_EXC),fine);
                }
                each(out);
            }
        }
    }
}

// ---- What the model draws where, by cell ----
struct Frame {
    double cell[3],origin[3];
    Index most[3];                                          // cells, x y z
    Index At(const Index* k) const noexcept { return (k[1]*most[2]+k[2])*most[0]+k[0]; }
    Index All() const noexcept { return most[0]*most[1]*most[2]; }
    __m256d In(const Four& p,int a) const noexcept { return _mm256_div_pd(_mm256_sub_pd(p.at[a],_mm256_set1_pd(origin[a])),_mm256_set1_pd(cell[a])); }
    void Clip(__m256d v,int a,std::int32_t* out) const noexcept {
        v=_mm256_max_pd(_mm256_min_pd(v,_mm256_set1_pd(static_cast<double>(most[a]-1))),_mm256_setzero_pd());
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out),_mm256_cvttpd_epi32(v));
    }
};
constexpr std::uint8_t kDrawn=1,kBy=2;                      // something is drawn in it; or no further than kSpare from it

std::vector<std::uint8_t> Drawn(const Frame& f,const std::vector<Corners>& own) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(f.All()),0);
    Points(own,std::min({f.cell[0],f.cell[1],f.cell[2]})/4,[&](const Four& p) {
        std::int32_t here[3][4],low[3][4],high[3][4];
        for(int a=0;a<3;++a) {
            const __m256d at=f.In(p,a),off=_mm256_set1_pd(kSpare/f.cell[a]);
            f.Clip(_mm256_floor_pd(at),a,here[a]);
            f.Clip(_mm256_floor_pd(_mm256_sub_pd(at,off)),a,low[a]);
            f.Clip(_mm256_floor_pd(_mm256_add_pd(at,off)),a,high[a]);
        }
        for(int n=0;n<4;++n) {
            const Index k[3]{here[0][n],here[1][n],here[2][n]};
            out[static_cast<std::size_t>(f.At(k))]|=kDrawn|kBy;
            for(Index y=low[1][n];y<=high[1][n];++y)for(Index z=low[2][n];z<=high[2][n];++z)for(Index x=low[0][n];x<=high[0][n];++x) {
                const Index by[3]{x,y,z};
                out[static_cast<std::size_t>(f.At(by))]|=kBy;
            }
        }
    });
    return out;
}

// The cells something is drawn in that have no matter in them or the 26 round them. What lies just on the plane between two
// cells is in both: it is bare if neither has any.
Index Bare(const Frame& f,const std::vector<Corners>& own,const std::vector<Cell>& cells,const std::vector<std::uint8_t>& drawn) {
    const std::size_t all=cells.size();
    std::vector<std::uint8_t> by(all),out;
    for(std::size_t i=0;i<all;++i)by[i]=IsSolid(cells[i]) ? 1 : 0;
    const Index step[3]{1,f.most[0]*f.most[2],f.most[0]};
    for(int a=0;a<3;++a) {
        const std::vector<std::uint8_t> was=by;
        Index k[3];
        for(k[1]=0;k[1]<f.most[1];++k[1])for(k[2]=0;k[2]<f.most[2];++k[2])for(k[0]=0;k[0]<f.most[0];++k[0]) {
            const Index i=f.At(k);
            if(k[a]>0)by[static_cast<std::size_t>(i)]|=was[static_cast<std::size_t>(i-step[a])];
            if(k[a]+1<f.most[a])by[static_cast<std::size_t>(i)]|=was[static_cast<std::size_t>(i+step[a])];
        }
    }
    bool doubt=false;
    for(std::size_t i=0;i<all && !doubt;++i)doubt=(drawn[i]&kDrawn)!=0 && by[i]==0;
    if(!doubt)return 0;
    out.assign(all,0);
    Points(own,std::min({f.cell[0],f.cell[1],f.cell[2]})/4,[&](const Four& p) {
        std::int32_t up[3][4],low[3][4];
        for(int a=0;a<3;++a) {
            const __m256d at=f.In(p,a);
            f.Clip(_mm256_floor_pd(at),a,up[a]);
            f.Clip(_mm256_sub_pd(_mm256_ceil_pd(at),_mm256_set1_pd(1)),a,low[a]);
        }
        for(int n=0;n<4;++n) {
            bool some=false;
            for(int c=0;c<8 && !some;++c) {
                const Index k[3]{((c&1)!=0 ? low : up)[0][n],((c&2)!=0 ? low : up)[1][n],((c&4)!=0 ? low : up)[2][n]};
                some=by[static_cast<std::size_t>(f.At(k))]!=0;
            }
            const Index k[3]{up[0][n],up[1][n],up[2][n]};
            if(!some)out[static_cast<std::size_t>(f.At(k))]=1;
        }
    });
    return std::count(out.begin(),out.end(),std::uint8_t{1});
}

// ---- Where somebody gets to ----
// Yes and no, a bit each: x along a row of words; the rows by z, then by y.
struct Volume {
    Index x,y,z,words;
    std::vector<std::uint64_t> all;
    Volume(Index wide,Index high,Index deep) : x(wide),y(high),z(deep),words((wide+63)/64),all(static_cast<std::size_t>(words*high*deep),0) {}
    std::uint64_t* Row(Index i) noexcept { return all.data()+i*words; }
    bool Get(Index row,Index at) const noexcept { return (all[static_cast<std::size_t>(row*words+at/64)]>>(at%64)&1)!=0; }
    void Set(Index row,Index at) noexcept { all[static_cast<std::size_t>(row*words+at/64)]|=std::uint64_t{1}<<(at%64); }
};
// Every place gets what the `size` from it on have between them (`up`), or the `size` up to it. Past the end: `past`.
void Sweep(Volume& v,int axis,Index size,bool up,std::uint64_t past) {
    for(Index had=1;had<size;) {
        const Index s=std::min(had,size-had);
        had+=s;
        if(axis==0) {
            const Index far_=s/64,bits=s%64;
            for(Index i=0;i<v.y*v.z;++i) {
                std::uint64_t* r=v.Row(i);
                const auto at=[&](Index w) { return w>=0 && w<v.words ? r[w] : past; };
                if(up)for(Index w=0;w<v.words;++w)r[w]|=bits!=0 ? at(w+far_)>>bits|at(w+far_+1)<<(64-bits) : at(w+far_);
                else for(Index w=v.words-1;w>=0;--w)r[w]|=bits!=0 ? at(w-far_)<<bits|at(w-far_-1)>>(64-bits) : at(w-far_);
            }
            continue;
        }
        const Index lines=axis==1 ? v.y : v.z,other=axis==1 ? v.z : v.y,next=axis==1 ? v.z : 1,step=axis==1 ? 1 : v.z;
        for(Index o=0;o<other;++o)for(Index n=0;n<lines;++n) {
            const Index i=up ? n : lines-1-n,j=up ? i+s : i-s;
            std::uint64_t* r=v.Row(o*step+i*next);
            if(j<0 || j>=lines) { if(past!=0)std::fill_n(r,v.words,past);continue; }
            const std::uint64_t* q=v.Row(o*step+j*next);
            for(Index w=0;w<v.words;++w)r[w]|=q[w];
        }
    }
}
// All of a row's runs of `open` that have one of `at`.
void Spread(std::uint64_t* at,const std::uint64_t* open,Index words) noexcept {
    std::uint64_t carry=0;
    for(Index w=0;w<words;++w) {
        const std::uint64_t half=open[w]+at[w],sum=half+carry;
        carry=half<open[w] || sum<half ? 1 : 0;
        at[w]|=(sum^open[w])&open[w];
    }
    std::uint64_t top=0;
    for(Index w=words-1;w>=0;--w) {
        std::uint64_t g=at[w]|(top&open[w]),p=open[w];
        for(int s=1;s<64;s*=2) { g|=p&(g>>s);p&=p>>s; }
        at[w]=g;
        top=g<<63;
    }
}

// Of the cells marked in `made` those stay that somebody 1 m wide and 1.75 m high gets to from outside, looked for with cells in
// `parts` a side. What stops them is every surface there. Of a gap just as wide as they are the parts at both ends may have a
// surface in them: with one part less than their size none is overlooked, but some narrower gaps are taken too; `whole`: those
// through which all of them goes. How many stay.
Index Ways(const Frame& f,const std::vector<Corners>& own,const std::vector<Corners>& others,Index parts,bool whole,std::vector<std::uint8_t>& made) {
    Index box[3],most[3];
    for(int a=0;a<3;++a) {
        box[a]=std::max<Index>(1,static_cast<Index>(Ceil((a==1 ? 1.75 : 1.)*kUnit*static_cast<double>(parts)/f.cell[a]))-(whole ? 0 : 1));
        most[a]=f.most[a]*parts;
    }
    const double least=std::min({f.cell[0],f.cell[1],f.cell[2]});
    Volume free(most[0]+2*box[0],most[1]+box[1],most[2]+2*box[2]);      // first what is not
    for(const std::vector<Corners>* some:{&own,&others})Points(*some,least/static_cast<double>(parts)/(whole ? 4 : 2),[&](const Four& p) {
        std::int32_t k[3][4];
        __m256d in=_mm256_castsi256_pd(_mm256_set1_epi64x(-1));
        for(int a=0;a<3;++a) {
            const __m256d at=_mm256_floor_pd(_mm256_mul_pd(f.In(p,a),_mm256_set1_pd(static_cast<double>(parts))));
            in=_mm256_and_pd(in,_mm256_and_pd(_mm256_cmp_pd(at,_mm256_setzero_pd(),_CMP_GE_OQ),
                                              _mm256_cmp_pd(at,_mm256_set1_pd(static_cast<double>(most[a])),_CMP_LT_OQ)));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(k[a]),_mm256_cvttpd_epi32(at));
        }
        const int which=_mm256_movemask_pd(in);
        for(int n=0;n<4;++n)if((which>>n&1)!=0)free.Set(k[1][n]*free.z+k[2][n]+box[2],k[0][n]+box[0]);
    });
    if(free.x%64!=0)for(Index i=0;i<free.y*free.z;++i)free.Row(i)[free.words-1]|=~std::uint64_t{0}<<(free.x%64);
    for(int a=0;a<3;++a)Sweep(free,a,box[a],true,~std::uint64_t{0});    // by the low corner of whoever stands there
    for(std::uint64_t& w:free.all)w=~w;
    Volume got(free.x,free.y,free.z);
    std::vector<std::uint8_t> waits(static_cast<std::size_t>(free.y*free.z),0);
    std::vector<Index> todo{(free.y-box[1])*free.z};                    // over all there is, at the edge
    got.Set(todo[0],0);
    waits[static_cast<std::size_t>(todo[0])]=1;
    while(!todo.empty()) {
        const Index i=todo.back();
        todo.pop_back();
        waits[static_cast<std::size_t>(i)]=0;
        std::uint64_t* r=got.Row(i);
        Spread(r,free.Row(i),free.words);
        const Index y=i/free.z,z=i%free.z;
        const Index to[4]{y>0 ? i-free.z : -1,y+1<free.y ? i+free.z : -1,z>0 ? i-1 : -1,z+1<free.z ? i+1 : -1};
        for(const Index j:to)if(j>=0) {
            std::uint64_t *q=got.Row(j),more=0;
            const std::uint64_t* open=free.Row(j);
            for(Index w=0;w<free.words;++w) {
                const std::uint64_t add=r[w]&open[w]&~q[w];
                q[w]|=add;
                more|=add;
            }
            if(more!=0 && waits[static_cast<std::size_t>(j)]==0) { waits[static_cast<std::size_t>(j)]=1;todo.push_back(j); }
        }
    }
    for(int a=0;a<3;++a)Sweep(got,a,box[a],false,0);                    // all of them
    Index stay=0,k[3];
    for(k[1]=0;k[1]<f.most[1];++k[1])for(k[2]=0;k[2]<f.most[2];++k[2])for(k[0]=0;k[0]<f.most[0];++k[0]) {
        std::uint8_t& m=made[static_cast<std::size_t>(f.At(k))];
        if(m==0)continue;
        bool some=false;
        for(Index y=0;y<parts && !some;++y)for(Index z=0;z<parts && !some;++z)for(Index x=0;x<parts && !some;++x)
            some=got.Get((k[1]*parts+y)*got.z+k[2]*parts+z+box[2],k[0]*parts+x+box[0]);
        m=some ? 1 : 0;
        stay+=m;
    }
    return stay;
}

// ---- Where the collision is ----
struct Block { Point low,high; };

Block Around(const Corners& t) noexcept {
    Block out;
    for(std::size_t a=0;a<3;++a) { out.low[a]=std::min({t[0][a],t[1][a],t[2][a]});out.high[a]=std::max({t[0][a],t[1][a],t[2][a]}); }
    return out;
}

// Triangles and boxes by where they are: how far a point is from the nearest one's surface.
class Tree {
public:
    Tree(std::vector<Corners> faces,std::vector<Block> blocks) : faces_(std::move(faces)),blocks_(std::move(blocks)) {
        const std::size_t all=faces_.size()+blocks_.size();
        order_.resize(all);
        bounds_.resize(all);
        for(std::size_t i=0;i<all;++i) {
            order_[i]=static_cast<std::uint32_t>(i);
            if(i>=faces_.size()) { bounds_[i]=blocks_[i-faces_.size()];continue; }
            bounds_[i]=Around(faces_[i]);
        }
        if(all!=0)Split(0,all);
    }
    double From(const Point& p,double most) const {         // infinite: further than `most`
        double best=most;
        bool any=false;
        std::uint32_t stack[128];
        int n=0;
        if(!nodes_.empty())stack[n++]=0;
        while(n!=0) {
            const Node& at=nodes_[stack[--n]];
            bool by=true;
            for(std::size_t a=0;a<3 && by;++a)by=p[a]>=at.around.low[a]-best && p[a]<=at.around.high[a]+best;
            if(!by)continue;
            if(at.next!=0) { stack[n++]=at.next;stack[n++]=static_cast<std::uint32_t>(&at-nodes_.data())+1;continue; }
            for(std::uint32_t i=at.first;i<at.last;++i) {
                const std::uint32_t k=order_[i];
                const double d=k<faces_.size() ? Face(p,faces_[k]) : Hull(p,blocks_[k-faces_.size()]);
                if(d<=best) { best=d;any=true; }
            }
        }
        return any ? best : kNone;
    }
    // Whether anything is no further than that. `last`: what was, and is as a rule for the next place too.
    bool Near(const Point& p,double most,std::uint32_t* last) const {
        const auto far_=[&](std::uint32_t k) { return k<faces_.size() ? Face(p,faces_[k]) : Hull(p,blocks_[k-faces_.size()]); };
        if(*last<faces_.size()+blocks_.size() && far_(*last)<=most)return true;
        std::uint32_t stack[128];
        int n=0;
        if(!nodes_.empty())stack[n++]=0;
        while(n!=0) {
            const Node& at=nodes_[stack[--n]];
            bool by=true;
            for(std::size_t a=0;a<3 && by;++a)by=p[a]>=at.around.low[a]-most && p[a]<=at.around.high[a]+most;
            if(!by)continue;
            if(at.next!=0) { stack[n++]=at.next;stack[n++]=static_cast<std::uint32_t>(&at-nodes_.data())+1;continue; }
            for(std::uint32_t i=at.first;i<at.last;++i) {
                const std::uint32_t k=order_[i];
                if(far_(k)<=most){*last=k;return true;}
            }
        }
        return false;
    }
    // Whether a way from `p` along `d` gets to `most` times as far as `d` is long past all of them.
    bool Free(const Point& p,const Point& d,double most) const {
        std::uint32_t stack[128];
        int n=0;
        if(!nodes_.empty())stack[n++]=0;
        while(n!=0) {
            const Node& at=nodes_[stack[--n]];
            if(!Through(at.around,p,d,most))continue;
            if(at.next!=0) { stack[n++]=at.next;stack[n++]=static_cast<std::uint32_t>(&at-nodes_.data())+1;continue; }
            for(std::uint32_t i=at.first;i<at.last;++i) {
                const std::uint32_t k=order_[i];
                if(k<faces_.size() ? Hits(faces_[k],p,d,most) : Through(blocks_[k-faces_.size()],p,d,most))return false;
            }
        }
        return true;
    }
    bool Within(const Point& p) const {                     // one of the boxes
        std::uint32_t stack[128];
        int n=0;
        if(!nodes_.empty())stack[n++]=0;
        const auto in=[&](const Block& b) { return p[0]>b.low[0] && p[0]<b.high[0] && p[1]>b.low[1] && p[1]<b.high[1] && p[2]>b.low[2] && p[2]<b.high[2]; };
        while(n!=0) {
            const Node& at=nodes_[stack[--n]];
            if(!in(at.around))continue;
            if(at.next!=0) { stack[n++]=at.next;stack[n++]=static_cast<std::uint32_t>(&at-nodes_.data())+1;continue; }
            for(std::uint32_t i=at.first;i<at.last;++i)if(order_[i]>=faces_.size() && in(blocks_[order_[i]-faces_.size()]))return true;
        }
        return false;
    }
private:
    static bool Through(const Block& b,const Point& p,const Point& d,double most) noexcept {
        double from=0,to=most;
        for(std::size_t a=0;a<3;++a) {
            if(std::abs(d[a])<1e-12) { if(p[a]<b.low[a] || p[a]>b.high[a])return false;continue; }
            const double s=(b.low[a]-p[a])/d[a],t=(b.high[a]-p[a])/d[a];
            from=std::max(from,std::min(s,t));
            to=std::min(to,std::max(s,t));
        }
        return from<=to;
    }
    static bool Hits(const Corners& t,const Point& p,const Point& d,double most) noexcept {
        const auto dot=[](const Point& a,const Point& b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; };
        const auto less=[](const Point& a,const Point& b) { return Point{a[0]-b[0],a[1]-b[1],a[2]-b[2]}; };
        const auto cross=[](const Point& a,const Point& b) { return Point{a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]}; };
        const Point e=less(t[1],t[0]),f=less(t[2],t[0]),h=cross(d,f);
        const double by=dot(e,h);
        if(std::abs(by)<1e-9)return false;
        const Point s=less(p,t[0]),q=cross(s,e);
        const double u=dot(s,h)/by,v=dot(d,q)/by,at=dot(f,q)/by;
        return u>=0 && v>=0 && u+v<=1 && at>=0 && at<=most;
    }
    struct Node { Block around;std::uint32_t first=0,last=0,next=0; };      // next: the second half's, the first is the one after; 0: a leaf
    void Split(std::size_t first,std::size_t last) {
        const std::size_t me=nodes_.size();
        nodes_.push_back({});
        Block all{{kNone,kNone,kNone},{-kNone,-kNone,-kNone}},mid=all;
        for(std::size_t i=first;i<last;++i)for(std::size_t a=0;a<3;++a) {
            const Block& b=bounds_[order_[i]];
            all.low[a]=std::min(all.low[a],b.low[a]);
            all.high[a]=std::max(all.high[a],b.high[a]);
            mid.low[a]=std::min(mid.low[a],b.low[a]+b.high[a]);
            mid.high[a]=std::max(mid.high[a],b.low[a]+b.high[a]);
        }
        nodes_[me].around=all;
        nodes_[me].first=static_cast<std::uint32_t>(first);
        nodes_[me].last=static_cast<std::uint32_t>(last);
        std::size_t axis=0;
        for(std::size_t a=1;a<3;++a)if(mid.high[a]-mid.low[a]>mid.high[axis]-mid.low[axis])axis=a;
        if(last-first<=8 || !(mid.high[axis]>mid.low[axis]))return;
        const std::size_t half=(first+last)/2;
        const auto from=order_.begin();
        std::nth_element(from+static_cast<Index>(first),from+static_cast<Index>(half),from+static_cast<Index>(last),[&](std::uint32_t a,std::uint32_t b) {
            return bounds_[a].low[axis]+bounds_[a].high[axis]<bounds_[b].low[axis]+bounds_[b].high[axis];
        });
        Split(first,half);
        nodes_[me].next=static_cast<std::uint32_t>(nodes_.size());
        Split(half,last);
    }
    static double Hull(const Point& p,const Block& b) noexcept {
        double out=0,in=kNone;
        for(std::size_t a=0;a<3;++a) {
            const double past=std::max({b.low[a]-p[a],p[a]-b.high[a],0.});
            out+=past*past;
            in=std::min({in,p[a]-b.low[a],b.high[a]-p[a]});
        }
        return out>0 ? std::sqrt(out) : in;
    }
    static double Face(const Point& p,const Corners& t) noexcept {          // to its plane where it is over it, to its sides
        const auto dot=[](const Point& a,const Point& b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; };
        const auto less=[](const Point& a,const Point& b) { return Point{a[0]-b[0],a[1]-b[1],a[2]-b[2]}; };
        const auto cross=[](const Point& a,const Point& b) { return Point{a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]}; };
        const Point n=cross(less(t[1],t[0]),less(t[2],t[0]));
        const double size=std::sqrt(dot(n,n));
        double best=kNone;
        bool over=size>1e-9;
        for(std::size_t k=0;k<3;++k) {
            const Point d=less(t[(k+1)%3],t[k]),from=less(p,t[k]);
            const double along=std::clamp(dot(from,d)/std::max(dot(d,d),1e-9),0.,1.);
            const Point off{t[k][0]+along*d[0]-p[0],t[k][1]+along*d[1]-p[1],t[k][2]+along*d[2]-p[2]};
            best=std::min(best,std::sqrt(dot(off,off)));
            over=over && dot(cross(d,from),n)>=0;
        }
        return over ? std::min(best,std::abs(dot(less(p,t[0]),n))/size) : best;
    }
    std::vector<Corners> faces_;
    std::vector<Block> blocks_,bounds_;
    std::vector<std::uint32_t> order_;
    std::vector<Node> nodes_;
};

// How high some are at the places of a net, `first`, then every `step`: the highest and the lowest of them.
struct Net {
    double first[2],step[2];
    Index size[2];
    std::vector<double> high,low;
    void Clear() {
        const auto count=static_cast<std::size_t>(size[0]*size[1]);
        high.assign(count,-kNone);
        low.assign(count,kNone);
    }
    // As met with going down the axis, or up it (then below nothing).
    double Met(std::size_t i,double way) const noexcept { return way>0 ? high[i] : -low[i]; }
    bool Of(const double* from,const double* to,Index* begin,Index* end) const noexcept {
        for(int a=0;a<2;++a) {
            const double l=std::max(Ceil((from[a]-first[a])/step[a]),0.),h=std::min(Floor((to[a]-first[a])/step[a]),static_cast<double>(size[a]-1));
            if(!(l<=h))return false;
            begin[a]=static_cast<Index>(l);
            end[a]=static_cast<Index>(h);
        }
        return true;
    }
    void Put(Index i,double at) noexcept {
        double &h=high[static_cast<std::size_t>(i)],&l=low[static_cast<std::size_t>(i)];
        h=std::max(h,at);
        l=std::min(l,at);
    }
};
void Put(const Corners& t,const std::size_t* k,Net* nets,int count) noexcept {
    const double a[3]{t[0][k[0]],t[0][k[1]],t[0][k[2]]};
    const double ab[3]{t[1][k[0]]-a[0],t[1][k[1]]-a[1],t[1][k[2]]-a[2]},ac[3]{t[2][k[0]]-a[0],t[2][k[1]]-a[1],t[2][k[2]]-a[2]};
    const double area=ab[0]*ac[1]-ab[1]*ac[0];
    if(area==0)return;
    const double low[2]{std::min({t[0][k[0]],t[1][k[0]],t[2][k[0]]}),std::min({t[0][k[1]],t[1][k[1]],t[2][k[1]]})};
    const double high[2]{std::max({t[0][k[0]],t[1][k[0]],t[2][k[0]]}),std::max({t[0][k[1]],t[1][k[1]],t[2][k[1]]})};
    for(Net* net=nets;net!=nets+count;++net) {
        Index from[2],to[2];
        if(!net->Of(low,high,from,to))continue;
        for(Index z=from[1];z<=to[1];++z) {
            const double pz=net->first[1]+static_cast<double>(z)*net->step[1]-a[1];
            for(Index x=from[0];x<=to[0];++x) {
                const double px=net->first[0]+static_cast<double>(x)*net->step[0]-a[0];
                const double u=(px*ac[1]-pz*ac[0])/area,v=(pz*ab[0]-px*ab[1])/area;
                if(u>=0 && v>=0 && u+v<=1)net->Put(z*net->size[0]+x,a[2]+u*ab[2]+v*ac[2]);
            }
        }
    }
}
void Put(const Block& b,const std::size_t* k,Net* net) noexcept {
    const double low[2]{b.low[k[0]],b.low[k[1]]},high[2]{b.high[k[0]],b.high[k[1]]};
    Index from[2],to[2];
    if(!(low[0]<high[0] && low[1]<high[1]) || !net->Of(low,high,from,to))return;
    for(Index z=from[1];z<=to[1];++z)for(Index x=from[0];x<=to[0];++x) { net->Put(z*net->size[0]+x,b.high[k[2]]);net->Put(z*net->size[0]+x,b.low[k[2]]); }
}

// A place that is too far off along the axis: is it so in the nearest direction too?
struct Doubt { Point at;double off;int kind; };

// Those of some that are no further than kNear from one of the points, and some more.
class Close {
public:
    Close(const Frame& f,const std::vector<Doubt>& all) {
        for(std::size_t a=0;a<3;++a) { from_[a]=f.origin[a]-kSide;size_[a]=static_cast<Index>(static_cast<double>(f.most[a])*f.cell[a]/kSide)+3; }
        some_.assign(static_cast<std::size_t>(size_[0]*size_[1]*size_[2]),0);
        for(const Doubt& d:all) {
            Index low[3],high[3];
            Of({d.at,d.at},low,high);
            for(Index y=low[1];y<=high[1];++y)for(Index z=low[2];z<=high[2];++z)for(Index x=low[0];x<=high[0];++x)some_[At(x,y,z)]=1;
        }
    }
    bool To(const Block& b) const noexcept {
        Index low[3],high[3];
        Of(b,low,high);
        for(Index y=low[1];y<=high[1];++y)for(Index z=low[2];z<=high[2];++z)for(Index x=low[0];x<=high[0];++x)if(some_[At(x,y,z)]!=0)return true;
        return false;
    }
private:
    static constexpr double kSide=512;
    std::size_t At(Index x,Index y,Index z) const noexcept { return static_cast<std::size_t>((y*size_[2]+z)*size_[0]+x); }
    void Of(const Block& b,Index* low,Index* high) const noexcept {     // the tiles; past the end: the last ones
        for(std::size_t a=0;a<3;++a) {
            const double most=static_cast<double>(size_[a]-1);
            low[a]=static_cast<Index>(std::clamp(Floor((b.low[a]-kNear-from_[a])/kSide),0.,most));
            high[a]=static_cast<Index>(std::clamp(Floor((b.high[a]+kNear-from_[a])/kSide),0.,most));
        }
    }
    double from_[3];
    Index size_[3];
    std::vector<std::uint8_t> some_;
};
// How far the collision is from the surface that is drawn, counted by 1/256 m (tools/voxel_check.py, the module's text): `out`, kLots
// each of the top's level places, its others, the sides' level ones, their others.
void Off(const Frame& f,const std::vector<Block>& blocks,const std::vector<Corners>& askew,const std::vector<Corners>& own,
         const std::vector<Corners>& others,std::int64_t* out) {
    constexpr double places[2][2]{{.29,.61},{.77,.13}},beside[5][2]{{0,0},{.06,0},{-.06,0},{0,.06},{0,-.06}};
    const auto count=[&](double d,int kind) {
        const Index lot=std::isinf(d) ? kLots-1 : static_cast<Index>(std::clamp(Nearest(d),-static_cast<double>(kOff),static_cast<double>(kOff)))+kOff;
        ++out[kind*kLots+lot];
    };
    std::vector<Doubt> over,under;
    std::vector<Net> drawn(10),got(2),rest(2);
    for(std::size_t axis=0;axis<3;++axis) {
        const std::size_t k[3]{axis==0 ? 1u : 0u,axis==2 ? 1u : 2u,axis};
        const auto aim=[&](Net& net,int place,int by) {
            for(int a=0;a<2;++a) {
                net.step[a]=f.cell[k[a]];
                net.size[a]=f.most[k[a]];
                net.first[a]=f.origin[k[a]]+f.cell[k[a]]*(places[place][a]+beside[by][a]);
            }
            net.Clear();
        };
        for(int p=0;p<2;++p) {
            for(int n=0;n<5;++n)aim(drawn[static_cast<std::size_t>(5*p+n)],p,n);
            aim(got[static_cast<std::size_t>(p)],p,0);
            aim(rest[static_cast<std::size_t>(p)],p,0);
        }
        for(const Corners& t:own)Put(t,k,drawn.data(),10);
        for(const Corners& t:others)Put(t,k,rest.data(),2);             // a part of the stock's before it
        for(const Corners& t:askew)Put(t,k,got.data(),2);
        for(const Block& b:blocks)for(Net& net:got)Put(b,k,&net);
        for(int look=0;look<(axis==1 ? 1 : 2);++look)for(std::size_t p=0;p<2;++p) {
            const double way=look==0 ? 1 : -1;
            const Net* by=&drawn[5*p];
            const Index wide=by->size[0];
            for(std::size_t i=0;i<by->high.size();++i) {
                const double at=by[0].Met(i,way),g=got[p].Met(i,way);
                if(at==-kNone)continue;
                bool flat=true;
                double low=at,high=std::max(at,rest[p].Met(i,way));
                for(int n=1;n<5;++n) {
                    const double next=by[n].Met(i,way);
                    flat=flat && std::abs(next-at)<.0025*f.cell[k[n<3 ? 0 : 1]]+.02;
                    low=std::min(low,next);
                }
                if(flat)low=at;
                else for(int n=1;n<5;++n)high=std::max(high,by[n].Met(i,way));
                const double d=g>high ? g-high : g<low ? g-low : 0;     // nothing met beside where nothing is drawn: as it should be
                const int kind=(axis==1 ? 0 : 2)+(flat ? 0 : 1);
                if(std::abs(d)<=kNear) { count(d,kind);continue; }
                Point where;                                            // beside it?
                where[k[0]]=f.origin[k[0]]+f.cell[k[0]]*(static_cast<double>(static_cast<Index>(i)%wide)+places[p][0]);
                where[k[1]]=f.origin[k[1]]+f.cell[k[1]]*(static_cast<double>(static_cast<Index>(i)/wide)+places[p][1]);
                where[axis]=(d>0 ? g : at)*way;
                (d>0 ? over : under).push_back({where,d,kind});
            }
        }
    }
    for(const std::vector<Doubt>* all:{&over,&under})if(!all->empty()) {
        const Close close(f,*all);
        std::vector<Corners> faces;
        std::vector<Block> boxes;
        const auto take=[&](const std::vector<Corners>& from) { for(const Corners& t:from)if(close.To(Around(t)))faces.push_back(t); };
        if(all==&over) { take(own);take(others); }
        else {
            take(askew);
            for(const Block& b:blocks)if(close.To(b))boxes.push_back(b);
        }
        const Tree tree(std::move(faces),std::move(boxes));
        for(const Doubt& d:*all) {
            const double by=tree.From(d.at,kNear);
            count(d.off>0 ? std::min(d.off,by) : -std::min(-d.off,by),d.kind);
        }
    }
}

// ---- What is drawn with nothing there, and what is there with nothing drawn ----
struct Lack { double off[8]{};Point at[8]{};std::int64_t places=0;Point low{kNone,kNone,kNone},high{-kNone,-kNone,-kNone}; };
// Whether anybody outside sees a place: some way from it gets clear of the building.
bool Seen(const Point& p,const Tree& drawn,const Tree* matter,double clear) {
    for(int y=0;y<=2;++y)for(int x=-2;x<=2;++x)for(int z=-2;z<=2;++z) {
        if(std::max({std::abs(x),std::abs(y),std::abs(z)})!=2 && (x!=0 || z!=0 || y!=1))continue;
        const double u=x+.0131,v=y+.0173,w=z+.0113,size=std::sqrt(u*u+v*v+w*w);     // never along the seam of two pieces
        const Point d{u/size,v/size,w/size};
        const Point from{p[0]+d[0]*4,p[1]+d[1]*4,p[2]+d[2]*4};
        if(drawn.Free(from,d,clear) && (matter==nullptr || matter->Free(from,d,clear)))return true;
    }
    return false;
}

// A slab's sides, all of them.
void Sides(const Slab& s,const Plate& plate,std::vector<Corners>& out) {
    Point near_[kCorners],far_[kCorners];
    const std::size_t n=plate.corners;
    for(std::size_t c=0;c<n;++c) {
        const auto& p=plate.at[c];
        near_[c]={static_cast<double>(s.at.x+p[0]),static_cast<double>(s.at.y+p[1]),static_cast<double>(s.at.z+p[2])};
        far_[c]=near_[c];
        far_[c][plate.axis]+=plate.depth;
    }
    for(std::size_t c=2;c<n;++c) { out.push_back({near_[0],near_[c-1],near_[c]});out.push_back({far_[0],far_[c-1],far_[c]}); }
    for(std::size_t c=0;c<n;++c) {
        const std::size_t d=(c+1)%n;
        out.push_back({near_[c],near_[d],far_[d]});
        out.push_back({near_[c],far_[d],far_[c]});
    }
}

std::vector<Corners> Taken(const std::int64_t* from,std::size_t count) {
    std::vector<Corners> out(count);
    for(Corners& t:out)for(Point& p:t)for(double& v:p)v=static_cast<double>(*from++);
    return out;
}

}  // namespace

// Of a grid and its forms, encoded, and the triangles it stands for and those that stay the stock's (nine whole numbers each, 1/256 m
// of the building's frame): `out` gets how many solid cells without a surface somebody gets to from outside, how many with one have
// no matter near, then the counts of Off; `pieces` the boxes and the slabs of every chunk, `*chunks` of them (there is room for that
// many before). `what`: 1, the ways are looked for as fine as it takes (else those found may be too narrow yet); 2, the counts
// (else 0). 0; -1: the bytes are none of a grid with its forms, or there is no room; -2: no memory.
extern "C" __declspec(dllexport) int edf6_voxel_measure(const unsigned char* grid,std::size_t size,const unsigned char* forms,std::size_t length,
                                                        const std::int64_t* own,std::size_t owns,const std::int64_t* others,std::size_t rest,
                                                        int what,std::int64_t* out,std::int32_t* pieces,std::size_t* chunks) {
    try {
        Grid g;
        if(!Decode(grid,size,&g) || !Attach(&g,length!=0 ? DecodeForms(forms,length) : nullptr))return -1;
        const Int3 lots=g.Chunks();
        const auto count=static_cast<std::size_t>(lots.x)*static_cast<std::size_t>(lots.y)*static_cast<std::size_t>(lots.z);
        if(count>*chunks)return -1;
        *chunks=count;
        std::fill_n(out,2+4*kLots,std::int64_t{0});
        std::vector<Block> blocks;
        std::vector<Corners> askew;
        Pieces shapes;
        for(std::size_t id=0;id<count;++id) {
            if(!Solids(g,static_cast<ChunkId>(id),shapes))return -1;
            pieces[2*id]=static_cast<std::int32_t>(shapes.bricks.size());
            pieces[2*id+1]=static_cast<std::int32_t>(shapes.slabs.size());
            const auto point=[](const Int3& p) { return Point{static_cast<double>(p.x),static_cast<double>(p.y),static_cast<double>(p.z)}; };
            for(const Brick& b:shapes.bricks)blocks.push_back({point(b.low),point(b.high)});
            for(const Slab& s:shapes.slabs)Sides(s,g.forms->plates[s.plate],askew);
        }
        const Frame f{{static_cast<double>(g.cell.x),static_cast<double>(g.cell.y),static_cast<double>(g.cell.z)},
                      {static_cast<double>(g.origin.x),static_cast<double>(g.origin.y),static_cast<double>(g.origin.z)},{g.size.x,g.size.y,g.size.z}};
        const std::vector<Corners> mine=Taken(own,owns),theirs=Taken(others,rest);
        const std::vector<std::uint8_t> drawn=Drawn(f,mine);
        std::vector<std::uint8_t> made(drawn.size());
        bool any=false;
        for(std::size_t i=0;i<made.size();++i) { made[i]=IsSolid(g.cells[i]) && (drawn[i]&kBy)==0 ? 1 : 0;any=any || made[i]!=0; }
        if(any) {
            const Index parts=std::max<Index>(2,(std::max({g.cell.x,g.cell.y,g.cell.z})*4+255)/256);    // quarters of a metre, or finer
            out[0]=Ways(f,mine,theirs,parts,false,made);
            if(out[0]!=0 && (what&1)!=0)out[0]=Ways(f,mine,theirs,2*parts,true,made);          // is the gap that wide?
        }
        out[1]=Bare(f,mine,g.cells,drawn);
        if((what&2)!=0)Off(f,blocks,askew,mine,theirs,out+2);
        return 0;
    } catch(const std::bad_alloc&) { return -2; }
}

// Places on the triangles `own` (none further than `step` from the next) that are more than `limit` from all matter, and places on the
// matter's sides that are as far from all that is drawn, `own` and `others`, and that nobody finds within other matter; by cell. A row,
// thirteen f64: 0 or 1, which of the two; the furthest off, and where; how many; the box of them all; whether that place is seen from outside.
// How many rows there are (there is room for `room`); -1: the bytes are none of a grid with its forms; -2: no memory.
extern "C" __declspec(dllexport) std::ptrdiff_t edf6_voxel_lacking(const unsigned char* grid,std::size_t size,const unsigned char* forms,std::size_t length,
                                                                   const std::int64_t* own,std::size_t owns,const std::int64_t* others,std::size_t rest,
                                                                   double step,double limit,double* out,std::size_t room) {
    try {
        Grid g;
        if(!Decode(grid,size,&g) || !Attach(&g,length!=0 ? DecodeForms(forms,length) : nullptr))return -1;
        const Int3 lots=g.Chunks();
        std::vector<Block> blocks;
        std::vector<Corners> askew;
        Pieces shapes;
        for(ChunkId id=0;id<static_cast<ChunkId>(lots.x*lots.y*lots.z);++id) {
            if(!Solids(g,id,shapes))return -1;
            const auto point=[](const Int3& p) { return Point{static_cast<double>(p.x),static_cast<double>(p.y),static_cast<double>(p.z)}; };
            for(const Brick& b:shapes.bricks)blocks.push_back({point(b.low),point(b.high)});
            for(const Slab& s:shapes.slabs)Sides(s,g.forms->plates[s.plate],askew);
        }
        const std::vector<Corners> mine=Taken(own,owns);
        std::vector<Corners> all=Taken(others,rest);
        all.insert(all.end(),mine.begin(),mine.end());
        const Frame f{{static_cast<double>(g.cell.x),static_cast<double>(g.cell.y),static_cast<double>(g.cell.z)},
                      {static_cast<double>(g.origin.x),static_cast<double>(g.origin.y),static_cast<double>(g.origin.z)},{g.size.x,g.size.y,g.size.z}};
        // Cells with the outside in them or round them: what lies in others is a room's, which nothing of is drawn while the building is whole.
        std::vector<std::uint8_t> out_(g.cells.size());
        for(std::int32_t y=0;y<g.size.y;++y)for(std::int32_t z=0;z<g.size.z;++z)for(std::int32_t x=0;x<g.size.x;++x)
            for(int k=0;k<27;++k)if(g.At(x+k%3-1,y+k/9-1,z+k/3%3-1)==Empty(Void::outside)){out_[g.Index(x,y,z)]=1;break;}
        const Tree matter(askew,blocks),drawn(all,{});
        std::vector<Corners> sides=askew;                       // of the boxes too: each side two triangles
        for(const Block& b:blocks)for(std::size_t a=0;a<3;++a)for(const Point* const end:{&b.low,&b.high}) {
            Point p=b.low,q=b.low,r=b.high,t=b.high;
            const std::size_t u=(a+1)%3;
            q[u]=b.high[u];t[u]=b.low[u];
            for(Point* const v:{&p,&q,&r,&t})(*v)[a]=(*end)[a];
            sides.push_back({q,p,r});sides.push_back({t,p,r});
        }
        const double clear=std::sqrt(std::pow(f.cell[0]*g.size.x,2)+std::pow(f.cell[1]*g.size.y,2)+std::pow(f.cell[2]*g.size.z,2))+4*256;
        std::size_t rows=0;
        for(int kind=0;kind<2;++kind) {
            std::vector<Lack> by(static_cast<std::size_t>(f.All()));
            const Tree& to=kind==0 ? matter : drawn;
            std::uint32_t last=UINT32_MAX;
            Points(kind==0 ? mine : sides,step,[&](const Four& p) {
                alignas(32) double at[3][4];
                std::int32_t cell[3][4];
                for(int a=0;a<3;++a){_mm256_store_pd(at[a],p.at[a]);f.Clip(_mm256_floor_pd(f.In(p,a)),a,cell[a]);}
                for(int n=0;n<4;++n) {
                    const Point here{at[0][n],at[1][n],at[2][n]};
                    const Index k[3]{cell[0][n],cell[1][n],cell[2][n]};
                    const auto i=static_cast<std::size_t>(f.At(k));
                    if(kind==1 && (out_[i]==0 || here[1]<=0))continue;      // nobody gets below the ground
                    std::size_t part=0;                         // of the cell's eight
                    for(std::size_t a=0;a<3;++a)part|=(here[a]-f.origin[a])/f.cell[a]-static_cast<double>(k[a])>.5 ? std::size_t{1}<<a : 0;
                    if(kind==0 && here[1]<=limit)continue;      // the ground is met there
                    if(to.Near(here,limit,&last) || (kind==0 && matter.Within(here)))continue;
                    if(kind==1) {                               // a side between two of the boxes is none
                        bool bare=false;
                        for(std::size_t a=0;a<6 && !bare;++a){Point by_=here;by_[a%3]+=a<3 ? 1.5 : -1.5;bare=!matter.Within(by_);}
                        if(!bare)continue;
                    }
                    Lack& l=by[i];
                    ++l.places;
                    for(std::size_t a=0;a<3;++a){l.low[a]=std::min(l.low[a],here[a]);l.high[a]=std::max(l.high[a],here[a]);}
                    double off=limit;                           // no further than it has to look
                    if(l.off[part]!=0 && to.Near(here,l.off[part],&last))continue;
                    for(off=std::max(limit,l.off[part])*2;off<1024 && !to.Near(here,off,&last);)off*=2;
                    off=std::min(kind==0 ? std::min(1024.,here[1]) : 1024.,to.From(here,std::min(off,1024.)));
                    if(off>l.off[part]){l.off[part]=off;l.at[part]=here;}
                }
            });
            for(const Lack& l:by)if(l.places!=0) {
                if(rows<room) {
                    double* const r=out+rows*13;
                    std::size_t order[8]{0,1,2,3,4,5,6,7};
                    std::sort(order,order+8,[&](std::size_t p,std::size_t q) { return l.off[p]!=l.off[q] ? l.off[p]>l.off[q] : p<q; });
                    std::size_t which=order[0];                 // the furthest that is seen, or the furthest
                    bool seen=false;
                    for(std::size_t n=0;n<8 && !seen && l.off[order[n]]>0;++n)if(Seen(l.at[order[n]],drawn,kind==0 ? nullptr : &matter,clear)){seen=true;which=order[n];}
                    r[0]=kind;r[1]=l.off[which];r[5]=static_cast<double>(l.places);r[12]=seen ? 1 : 0;
                    for(std::size_t a=0;a<3;++a){r[2+a]=l.at[which][a];r[6+a]=l.low[a];r[9+a]=l.high[a];}
                }
                ++rows;
            }
        }
        return static_cast<std::ptrdiff_t>(rows);
    } catch(const std::bad_alloc&) { return -2; }
}

// How far the one of `from` that is furthest from all of `to` is from the nearest of them; points in a plane.
extern "C" __declspec(dllexport) double edf6_voxel_apart(const double* from,std::size_t count,const double* to,std::size_t many) {
    double most=0;
    std::size_t last=0;
    for(std::size_t i=0;i<count;++i) {
        double best=kNone;
        // the last one's nearest, and on from there: with one that is no further than what was found already this one does not count
        for(std::size_t n=0,k=last;n<many && best>most;++n) {
            const double x=from[2*i]-to[2*k],y=from[2*i+1]-to[2*k+1],d=x*x+y*y;
            if(d<best) { best=d;last=k; }
            if(++k==many)k=0;
        }
        most=std::max(most,best);
    }
    return std::sqrt(most);
}
