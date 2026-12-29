// Voxel buildings: a map's own (docs/plan-2026-12-22-voxel-buildings.md §4). Which building of the map is which of the installer's
// voxels (voxel_stock.h: by its record's number, and by what stands there), told to voxel_runtime.h BuildingIn as streamworld_props.cpp
// tells the generated world's. From there on nothing knows the difference but this file, which has what the stock does with such a
// building and a generated one has not: those that fall with it, its obstacle, its parts that are not the grid's.
#pragma once
#include "voxel_runtime.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace crew::voxel {

constexpr BuildingKey CityKey(std::uint32_t record) noexcept { return std::uint64_t{record}+1; }       // the room's: voxel_types.h BuildingKey
constexpr bool OfCity(BuildingKey key) noexcept { return key!=0 && (key>>63)==0; }

// The thread that loads the map, before any of its Preloads: `map` its name in capitals.
void CityLoading(const wchar_t* map) noexcept;
// Any thread, while a Preload is made: the authored modes of the record's parts, one each, when its voxels are here and are to be used:
// then every part has bodies of its own, so that those that are not the grid's can stay where they are. count 0: as the game has it.
struct CityModes { const std::uint16_t* first=nullptr;std::size_t count=0; };
CityModes CityWants(std::uint32_t record) noexcept;
void CityOn(const wchar_t* game) noexcept;      // once voxel buildings are installed: before it there are none. `game`: the game's folder

// Game thread.
void CityTick(double now);                      // before the yard's: buildings in, those the stock let go out; what to make ready
int CityWorking(unsigned long* threads,int most) noexcept;      // any thread: the makers of its shapes that are at one
void CityAfter();                               // after it: what the yard's changes set off among the others
void CityClear() noexcept;                      // the mission's over: every building's reference given back
bool CitySite(BuildingKey key,Placement* at) noexcept;
void CityGone(const Placement& at) noexcept;    // nothing of it stands (World::Gone)
void CityFell(const Placement& at) noexcept;    // the stock is to fell it (World::Fell)
void CityShed(const Placement& at,std::uint32_t part) noexcept;
std::string CitySaid();                         // for `VOXEL heard`: the makers' counts; empty: no such map

}  // namespace crew::voxel
