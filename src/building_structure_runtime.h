#pragma once
// The hooks on the game's placed buildings (Structure): the parts of one with voxels given bodies of their own, its hits the voxels', and
// one the stock fells going as the one body it was (docs/re/building-collapse-re.md, docs/plan-2026-12-22-voxel-buildings.md §14).

namespace crew {
bool InstallBuildingStructure() noexcept;
bool BuildingHooksReady() noexcept;
// One part of a building let go as the stock lets it go when it is hit: its CrashModel, its body out of the world, no longer drawn; one
// that has no body is no longer drawn and that is all. `record`: of its Preload's table. Told to nobody.
void DropBuildingPart(unsigned char* object,unsigned char* record) noexcept;
}  // namespace crew

namespace crew {
void BuildingViewGone(unsigned record) noexcept;
void TickBuildingViews() noexcept;
void ClearBuildingViews() noexcept;
void BeginBuildingViews() noexcept;
}
