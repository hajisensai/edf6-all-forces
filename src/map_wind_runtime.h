#pragma once
#include "map_wind.h"
#include "wind_sound.h"

namespace crew::windflow::runtime {
// Called by the simulation thread, once per scene. No renderer or listener
// contributes to the exterior boundary, geometry or thermal history.
void Install() noexcept;
void Reset() noexcept;
void MoveOrigin(const float* delta) noexcept;
void Tick(std::uint64_t now,const wind::Vec& inflow,float rain,const float* eye0,const float* eye1) noexcept;
void Inject(const float* at,float radius,const float* dir,float push,float kelvin,float pulse=0.f) noexcept;
Sample At(const float* pos,wind::Vec fallback,bool windows) noexcept;
bool SharesAir(const float* listener,const float* cell) noexcept;
void View(const float* eye,unsigned slot,Environment& env) noexcept;
WindowMode WindowProbeMode() noexcept;
std::shared_ptr<WindowProbe> ObserveWindow(const WindowProbe* prior,const Jet* player);
} // namespace crew::windflow::runtime
