// Voxel buildings (docs/plan-2026-12-22-voxel-buildings.md): the values every part shares. Pure: no Windows, no game, no D3D.
//
// One state, two consumers. A damaged building is a set of Bodies: body 0 stands, the others fell off it. A body's Grid is
// the only truth of its shape; the collision (voxel_collision.h) and the surface (voxel_surface.h) are both derived from
// the same Grid version, chunk by chunk, and neither may add or drop matter of its own.
//
// Everything that changes a Grid is integer arithmetic on the values below, so every machine of a room that applies the
// same events in the same order holds the same bytes (HashOf, voxel_core.h). No float goes into a Grid.
#pragma once
#include <cstddef>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

namespace crew::voxel {

// Lengths in the building's own frame (its placement's origin, before yaw): 1/256 m.
constexpr std::int32_t kUnit=256;
struct Int3 { std::int32_t x=0,y=0,z=0; };
inline bool operator==(Int3 a,Int3 b) noexcept { return a.x==b.x && a.y==b.y && a.z==b.z; }
inline bool operator!=(Int3 a,Int3 b) noexcept { return !(a==b); }

// Collision and surface are rebuilt by chunk: 16 cells a side (8 m at the usual cell).
constexpr std::int32_t kChunk=16;
// The most cells of a building (1 byte material, 1 byte health: 2 MB). A bigger one takes a coarser cell (CellFor).
constexpr std::uint32_t kMostCells=1u<<20;
constexpr std::int32_t kLeastCell=kUnit/2,kMostCell=kUnit*2;   // 0.5 m .. 2 m
// Empty cells kept round the building in x and z (and one on top): the surface's samples and the rubble need them.
constexpr std::int32_t kMargin=2;

enum class Material : std::uint8_t {
    none=0,
    curtain,      // glass and light panels
    masonry,      // infill and partition walls
    slab,         // floors and the roof
    concrete,     // bearing walls, the core
    column,       // columns and beams (the most steel)
    rubble,       // settled debris: carries nothing but rubble
    girder,       // a steel bridge's: thin plates with air between, over spans no floor has
    count
};
constexpr std::size_t kMaterials=static_cast<std::size_t>(Material::count);

// What an empty cell was: the surface draws a face against `inside` and `carved`, never against `outside` (there the
// stock model's own wall is the surface). Rubble has no wall of the model's: its faces are drawn against all three.
enum class Void : std::uint8_t { outside=0, inside=1, carved=2 };

// A cell: bits 0-3 the material; bits 4-5 its Void when none, and for rubble the Void of the cell it came to lie in (0 for
// every other material); bit 6 kAnchored (its bottom rests on the ground),
// bit 7 kShell (one of its faces is a face of the stock model's outside).
using Cell=std::uint8_t;
constexpr Cell kMaterialBits=0x0F,kVoidBits=0x30,kAnchored=0x40,kShell=0x80;
constexpr Cell Solid(Material m,bool anchored=false,bool shell=false) noexcept {
    return static_cast<Cell>(static_cast<unsigned>(m)|(anchored ? kAnchored : 0u)|(shell ? kShell : 0u));
}
constexpr Cell Empty(Void v) noexcept { return static_cast<Cell>(static_cast<unsigned>(v)<<4); }
constexpr Material MaterialOf(Cell c) noexcept { return static_cast<Material>(c&kMaterialBits); }
constexpr bool IsSolid(Cell c) noexcept { return (c&kMaterialBits)!=0; }
constexpr Void VoidOf(Cell c) noexcept { return static_cast<Void>((c&kVoidBits)>>4); }
// Rubble lies in a cell that was empty, and that cell is what it was again when the rubble goes: dug out from behind a whole
// wall it leaves the outside there, not a break. Any other matter that goes leaves a break. These two are the only ways a
// cell changes between solid and empty.
constexpr Cell RubbleIn(Cell empty,bool anchored) noexcept {
    return static_cast<Cell>(Solid(Material::rubble,anchored)|(empty&kVoidBits));
}
constexpr Cell Emptied(Cell solid) noexcept {
    return MaterialOf(solid)==Material::rubble ? static_cast<Cell>(solid&kVoidBits) : Empty(Void::carved);
}
constexpr std::uint8_t kWhole=255;   // a cell's health when made; 0 only for an empty cell

// How much of a cell its matter fills. A cell is matter or it is not, and that alone decides what an event takes, what holds and
// what falls; but the model's roof lies where it lies, not where a cell ends. So the cells a surface of the model passes
// through have a form: boxes, to 1/256 m, which the collision and the mass go by. A cell without one is whole, and so is all
// rubble. Forms are made with the building (voxel_forms.h) and never change: an event takes a cell with all of its form.
// One Forms is shared by every copy of the building's grid and by all that falls off it.
struct Part { std::int16_t low[3]{},high[3]{}; };   // from the cell's low corner; may lie past its sides (less than a cell)
// What lies askew: the surface itself, a convex polygon, and matter `depth` (not 0) along an axis from it: a prism, the hull of
// `at` and of the same corners `depth` further. Seen along the axis no corner is in line with others, and they go round one way.
struct Plate {
    std::uint8_t axis=0,corners=0;      // 3 to kCorners
    std::int16_t depth=0;
    std::int16_t at[8][3]{};            // 1/256 m, from the first, which is 0 0 0
};
struct Stand { std::uint32_t plate=0;std::int16_t at[3]{}; };   // a Plate in a cell: where its first corner is, as a Part's
constexpr std::uint8_t kCorners=8;
struct Forms {
    Int3 size{};                        // the whole building's cells
    std::vector<std::uint32_t> rows;    // size.y * size.z + 1: where the cells of a row (z + y * size.z) begin in the next two
    std::vector<std::uint16_t> x;       // the cells that have a form, ascending in their row
    std::vector<std::uint32_t> form;
    std::vector<std::uint32_t> first;   // one more than there are forms: where a form's parts begin. A form without any: nothing is
                                        // drawn of the cell and nothing stands in the way there
    std::vector<Part> parts;
    std::vector<std::uint32_t> firstStand;  // as `first`, of the stands
    std::vector<Stand> stands;
    std::vector<Plate> plates;              // each once: one shape for all of the building's
    std::uint64_t hash=0;               // of its bytes (EncodeForms); never 0
    // The form of a cell, or -1: it is whole.
    std::int32_t Of(Int3 at) const noexcept {
        if(at.x<0 || at.y<0 || at.z<0 || at.x>=size.x || at.y>=size.y || at.z>=size.z)return -1;
        const std::size_t row=static_cast<std::size_t>(at.y)*static_cast<std::size_t>(size.z)+static_cast<std::size_t>(at.z);
        const auto from=x.begin()+rows[row],to=x.begin()+rows[row+1],i=std::lower_bound(from,to,static_cast<std::uint16_t>(at.x));
        return i!=to && *i==at.x ? static_cast<std::int32_t>(form[static_cast<std::size_t>(i-x.begin())]) : -1;
    }
};

// A body's cells. x fastest, then z, then y (a storey's cells lie together). `origin`: the low corner of cell (0,0,0) in
// the building's frame; a body that fell keeps the frame it was in when it left (its pose moves it, voxel_motion.h).
struct Grid {
    Int3 size{};                        // cells a side
    Int3 cell{};                        // 1/256 m a side (y fitted to the storey: CellFor)
    Int3 origin{};                      // 1/256 m
    std::vector<Cell> cells;
    std::vector<std::uint8_t> health;   // as many
    std::uint32_t version=0;            // one more with every change (an event applied, a body taken out)
    // The building's forms: `formsHash` says which (0: every cell is whole) and goes with the bytes; `forms` are given by
    // whoever has the building's data (voxel_forms.h Attach). Cell p of this grid is cell p + formsAt of theirs.
    std::uint64_t formsHash=0;
    Int3 formsAt{};
    std::shared_ptr<const Forms> forms;
    // Whether the forms it names are there. Without them nobody knows its shape: Solids and MassOf refuse.
    bool Formed() const noexcept { return formsHash==0 || (forms!=nullptr && forms->hash==formsHash); }

