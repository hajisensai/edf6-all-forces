// Voxel buildings: the stock's, out of the file the installer bakes (docs/plan-2026-12-22-voxel-buildings.md §4).
// Written by pylib/voxel_stock.py, which has the layout; the same buildings from both (tests/test_voxel_stock.py).
//
// A building of a map is known by its record's number there and by what stands under it (CheckOf): where another mod's map has
// another building at that number, that one has no voxels.
//
// The file has every different grid once, the models' surfaces once, and of each placement which parts of it the grid stands
// for. How much of a cell there is (voxel_forms.h) is not in it: that is some fifty times as much. It is made of the two here, and of
// what takes longest to find out about them, which the installer has done (FormsKnown): whole numbers, the same on every machine.
#pragma once
#include "voxel_types.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace crew::voxel {

// Where a building's matter is, 1/256 m of its own frame, and the floor of its grid.
struct StockBox { std::int32_t low[3]{},high[3]{},bottom=0; };
static_assert(sizeof(StockBox)==28);

// Of a building as the map in memory has it: `record`, its MAPB record, `entry`, its MAPO entry (map_spawn.h). `readable` is
// asked before anything is read. `parts`: how many, without the signs. False: no parts there, or not as they should be.
bool CheckOf(const unsigned char* record,const unsigned char* entry,bool (*readable)(const void*,std::size_t),std::uint64_t* out,std::uint32_t* parts);

class Stock {
public:
    // Null: no such file, or none of these. `why`: a short reason in English for the log.
    static std::shared_ptr<const Stock> Open(const wchar_t* path,const char** why);
    virtual ~Stock()=default;
    // Of all that is in it: two machines with the same have the same buildings.
    virtual std::uint64_t Digest() const noexcept=0;
    // The buildings of a map, by record; none: the map is not the game's own, or has none.
    struct Row { std::uint32_t record,placement;std::uint64_t check; };
    struct Rows {
        const Row *first=nullptr,*last=nullptr;
        const Row* begin() const noexcept { return first; }
        const Row* end() const noexcept { return last; }
    };
    virtual Rows MapOf(std::wstring_view name) const noexcept=0;
    // How many placements there are: they are numbered as they were given to bake_all.
    virtual std::uint32_t Placements() const noexcept=0;
    // Whether there are voxels of it; a placement without falls as the stock's do.
    virtual bool Has(std::uint32_t placement) const noexcept=0;
    virtual StockBox BoxOf(std::uint32_t placement) const noexcept=0;           // of one it has
    // The parts' modes as the map is made with (building_parts.h BodyMode), one for each part; a sign's is never another.
    struct Modes { const std::uint16_t* first=nullptr;std::size_t count=0; };
    virtual Modes ModesOf(std::uint32_t placement) const noexcept=0;

    // A part that is not the grid's: the stock's to draw, and to let go when what is behind it is gone. Low over high: nothing
    // of it is seen. A sign of the entry's other list is one of these, numbered after its parts.
    struct Rest { std::uint32_t part=0;std::int32_t low[3]{},high[3]{}; };
    struct Building { Grid grid;std::vector<std::uint32_t> own;std::vector<Rest> rest; };   // parts in the definition's order
    // The building whole, with its forms: for a worker thread (a tenth of a second for most, a few seconds for the largest).
    // Any number of them at a time. False (out untouched): it has none, or the file is damaged.
    virtual bool Make(std::uint32_t placement,Building* out,const char** why) const=0;
};

}  // namespace crew::voxel
