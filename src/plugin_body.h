// The plugin's aircraft bodies (body506.cpp): which plugin body a vehicle is (PluginBody), the 506 physics slot's
// vtable and its check. Each body's step is declared by its owner (jet.h, playerjet.h, sazabi.h, dreadnought.h,
// subcarrier.h).
#pragma once
#include <Windows.h>
#include <cstddef>
#include <cstdint>

namespace crew {
// Player fighters and strike aircraft have their own scene class and physics.
// Legacy packs, NPCs and carriers still use the marked 506 dispatcher.
enum class PluginBody { none, jet, sub, playerJet, sazabi, dreadnought };
PluginBody BodyOf(const void* vehicle) noexcept;
PluginBody BodyFromMark(float mark) noexcept;
float BodyMark(const void* vehicle) noexcept;      // aircraft model mark, 0 on other classes
// Only the original 506, never the dedicated player aircraft.
bool Heli506Vtable(const void* vtable) noexcept;
bool InstallBody506() noexcept;                    // before InstallJets / InstallSub / InstallPlayerJets
bool Body506Ok() noexcept;                         // the physics hook is in
bool Body506ReadsSolver() noexcept;                // ...and it reads the solver's velocity before the stock step (GroundContact)
}  // namespace crew
