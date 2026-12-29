// Voxel buildings: what holds, what falls, what is rubble, what it weighs (voxel_core.h Solve, Split, Extract, Settle, Fits,
// Drop, MassOf; docs/plan-2026-12-22-voxel-buildings.md §3).
//
// Three tiers, each held by itself and the ones before it, never by a later one:
//   frame (slab, concrete, column) - what carries;
//   fill (curtain, masonry)        - stands on the frame, beside it or hangs from it; no floor rests on a glass wall;
//   rubble                         - lies on anything; nothing but rubble rests on it.
// Without them a whole office's floors would stand on its outside panels, and one heap of rubble would prop a storey up.
//
// Held: a cell's `step` is the fewest sideways cells between it and what stands straight on the ground (frame), or on a tier
// before its own. Up costs nothing and is always allowed; a step sideways, or down (hanging), costs one and is allowed while
// the sum is within the spans of the material stepped into. The steps are the levels of a breadth first flood, held as bits
// (64 cells a word). Times: voxel_structure_test --bench.
//
// Load goes back down the same ways: each cell's own weight and what it was given go in equal parts to the cells it was
// reached from. Taken level by level from the last, and from the top down within one, every cell has all of its load when its
// turn comes. Whole numbers with the remainder given out, so what reaches the ground is exactly what stands.
#include "voxel_core.h"
#include "voxel_core_detail.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <emmintrin.h>
#include <intrin.h>
#include <iterator>
#include <utility>

namespace crew::voxel {
namespace {

using Word=std::uint64_t;
using Bits=std::vector<Word>;

int Lowest(Word w) noexcept { unsigned long i=0;_BitScanForward64(&i,w);return static_cast<int>(i); }
int Highest(Word w) noexcept { unsigned long i=0;_BitScanReverse64(&i,w);return static_cast<int>(i); }
// Bit counts without the popcnt instruction (the build targets plain x64).
std::uint32_t Count(Word w) noexcept {
    w-=(w>>1)&0x5555555555555555ull;
    w=(w&0x3333333333333333ull)+((w>>2)&0x3333333333333333ull);
    return static_cast<std::uint32_t>((((w+(w>>4))&0x0F0F0F0F0F0F0F0Full)*0x0101010101010101ull)>>56);
}
bool Test(const Bits& b,std::size_t i) noexcept { return (b[i>>6]>>(i&63)&1u)!=0; }
void Set(Bits& b,std::size_t i) noexcept { b[i>>6]|=Word{1}<<(i&63); }

// Word w of `from` moved `by` cells up / down the order. What is asked for has cells in few words, so only those are worked out.
Word Up(const Bits& from,std::size_t w,std::size_t by) noexcept {
    const std::size_t q=by>>6;
    const unsigned r=by&63;
    if(w<q)return 0;
    return r==0 ? from[w-q] : from[w-q]<<r|(w>q ? from[w-q-1]>>(64-r) : 0);
}
Word Down(const Bits& from,std::size_t w,std::size_t by) noexcept {
    const std::size_t q=by>>6,n=from.size();
    const unsigned r=by&63;
    if(w+q>=n)return 0;
    return r==0 ? from[w+q] : from[w+q]>>r|(w+q+1<n ? from[w+q+1]<<(64-r) : 0);
}

// ---- The materials ----
// Of a cell that is always half a metre thick, so the densities are the thing's own spread over that: a 17 cm floor, a 12 cm
// brick wall. bears: in tens of kPa.
constexpr Strength kStrength[kMaterials]{
    //  density  bears  spans shield toughness
    {      0,       0,    0,     0,      1},      // none
    {     10,     100,    4,     4,     40},      // curtain
    {     60,     400,    6,    24,    300},      // masonry
    {     80,    3000,   14,    40,    800},      // slab: a column's load goes through the floor it meets
    {    140,    1500,   14,    64,   1200},      // concrete
    {    240,    3000,   16,    80,   2400},      // column
    {    140,     100,    3,    24,    200},      // rubble
    // A simple steel girder bridge is built over 25 to 50 m, 1/20 of that high (the Chubu Regional Bureau's road design manual,
    // table 5-III-1): half of 50 m to the nearer support, and as much bending in what sticks out 25 m from the only one. Over its
    // 2.5 m of height some 350 kg/m^2 of steel and 750 of deck and paving: 1.8 % of a section is steel, of 315 MPa.
    {     45,     560,   50,    48,   1200},      // girder
};
constexpr bool TableFits() noexcept {
    for(const Strength& s:kStrength)if(s.density>250 || s.shield>240 || s.toughness==0)return false;
    return true;
}
static_assert(TableFits(),"the load of kMostCells fits 32 bits (kPart), a shield Apply's arithmetic, a division by toughness");

constexpr int kTiers=3;
constexpr int TierOf(std::size_t m) noexcept {
    switch(static_cast<Material>(m)) {
    case Material::slab: case Material::concrete: case Material::column: case Material::girder: return 0;
    case Material::curtain: case Material::masonry: return 1;
    default: return 2;
    }
}
// Cells of this grid a material may span: Strength::spans are of 0.5 m.
int SpanOf(const Grid& g,std::size_t m) noexcept {
    const int side=std::max(g.cell.x,g.cell.z);
    return std::max(1,(2*kStrength[m].spans*kLeastCell+side)/(2*side));
}

// ---- What is held ----
struct Tier {
    std::vector<Bits> steps;                    // the cells at each step
    Bits before;                                // what the tiers before this one hold
    std::array<int,kMaterials> spans{};         // of its own materials; -1 another's
};
struct Held {
    std::size_t words=0,row=0,layer=0;          // cells to the next z, the next y
    Bits solid[kMaterials];                     // by material
    Bits anchors;                               // solid cells on ground that is there
    Bits firstX,lastX,firstZ,lastZ;             // the cells with no neighbour on that side, inverted
    Tier tiers[kTiers];
    Bits all;                                   // every held cell

