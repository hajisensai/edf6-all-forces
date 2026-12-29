// Voxel buildings, the pure core (docs/plan-2026-12-22-voxel-buildings.md §3): what an event takes out of a grid, what
// then falls, the boxes of a chunk, a body's mass, the bytes and the hash. No Windows, no game, no D3D, no float in
// anything that decides a cell. Implementations: voxel_carve.cpp (Apply, LoseGround), voxel_structure.cpp (the rest),
// voxel_boxes.cpp (Boxes, Solids), voxel_codec.cpp (Encode, Decode, HashOf).
//
// Threads: every function works on its arguments alone; a grid is used by one thread at a time (the runtime hands it to
// the worker and back, voxel_runtime.h). None throws past its signature but std::bad_alloc from the vectors.
#pragma once
#include "voxel_types.h"
#include <cstdint>
#include <vector>

namespace crew::voxel {

// The chunks whose cells or whose neighbours' cells changed (a face of a chunk depends on the next one's first layer):
// sorted, each once. The collision rebuilds `cells`, the surface `faces` (a superset; corners count as neighbours).
// It adds up: every function below that takes one adds its chunks to those it holds, so one Dirty goes through all the calls
// of a Step on the same grid. Whoever has used it clears it. A cell that only lost health marks nothing. Null: not wanted.
struct Dirty {
    std::vector<ChunkId> cells,faces;
    bool Empty() const noexcept { return cells.empty() && faces.empty(); }
};

// ---- Carving ----
struct CarveResult {
    std::uint32_t removed=0;                    // cells
    std::uint32_t damaged=0;                    // cells that only lost health
    std::uint32_t removedBy[kMaterials]{};      // the dust and the chips the effects draw
    Int3 low{},high{};                          // the removed cells' bounds (high exclusive); equal: none
};
// One event on its body's grid. Contract:
//  - only solid cells change, and only to Emptied(cell) with health 0, or to a lower health: matter is never added
//    (a guest's collision cannot grow into somebody);
//  - blast: a cell goes when its centre is within reach[material], less what stood in the way (an integer walk from the
//    centre to the cell: each solid cell crossed shortens the reach by its material's Shield), the edge moved by up to a
//    quarter of a cell's hash of (seed, cell);
//    a centre in a solid cell on an open one is taken for the open one's: what hits a wall goes off before it, not in it;
//  - round, impact: by the distance to the cell's nearest point; crush: to its centre, and the cell the point lies in;
//  - settle, undermine: no cell goes here (Settle, LoseGround do their work);
//  - an event that removes or damages nothing still counts: version is one more, so every machine's count agrees.
// Time: O(cells within the greatest reach x the walk's length).
CarveResult Apply(Grid& grid,const Carve& event,Dirty* dirty);

// ---- What holds ----
struct Strength {
    std::uint16_t density;     // kg/m^3 / 10 (mass, and the load below)
    std::uint16_t bears;       // in tens of kPa (3000: 30 MPa): what a whole cell's section carries before it gives; a worn
                               // cell carries health/255 of it
    std::uint8_t spans;        // cells of 0.5 m a load may travel sideways to something under it, counted face by face
    std::uint8_t shield;       // sixteenths of a metre of reach one metre of it takes off a blast
    std::uint16_t toughness;   // health points a cell of 0.5 m is worth to a round
};
const Strength& StrengthOf(Material m) noexcept;

// What holds a cell. Materials are in three tiers; a tier is held by the ground, by itself and by the tiers before it, never
// by a later one:
//   1. slab, concrete, column, girder   the frame
//   2. curtain, masonry         glass and brick stand on the frame, beside it or hang from it, and carry no frame: a floor
//                               that rests on brick walls alone falls, so a source gives every storey columns or concrete
//   3. rubble                   lies on anything; nothing but rubble rests on it
// A cell is held when a path of its own tier's cells leads from it to an anchor whose ground is there, or to a held cell of a
// tier before. On the way from there, up is free; each step sideways or down (hanging) counts one, and a cell may be stepped
// into that way while the count is within its own material's spans.
struct Solved {
    // The cells nothing holds: each connected lot one island, its cells' indexes ascending; islands
    // ordered by their lowest index (so body numbers agree on every machine).
    std::vector<std::vector<std::uint32_t>> falling;
    // Cells that carry more than they bear, worst first (at most 64). They do not fall here: the host warns (dust, creak),
    // waits, and sends Carve{crush} for them; the next Solve then finds what they held up falling. This is the bottom-up
    // chain of a collapse, and it stops by itself when the load finds another way down.
    std::vector<std::uint32_t> overloaded;
    std::uint32_t standing=0;                   // solid cells still held
};
// Only body 0 stands on anchors. For a body that fell (no anchor): Split.
// After every island of `falling` has been taken out, no solid cell of the grid is unheld: that is the no-floating rule,
// and Solve on the result returns no island (tests/voxel_structure_test.cpp checks it on random events).
// lostGround: columns (x + z * size.x) whose ground was dug away, sorted; their anchors hold no more. The list is part of the
// building's state as its grid is: it changes only by LoseGround, in the events' order, and Settle, Fits and Drop are given
// the same one, or they would heap up what the next Solve takes away again, for ever.
//
// The order of an event's work, the same on every machine (voxel_motion.h Leave says which island goes which way):
//   1. Apply, whatever the kind (it counts the event); after it LoseGround for an undermine, Settle for a settle that heaps;
//   2. Solve; when nothing falls, done;
//   3. Extract every island that falls or goes as chips, all of them before the first Drop: rubble must not be heaped on
//      something that is about to go itself;
//   4. Drop the others, one by one in their order;
//   5. from 2 again, the islands numbered on: a dropped one may have come down on another one of the same list.
Solved Solve(const Grid& grid,const std::vector<std::uint32_t>& lostGround);
// Carve{undermine}: the columns whose middle is within reach[0] of `centre`, level, and the one it lies in, put into the list
// (sorted, each once). Any other kind: nothing. Apply counts the event.
void LoseGround(const Grid& standing,const Carve& event,std::vector<std::uint32_t>* lostGround);
// An undermine that alone takes the ground from every column brings the building down, and its walls go under it: cut loose and no more,
// its blocks would stand on each other as high as before, there being nowhere to fall to (city, 2026-12-24: a script's raze). Of what is
// no floor only the lowest cell over each floor stays, and one every 3 m where there is none. Between LoseGround and Solve. False: not such an event.
bool Buckle(Grid& standing,const Carve& event,Dirty* dirty);
// A fallen body's connected lots (six neighbours). One lot: it is still whole.
std::vector<std::vector<std::uint32_t>> Split(const Grid& grid);
// `cells` moved out of `from` into a new grid cut to their bounds plus a margin cell each side, same cell size, origin set
// so that nothing moves in the building's frame. In `from` they become Emptied. Anchors are cleared in the new grid; its empty
// cells are what they were, and Emptied where what stays behind stands. The cells keep their forms (Grid::forms, formsAt).
// from.version goes one up; the new grid's is 1.
Grid Extract(Grid& from,const std::vector<std::uint32_t>& cells,Dirty* dirty);

// ---- Rubble: the only two ways matter is added, both the host's word (an event), both only into empty cells of the standing
// grid, as Material::rubble (RubbleIn). The host sends neither while anybody is within half a metre of where the cells would go.
//
// The grid does not know where the ground is, and no guess is made: `ground` is the host's word (Carve::ground). A cell is
// anchored only in that row, over no solid cell of the building, in a column whose ground is not lost.
//
// The row whose cells' low faces are nearest to a height of the terrain (1/256 m, the building's frame): the one the lowest
// cells of a body at rest there come to lie in. Outside the grid: kNoGround.
constexpr std::int16_t GroundRow(const Grid& grid,std::int32_t height) noexcept {
    if(grid.cell.y<=0)return kNoGround;
    const std::int64_t from=2*(static_cast<std::int64_t>(height)-grid.origin.y)+grid.cell.y;    // half a cell up, doubled
    if(from<0)return kNoGround;
    const std::int64_t row=from/(2*static_cast<std::int64_t>(grid.cell.y));
    return row<grid.size.y && row<=4096 ? static_cast<std::int16_t>(row) : kNoGround;
}
// A body at rest at `at`: its cells, turned and rounded in integers. A cell that lands outside the grid or in a solid one has
// no room. When any that has room lies right on a held cell of the building, the building is what the body lies on: nothing of
// it is anchored, however far a part of it hangs down past the edge. Otherwise its cells in the ground's row are. What nothing
// then holds (Solve's rules) is dust: Solve after a Settle finds no island that was not there before it.
// Fits: how many come to lie so, and changes nothing. Settle places those, and beside them the ones that had no room of their own
// (two centres in one cell, a cell in a wall or under the ground's row, one that nothing holds): the nearest
// place there is, no more than four cells aside, always right on a held cell or, within two cells of one
// that lies so, on the ground. What a player sees lie there stays as much as it was.
// Returns how many it placed in all: 0 when Fits is, and never more than the body has. Stays: the same number, and changes nothing.
std::uint32_t Settle(Grid& standing,const Grid& body,const PackedPose& at,const std::vector<std::uint32_t>& lostGround,
                     std::int32_t ground,Dirty* dirty);
std::uint32_t Fits(const Grid& standing,const Grid& body,const PackedPose& at,const std::vector<std::uint32_t>& lostGround,
                   std::int32_t ground);
std::uint32_t Stays(const Grid& standing,const Grid& body,const PackedPose& at,const std::vector<std::uint32_t>& lostGround,
                    std::int32_t ground);
// An island that may not become a body (voxel_motion.h Leave::drop): taken out (Emptied) and heaped under each of its columns
// on what comes first, a solid cell or the ground, a third of its cells kept (the rest is dust). Columns with neither under
// them (their ground lost, or below the grid): gone. Every island that is extracted must be out before (the order at Solve).
// Returns how many cells the heaps have.
std::uint32_t Drop(Grid& standing,const std::vector<std::uint32_t>& cells,const std::vector<std::uint32_t>& lostGround,
                   std::int32_t ground,Dirty* dirty);

struct Mass {
    double kg=0;
    double centre[3]{};                         // m, the body's grid frame
    double inertia[6]{};                        // kg m^2 about the centre: xx yy zz xy xz yz
};
// Of what the cells hold: a cell with a form weighs what its parts fill, so a body's mass is that of its Solids. (What Solve
// weighs is whole cells: a guess to the safe side, and no float.) All 0: nothing solid, a grid that is not Formed, or cells
// whose forms have no part: nothing to see or to meet with, so no body.
Mass MassOf(const Grid& grid) noexcept;

// ---- The collision's boxes ----
struct Box {
    std::uint8_t low[3]{};                      // cells from the chunk's corner, 0..15 (x, y, z)
    std::uint8_t size[3]{};                     // cells, 1..16
};
// The chunk's solid cells as boxes: disjoint, their union exactly the solid cells (tests/voxel_boxes_test.cpp counts them),
// in the same order for the same cells. Greedy: runs along x, joined along z, then along y. `out` is cleared first.
void Boxes(const Grid& grid,ChunkId chunk,std::vector<Box>& out);
// The same chunk as it is met with: whole cells as whole cells, the others as their forms' parts, joined where they lie flush.
// This, not Boxes, is what the collision is made of. A part may reach past the chunk's own cells, by less than a cell; its cell
// is the chunk's all the same, so Dirty::cells is right for both. Nothing between two boxes that touch: they share the plane
// to 1/256 m. Next to a cell that was dug away a form stays as it is: whole towards the break, the model's surface outside.
struct Brick { Int3 low{},high{}; };           // 1/256 m, the building's frame
struct Slab { std::uint32_t plate=0;Int3 at{}; };   // grid.forms->plates[plate], its first corner there
struct Pieces { std::vector<Brick> bricks;std::vector<Slab> slabs; };
// How long a chunk's shape takes to make, nanoseconds: measured with the game's own functions, on one thread of a desktop's
// processor and outside the game, up to 25000 of them. A box 900, a piece of the compound 350; a slab's own shape (30000 as a
// hull) is made once for each of forms->plates, when the building's are. For a worker's thread: what the game's own does with
// a shape that is made is to change a pointer, whatever the number.
inline std::int64_t MakingOf(const Pieces& p) noexcept { return static_cast<std::int64_t>(1250*p.bricks.size()+350*p.slabs.size()); }
constexpr std::int64_t kMakingMost=1000000000/240;      // a quarter of a frame; FormsOf gives no forms with a chunk over it
// A Plate whose corners are a rectangle's, as a box that lies askew (a twentieth of what its hull costs): 1/256 m from the first
// corner; the axes are the box's own sides, of length 1. False: it is none.
struct Leaning { float middle[3]{},half[3]{},axes[3][3]{}; };
bool Lean(const Plate& plate,Leaning* out) noexcept;
// False (out empty): the grid is not Formed, or is none.
bool Solids(const Grid& grid,ChunkId chunk,Pieces& out);

// ---- Bytes ----
// Runs of equal (cell, health); little endian; the header carries size, cell, origin, version, and which forms (their hash and
// formsAt; the forms themselves are the building's data, and never go over the net). The same bytes for the same grid. A
// 12 x 12 x 30 m building is a few KB. Used by the snapshot and by a parked block's state alike.
std::vector<unsigned char> Encode(const Grid& grid);
// A grid that names forms has none yet: Attach (voxel_forms.h) before anything is made of it.
// False (out untouched): anything Encode would not have written of a grid there can be: truncated, trailing bytes, CellCount 0,
// a cell's length or an origin past any building's, a material or a Void that is not one, a Void on a solid cell that is not
// rubble, health of 0 on a solid cell, two runs for one.
bool Decode(const unsigned char* bytes,std::size_t size,Grid* out);
// FNV-1a 64 over the header (version and the forms' hash included: two machines whose building's data differ do not agree), the
// cells and the health, then the lost columns: all of the building's state that decides what falls. No default: a standing
// building's hash without its lost columns looks right and is not. A fallen body has none ({}).
std::uint64_t HashOf(const Grid& grid,const std::vector<std::uint32_t>& lostGround) noexcept;

}  // namespace crew::voxel
