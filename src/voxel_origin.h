// Voxel buildings: what a building is made of, whoever says so (docs/plan-2026-12-22-voxel-buildings.md §4): a recipe the generated
// world carries (OriginOf), or the installer's voxels of one of the game's own (voxel_city.h). All that comes after is one way.
#pragma once
#include "voxel_types.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace crew::voxel {

enum class Readback : std::uint8_t { waiting, ready, refused };        // of what is asked for once a frame

// Of a building of parts: which of them the grid stands for. The others stay the stock's, drawn and met, each till what it hangs on
// is gone; every machine has the same grid, so each lets go of the same ones and none tells another.
struct StockPart { std::uint32_t part=0;std::int32_t low[3]{},high[3]{};std::uint32_t cells=0; };     // 1/256 m; low over high: nothing of
                                                // it is seen, and it goes with the last of the building. cells: Holding of the whole one
struct StockParts { std::vector<std::uint32_t> own;std::vector<StockPart> rest; };     // own: ascending, each once
// The cells of a wall or a floor in the part's box and one cell about it.
std::uint32_t Holding(const Grid& grid,const StockPart& part) noexcept;
// Of `rest`, by its places there: those that nothing holds any more. Less than half of what did is nothing.
std::vector<std::uint32_t> Loosened(const Grid& grid,const std::vector<StockPart>& rest);

class Origin {
public:
    struct Box { float low[3]{},high[3]{};std::int32_t bottom=0; };    // the building's frame, m; its grid's floor, 1/256 m
    using Source=std::function<bool(Grid*,std::string*)>;               // the building whole: the worker's, any time after
    virtual ~Origin()=default;
    const Box& Where() const noexcept { return box_; }
    // Game thread, never waits: whether Take has it. To ask is to want it now, before all that nobody asked for. Refused: `why`, for good.
    virtual Readback Ask(std::string* why) const { (void)why;return Readback::ready; }
    virtual Source Take() const=0;              // after an Ask that said ready; the next one asks again
    virtual bool Same(const Origin& other) const noexcept=0;            // the very same cells, wherever either stands
    virtual std::shared_ptr<const StockParts> Parts() const noexcept { return nullptr; }     // once it was ready; null: all of it is the grid's
protected:
    Box box_{};
};
// A generated building's (voxel_source.h ReadRecipe's bytes), sound or refused. Null: they describe none.
std::shared_ptr<const Origin> OriginOf(const unsigned char* recipe,std::size_t bytes);

}  // namespace crew::voxel