    // Of word w, the members of a tier that may be stepped into sideways or downwards at `step`.
    Word Allowed(const Tier& tier,int step,std::size_t w) const noexcept {
        Word out=0;
        for(std::size_t m=1;m<kMaterials;++m)if(tier.spans[m]>=step)out|=solid[m][w];
        return out;
    }
};
// Every cell of `open` on top of one of `at` joins it, one pass from the bottom: a layer is done when the next one asks.
void Rise(Bits& at,const Bits& open,std::size_t layer) noexcept {
    for(std::size_t w=layer>>6;w<at.size();++w)if(open[w]!=0)for(;;) {     // again only for layers under 64 cells: there a word feeds itself
        const Word next=at[w]|(Up(at,w,layer)&open[w]);
        if(next==at[w])break;
        at[w]=next;
        if(layer>=64)break;
    }
}

void Read(const Grid& g,const std::vector<std::uint32_t>& lostGround,Held* h) {
    const std::size_t count=g.cells.size();
    h->words=(count+63)>>6;
    h->row=static_cast<std::size_t>(g.size.x);
    h->layer=h->row*static_cast<std::size_t>(g.size.z);
    for(std::size_t m=1;m<kMaterials;++m)h->solid[m].assign(h->words,0);
    h->anchors.assign(h->words,0);
    std::size_t i=0;
    const __m128i kind=_mm_set1_epi8(static_cast<char>(kMaterialBits)),anchor=_mm_set1_epi8(static_cast<char>(kAnchored)),zero=_mm_setzero_si128();
    for(;i+16<=count;i+=16) {
        const __m128i v=_mm_loadu_si128(reinterpret_cast<const __m128i*>(g.cells.data()+i)),m=_mm_and_si128(v,kind);
        const unsigned solid=~static_cast<unsigned>(_mm_movemask_epi8(_mm_cmpeq_epi8(m,zero)))&0xFFFFu;
        if(solid==0)continue;
        const unsigned shift=i&63;
        for(std::size_t k=1;k<kMaterials;++k)
            h->solid[k][i>>6]|=static_cast<Word>(static_cast<unsigned>(_mm_movemask_epi8(_mm_cmpeq_epi8(m,_mm_set1_epi8(static_cast<char>(k))))))<<shift;
        const unsigned free=static_cast<unsigned>(_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_and_si128(v,anchor),zero)));
        h->anchors[i>>6]|=static_cast<Word>(solid&~free&0xFFFFu)<<shift;
    }
    for(;i<count;++i)if(IsSolid(g.cells[i])) {
        const auto m=static_cast<std::size_t>(g.cells[i]&kMaterialBits);
        if(m<kMaterials)Set(h->solid[m],i);
        if(g.cells[i]&kAnchored)Set(h->anchors,i);
    }
    for(const std::uint32_t column:lostGround)if(column<h->layer)
        for(std::size_t c=column;c<count;c+=h->layer)h->anchors[c>>6]&=~(Word{1}<<(c&63));
    // The sides: a shift by one cell must not go round into the next row, nor by a row into the next layer.
    for(Bits* b:{&h->firstX,&h->lastX,&h->firstZ,&h->lastZ})b->assign(h->words,~Word{0});
    const auto clear=[](Bits& b,std::size_t c) noexcept { b[c>>6]&=~(Word{1}<<(c&63)); };
    for(std::size_t c=0;c<count;c+=h->row){clear(h->firstX,c);clear(h->lastX,c+h->row-1);}
    for(std::size_t c=0;c<count;c+=h->layer)for(std::size_t x=0;x<h->row;++x){clear(h->firstZ,c+x);clear(h->lastZ,c+h->layer-h->row+x);}
    for(int t=0;t<kTiers;++t)for(std::size_t m=0;m<kMaterials;++m)
        h->tiers[t].spans[m]=m!=0 && TierOf(m)==t ? SpanOf(g,m) : -1;
}

void Flood(Held* h) {
    h->all.assign(h->words,0);
    Bits open(h->words),sources;
    for(Tier& tier:h->tiers) {
        tier.before=h->all;
        for(std::size_t w=0;w<h->words;++w)open[w]=h->Allowed(tier,0,w);        // the tier's cells, less those reached
        Bits at(h->words);                      // on the ground, or on a tier before
        for(std::size_t w=0;w<h->words;++w)at[w]=open[w]==0 ? 0 : (h->anchors[w]|Up(tier.before,w,h->layer))&open[w];
        Rise(at,open,h->layer);
        sources=tier.before;                    // and beside or under one: a step
        for(int step=1;;++step) {
            Word left=0;
            for(std::size_t w=0;w<h->words;++w){open[w]&=~at[w];left|=open[w];h->all[w]|=at[w];sources[w]|=at[w];}
            tier.steps.push_back(std::move(at));
            if(left==0)break;
            at.assign(h->words,0);
            Word any=0;
            for(std::size_t w=0;w<h->words;++w)if(open[w]!=0) {
                const Word beside=(Up(sources,w,1)&h->firstX[w])|(Down(sources,w,1)&h->lastX[w])|(Up(sources,w,h->row)&h->firstZ[w])|
                                 (Down(sources,w,h->row)&h->lastZ[w])|Down(sources,w,h->layer);
                if(beside!=0)any|=at[w]=beside&open[w]&h->Allowed(tier,step,w);
            }
            if(any==0)break;
            Rise(at,open,h->layer);
            std::fill(sources.begin(),sources.end(),Word{0});
        }
    }
}

