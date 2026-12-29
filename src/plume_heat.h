// The exhaust plumes' effect on what they strike (plume_heat.cpp; the physics plume_logic.h, the materials
// plume_material.h; docs/notes/plume-heat.md). Every flame of the plugin's goes through booster.cpp (JetFlames, NozzleFlames,
// FlareFlames), which hands each nozzle's plume here with the throttle it burns at: no caller changes.
#pragma once
#include "plume_logic.h"

namespace crew::plume {
// One nozzle's plume this frame: `v` the vehicle (the owner of its heat damage), `index` the nozzle among that vehicle's
// of this cycle, `m` its world matrix (+z the way the gas leaves, the origin its exit, rows unit), `diameter` m,
// `throttle` 0..1, `burner` the afterburner. Game thread. Every kTraceFrames frames per nozzle (and a few nozzles a frame
// in all) its axis is cast against the map, buildings, objects and water; the struck face heats, glows, gives way,
// scorches; the effects are queued (gpufx GpuFxQueueJetWash); offline / the host also melts the ground (TerrainMeltAt),
// breaks building faces and burns what stands in the impact.
void Nozzle(const unsigned char* v,int index,Cycle cycle,const float* m,float diameter,float throttle,bool burner) noexcept;
// Plugin setup (booster.cpp InstallBoosters): the quiet area hit the damage and the building melt go through.
void Install() noexcept;
// A new mission (booster.cpp ResetBoosters): the nozzles and the heated faces forgotten.
void Reset() noexcept;
}  // namespace crew::plume
