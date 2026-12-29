// The voxel buildings' probe of the test-only autopilot (tests/autopilot/voxel_probe.cpp): the unknowns P1 to P8 of
// docs/plan-2026-12-22-voxel-buildings.md §10 and the first two fallbacks of its §13, in one mission, those that
// share nothing side by side.
// Driven and judged by tests/autopilot/voxel_probe_run.py / pylib/voxel_judge.py.
#pragma once

namespace autopilot {
using LogFn=void(*)(const char* format,...) noexcept;
using HoldKeyFn=void(*)(int code,bool down) noexcept;

// "probe voxel start out=DIR [items=P2,P1,...] [player=x,z]": arms it (once a launch); DIR (no blanks) takes the vertex
// bytes read back. "... mode=accept keys=HEX,HEX": the acceptance of §11 on the real runtime instead (voxel_run.py), the keys its
// first two buildings'. "probe voxel ack NAME": the driver has the photo NAME asked for by a `VXPROBE shot NAME` row, or
// the flight asked for by `VXPROBE fly NAME` is over.
// `args`: what follows "voxel". False: refused, the reason logged.
bool VoxelProbeCommand(unsigned char* image,LogFn log,HoldKeyFn hold,const char* args) noexcept;
// Once per autopilot loop (its own thread): writes the rows the game's threads queued.
void VoxelProbeTick() noexcept;
}  // namespace autopilot