// ---- Load ----
constexpr std::uint32_t kPart=8;                // a load is in eighths of a density point: kMostCells x 250 x 8 < 2^32

struct Heavy { std::uint32_t cell,load,bears; };   // bears x health: load / bears says how far over
bool Worse(const Heavy& a,const Heavy& b) noexcept {
    const std::uint64_t x=static_cast<std::uint64_t>(a.load)*b.bears,y=static_cast<std::uint64_t>(b.load)*a.bears;
    return x!=y ? x>y : a.cell<b.cell;
}

void Weigh(const Grid& g,const Held& h,std::vector<std::uint32_t>* overloaded) {
    std::vector<std::uint32_t> load(g.cells.size(),0);
    std::vector<Heavy> heavy;
    // A cell's section gives when load/kPart x 10 kg/m^3 x its height x 9.81 m/s^2 > bears x 10 kPa x health/255:
    //   load x cell.y x 981 x 255 > bears x health x kPart x 1000 x 100 x 256.
    const std::uint64_t press=static_cast<std::uint64_t>(g.cell.y)*981*kWhole,give=static_cast<std::uint64_t>(kPart)*1000*100*kUnit;
    std::uint32_t whole[kMaterials]{};          // the load a whole cell takes
    for(std::size_t m=1;m<kMaterials;++m)
        whole[m]=static_cast<std::uint32_t>(std::min<std::uint64_t>(kStrength[m].bears*std::uint64_t{kWhole}*give/press,0xFFFFFFFFu));
    const auto down=[&](std::size_t i,std::uint32_t carried) {
        const auto m=static_cast<std::size_t>(g.cells[i]&kMaterialBits);
        if(g.health[i]==kWhole && carried<=whole[m])return;
        const std::uint32_t bears=static_cast<std::uint32_t>(kStrength[m].bears)*g.health[i];
        if(carried*press>bears*give)heavy.push_back({static_cast<std::uint32_t>(i),carried,std::max(bears,1u)});
    };
    Bits first;
    for(int t=kTiers-1;t>=0;--t) {
        const Tier& tier=h.tiers[t];
        for(int step=static_cast<int>(tier.steps.size())-1;step>=0;--step) {
            const Bits& now=tier.steps[static_cast<std::size_t>(step)];
            // Where a step's load goes sideways: the step before, and for the first the tiers before as well.
            const Bits* side=nullptr;
            if(step>1)side=&tier.steps[static_cast<std::size_t>(step)-1];
            else if(step==1) {
                first=tier.before;
                for(std::size_t w=0;w<h.words;++w)first[w]|=tier.steps[0][w];
                side=&first;
            }
            for(std::size_t w=h.words;w-->0;) {
                Word v=now[w];
                if(v==0)continue;
                Word below=0,ways[5]{};         // -x +x -z +z, hung from above
                if(step!=0) {
                    below=Up(now,w,h.layer);
                    const Word allowed=h.Allowed(tier,step,w);
                    ways[0]=Up(*side,w,1)&h.firstX[w]&allowed;
                    ways[1]=Down(*side,w,1)&h.lastX[w]&allowed;
                    ways[2]=Up(*side,w,h.row)&h.firstZ[w]&allowed;
                    ways[3]=Down(*side,w,h.row)&h.lastZ[w]&allowed;
                    ways[4]=Down(*side,w,h.layer)&allowed;
                }
                while(v!=0) {
                    const int bit=Highest(v);
                    const Word one=Word{1}<<bit;
                    v&=~one;
                    const std::size_t i=w*64+static_cast<std::size_t>(bit);
                    const std::uint32_t carried=load[i]+kStrength[g.cells[i]&kMaterialBits].density*kPart;
                    if(step==0) {               // straight down: the cell below, or the ground
                        if((h.anchors[w]&one)==0)load[i-h.layer]+=carried;
                        down(i,carried);
                        continue;
                    }
                    std::size_t ends[6];
                    std::uint32_t n=0;
                    if(below&one)ends[n++]=i-h.layer;
                    if(ways[0]&one)ends[n++]=i-1;
                    if(ways[1]&one)ends[n++]=i+1;
                    if(ways[2]&one)ends[n++]=i-h.row;
                    if(ways[3]&one)ends[n++]=i+h.row;
                    if(ways[4]&one)ends[n++]=i+h.layer;
                    if(n==0)continue;           // none: a held cell was reached from somewhere
                    const std::uint32_t each=carried/n,rest=carried%n;
                    for(std::uint32_t k=0;k<n;++k)load[ends[k]]+=each+(k<rest ? 1u : 0u);
                    if(below&one)down(i,each+(rest!=0 ? 1u : 0u));
                }
            }
        }
    }
    const std::size_t most=std::min<std::size_t>(heavy.size(),64);
    std::partial_sort(heavy.begin(),heavy.begin()+static_cast<std::ptrdiff_t>(most),heavy.end(),Worse);
    overloaded->reserve(most);
    for(std::size_t i=0;i<most;++i)overloaded->push_back(heavy[i].cell);
}

