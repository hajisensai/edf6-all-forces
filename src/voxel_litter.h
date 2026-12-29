// Voxel buildings: what is left lying of the cells that were shot out of a building or fell to dust (docs/plan-2026-12-22-voxel-
// buildings.md §5). A picture and nothing else: nobody meets it, no message tells of it, nothing stands on it. Low enough that whoever walks
// through it sees no step (kLitterRow). Drawn as a heap is: a grid of its own of small cells of rubble, in the surface's buffers.
// Pure; the worker's. Implementation: voxel_litter.cpp.
#pragma once
#include "voxel_core.h"
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

namespace crew::voxel {

struct Heights;

constexpr std::int32_t kLitterCell=96,kLitterRow=64;        // 1/256 m: how wide a piece is and how high, before it is worn
constexpr float kLitterReach=4;                 // m: no piece lies further out of its building's box than this
constexpr int kLitterBands=64;                  // of some 6 m each: higher up than all of them there is none
constexpr BodyId kLitterBody=0xFFFF;            // the lowest band's number among DrawBuilding::bodies, the next ones' down from it; no block has one (nextBody is far from them in any mission)
constexpr bool IsLitter(BodyId id) noexcept { return id<=kLitterBody && id>kLitterBody-kLitterBands; }

struct Litter {
    struct Piece { std::int32_t x=0,z=0;std::int32_t y=0;bool ground=false; };       // its column of band 0's grid; its low side, the building's frame
    // One grid from the ground to the roof would be millions of cells for a few hundred pieces: so many rows each, a surface each.
    struct Band {
        std::shared_ptr<const Grid> grid;
        std::vector<ChunkId> dirty;             // Dirty::faces of what the last Strew changed
        bool anew=false;                        // `grid` is another lattice than before: all of it, and its surface begins again
        bool other=false;                       // the last Strew changed it
    };
    std::vector<Piece> pieces;
    std::map<int,Band> bands;                   // 0: over the ground and beside the building; higher: over its own plan, on its floors. None: nothing lies
};

// The middles of the cells that went (the building's frame, 1/256 m), come down: those of `lost` that leave anything, each a few pieces beside
// each other, thrown aside the farther the higher they were, on whatever stands under them or the ground. What lay there already is looked at
// again: on what is gone it falls on, under what came to be there it is gone. True: `litter` is another.
bool Strew(Litter* litter,const std::vector<Int3>& lost,std::uint32_t seed,const Grid& standing,const Heights& ground);

}  // namespace crew::voxel
