// The core's entry points (crew.cpp, mission.cpp, loadout.cpp), which plugin.cpp installs in
// order.
#pragma once
#include <cstdint>

namespace crew {
// crew.cpp: the seat hooks (FindSeat, the on-foot prompt). False when no class's slot 49 could be hooked.
bool InstallCrew() noexcept;
// True only once the seat and mission hooks have both been installed.
bool CrewInstalled() noexcept;
// crew.cpp: chains every crewed class's per-frame input (the whole per-frame layer). Once, from whichever
// comes first after every plugin has loaded: the mission's start, the on-foot prompt, the board button.
void EnsureInputs() noexcept;
// mission.cpp: hooks the mission's player preload (offline and session), where MissionStart runs.
bool InstallMission() noexcept;
// mission.cpp: true once InstallMission has hooked the scene's end (FreeResourceGroup's 0x7A2EE0 call 0x70E35E), where
// the texture pool lets its groups go (texture_pool.h TexturePoolSceneOver).
bool MissionSceneEndHooked() noexcept;
// The preload's call (0x59DE50's signature): mission.cpp's hook hands it to loadout.cpp, which wraps it in
// the forced test-range loadout when that is on, else just makes it.
using PlayerPreloadFn=std::uintptr_t(__fastcall*)(std::uintptr_t,std::uintptr_t,std::uintptr_t,std::uintptr_t);
std::uintptr_t LoadoutPreload(PlayerPreloadFn call,std::uintptr_t a,std::uintptr_t b,std::uintptr_t c,std::uintptr_t d);
// loadout.cpp: forced test-range loadout (off unless EDF6TestRange.loadout.ini says Enabled=1).
bool InstallLoadout(const wchar_t* pluginIni) noexcept;
}  // namespace crew