// ---- Connected lots ----
// `open` is used up. Lots in the order of their lowest cell, each lot's cells ascending.
std::vector<std::vector<std::uint32_t>> Lots(const Held& h,Bits open) {
    std::vector<std::vector<std::uint32_t>> out;
    const std::size_t count=h.words*64;
    Bits sorted;
    for(std::size_t first=0;first<h.words;++first)while(open[first]!=0) {
        std::vector<std::uint32_t> lot;
        const auto take=[&](std::size_t i) {
            open[i>>6]&=~(Word{1}<<(i&63));
            lot.push_back(static_cast<std::uint32_t>(i));
        };
        take(first*64+static_cast<std::size_t>(Lowest(open[first])));
        std::size_t low=lot[0],high=lot[0];
        for(std::size_t at=0;at<lot.size();++at) {
            const std::size_t i=lot[at];
            low=std::min(low,i);high=std::max(high,i);
            if(Test(h.firstX,i) && Test(open,i-1))take(i-1);
            if(Test(h.lastX,i) && Test(open,i+1))take(i+1);
            if(Test(h.firstZ,i) && Test(open,i-h.row))take(i-h.row);
            if(Test(h.lastZ,i) && Test(open,i+h.row))take(i+h.row);
            if(i>=h.layer && Test(open,i-h.layer))take(i-h.layer);
            if(i+h.layer<count && Test(open,i+h.layer))take(i+h.layer);
        }
        // Ascending: a lot that fills its range is read back from bits, a sparse one sorted.
        if(lot.size()*4<(high>>6)-(low>>6))std::sort(lot.begin(),lot.end());
        else {
            if(sorted.empty())sorted.assign(h.words,0);
            for(const std::uint32_t i:lot)Set(sorted,i);
            std::size_t n=0;
            for(std::size_t w=low>>6;w<=high>>6;++w) {
                for(Word v=sorted[w];v!=0;v&=v-1)lot[n++]=static_cast<std::uint32_t>(w*64+static_cast<std::size_t>(Lowest(v)));
                sorted[w]=0;
            }
        }
        out.push_back(std::move(lot));
    }
    return out;
}

// ---- Rubble ----
struct Placed { std::uint32_t index;Int3 at;bool anchored; };
constexpr std::int32_t kAside=4;                // cells one without room goes to the side
constexpr std::int32_t kByAnchor=2;             // cells: that near to one on the ground the ground is in the same row

// By column (x + z * size.x): whether it has its ground.
std::vector<std::uint8_t> Grounded(const Grid& g,const std::vector<std::uint32_t>& lostGround) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(g.size.x)*static_cast<std::size_t>(g.size.z),1);
    for(const std::uint32_t column:lostGround)if(column<out.size())out[column]=0;
    return out;
}

