// Offline, game-thread GrenadeBullet01 and collision checks. The driver
// passes -228 only for the EDF5 pack's M072_2 warehouse, -105 for EDF4.1 M105, -1 for unavailable
// sessions and the normal story row for stock tests.
#pragma once
namespace autopilot {
bool ArmBuildingShot(const char* stage) noexcept;
bool ArmBuildingPoint(bool blast,float x,float y,float z,float radius) noexcept;
bool BuildingShotPending() noexcept;
void BuildingShotStep(int offlineStoryRow,void(*log)(const char*,...) noexcept) noexcept;
}
