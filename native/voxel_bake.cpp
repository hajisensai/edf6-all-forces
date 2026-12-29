// The installer's side of a baked building (pylib/voxel_bake.py, over ctypes), in edf6cmpl.dll:
//  - the judge: the very Solve and Sound the game runs (src/voxel_core.h, src/voxel_source.h), so what holds is written down once;
//  - the geometry: which parts of a cell a surface passes through, and which of the space between is open to somebody from outside.
// Whole numbers throughout. No exception crosses the border: a call that runs out of memory returns its error value.
#include "voxel_bake.h"
#include "voxel_forms.h"
#include "voxel_source.h"
#include "voxel_stock.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>

using namespace crew::voxel;

namespace {

using Vec=std::array<std::int64_t,3>;
Vec Minus(const Vec& a,const Vec& b) noexcept { return {a[0]-b[0],a[1]-b[1],a[2]-b[2]}; }
Vec Cross(const Vec& a,const Vec& b) noexcept { return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]}; }
std::int64_t Dot(const Vec& a,const Vec& b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
std::int64_t Floor(std::int64_t a,std::int64_t b) noexcept { return a>=0 ? a/b : -((b-1-a)/b); }     // b > 0

// A volume of yes and no, a bit each: x along a row of words, the rows by z, then by y. A building of 120 x 120 x 150 m has
// 138 million quarter metres; a byte of each, and a list of where somebody may stand, came to gigabytes.
struct Bits {
    std::ptrdiff_t x,y,z,words;
    std::vector<std::uint64_t> all;
    Bits(std::ptrdiff_t wide,std::ptrdiff_t high,std::ptrdiff_t deep) : x(wide),y(high),z(deep),words((wide+63)/64),
        all(static_cast<std::size_t>(words*high*deep),0) {}
    std::ptrdiff_t Rows() const noexcept { return y*z; }
    std::uint64_t* Row(std::ptrdiff_t i) noexcept { return all.data()+i*words; }
    const std::uint64_t* Row(std::ptrdiff_t i) const noexcept { return all.data()+i*words; }
    std::uint64_t Last() const noexcept { return x%64==0 ? ~std::uint64_t{0} : (std::uint64_t{1}<<(x%64))-1; }     // a row's last word: what is in it
    void Fill(std::ptrdiff_t first,std::ptrdiff_t last,std::ptrdiff_t row) noexcept {
        std::uint64_t* const to=Row(row);
        const std::uint64_t from=~std::uint64_t{0}<<(first%64),until=~std::uint64_t{0}>>(63-last%64);
        if(first/64==last/64){to[first/64]|=from&until;return;}
        to[first/64]|=from;
        for(std::ptrdiff_t w=first/64+1;w<last/64;++w)to[w]=~std::uint64_t{0};
        to[last/64]|=until;
    }
    void Set(std::ptrdiff_t i,std::ptrdiff_t row) noexcept { Row(row)[i/64]|=std::uint64_t{1}<<(i%64); }
};
// A row's word w as it would be with the row moved `by` places down (by > 0) or up; nothing comes in from past its ends.
std::uint64_t Moved(const std::uint64_t* row,std::ptrdiff_t words,std::ptrdiff_t w,std::ptrdiff_t by) noexcept {
    const auto word=[&](std::ptrdiff_t i) { return i<0 || i>=words ? 0 : row[i]; };
    const std::ptrdiff_t from=w*64+by,i=Floor(from,64);
    const int off=static_cast<int>(from-i*64);
    return off==0 ? word(i) : word(i)>>off|word(i+1)<<(64-off);
}
// The box of `wide` x `high` x `wide` somewhere in a volume, its positions told by their low corner. Clears a position where the
// box does not lie in places that are all set; with `spread`, sets every place of a box whose corner is set.
void SlideAll(Bits& is,std::ptrdiff_t wide,std::ptrdiff_t high,bool spread) noexcept {
    // Boxes of 1, 2, 4 ... places, the last time what is still wanted; the places not yet done have their old values.
    const auto each=[](std::ptrdiff_t box,const auto& f) {
        for(std::ptrdiff_t done=1;done<box;) {
            const std::ptrdiff_t by=std::min(done,box-done);
            f(by);
            done+=by;
        }
    };
    each(wide,[&](std::ptrdiff_t by) {
        for(std::ptrdiff_t r=0;r<is.Rows();++r) {
            std::uint64_t* const row=is.Row(r);
            if(spread) {
                for(std::ptrdiff_t w=is.words;w-->0;)row[w]|=Moved(row,is.words,w,-by);
                row[is.words-1]&=is.Last();
            } else for(std::ptrdiff_t w=0;w<is.words;++w)row[w]&=Moved(row,is.words,w,by);
        }
    });
    const auto rows=[&](std::ptrdiff_t box,std::ptrdiff_t stride,std::ptrdiff_t length) {
        each(box,[&](std::ptrdiff_t by) {
            const std::ptrdiff_t step=by*stride;
            for(std::ptrdiff_t n=0;n<is.Rows();++n) {
                const std::ptrdiff_t r=spread ? is.Rows()-1-n : n,k=r/stride%length;
                std::uint64_t* const to=is.Row(r);
                if(spread){if(k>=by)for(std::ptrdiff_t w=0;w<is.words;++w)to[w]|=to[w-step*is.words];}
                else if(k+by<length)for(std::ptrdiff_t w=0;w<is.words;++w)to[w]&=to[w+step*is.words];
                else std::fill(to,to+is.words,std::uint64_t{0});
            }
        });
    };
    rows(wide,1,is.z);
    rows(high,is.z,is.y);
}

// Everything of `fits` that a way of steps leads to from what is `reached` already, reached too.
void Spread(const Bits& fits,Bits& reached) {
    const std::ptrdiff_t rows=fits.Rows(),words=fits.words;
    std::vector<std::uint32_t> queue(static_cast<std::size_t>(rows));       // a ring: each row is in it once at the most
    std::vector<std::uint8_t> waits(static_cast<std::size_t>(rows),2);
    for(std::ptrdiff_t r=0;r<rows;++r)queue[static_cast<std::size_t>(r)]=static_cast<std::uint32_t>(r);
    for(std::size_t first=0,count=queue.size();count!=0;--count) {
        const std::ptrdiff_t r=queue[first],z=r%fits.z,y=r/fits.z;
        first=first+1==queue.size() ? 0 : first+1;
        const bool fresh=waits[static_cast<std::size_t>(r)]==2;             // what it had from the start may lead on along it
        waits[static_cast<std::size_t>(r)]=0;
        const std::uint64_t* const may=fits.Row(r);
        std::uint64_t* const has=reached.Row(r);
        const std::ptrdiff_t next[4]{z>0 ? r-1 : r,z+1<fits.z ? r+1 : r,y>0 ? r-fits.z : r,y+1<fits.y ? r+fits.z : r};
        bool more=false;
        const auto take=[&](std::ptrdiff_t w,std::uint64_t from) {      // along the row, within a word, both ways
            std::uint64_t run=may[w],now=has[w]|(from&run);
            if(now==has[w] && !fresh)return;
            now|=(((now&run)+run)^run)&run;                             // up through what is free: carried
            for(int by=1;by<64;by*=2){now|=now>>by&run;run&=run>>by;}   // and down, by 1, 2, 4 ...
            if(now==has[w])return;
            has[w]=now;
            more=true;
        };
        for(std::ptrdiff_t w=0;w<words;++w) {
            std::uint64_t from=w>0 ? has[w-1]>>63 : 0;
            for(const std::ptrdiff_t n:next)from|=reached.Row(n)[w];
            take(w,from);
        }
        for(std::ptrdiff_t w=words-1;w-->0;)take(w,has[w+1]<<63);
        if(!more)continue;
        for(const std::ptrdiff_t n:next)if(n!=r && waits[static_cast<std::size_t>(n)]==0) {
            waits[static_cast<std::size_t>(n)]=1;
            queue[(first+count-1)%queue.size()]=static_cast<std::uint32_t>(n);
            ++count;
        }
    }
}

// The boxes that any of the triangles passes through, a run along x at a time: set(first, last, y, z). The rules:
// edf6_voxel_touch below. False: a corner too far from the origin.
// A triangle and a box are apart where they are along one of the box's axes, across the triangle's plane or across an edge of
// each: along any of those what the box takes grows evenly with x, so each tells from which x to which it may be.
template<class Set>
bool Touch(const std::int64_t* triangles,std::size_t count,const std::int32_t* box,const std::int32_t* size,const Set& set) noexcept {
    struct Axis { Vec way;std::int64_t low,high; };             // what the triangle takes along it
    for(std::size_t n=0;n<count;++n) {
        std::array<Vec,3> t;
        for(std::size_t c=0;c<3;++c)for(std::size_t k=0;k<3;++k) {
            t[c][k]=triangles[n*9+c*3+k];
            if(t[c][k]<-(1<<19) || t[c][k]>(1<<19))return false;
        }
        std::array<Axis,10> axes;
        std::size_t some=0;
        const auto add=[&](const Vec& way) {
            if((way[0]!=0)+(way[1]!=0)+(way[2]!=0)<2)return;    // the box's own: the bounds below
            const std::int64_t a=Dot(way,t[0]),b=Dot(way,t[1]),c=Dot(way,t[2]);
            axes[some++]={way,std::min({a,b,c}),std::max({a,b,c})};
        };
        add(Cross(Minus(t[1],t[0]),Minus(t[2],t[0])));
        for(std::size_t e=0;e<3;++e) {
            const Vec d=Minus(t[(e+1)%3],t[e]);
            add({0,d[2],-d[1]});add({-d[2],0,d[0]});add({d[1],-d[0],0});
        }
        Vec from,to;
        for(std::size_t k=0;k<3;++k) {
            const std::int64_t low=std::min({t[0][k],t[1][k],t[2][k]}),high=std::max({t[0][k],t[1][k],t[2][k]});
            from[k]=std::max<std::int64_t>(0,low==static_cast<std::int64_t>(size[k])*box[k] ? size[k]-1 : Floor(low,box[k]));
            to[k]=std::min<std::int64_t>(size[k]-1,Floor(high,box[k]));      // beyond the grid: none
        }
        // The x whose box, `wide` more than its low side, is not apart from it along any axis.
        const auto run=[&](std::int64_t y,std::int64_t z,std::int64_t wide,std::int64_t first,std::int64_t last) {
            const std::int64_t low[2]{y*box[1],z*box[2]},high[2]{low[0]+box[1]-(y+1<size[1] ? 1 : 0),low[1]+box[2]-(z+1<size[2] ? 1 : 0)};
            for(std::size_t i=0;i<some && first<=last;++i) {
                const Axis& a=axes[i];
                std::int64_t least=a.way[0]<0 ? a.way[0]*wide : 0,most=a.way[0]>0 ? a.way[0]*wide : 0;     // but for x
                for(std::size_t k=0;k<2;++k) {
                    const std::int64_t w=a.way[k+1];
                    least+=w*(w>0 ? low[k] : high[k]);
                    most+=w*(w>0 ? high[k] : low[k]);
                }
                const std::int64_t step=a.way[0]*box[0];
                // least + step x <= a.high, most + step x >= a.low
                if(step==0){if(least>a.high || most<a.low)last=first-1;}
                else if(step>0){last=std::min(last,Floor(a.high-least,step));first=std::max(first,-Floor(most-a.low,step));}
                else {first=std::max(first,-Floor(a.high-least,-step));last=std::min(last,Floor(most-a.low,-step));}
            }
            if(first<=last)set(first,last,y,z);
        };
        for(std::int64_t y=from[1];y<=to[1];++y)for(std::int64_t z=from[2];z<=to[2];++z) {
            run(y,z,box[0]-1,from[0],std::min<std::int64_t>(to[0],size[0]-2));
            if(to[0]==size[0]-1)run(y,z,box[0],std::max<std::int64_t>(from[0],size[0]-1),to[0]);       // the last has its far side too
        }
    }
    return true;
}
int Open(const std::int64_t* own,std::size_t owns,const std::int64_t* others,std::size_t rest,const std::int32_t* box,const std::uint8_t* solid,
         const std::int32_t* size,std::int32_t parts,std::int32_t wide,std::int32_t high,std::uint8_t* out) {
    const std::ptrdiff_t cx=size[0],cy=size[1],cz=size[2];
    // Room for the box all round and over the top; nothing under the lowest row (the ground).
    const std::ptrdiff_t vx=parts*cx+2*wide,vy=parts*cy+high,vz=parts*cz+2*wide;
    const std::int32_t fine[3]{parts*size[0],parts*size[1],parts*size[2]};
    const auto row=[&](std::ptrdiff_t y,std::ptrdiff_t z) { return y*vz+z+wide; };
    const auto mark=[&](Bits& to,const std::int64_t* triangles,std::size_t count) {
        return Touch(triangles,count,box,fine,[&](std::int64_t first,std::int64_t last,std::int64_t y,std::int64_t z) { to.Fill(first+wide,last+wide,row(y,z)); });
    };
    Bits touched(vx,vy,vz),fits(vx,vy,vz);
    if(!mark(touched,own,owns) || !mark(fits,others,rest))return -2;
    Bits hollow(vx,vy,vz);
    for(std::ptrdiff_t r=0;r<touched.Rows();++r)for(std::ptrdiff_t w=0;w<touched.words;++w) {
        const std::uint64_t all=w+1==touched.words ? touched.Last() : ~std::uint64_t{0};
        hollow.Row(r)[w]=all&~touched.Row(r)[w];
        fits.Row(r)[w]=all&~(touched.Row(r)[w]|fits.Row(r)[w]);
    }
    touched=Bits(0,0,0);                                    // made again when it is wanted: four volumes at once at the most
    SlideAll(fits,wide,high,false);
    SlideAll(hollow,wide,high,false);
    // Where the box stands free, and what of that is reached from outside.
    Bits reached(vx,vy,vz);
    reached.Set(0,0);
    Spread(fits,reached);
    {
        // What stays the stock's may fill a hollow of the building's own, that nobody fits beside it: a room nevertheless.
        Bits known=fits;
        for(std::size_t i=0;i<hollow.all.size();++i)hollow.all[i]|=fits.all[i];
        Spread(hollow,known);
        for(std::size_t i=0;i<hollow.all.size();++i)fits.all[i]=(fits.all[i]&~reached.all[i])|(hollow.all[i]&~known.all[i]);
    }
    hollow=Bits(0,0,0);
    touched=Bits(vx,vy,vz);
    mark(touched,own,owns);
    SlideAll(reached,wide,high,true);
    SlideAll(fits,wide,high,true);
    // They are somewhat bigger than the boxes they are taken for, so some of the next box may be theirs too, whatever keeps them
    // from being all in it: one that has a surface of the stock's, or a free one with a ledge under it. Not one with a surface of
    // the building's own: its cell has matter by that anyway.
    std::vector<std::uint64_t> any(static_cast<std::size_t>(reached.words)),open1=any,room1=any,around=any;
    const auto beside=[&](std::ptrdiff_t y,std::ptrdiff_t z,std::uint64_t* to) {   // the row's places with a reached one among the 27
        std::fill(any.begin(),any.end(),std::uint64_t{0});
        for(std::ptrdiff_t b=y>0 ? -1 : 0;b<=1;++b)for(std::ptrdiff_t c=-1;c<=1;++c) {
            const std::uint64_t* const from=reached.Row(row(y+b,z+c));
            for(std::ptrdiff_t w=0;w<reached.words;++w)any[static_cast<std::size_t>(w)]|=from[w];
        }
        for(std::ptrdiff_t w=0;w<reached.words;++w)
            to[w]=any[static_cast<std::size_t>(w)]|Moved(any.data(),reached.words,w,1)|Moved(any.data(),reached.words,w,-1);
    };
    // By cell: swept from outside; swept in a room of its own; else that of the nearest swept one, the outside first; sealed: inside.
    const std::size_t count=static_cast<std::size_t>(cx*cy*cz);
    constexpr std::uint8_t kNone=0xFF;
    std::vector<std::uint32_t> open,rooms,next;
    const auto some=[&](const std::vector<std::uint64_t>& bits,std::ptrdiff_t x) {      // of the cell's parts
        for(std::ptrdiff_t k=parts*x+wide;k<parts*x+wide+parts;++k)if(bits[static_cast<std::size_t>(k/64)]>>(k%64)&1)return true;
        return false;
    };
    for(std::ptrdiff_t y=0,i=0;y<cy;++y)for(std::ptrdiff_t z=0;z<cz;++z) {
        std::fill(open1.begin(),open1.end(),std::uint64_t{0});
        std::fill(room1.begin(),room1.end(),std::uint64_t{0});
        for(std::ptrdiff_t b=parts*y;b<parts*(y+1);++b)for(std::ptrdiff_t c=parts*z;c<parts*(z+1);++c) {
            const std::uint64_t* const has=reached.Row(row(b,c));
            const std::uint64_t* const fit=fits.Row(row(b,c));
            const std::uint64_t* const own1=touched.Row(row(b,c));
            beside(b,c,around.data());
            for(std::size_t w=0;w<around.size();++w) {
                open1[w]|=has[w]|(around[w]&~own1[w]);
                room1[w]|=fit[w];
            }
        }
        for(std::ptrdiff_t x=0;x<cx;++x,++i) {
            const bool from=some(open1,x),room=some(room1,x);
            const auto c=static_cast<std::size_t>(i);
            out[c]=from ? 1 : room ? 3 : kNone;
            if(solid[c]==0 && (from || room))(from ? open : rooms).push_back(static_cast<std::uint32_t>(i));
        }
    }
    const std::ptrdiff_t cellLayer=cx*cz;
    while(!open.empty() || !rooms.empty())for(const bool from:{true,false}) {
        std::vector<std::uint32_t>& front=from ? open : rooms;
        next.clear();
        for(const std::ptrdiff_t p:front) {
            const std::ptrdiff_t x=p%cx,z=p/cx%cz,y=p/cellLayer;
            const auto go=[&](bool may,std::ptrdiff_t to) {
                if(!may || out[to]!=kNone || solid[to]!=0)return;
                out[to]=from ? 0 : 2;
                next.push_back(static_cast<std::uint32_t>(to));
            };
            go(x>0,p-1);go(x+1<cx,p+1);go(z>0,p-cx);go(z+1<cz,p+cx);go(y>0,p-cellLayer);go(y+1<cy,p+cellLayer);
        }
        front.swap(next);
    }
    for(std::size_t i=0;i<count;++i)if(out[i]==kNone)out[i]=2;
    return 0;
}

void Grounded(const std::uint8_t* cells,const std::int32_t* size,std::uint8_t* out) {
    const std::ptrdiff_t cx=size[0],cz=size[2],layer=cx*cz,count=layer*size[1];
    std::vector<std::ptrdiff_t> open;
    const auto go=[&](std::ptrdiff_t to) {
        if((cells[to]&kMaterialBits)==0 || out[to]!=0)return;
        out[to]=1;
        open.push_back(to);
    };
    std::fill(out,out+count,std::uint8_t{0});
    for(std::ptrdiff_t i=0;i<count;++i)if(cells[i]&kAnchored)go(i);
    while(!open.empty()) {
        const std::ptrdiff_t p=open.back(),x=p%cx,z=p/cx%cz;
        open.pop_back();
        if(x>0)go(p-1);
        if(x+1<cx)go(p+1);
        if(z>0)go(p-cx);
        if(z+1<cz)go(p+cx);
        if(p>=layer)go(p-layer);
        if(p+layer<count)go(p+layer);
    }
}

}  // namespace