// Where a body's cells come to lie as rubble: turned by the pose, each into the cell its centre falls in, taken if that is
// empty and if the rubble there is held. What holds the body is the building, if any cell of it lies right on a held one, and
// else the ground, in the row the host says it is in. Its lowest cells tell nothing: a slab on a floor has them out past the
// floor's edge as often as not, and an anchor there would hold rubble in the air for good.
// `more`: also those that found no room so, each at the nearest place there is (voxel_core.h Settle).
std::vector<Placed> Lay(const Grid& standing,const Grid& body,const PackedPose& pose,const std::vector<std::uint32_t>& lostGround,std::int32_t ground,bool more) {
    std::vector<Placed> out;
    if(!detail::Usable(standing) || !detail::Usable(body))return out;
    const std::int64_t x=pose.rotation[0],y=pose.rotation[1],z=pose.rotation[2],w=pose.rotation[3];
    const std::int64_t norm=x*x+y*y+z*z+w*w;    // below 2^32
    if(norm==0)return out;
    const std::int64_t turn[3][3]{{w*w+x*x-y*y-z*z,2*(x*y-w*z),2*(x*z+w*y)},
                                  {2*(x*y+w*z),w*w-x*x+y*y-z*z,2*(y*z-w*x)},
                                  {2*(x*z-w*y),2*(y*z+w*x),w*w-x*x-y*y+z*z}};
    const std::int64_t shift[3]{static_cast<std::int64_t>(pose.position.x)-standing.origin.x,
                                static_cast<std::int64_t>(pose.position.y)-standing.origin.y,
                                static_cast<std::int64_t>(pose.position.z)-standing.origin.z};
    const std::int64_t origin[3]{body.origin.x,body.origin.y,body.origin.z};
    constexpr std::int64_t kMost=std::int64_t{1}<<25;       // 128 km, doubled lengths below 2^27: no product leaves 63 bits
    for(int a=0;a<3;++a)if(shift[a]>kMost || shift[a]<-kMost || origin[a]>kMost || origin[a]<-kMost)return out;
    const std::int64_t side[3]{standing.cell.x,standing.cell.y,standing.cell.z};
    const std::int32_t size[3]{standing.size.x,standing.size.y,standing.size.z};
    std::vector<Int3> homeless;                 // in the body's order
    std::size_t i=0;
    for(std::int32_t cy=0;cy<body.size.y;++cy)for(std::int32_t cz=0;cz<body.size.z;++cz)for(std::int32_t cx=0;cx<body.size.x;++cx,++i) {
        if(!IsSolid(body.cells[i]))continue;
        const std::int64_t p[3]{2*origin[0]+static_cast<std::int64_t>(2*cx+1)*body.cell.x,2*origin[1]+static_cast<std::int64_t>(2*cy+1)*body.cell.y,
                                2*origin[2]+static_cast<std::int64_t>(2*cz+1)*body.cell.z};
        std::int32_t at[3];
        bool in=true;
        for(int a=0;a<3 && in;++a) {
            const std::int64_t c=detail::FloorDiv(turn[a][0]*p[0]+turn[a][1]*p[1]+turn[a][2]*p[2]+2*shift[a]*norm,2*side[a]*norm);
            in=c>=0 && c<size[a];
            at[a]=in ? static_cast<std::int32_t>(c) : 0;
        }
        if(!in)continue;
        const std::size_t to=standing.Index(at[0],at[1],at[2]);
        if(!IsSolid(standing.cells[to]))out.push_back({static_cast<std::uint32_t>(to),{at[0],at[1],at[2]},false});
        else if(more)homeless.push_back({at[0],at[1],at[2]});
    }
    if(out.empty())return out;
    std::sort(out.begin(),out.end(),[](const Placed& a,const Placed& b) noexcept { return a.index<b.index; });
    if(more)for(std::size_t k=1;k<out.size();++k)if(out[k].index==out[k-1].index)homeless.push_back(out[k].at);
    out.erase(std::unique(out.begin(),out.end(),[](const Placed& a,const Placed& b) noexcept { return a.index==b.index; }),out.end());

    const std::size_t layer=static_cast<std::size_t>(standing.size.x)*static_cast<std::size_t>(standing.size.z);
    const auto under=[&](const Placed& p) noexcept { return p.at.y>0 && IsSolid(standing.cells[p.index-layer]); };
    bool onBuilding=false;
    if(std::any_of(out.begin(),out.end(),under)) {
        Held alone;                             // the building without it
        Read(standing,lostGround,&alone);
        Flood(&alone);
        onBuilding=std::any_of(out.begin(),out.end(),[&](const Placed& p) noexcept { return p.at.y>0 && Test(alone.all,p.index-layer); });
    }
    const std::vector<std::uint8_t> grounded=Grounded(standing,lostGround);
    if(!onBuilding) {
        for(Placed& p:out)p.anchored=p.at.y==ground && !under(p) && grounded[p.index%layer]!=0;
    }
    Grid with;                                  // the building with all of it in
    with.size=standing.size;with.cell=standing.cell;with.cells=standing.cells;
    for(const Placed& p:out)with.cells[p.index]=RubbleIn(with.cells[p.index],p.anchored);
    Held held;
    Read(with,lostGround,&held);
    Flood(&held);
    if(more)for(const Placed& p:out)if(!Test(held.all,p.index)) {
        with.cells[p.index]=standing.cells[p.index];
        homeless.push_back(p.at);
    }
    out.erase(std::remove_if(out.begin(),out.end(),[&](const Placed& p) { return !Test(held.all,p.index); }),out.end());
    if(out.empty())return out;
    // The ground's row is the ground's where the body lies on it, and on a slope is that no more some metres on: by those it stands on alone.
    std::vector<std::uint8_t> earth(layer,0);
    if(more)for(const Placed& p:out)if(p.anchored)
        for(std::int32_t dz=-kByAnchor;dz<=kByAnchor;++dz)for(std::int32_t dx=-kByAnchor;dx<=kByAnchor;++dx)
            if(standing.Inside(p.at.x+dx,0,p.at.z+dz) && grounded[standing.Index(p.at.x+dx,0,p.at.z+dz)]!=0)earth[standing.Index(p.at.x+dx,0,p.at.z+dz)]=1;
    // Right on what is held, or on the ground itself: such a cell is held by the same rules, and nothing it takes is another's.
    enum class Room { none,air,held,ground };
    const auto room=[&](std::int32_t cx,std::int32_t cy,std::int32_t cz) {
        if(!standing.Inside(cx,cy,cz))return Room::none;
        const std::size_t c=standing.Index(cx,cy,cz);
        if(IsSolid(with.cells[c]))return Room::none;
        if(cy>0 && IsSolid(with.cells[c-layer]))return Test(held.all,c-layer) ? Room::held : Room::none;
        return cy==ground && earth[c%layer]!=0 ? Room::ground : cy>0 ? Room::air : Room::none;
    };
    const auto put=[&](std::int32_t cx,std::int32_t cy,std::int32_t cz,bool anchored) {
        const std::size_t c=standing.Index(cx,cy,cz);
        with.cells[c]=RubbleIn(with.cells[c],anchored);
        Set(held.all,c);
        out.push_back({static_cast<std::uint32_t>(c),{cx,cy,cz},anchored});
    };
    // Where it has the least way to: a cell aside or down is one, a cell up two, so that a heap grows broad and no pole. In each column
    // up its own rubble, never through the building, or down to what holds it. The first of equals.
    const auto home=[&](const Int3& p) {
        Int3 best{};
        std::int32_t least=0;
        bool onEarth=false;
        for(std::int32_t dz=-kAside;dz<=kAside;++dz)for(std::int32_t dx=-kAside;dx<=kAside;++dx) {
            const std::int32_t cx=p.x+dx,cz=p.z+dz,aside=(dx<0 ? -dx : dx)+(dz<0 ? -dz : dz);
            if(!standing.Inside(cx,p.y,cz) || (least!=0 && aside>=least))continue;
            const auto rubble=[&](std::int32_t y) { return standing.Inside(cx,y,cz) && IsSolid(with.At(cx,y,cz)) && MaterialOf(with.At(cx,y,cz))==Material::rubble; };
            std::int32_t cy=p.y;
            if(cy==ground-1 && earth[standing.Index(cx,0,cz)]!=0)cy=ground;      // half in the earth
            if(rubble(cy))while(rubble(cy))++cy;
            else while(cy>0 && room(cx,cy,cz)==Room::air)--cy;
            const Room r=room(cx,cy,cz);
            const std::int32_t way=1+aside+(cy>p.y ? 2*(cy-p.y) : p.y-cy);
            if((r!=Room::held && r!=Room::ground) || (least!=0 && way>=least))continue;
            best={cx,cy,cz};least=way;onEarth=r==Room::ground;
        }
        if(least!=0)put(best.x,best.y,best.z,onEarth);
        return least!=0;
    };
    // Again while one finds a place: what lies there now is what the next can lie on.
    for(std::size_t was=homeless.size()+1;homeless.size()<was;) {
        was=homeless.size();
        std::size_t left=0;
        for(const Int3 p:homeless)if(!home(p))homeless[left++]=p;
        homeless.resize(left);
    }
    std::sort(out.begin(),out.end(),[](const Placed& a,const Placed& b) noexcept { return a.index<b.index; });
    return out;
}

}  // namespace

