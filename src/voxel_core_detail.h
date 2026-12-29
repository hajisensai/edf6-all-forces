// Voxel buildings, what the four files of the core share and nobody else needs (voxel_carve.cpp, voxel_structure.cpp,
// voxel_boxes.cpp, voxel_codec.cpp): integer helpers and the marks of the changed chunks. Not an interface.
#pragma once
#include "voxel_core.h"
#include <algorithm>
#include <cstdint>
#include <vector>

namespace crew::voxel::detail {

// A grid the core may walk: its arrays are as long as its size says, its cells have a length.
inline bool Usable(const Grid& g) noexcept {
    const std::uint32_t count=CellCount(g.size);
    return count!=0 && g.cells.size()==count && g.health.size()==count && g.cell.x>0 && g.cell.y>0 && g.cell.z>0;
}

// The form of a cell at `at`, or -1: whole. (Rubble lies in a cell that may have had one.)
inline std::int32_t FormOf(const Grid& g,Int3 at,Cell cell) noexcept {
    if(g.formsHash==0 || MaterialOf(cell)==Material::rubble)return -1;
    return g.forms->Of({at.x+g.formsAt.x,at.y+g.formsAt.y,at.z+g.formsAt.z});
}

constexpr std::int64_t FloorDiv(std::int64_t a,std::int64_t b) noexcept {   // b > 0
    const std::int64_t q=a/b;
    return a%b<0 ? q-1 : q;
}

// A cell's own random number for an event: no generator state, so the order the cells are visited in does not matter.
constexpr std::uint32_t HashCell(std::uint32_t seed,std::int32_t x,std::int32_t y,std::int32_t z) noexcept {
    std::uint64_t h=seed;
    h=(h^static_cast<std::uint32_t>(x))*0x9E3779B97F4A7C15ull;h^=h>>32;
    h=(h^static_cast<std::uint32_t>(y))*0xBF58476D1CE4E5B9ull;h^=h>>32;
    h=(h^static_cast<std::uint32_t>(z))*0x94D049BB133111EBull;h^=h>>32;
    return static_cast<std::uint32_t>(h);
}

// The chunks a set of changed cells touches. `faces` takes every chunk with one of the 26 cells round a changed one: a
// face's corners are moved by the cells round the corner, and PackField's apron has the diagonal ones too.
// Finish adds them to what the Dirty holds already (one Step is an Apply and several Extracts): sorted, each once.
class Marks {
public:
    Marks(const Grid& grid,Dirty* out) : out_(out),chunks_(grid.Chunks()),size_(grid.size) {
        if(out_==nullptr)return;
        const auto n=static_cast<std::size_t>(chunks_.x)*static_cast<std::size_t>(chunks_.y)*static_cast<std::size_t>(chunks_.z);
        flags_.assign(n,0);
    }
    void Add(std::int32_t x,std::int32_t y,std::int32_t z) noexcept {
        if(out_==nullptr)return;
        const Int3 c{x/kChunk,y/kChunk,z/kChunk};
        flags_[ChunkOf(chunks_,c)]|=3;
        const auto inner=[](std::int32_t v) noexcept { return ((v+1)&(kChunk-1))>1; };   // 1..14 of its chunk
        if(inner(x) && inner(y) && inner(z))return;
        const Int3 a{std::max(x-1,0)/kChunk,std::max(y-1,0)/kChunk,std::max(z-1,0)/kChunk};
        const Int3 b{std::min(x+1,size_.x-1)/kChunk,std::min(y+1,size_.y-1)/kChunk,std::min(z+1,size_.z-1)/kChunk};
        for(std::int32_t cy=a.y;cy<=b.y;++cy)for(std::int32_t cz=a.z;cz<=b.z;++cz)for(std::int32_t cx=a.x;cx<=b.x;++cx)
            flags_[ChunkOf(chunks_,{cx,cy,cz})]|=2;
    }
    void Finish() {
        if(out_==nullptr)return;
        for(const ChunkId id:out_->cells)if(id<flags_.size())flags_[id]|=1;
        for(const ChunkId id:out_->faces)if(id<flags_.size())flags_[id]|=2;
        out_->cells.clear();out_->faces.clear();
        for(std::size_t i=0;i<flags_.size();++i) {
            if(flags_[i]&1)out_->cells.push_back(static_cast<ChunkId>(i));
            if(flags_[i]&2)out_->faces.push_back(static_cast<ChunkId>(i));
        }
    }
private:
    Dirty* out_;
    Int3 chunks_,size_;
    std::vector<std::uint8_t> flags_;
};

}  // namespace crew::voxel::detail
