// The ground vehicles' real speed in the native drive (ground_drive_logic.h; docs/plans/feature-2026-12-01-ground-custom.md §3).
#pragma once
namespace crew {
// Before the stock input of `vehicle` (modules.cpp kVehicleSteps): a tank / AA / rocket vehicle hull or the Depth
// Crawler (its file one of pylib/ground_parts.py's, or a custom one) driven by its hull's and engine's physics: a tracked
// hull's gear table scaled to its physical top once, its row's lerp this frame its acceleration; the walker's speed
// setting this frame its acceleration toward its top. Game thread.
void GroundDriveInput(unsigned char* vehicle) noexcept;
void ResetGroundDrive() noexcept;   // a new mission
}  // namespace crew