const Strength& StrengthOf(Material m) noexcept {
    const auto i=static_cast<std::size_t>(m);
    return kStrength[i<kMaterials ? i : 0];
}

Solved Solve(const Grid& grid,const std::vector<std::uint32_t>& lostGround) {
    Solved out;
    if(!detail::Usable(grid))return out;
    Held held;
    Read(grid,lostGround,&held);
    Flood(&held);
    Bits loose(held.words,0);
    Word any=0;
    for(std::size_t w=0;w<held.words;++w) {
        for(std::size_t m=1;m<kMaterials;++m)loose[w]|=held.solid[m][w];
        loose[w]&=~held.all[w];
        any|=loose[w];
        out.standing+=Count(held.all[w]);
    }
    if(any!=0)out.falling=Lots(held,std::move(loose));
    Weigh(grid,held,&out.overloaded);
    return out;
}

std::vector<std::vector<std::uint32_t>> Split(const Grid& grid) {
    if(!detail::Usable(grid))return {};
    Held held;
    Read(grid,{},&held);
    Bits solid(held.words,0);
    for(std::size_t m=1;m<kMaterials;++m)for(std::size_t w=0;w<held.words;++w)solid[w]|=held.solid[m][w];
    return Lots(held,std::move(solid));
}

Grid Extract(Grid& from,const std::vector<std::uint32_t>& cells,Dirty* dirty) {
    Grid out;
    ++from.version;
    if(!detail::Usable(from))return out;
    const auto place=[&](std::uint32_t i) noexcept -> Int3 {
        const auto x=static_cast<std::uint32_t>(from.size.x),z=static_cast<std::uint32_t>(from.size.z);
        return {static_cast<std::int32_t>(i%x),static_cast<std::int32_t>(i/(x*z)),static_cast<std::int32_t>(i/x%z)};
    };
    Int3 low=from.size,high{-1,-1,-1};
    for(const std::uint32_t i:cells)if(i<from.cells.size() && IsSolid(from.cells[i])) {
        const Int3 p=place(i);
        low={std::min(low.x,p.x),std::min(low.y,p.y),std::min(low.z,p.z)};
        high={std::max(high.x,p.x),std::max(high.y,p.y),std::max(high.z,p.z)};
    }
    if(high.x<0)return out;
    // A cell round it. Of a body as wide as a grid at its limit the margin would not fit (kMostCells): it does without, and past
    // the edge reads as outside either way.
    Int3 size{high.x-low.x+3,high.y-low.y+3,high.z-low.z+3};
    std::int32_t margin=1;
    if(CellCount(size)==0){size={size.x-2,size.y-2,size.z-2};margin=0;}
    low={low.x-margin,low.y-margin,low.z-margin};
    out.size=size;
    out.cell=from.cell;
    out.origin={from.origin.x+low.x*from.cell.x,from.origin.y+low.y*from.cell.y,from.origin.z+low.z*from.cell.z};
    out.version=1;
    if(from.formsHash!=0) {
        out.formsHash=from.formsHash;
        out.formsAt={from.formsAt.x+low.x,from.formsAt.y+low.y,from.formsAt.z+low.z};
        out.forms=from.forms;
    }
    out.cells.resize(CellCount(size));
    out.health.assign(out.cells.size(),0);
    // The empty cells keep what they were; what stays behind is gone from there as if it had been dug out.
    std::size_t to=0;
    for(std::int32_t y=0;y<size.y;++y)for(std::int32_t z=0;z<size.z;++z)for(std::int32_t x=0;x<size.x;++x,++to) {
        const Cell c=from.At(low.x+x,low.y+y,low.z+z);
        out.cells[to]=IsSolid(c) ? Emptied(c) : c;
    }
    detail::Marks marks(from,dirty);
    for(const std::uint32_t i:cells)if(i<from.cells.size() && IsSolid(from.cells[i])) {
        const Int3 p=place(i);
        const std::size_t n=out.Index(p.x-low.x,p.y-low.y,p.z-low.z);
        out.cells[n]=static_cast<Cell>(from.cells[i]&~kAnchored);
        out.health[n]=from.health[i];
        from.cells[i]=Emptied(from.cells[i]);
        from.health[i]=0;
        marks.Add(p.x,p.y,p.z);
    }
    marks.Finish();
    return out;
}

