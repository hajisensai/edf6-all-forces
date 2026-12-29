// Voxel buildings: how much of a cell there is (voxel_types.h Forms; docs/plan-2026-12-22-voxel-buildings.md §6.4). Pure, whole
// numbers throughout. What a chunk's collision is then made of: voxel_core.h Solids.
//
// As whole cells a roof was up to a cell too high, 1.17 m on some of the stock's, and whoever stood on it was pushed up there
// the moment the voxels took over; walls stood out as far. With forms both are where the model draws them.
//
// Made once for a building, of its grid and its surfaces: a stock building's from the installed model (voxel_stock.h Make), a
// generated one's from its recipe (voxel_source.h Build). Whole numbers: the same on every machine.
#pragma once
#include "voxel_types.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace crew::voxel {

// A corner of a surface: 1/256 m, the building's frame.
using Triangle=std::array<Int3,3>;

// A sheet's thickness, and the least a surface that lies along the cells' axes is told apart from the next: 3/64 m.
constexpr std::int32_t kSheet=12;

// The forms of the cells of `grid` from the surfaces of the model it stands for:
//  - a place in a cell is air when something gets there from the outside's cells without passing through a surface, else matter;
//  - what is air on both sides of a surface gets matter kSheet thick there, a level one on its unseen side, or under it;
//  - where air would come to a room without passing a surface (the room is closed by the cells alone) a sheet lies between;
//  - matter in a cell that is not solid belongs to a solid one beside it, past whose sides it then goes;
//  - what lies askew is a Plate for all that lies in one plane in a cell, the matter on its unseen side; a rod, a knob: a box;
//  - a solid cell without a surface in it is whole; one that is seen from outside all the same has no part, for the model
//    shows nothing there. Seen: at a slant too, over a parapet or past a post;
//  - what is drawn and got nothing of that (a rail, a bar, a thin sign) gets its own box or Plate; the gaps between bars stay.
// What else stands there (a sign, an air conditioner) counts for nothing: what it hides of the building is where it is drawn all
// the same, and placements that differ in their signs alone share their forms.
// Where a chunk's shape takes longer to make than there is (voxel_core.h kMakingMost) the building is done again with fewer
// pieces: longer steps along what lies askew, no boxes but one behind it, corrugations 16/256 m deep as one plane.
// Null: a corner further than 2^18 from the grid's origin, or a chunk that still takes too long.
//
// Most of that time goes into what one sees from outside, into which of what is drawn has nothing to meet by it, and into finding out how
// many pieces there may be. `known` (may be null): gets all of that; FormsKnown makes the same forms of the same two and of it, in a third
// of the time. Null of that: these are not the two it was found out of, or `known` is damaged.
std::shared_ptr<const Forms> FormsOf(const Grid& grid,const std::vector<Triangle>& surfaces,std::vector<unsigned char>* known=nullptr);
std::shared_ptr<const Forms> FormsKnown(const Grid& grid,const std::vector<Triangle>& surfaces,const unsigned char* known,std::size_t bytes);

// The same where it is known of every place whether it is matter: `matter.At(p)`, p in 1/512 m. `surfaces`: where it changes.
class Matter {
public:
    virtual ~Matter()=default;
    virtual bool At(const Int3& twice) const=0;
};
std::shared_ptr<const Forms> FormsOf(const Grid& grid,const std::vector<Triangle>& surfaces,const Matter& matter);

// Gives a grid the forms it names. False (nothing done): it names others, so this machine's data of the building are not those
// the grid was made with; whoever asked must not go on with it. A grid that names none takes none.
bool Attach(Grid* grid,std::shared_ptr<const Forms> forms) noexcept;

// ---- Bytes ---- (the installed data)
std::vector<unsigned char> EncodeForms(const Forms& forms);
// Null: anything EncodeForms would not have written.
std::shared_ptr<const Forms> DecodeForms(const unsigned char* bytes,std::size_t size);

}  // namespace crew::voxel
