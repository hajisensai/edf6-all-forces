// Voxel buildings: a chunk's solid cells as boxes, whole and by their forms (voxel_core.h Boxes, Solids; 
// docs/plan-2026-12-22-voxel-buildings.md §6).
#include "voxel_core.h"
#include "voxel_core_detail.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <array>
#include <cstdint>
#include <emmintrin.h>
#include <intrin.h>

namespace crew::voxel {
namespace {

using Rows=std::uint16_t[kChunk][kChunk];       // a row along x as 16 bits, by y and z

// The chunk's solid cells; its low cell. False: no such chunk.
bool Read(const Grid& grid,ChunkId chunk,Rows& rows,Int3* from) noexcept {
    if(!detail::Usable(grid))return false;
    const Int3 chunks=grid.Chunks(),at=ChunkAt(chunks,chunk);
    if(at.x>=chunks.x || at.y>=chunks.y || at.z>=chunks.z || at.x<0 || at.y<0 || at.z<0)return false;
    const Int3 low{at.x*kChunk,at.y*kChunk,at.z*kChunk};
    const std::int32_t nx=std::min(kChunk,grid.size.x-low.x),ny=std::min(kChunk,grid.size.y-low.y),nz=std::min(kChunk,grid.size.z-low.z);
    for(std::int32_t y=0;y<ny;++y)for(std::int32_t z=0;z<nz;++z) {
        const Cell* row=grid.cells.data()+grid.Index(low.x,low.y+y,low.z+z);
        unsigned bits=0;
        if(nx==kChunk) {
            const __m128i v=_mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(row)),_mm_set1_epi8(static_cast<char>(kMaterialBits)));
            bits=~static_cast<unsigned>(_mm_movemask_epi8(_mm_cmpeq_epi8(v,_mm_setzero_si128())))&0xFFFFu;
        } else for(std::int32_t x=0;x<nx;++x)if(IsSolid(row[x]))bits|=1u<<x;
        rows[y][z]=static_cast<std::uint16_t>(bits);
    }
    *from=low;
    return true;
}

// What is left in the rows, box by box.
template<class Take> void Cover(Rows& rows,const Take& take) {
    // The lowest run left, as far along z as each next row has all of it, then along y as far as every one of those rows has.
    // What a box takes is cleared, so the boxes are disjoint; the loop ends when nothing is left, so none is missed.
    for(std::int32_t y=0;y<kChunk;++y)for(std::int32_t z=0;z<kChunk;++z)while(rows[y][z]!=0) {
        unsigned long x=0,length=0;
        _BitScanForward(&x,rows[y][z]);
        _BitScanForward(&length,~(static_cast<unsigned long>(rows[y][z])>>x));
        const unsigned run=((1u<<length)-1u)<<x;
        std::int32_t dz=1,dy=1;
        while(z+dz<kChunk && (rows[y][z+dz]&run)==run)++dz;
        const auto layer=[&](std::int32_t up) noexcept {
            for(std::int32_t i=0;i<dz;++i)if((rows[up][z+i]&run)!=run)return false;
            return true;
        };
        while(y+dy<kChunk && layer(y+dy))++dy;
        for(std::int32_t j=0;j<dy;++j)for(std::int32_t i=0;i<dz;++i)rows[y+j][z+i]=static_cast<std::uint16_t>(rows[y+j][z+i]&~run);
        Box box;
        box.low[0]=static_cast<std::uint8_t>(x);box.low[1]=static_cast<std::uint8_t>(y);box.low[2]=static_cast<std::uint8_t>(z);
        box.size[0]=static_cast<std::uint8_t>(length);box.size[1]=static_cast<std::uint8_t>(dy);box.size[2]=static_cast<std::uint8_t>(dz);
        take(box);
    }
}

using Six=std::array<std::int32_t,6>;           // low x y z, high x y z

// Boxes that lie flush along an axis, as one.
void Join(std::vector<Six>& boxes,std::size_t axis) {
    const std::size_t a=axis,b=(axis+1)%3,c=(axis+2)%3;
    std::sort(boxes.begin(),boxes.end(),[&](const Six& p,const Six& q) noexcept {
        for(const std::size_t k:{b,b+3,c,c+3})if(p[k]!=q[k])return p[k]<q[k];
        return p[a]!=q[a] ? p[a]<q[a] : p[a+3]<q[a+3];
    });
    std::size_t kept=0;
    for(std::size_t i=1;i<boxes.size();++i) {
        Six& last=boxes[kept];
        const Six& next=boxes[i];
        if(last[b]==next[b] && last[b+3]==next[b+3] && last[c]==next[c] && last[c+3]==next[c+3] && next[a]<=last[a+3])
            last[a+3]=std::max(last[a+3],next[a+3]);
        else boxes[++kept]=next;
    }
    if(!boxes.empty())boxes.resize(kept+1);
}

}  // namespace

void Boxes(const Grid& grid,ChunkId chunk,std::vector<Box>& out) {
    out.clear();
    Rows rows{};
    Int3 low;
    if(Read(grid,chunk,rows,&low))Cover(rows,[&](const Box& box) { out.push_back(box); });
}