std::uint32_t Fits(const Grid& standing,const Grid& body,const PackedPose& at,const std::vector<std::uint32_t>& lostGround,
                   std::int32_t ground) {
    return static_cast<std::uint32_t>(Lay(standing,body,at,lostGround,ground,false).size());
}
std::uint32_t Stays(const Grid& standing,const Grid& body,const PackedPose& at,const std::vector<std::uint32_t>& lostGround,
                    std::int32_t ground) {
    return static_cast<std::uint32_t>(Lay(standing,body,at,lostGround,ground,true).size());
}

std::uint32_t Settle(Grid& standing,const Grid& body,const PackedPose& at,const std::vector<std::uint32_t>& lostGround,
                     std::int32_t ground,Dirty* dirty) {
    const std::vector<Placed> cells=Lay(standing,body,at,lostGround,ground,true);
    if(!cells.empty()) {
        detail::Marks marks(standing,dirty);
        for(const Placed& p:cells) {
            standing.cells[p.index]=RubbleIn(standing.cells[p.index],p.anchored);
            standing.health[p.index]=kWhole;
            marks.Add(p.at.x,p.at.y,p.at.z);
        }
        marks.Finish();
    }
    ++standing.version;
    return static_cast<std::uint32_t>(cells.size());
}

std::uint32_t Drop(Grid& standing,const std::vector<std::uint32_t>& cells,const std::vector<std::uint32_t>& lostGround,
                   std::int32_t ground,Dirty* dirty) {
    ++standing.version;
    if(!detail::Usable(standing))return 0;
    const auto row=static_cast<std::uint32_t>(standing.size.x),layer=row*static_cast<std::uint32_t>(standing.size.z);
    detail::Marks marks(standing,dirty);
    struct Column { std::uint32_t column,lowest,count; };
    std::vector<Column> columns;
    std::vector<std::uint32_t> gone;
    for(const std::uint32_t i:cells)if(i<standing.cells.size() && IsSolid(standing.cells[i])) {
        standing.cells[i]=Emptied(standing.cells[i]);
        standing.health[i]=0;
        gone.push_back(i);
        marks.Add(static_cast<std::int32_t>(i%row),static_cast<std::int32_t>(i/layer),static_cast<std::int32_t>(i/row%standing.size.z));
    }
    std::sort(gone.begin(),gone.end(),[layer](std::uint32_t a,std::uint32_t b) noexcept {
        return a%layer!=b%layer ? a%layer<b%layer : a<b;
    });
    for(const std::uint32_t i:gone) {
        if(columns.empty() || columns.back().column!=i%layer)columns.push_back({i%layer,i/layer,0});
        ++columns.back().count;
    }
    const std::vector<std::uint8_t> grounded=Grounded(standing,lostGround);
    std::uint32_t placed=0,thirds=0;            // thirds carried from a column to the next: a floor one cell thick leaves a third too
    for(const Column& c:columns) {
        std::uint32_t y=c.lowest;
        const auto solid=[&] { return y>0 && IsSolid(standing.cells[c.column+(y-1)*layer]); };
        const auto earth=[&] { return static_cast<std::int32_t>(y)==ground && grounded[c.column]!=0; };
        while(y>0 && !solid() && !earth())--y;
        bool anchored=!solid();
        if(anchored && !earth())continue;       // nothing under it
        thirds+=c.count;
        for(;thirds>=3 && y<static_cast<std::uint32_t>(standing.size.y) && !IsSolid(standing.cells[c.column+y*layer]);++y,thirds-=3) {
            const std::uint32_t i=c.column+y*layer;
            standing.cells[i]=RubbleIn(standing.cells[i],anchored);
            standing.health[i]=kWhole;
            anchored=false;                     // the rest lies on the first
            marks.Add(static_cast<std::int32_t>(c.column%row),static_cast<std::int32_t>(y),static_cast<std::int32_t>(c.column/row));
            ++placed;
        }
    }
    marks.Finish();
    return placed;
}