// `bytes`: an encoded grid (voxel_core.h Encode). 1: sound; 0: not, `why` (at least 64 bytes) says what; -1: no grid.
// `weak` takes the cells nothing holds or, when all are held, those that carry too much, `cap` at most; *count: how many;
// *held: whether nothing falls.
extern "C" __declspec(dllexport) int edf6_voxel_sound(const unsigned char* bytes,std::size_t size,std::uint32_t* weak,
                                                      std::size_t cap,std::size_t* count,int* held,char* why) {
    *count=0;
    *held=0;
    why[0]=0;
    try {
        Grid grid;
        if(!Decode(bytes,size,&grid))return -1;
        const voxelbake::Verdict v=voxelbake::Judge(grid);
        std::copy_n(v.weak.begin(),std::min(cap,v.weak.size()),weak);
        *count=v.weak.size();
        *held=v.held ? 1 : 0;
        if(v.why!=nullptr)strncpy_s(why,64,v.why,_TRUNCATE);
        return v.why==nullptr ? 1 : 0;
    } catch(const std::bad_alloc&) { return -1; }
}
// A recipe's cells, encoded (pylib/voxel_recipe.py build is the same in Python). The length, 0: no recipe or no building;
// longer than `cap`: nothing written, ask again. After them, from `*grids` on, its forms (EncodeForms).
extern "C" __declspec(dllexport) std::size_t edf6_voxel_build(const unsigned char* recipe,std::size_t size,unsigned char* out,std::size_t cap,std::size_t* grids) {
    try {
        Recipe r;
        Grid grid;
        if(!ReadRecipe(recipe,size,&r) || !Build(r,&grid))return 0;
        auto bytes=Encode(grid);
        *grids=bytes.size();
        const auto forms=EncodeForms(*grid.forms);
        bytes.insert(bytes.end(),forms.begin(),forms.end());
        if(bytes.size()<=cap)std::memcpy(out,bytes.data(),bytes.size());
        return bytes.size();
    } catch(const std::bad_alloc&) { return 0; }
}
// The boxes of side `box` from the origin (size: x y z of them, x fastest, then z, then y) that any of `count` triangles
// (9 numbers each, relative to the origin) passes through: 1 in `out`, the others left as they are. A box ends one short of
// the next one's first number, so a surface on their border is the next one's alone; on the last box's end: the last one's.
// What a triangle has beyond the boxes is nobody's.
// -1: a corner further than 2^19 from the origin (the products would not fit).
extern "C" __declspec(dllexport) int edf6_voxel_touch(const std::int64_t* triangles,std::size_t count,const std::int32_t* box,
                                                      const std::int32_t* size,std::uint8_t* out) {
    return Touch(triangles,count,box,size,[&](std::int64_t first,std::int64_t last,std::int64_t y,std::int64_t z) {
        std::memset(out+(y*size[2]+z)*size[0]+first,1,static_cast<std::size_t>(last-first+1));
    }) ? 0 : -1;
}
// By cell how many of its eight halves (2 x 2 x 2) any of the triangles passes through; `box`: a half's sides, `size`: the cells.
extern "C" __declspec(dllexport) int edf6_voxel_halves(const std::int64_t* triangles,std::size_t count,const std::int32_t* box,
                                                       const std::int32_t* size,std::uint8_t* out) {
    const std::int32_t halves[3]={2*size[0],2*size[1],2*size[2]};
    const std::size_t all=static_cast<std::size_t>(size[0])*static_cast<std::size_t>(size[1])*static_cast<std::size_t>(size[2]);
    std::fill(out,out+all,std::uint8_t{0});                     // a bit each, then how many
    if(!Touch(triangles,count,box,halves,[&](std::int64_t first,std::int64_t last,std::int64_t y,std::int64_t z) {
        std::uint8_t* const row=out+(y/2*size[2]+z/2)*size[0];
        const int by=static_cast<int>((y%2)*4+(z%2)*2);
        for(std::int64_t x=first;x<=last;++x)row[x/2]|=static_cast<std::uint8_t>(1<<(by+x%2));
    }))return -1;
    for(std::size_t i=0;i<all;++i) {
        std::uint8_t v=out[i];
        v=static_cast<std::uint8_t>((v&0x55)+(v>>1&0x55));
        v=static_cast<std::uint8_t>((v&0x33)+(v>>2&0x33));
        out[i]=static_cast<std::uint8_t>((v&15)+(v>>4));
    }
    return 0;
}
// A grid's bytes (voxel_core.h Encode) from its cells and their health; `head`: size, cell, origin, x y z each. Their length,
// `out` filled if `cap` is enough; -1: no memory.
extern "C" __declspec(dllexport) std::ptrdiff_t edf6_voxel_encode(const std::uint8_t* cells,const std::uint8_t* health,const std::int32_t* head,
                                                                 std::uint32_t version,std::uint64_t forms,unsigned char* out,std::size_t cap) {
    try {
        Grid g;
        g.size={head[0],head[1],head[2]};
        g.cell={head[3],head[4],head[5]};
        g.origin={head[6],head[7],head[8]};
        g.version=version;
        g.formsHash=forms;
        const std::size_t all=static_cast<std::size_t>(head[0])*static_cast<std::size_t>(head[1])*static_cast<std::size_t>(head[2]);
        g.cells.assign(cells,cells+all);
        g.health.assign(health,health+all);
        const std::vector<unsigned char> bytes=Encode(g);
        if(bytes.size()<=cap)std::memcpy(out,bytes.data(),bytes.size());
        return static_cast<std::ptrdiff_t>(bytes.size());
    } catch(const std::bad_alloc&) { return -1; }
}
// Which triangles hang together: those that share a corner, or are joined by such. `out`: a number each, from 0 on in the order
// they first come. How many; -1: no memory.
extern "C" __declspec(dllexport) std::ptrdiff_t edf6_voxel_islands(const std::int64_t* triangles,std::size_t count,std::uint32_t* out) {
    try {
        std::vector<std::uint32_t> corner(count*3),up(count);
        for(std::uint32_t i=0;i<corner.size();++i)corner[i]=i;
        const auto at=[&](std::uint32_t i) { const std::int64_t* p=triangles+std::size_t{3}*i;return Vec{p[0],p[1],p[2]}; };
        std::sort(corner.begin(),corner.end(),[&](std::uint32_t a,std::uint32_t b) { return at(a)<at(b); });
        for(std::uint32_t i=0;i<count;++i)up[i]=i;
        const auto root=[&](std::uint32_t i) { while(up[i]!=i)i=up[i]=up[up[i]];return i; };
        for(std::size_t i=1;i<corner.size();++i)if(at(corner[i])==at(corner[i-1])) {
            const std::uint32_t a=root(corner[i]/3),b=root(corner[i-1]/3);
            up[std::max(a,b)]=std::min(a,b);            // so a root is the first of its own
        }
        std::uint32_t some=0;
        for(std::uint32_t i=0;i<count;++i)out[i]=root(i)==i ? some++ : out[root(i)];
        return static_cast<std::ptrdiff_t>(some);
    } catch(const std::bad_alloc&) { return -1; }
}
// What is open. `own`: the triangles of the building (as edf6_voxel_touch's; `size`: the cells, `parts` boxes of side `box` to
// a cell's side), `others`: those of what stands there besides; `solid`: the cells that are matter.
// Somebody `wide` x `high` x `wide` boxes big comes from outside, by any way, flying too. `out`, by cell:
//   1 they pass through it; 0 the outside's all the same (a gap too narrow for them); 3 they would fit, but nothing leads
//   there: a room; 2 a room's corners, or a hollow sealed on every side.
// Of a solid cell only 1 (they pass through a part of it) and 3 mean anything. -1: no memory; -2: a corner too far away.
// Memory: four bits a box, under 0.3 GB at the most (2^20 cells of 2 m); a building of 120 x 120 x 150 m: 0.15 GB.
extern "C" __declspec(dllexport) int edf6_voxel_open(const std::int64_t* own,std::size_t owns,const std::int64_t* others,std::size_t rest,
                                                     const std::int32_t* box,const std::uint8_t* solid,const std::int32_t* size,
                                                     std::int32_t parts,std::int32_t wide,std::int32_t high,std::uint8_t* out) {
    try { return Open(own,owns,others,rest,box,solid,size,parts,wide,high,out); } catch(const std::bad_alloc&) { return -1; }
}
// The solid ones of `cells` (voxel_core.h; `size` as above) that a way from face to face leads to from an anchored one: 1 in
// `out`, else 0. What is solid and not reached touches the building at an edge at the most. -1: no memory.
extern "C" __declspec(dllexport) int edf6_voxel_grounded(const std::uint8_t* cells,const std::int32_t* size,std::uint8_t* out) {
    try { Grounded(cells,size,out);return 0; } catch(const std::bad_alloc&) { return -1; }
}
// The cells of `cells` (`size` as above, `high` a cell's height) that say they are outside and are of a closed hollow
// (voxel_source.h Hollows): 1 in `out`, the others left as they are. -1: no memory.
extern "C" __declspec(dllexport) int edf6_voxel_hollows(const std::uint8_t* cells,const std::int32_t* size,std::int32_t high,std::uint8_t* out) {
    try {
        Grid grid;
        grid.size={size[0],size[1],size[2]};
        grid.cell={1,high,1};
        grid.cells.assign(cells,cells+static_cast<std::size_t>(size[0])*static_cast<std::size_t>(size[1])*static_cast<std::size_t>(size[2]));
        for(const std::uint32_t i:Hollows(grid))out[i]=1;
        return 0;
    } catch(const std::bad_alloc&) { return -1; }
}

