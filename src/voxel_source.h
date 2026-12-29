// Voxel buildings: where a whole building's cells come from (docs/plan-2026-12-22-voxel-buildings.md §4). Pure.
// Implementation: voxel_source.cpp. Offline twin: pylib/voxel_bake.py (the installer's), byte for byte the same grid from
// the same recipe (tests/voxel_source_test.cpp against tests/test_voxel_bake.py's fixtures).
//
// Two sources, one result:
//  - Recipe: a generated building (the world's, the test range's). The installer writes the shape it generated the model
//    from: the outline, the storeys, the style. Some 200 bytes a building; the cells are made here when it is first hit.
//  - Baked: a stock city building. The installer rasterises the model's outside, floods from outside to find the inside, puts
//    in floors, core, columns and partitions by rule and writes the grid (voxel_core.h Encode).
// Both have an inside: floors at every storey, columns on a grid, a core, partitions. A shell alone is refused (Sound).
#pragma once
#include "voxel_core.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace crew::voxel {

enum class Style : std::uint8_t { house=0, apartment=1, office=2, tower=3, hall=4 };
struct Corner { std::int32_t x=0,z=0; };        // 1/256 m, the building's frame
// A triangle of a pitched roof as the model draws it: 1/256 m, y over the walls' top (0 at the eaves); wound either way.
struct Pitch { Int3 corners[3]; };

struct Recipe {
    // The outer ring first, then the holes; each closed (the first corner not repeated), the outer counter-clockwise seen
    // from above (x to the right, z down the page: the sum of (x1 z2 - x2 z1) is negative), the holes clockwise.
    std::vector<std::vector<Corner>> rings;
    std::int32_t bottom=0;                      // 1/256 m: the walls' foot (below the ground: the skirt)
    std::int32_t ground=0;                      // the grade the lowest floor lies on
    std::int32_t storey=0;                      // a storey's height
    std::uint16_t storeys=0;
    std::int32_t over=0;                        // the walls' top over the last storey's: what rounding a storey left, at most 1 each
    std::int32_t roof=0;                        // the roof's rise over the last storey (0: flat)
    // The pitched roof (roof>0), the model's own triangles: the rise alone does not say a gable from a hip, nor what a
    // straight skeleton (pylib/building_roof.py, floating point) made of an L. Empty when flat.
    std::vector<Pitch> pitches;
    Style style=Style::apartment;
    std::uint32_t seed=0;                       // partitions and the core's place
};

// The recipe's bytes, as the installer writes them (pylib/voxel_recipe.py pack). False (out untouched): cut short, bytes left
// over, another version, or counts past what a building has. Whether it describes a building is Build's to say.
bool ReadRecipe(const unsigned char* bytes,std::size_t size,Recipe* out);

// The cell of a building this big: 0.5 m, coarser until its cells (margins in) are at most kMostCells; y fitted so that a
// whole number of cells is a storey. {0,0,0}: even kMostCell is too fine (the building stays the stock's).
Int3 CellFor(Int3 extent,std::int32_t storey) noexcept;

// The building whole. False: a recipe that is none (no ring, a ring that crosses itself, no storey, too big).
// Integer throughout: the same recipe gives the same bytes on every machine.
bool Build(const Recipe& recipe,Grid* out);

// The cells marked outside of every hollow a person fits in (1 m wide, 2 m high) but nobody gets into: from beside or over the
// grid, through the outside's own cells, a gap a cell wide and a person less a cell high is enough (the cells a wall takes
// round a door are up to a cell more than the wall). Such a hollow is a shell's inside with the wrong name.
std::vector<std::uint32_t> Hollows(const Grid& grid);

// Whether a grid may be used at all, whichever source it came from: every solid cell held (Solve finds no island and no
// overload), at least one floor a storey, at least one column or core cell in every storey, kShell on every face the model
// shows, no closed hollow that says it is outside (Hollows). `why`: a short reason in English for the log.
bool Sound(const Grid& grid,const char** why);
bool Sound(const Grid& grid,const Solved& solved,const char** why);     // Solve(grid,{}) known already

}  // namespace crew::voxel