bool Solids(const Grid& grid,ChunkId chunk,Pieces& out) {
    out.bricks.clear();
    out.slabs.clear();
    if(!grid.Formed())return false;
    Rows rows{};
    Int3 low;
    if(!Read(grid,chunk,rows,&low))return false;
    const std::int32_t cell[3]{grid.cell.x,grid.cell.y,grid.cell.z};
    const auto add=[&](std::vector<Six>& to,const std::int32_t (&at)[3],const auto& from,const auto& till) {
        Six six;
        for(std::size_t a=0;a<3;++a){six[a]=at[a]+from[a];six[a+3]=at[a]+till[a];}
        to.push_back(six);
    };
    std::vector<Six> boxes;
    const Int3 o=grid.origin;
    if(grid.formsHash!=0)for(std::int32_t y=0;y<kChunk;++y)for(std::int32_t z=0;z<kChunk;++z)for(unsigned left=rows[y][z];left!=0;left&=left-1) {
        unsigned long x=0;
        _BitScanForward(&x,left);
        const Int3 p{low.x+static_cast<std::int32_t>(x),low.y+y,low.z+z};
        const std::int32_t form=detail::FormOf(grid,p,grid.cells[grid.Index(p.x,p.y,p.z)]);
        if(form<0)continue;
        rows[y][z]=static_cast<std::uint16_t>(rows[y][z]&~(1u<<x));
        const Forms& f=*grid.forms;
        const std::int32_t at[3]{p.x*cell[0],p.y*cell[1],p.z*cell[2]};
        for(std::uint32_t k=f.first[static_cast<std::size_t>(form)];k<f.first[static_cast<std::size_t>(form)+1];++k)add(boxes,at,f.parts[k].low,f.parts[k].high);
        for(std::uint32_t k=f.firstStand[static_cast<std::size_t>(form)];k<f.firstStand[static_cast<std::size_t>(form)+1];++k) {
            const Stand& stand=f.stands[k];
            out.slabs.push_back({stand.plate,{o.x+at[0]+stand.at[0],o.y+at[1]+stand.at[1],o.z+at[2]+stand.at[2]}});
        }
    }
    const bool some=!boxes.empty();
    Cover(rows,[&](const Box& box) {
        std::int32_t at[3]{low.x*cell[0],low.y*cell[1],low.z*cell[2]},from[3],till[3];
        for(int a=0;a<3;++a){from[a]=box.low[a]*cell[a];till[a]=from[a]+box.size[a]*cell[a];}
        add(boxes,at,from,till);
    });
    if(some)for(const std::size_t axis:{std::size_t{0},std::size_t{2},std::size_t{1},std::size_t{0},std::size_t{2}})Join(boxes,axis);
    out.bricks.reserve(boxes.size());
    for(const Six& s:boxes)out.bricks.push_back({{o.x+s[0],o.y+s[1],o.z+s[2]},{o.x+s[3],o.y+s[4],o.z+s[5]}});
    return true;
}

bool Lean(const Plate& plate,Leaning* out) noexcept {
    if(plate.corners!=4)return false;
    float side[2][3],length[2],normal[3];
    for(std::size_t a=0;a<3;++a) {
        side[0][a]=static_cast<float>(plate.at[1][a]-plate.at[0][a]);
        side[1][a]=static_cast<float>(plate.at[3][a]-plate.at[0][a]);
        if(std::abs(plate.at[0][a]+plate.at[2][a]-plate.at[1][a]-plate.at[3][a])>2)return false;    // rounding
    }
    const auto dot=[](const float* p,const float* q) noexcept { return p[0]*q[0]+p[1]*q[1]+p[2]*q[2]; };
    for(int k=0;k<2;++k)length[k]=std::sqrt(dot(side[k],side[k]));
    if(!(length[0]>0) || !(length[1]>0) || std::fabs(dot(side[0],side[1]))>2*std::max(length[0],length[1]))return false;
    for(std::size_t a=0;a<3;++a)side[0][a]/=length[0];
    const float off=dot(side[0],side[1]);
    for(std::size_t a=0;a<3;++a)side[1][a]-=off*side[0][a];
    const float across=std::sqrt(dot(side[1],side[1]));
    for(std::size_t a=0;a<3;++a)side[1][a]/=across;
    for(std::size_t a=0;a<3;++a)normal[a]=side[0][(a+1)%3]*side[1][(a+2)%3]-side[0][(a+2)%3]*side[1][(a+1)%3];
    const float deep=normal[plate.axis]*static_cast<float>(plate.depth);        // along the normal, to the matter's side
    for(std::size_t a=0;a<3;++a) {
        out->axes[0][a]=side[0][a];out->axes[1][a]=side[1][a];out->axes[2][a]=normal[a];
        out->middle[a]=static_cast<float>(plate.at[0][a]+plate.at[1][a]+plate.at[2][a]+plate.at[3][a])/4+normal[a]*deep/2;
    }
    out->half[0]=length[0]/2;out->half[1]=across/2;out->half[2]=std::fabs(deep)/2;
    return true;
}

}  // namespace crew::voxel