// Forms::hash of bytes as EncodeForms writes them.
extern "C" __declspec(dllexport) std::uint64_t edf6_voxel_forms_hash(const unsigned char* bytes,std::size_t size) {
    std::uint64_t h=0xCBF29CE484222325ull;
    for(std::size_t i=0;i<size;++i)h=(h^bytes[i])*0x100000001B3ull;
    return h!=0 ? h : 1;
}
// The forms of a baked grid's cells (src/voxel_forms.h), as EncodeForms writes them: its length, `out` filled if `cap` is
// enough; 0: no grid, or a triangle too far away; -1: no memory. `own`: nine whole numbers a triangle, 1/256 m of the building's
// frame. `known`: 1: in their place what makes them again in a third of the time (FormsKnown).
extern "C" __declspec(dllexport) std::ptrdiff_t edf6_voxel_forms(const unsigned char* grid,std::size_t size,const std::int64_t* own,std::size_t owns,int known,
                                                                unsigned char* out,std::size_t cap) {
    try {
        Grid g;
        if(!Decode(grid,size,&g))return 0;
        std::vector<Triangle> surfaces(owns);
        const std::int64_t* p=own;
        for(Triangle& t:surfaces)for(Int3& c:t) {
            for(int a=0;a<3;++a)if(p[a]<-(1<<24) || p[a]>1<<24)return 0;
            c={static_cast<std::int32_t>(p[0]),static_cast<std::int32_t>(p[1]),static_cast<std::int32_t>(p[2])};
            p+=3;
        }
        std::vector<unsigned char> bytes;
        const std::shared_ptr<const Forms> forms=FormsOf(g,surfaces,known!=0 ? &bytes : nullptr);
        if(forms==nullptr)return 0;
        if(known==0)bytes=EncodeForms(*forms);
        if(bytes.size()<=cap)std::memcpy(out,bytes.data(),bytes.size());
        return static_cast<std::ptrdiff_t>(bytes.size());
    } catch(const std::bad_alloc&) { return -1; }
}