Mass MassOf(const Grid& grid) noexcept {
    Mass out;
    if(!detail::Usable(grid) || !grid.Formed())return out;
    // Whole number sums over the cells' indexes, so the result does not hang on an order of addition.
    std::int64_t sum=0,first[3]{},second[6]{};  // xx yy zz xy xz yz
    // The cells with a form apart, a part at a time in the cells' order: the same sums on every machine.
    const double side[3]{grid.cell.x/256.0,grid.cell.y/256.0,grid.cell.z/256.0},origin[3]{grid.origin.x/256.0,grid.origin.y/256.0,grid.origin.z/256.0};
    double moment[3]{},spread[6]{};             // about the grid's origin
    const auto parts=[&](std::int32_t form,const Int3& at,std::int64_t density) noexcept {
        const double corner[3]{at.x*side[0],at.y*side[1],at.z*side[2]};
        const std::size_t f=static_cast<std::size_t>(form);
        for(std::uint32_t k=grid.forms->first[f];k<grid.forms->first[f+1];++k) {
            const Part& part=grid.forms->parts[k];
            double wide[3],mid[3];
            for(int a=0;a<3;++a) {
                wide[a]=(part.high[a]-part.low[a])/256.0;
                mid[a]=corner[a]+(part.high[a]+part.low[a])/512.0;
            }
            const double kg=10.0*static_cast<double>(density)*wide[0]*wide[1]*wide[2];
            out.kg+=kg;
            for(int a=0;a<3;++a){moment[a]+=kg*mid[a];spread[a]+=kg*(mid[a]*mid[a]+wide[a]*wide[a]/12.0);}
            spread[3]+=kg*mid[0]*mid[1];spread[4]+=kg*mid[0]*mid[2];spread[5]+=kg*mid[1]*mid[2];
        }
        for(std::uint32_t k=grid.forms->firstStand[f];k<grid.forms->firstStand[f+1];++k) {      // a prism on three corners at a time
            const Stand& stand=grid.forms->stands[k];
            const Plate& plate=grid.forms->plates[stand.plate];
            const std::size_t axis=plate.axis,u=(axis+1)%3,v=(axis+2)%3;
            const double deep=plate.depth/256.0;
            const auto place=[&](std::size_t c,std::size_t a) noexcept { return corner[a]+(stand.at[a]+plate.at[c][a])/256.0; };
            for(std::size_t c=2;c<plate.corners;++c) {
                const std::size_t of[3]{0,c-1,c};
                const double twice=(place(of[1],u)-place(0,u))*(place(c,v)-place(0,v))-(place(of[1],v)-place(0,v))*(place(c,u)-place(0,u));
                const double kg=10.0*static_cast<double>(density)*0.5*(twice<0 ? -twice : twice)*(deep<0 ? -deep : deep);
                double all[3]{};
                for(int a=0;a<3;++a)for(const std::size_t o:of)all[a]+=place(o,static_cast<std::size_t>(a));
                const auto both=[&](std::size_t a,std::size_t b) noexcept {     // the mean of a times b
                    double sum=all[a]*all[b];
                    for(const std::size_t o:of)sum+=place(o,a)*place(o,b);
                    const double da=a==axis ? deep : 0,db=b==axis ? deep : 0;
                    return sum/12.0+(all[a]*db+all[b]*da)/6.0+da*db/3.0;
                };
                out.kg+=kg;
                for(std::size_t a=0;a<3;++a){moment[a]+=kg*(all[a]/3.0+(a==axis ? deep/2 : 0));spread[a]+=kg*both(a,a);}
                spread[3]+=kg*both(0,1);spread[4]+=kg*both(0,2);spread[5]+=kg*both(1,2);
            }
        }
    };
    std::size_t i=0;
    for(std::int64_t y=0;y<grid.size.y;++y)for(std::int64_t z=0;z<grid.size.z;++z)for(std::int64_t x=0;x<grid.size.x;++x,++i) {
        if(!IsSolid(grid.cells[i]))continue;
        const std::int64_t d=StrengthOf(MaterialOf(grid.cells[i])).density;
        const Int3 at{static_cast<std::int32_t>(x),static_cast<std::int32_t>(y),static_cast<std::int32_t>(z)};
        if(const std::int32_t form=detail::FormOf(grid,at,grid.cells[i]);form>=0){parts(form,at,d);continue;}
        sum+=d;
        first[0]+=d*x;first[1]+=d*y;first[2]+=d*z;
        second[0]+=d*x*x;second[1]+=d*y*y;second[2]+=d*z*z;
        second[3]+=d*x*y;second[4]+=d*x*z;second[5]+=d*y*z;
    }
    if(sum!=0) {
        const double point=10.0*side[0]*side[1]*side[2],all=static_cast<double>(sum);
        const auto about=[&](int s2,int a,int b) noexcept {     // sum d (a+1/2)(b+1/2)
            return (static_cast<double>(second[s2])+0.5*static_cast<double>(first[a]+first[b])+0.25*all)*side[a]*side[b]*point;
        };
        out.kg+=all*point;
        for(int a=0;a<3;++a) {
            moment[a]+=(static_cast<double>(first[a])+0.5*all)*side[a]*point;
            spread[a]+=about(a,a,a)+all*point*side[a]*side[a]/12.0;     // a cell is a box, not a point
        }
        spread[3]+=about(3,0,1);spread[4]+=about(4,0,2);spread[5]+=about(5,1,2);
    }
    if(!(out.kg>0))return out;
    double mean[3],about[3];
    for(int a=0;a<3;++a) {
        mean[a]=moment[a]/out.kg;
        out.centre[a]=origin[a]+mean[a];
        about[a]=spread[a]-out.kg*mean[a]*mean[a];
    }
    out.inertia[0]=about[1]+about[2];
    out.inertia[1]=about[0]+about[2];
    out.inertia[2]=about[0]+about[1];
    out.inertia[3]=-(spread[3]-out.kg*mean[0]*mean[1]);
    out.inertia[4]=-(spread[4]-out.kg*mean[0]*mean[2]);
    out.inertia[5]=-(spread[5]-out.kg*mean[1]*mean[2]);
    return out;
}

}  // namespace crew::voxel