    std::size_t Index(std::int32_t x,std::int32_t y,std::int32_t z) const noexcept {
        return (static_cast<std::size_t>(y)*static_cast<std::size_t>(size.z)+static_cast<std::size_t>(z))*
               static_cast<std::size_t>(size.x)+static_cast<std::size_t>(x);
    }
    bool Inside(std::int32_t x,std::int32_t y,std::int32_t z) const noexcept {
        return x>=0 && y>=0 && z>=0 && x<size.x && y<size.y && z<size.z;
    }
    // Outside the grid: outside the building.
    Cell At(std::int32_t x,std::int32_t y,std::int32_t z) const noexcept {
        return Inside(x,y,z) ? cells[Index(x,y,z)] : Empty(Void::outside);
    }
    Int3 Chunks() const noexcept {
        return {(size.x+kChunk-1)/kChunk,(size.y+kChunk-1)/kChunk,(size.z+kChunk-1)/kChunk};
    }
};
constexpr std::uint32_t CellCount(Int3 size) noexcept {
    return size.x>0 && size.y>0 && size.z>0 && size.x<=4096 && size.y<=4096 && size.z<=4096 &&
           static_cast<std::uint64_t>(size.x)*static_cast<std::uint64_t>(size.y)*static_cast<std::uint64_t>(size.z)<=kMostCells
           ? static_cast<std::uint32_t>(size.x*size.y*size.z) : 0u;
}

// A chunk of a grid by its number: x fastest, then z, then y.
using ChunkId=std::uint32_t;
constexpr ChunkId ChunkOf(Int3 chunks,Int3 at) noexcept { return static_cast<ChunkId>((at.y*chunks.z+at.z)*chunks.x+at.x); }
constexpr Int3 ChunkAt(Int3 chunks,ChunkId id) noexcept {
    const auto i=static_cast<std::int32_t>(id);
    return {i%chunks.x,i/(chunks.x*chunks.z),(i/chunks.x)%chunks.z};
}

// Where a body is, in integers and in the building's frame: what decides where its rubble lies is the same on every
// machine, and the stream world's origin may move without it.
struct PackedPose { Int3 position{};std::int16_t rotation[4]{0,0,0,32767}; };   // 1/256 m; a quaternion x 32767

// The room's name of a building: a map record + 1, or 2^63 | a streamed prop's id.
using BuildingKey=std::uint64_t;
// A body of a building. Numbers are given in the events' order, so they are the same on every machine; never reused.
using BodyId=std::uint16_t;
constexpr BodyId kStanding=0;

enum class CarveKind : std::uint8_t {
    blast=1,     // a sphere about `centre`: a material breaks within its own radius (`reach`), shielded by what is between
    round=2,     // a round's strike: `damage` off the health of the cells within reach[0] of `centre`
    impact=3,    // a falling body struck here: as `round`, the material's strength left out
    crush=4,     // the host's: supports overloaded for long enough give way (the cells within reach[0], whatever they are)
    settle=5,    // the host's: a body at rest becomes rubble or is let go (voxel_motion.h Rest); its pose goes with it
    undermine=6  // the host's: the ground under the standing body's columns within reach[0] of `centre` (level) is dug away
                 // (voxel_core.h LoseGround). No cell goes; what stood on it alone falls
};
constexpr std::int16_t kNoGround=-1;
// The one thing that changes a building. `reach` is worked out by the host alone, in floating point, from the blast model
// (blast_physics_logic.h), and sent as integers: no machine but the host's ever computes a radius.
struct Carve {
    BuildingKey building=0;
    std::uint32_t seq=0;                       // the building's running number, from 1; applied in order, no gaps
    BodyId body=kStanding;
    CarveKind kind=CarveKind::blast;
    std::uint8_t rest=0;                       // settle: a Rest
    Int3 centre{};                             // the body's grid frame, 1/256 m
    std::uint16_t reach[kMaterials]{};         // 1/16 m, by material ([0]: kinds round, impact, crush)
    std::uint16_t damage=0;                    // health points at the centre (kinds round, impact)
    std::uint32_t seed=0;                      // the ragged edge's (a hash of seed and cell; no generator state)
    // Where the ground is, for what comes to rest by this event (a settle's body; an island of any event that leaves by
    // Leave::drop): the row of the standing grid whose cells' low faces lie on it (voxel_core.h GroundRow, from the terrain's
    // height the host finds under them). Rubble is anchored in this row and in no other. kNoGround: none in the grid's
    // height, or none known; then only what lies on the building stays.
    std::int16_t ground=kNoGround;
};

}  // namespace crew::voxel