// A placement of a file of pylib/voxel_stock.py as the game makes it (src/voxel_stock.h): its grid as Encode writes it, then its
// forms as EncodeForms does; `*grids`: how much is the grid's. The length of both, `out` filled if `cap` is enough; 0 and
// `why` (64 bytes): there are none; -1: no memory.
extern "C" __declspec(dllexport) std::ptrdiff_t edf6_voxel_stock(const wchar_t* path,std::uint32_t placement,unsigned char* out,std::size_t cap,
                                                                std::size_t* grids,char* why) {
    try {
        const char* bad=nullptr;
        const std::shared_ptr<const Stock> stock=Stock::Open(path,&bad);
        Stock::Building made;
        if(stock==nullptr || !stock->Make(placement,&made,&bad)) {
            strncpy_s(why,64,bad,_TRUNCATE);
            return 0;
        }
        const std::vector<unsigned char> grid=Encode(made.grid),forms=EncodeForms(*made.grid.forms);
        *grids=grid.size();
        if(grid.size()+forms.size()<=cap) {
            std::memcpy(out,grid.data(),grid.size());
            std::memcpy(out+grid.size(),forms.data(),forms.size());
        }
        return static_cast<std::ptrdiff_t>(grid.size()+forms.size());
    } catch(const std::bad_alloc&) { return -1; }
}

