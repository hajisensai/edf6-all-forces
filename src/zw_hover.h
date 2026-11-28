// The Vehicler's hover hulls at run time (the pure part src/zw_hover_logic.h; docs/newclass-re/vehicler-v4v9-plan.md):
//  - V9 VZ-9 Avrocar (ZwBehavior::saucer, a 506 hull): its flight fields set once a hull to a level, quick-climbing,
//    settling hover (zwhover::Saucer) on every machine that has it: the same values everywhere from the hull's own, no
//    message (the stock heli replays its driver's stick on every machine, so every copy flies by the same fields);
//  - V5 Object 760 (ZwBehavior::skim, a 505 hull): the hovercraft's slide in turns (zwhover::SkimStep) on the one machine
//    that runs the hull (OnlineRunsHere) while a player of this machine drives it: its pose reaches the rest as the
//    vehicle's own sync does; over water (SeaAt) on the same machine its chassis held at a ride height over the surface
//    and driven / turned by the driver's stick (zwhover::WaterStep). Its higher, longer-travel springs are its SGO's
//    (pylib/zw_vehicles.py V5_RIDE), the same on every machine.
// Called from zw_vehicle_gear.cpp's tick (every frame, the game thread) and reset with it.
#pragma once

namespace crew {
void ZwHoverTick() noexcept;
void ResetZwHover() noexcept;
}  // namespace crew
