// Test-only scenario in the stock DANTI01 mission. Fires the plugin's ordinary one-frame
// GrenadeBullet01 at two fixed positions on stock placement 13, on the game thread.
#pragma once
namespace autopilot {
bool ArmBuildingShot(const char* stage) noexcept;
bool ArmBuildingPoint(bool blast,float x,float y,float z,float radius) noexcept;
bool BuildingShotPending() noexcept;
void BuildingShotStep(int offlineStoryRow,void(*log)(const char*,...) noexcept) noexcept;
}