// Which placement a map's building is (src/voxel_stock.h): its number in the map, its MAPB record, and its MAPO entry at `entry` of
// `mapo`, `size` bytes. -1: none; -2: the file does not open, or there is no memory; -3: the entry has no parts.
extern "C" __declspec(dllexport) std::int32_t edf6_voxel_stock_find(const wchar_t* path,const wchar_t* map,std::uint32_t number,const unsigned char* record,
                                                                    const unsigned char* mapo,std::size_t size,std::size_t entry) {
  try {
    static thread_local const unsigned char *ends[2],*other;
    ends[0]=mapo;
    ends[1]=mapo+size;
    other=record;
    std::uint64_t check=0;
    std::uint32_t parts=0;
    const auto readable=[](const void* p,std::size_t n) {
        const auto* at=static_cast<const unsigned char*>(p);
        return at==other || (at>=ends[0] && at<=ends[1] && n<=static_cast<std::size_t>(ends[1]-at));
    };
    const std::shared_ptr<const Stock> stock=Stock::Open(path,nullptr);
    if(stock==nullptr)return -2;
    if(!CheckOf(record,mapo+entry,readable,&check,&parts))return -3;
    for(const Stock::Row& r:stock->MapOf(map))
        if(r.record==number && r.check==check && stock->ModesOf(r.placement).count==parts)return static_cast<std::int32_t>(r.placement);
    return -1;
  } catch(const std::exception&) { return -2; }
}

// What the collision of a grid is made of, seven numbers a row: `*boxes` boxes (its chunk, low x y z, high x y z; 1/256 m), then
// the slabs, four rows each (its chunk, axis, corners, depth, eight corners x y z). How many rows there are.
// -1: the forms are not those the grid names; -2: no memory.
extern "C" __declspec(dllexport) std::ptrdiff_t edf6_voxel_solids(const unsigned char* grid,std::size_t size,const unsigned char* forms,std::size_t length,
                                                                 std::int32_t* out,std::size_t cap,std::size_t* boxes) {
    try {
        Grid g;
        if(!Decode(grid,size,&g) || !Attach(&g,length!=0 ? DecodeForms(forms,length) : nullptr))return -1;
        const Int3 chunks=g.Chunks();
        Pieces shapes;
        std::vector<std::array<std::int32_t,28>> slabs;
        std::size_t count=0;
        for(ChunkId id=0;id<static_cast<ChunkId>(chunks.x*chunks.y*chunks.z);++id) {
            if(!Solids(g,id,shapes))return -1;
            for(const Slab& s:shapes.slabs) {
                const Plate& plate=g.forms->plates[s.plate];
                std::array<std::int32_t,28> row{static_cast<std::int32_t>(id),plate.axis,plate.corners,plate.depth};
                for(std::size_t c=0;c<kCorners;++c) {
                    const auto& p=plate.at[c<plate.corners ? c : 0];
                    row[4+3*c]=s.at.x+p[0];row[5+3*c]=s.at.y+p[1];row[6+3*c]=s.at.z+p[2];
                }
                slabs.push_back(row);
            }
            for(const Brick& b:shapes.bricks)if(++count<=cap) {
                const std::int32_t row[7]{static_cast<std::int32_t>(id),b.low.x,b.low.y,b.low.z,b.high.x,b.high.y,b.high.z};
                std::memcpy(out+7*(count-1),row,sizeof row);
            }
        }
        *boxes=count;
        count+=4*slabs.size();
        if(count<=cap && !slabs.empty())std::memcpy(out+7**boxes,slabs.data(),sizeof slabs[0]*slabs.size());
        return static_cast<std::ptrdiff_t>(count);
    } catch(const std::bad_alloc&) { return -2; }
}
