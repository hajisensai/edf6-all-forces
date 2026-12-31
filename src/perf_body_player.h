#pragma once
#include "game_clock.h"
#include "objref.h"

namespace crew::perfbodies {
constexpr ULONGLONG kPlayerHumanMs=2000;
// Only values cross into the census. The reference is the camera's original
// weak identity, never a new reference made from a possibly reused address.
struct CameraFix { ObjRef human; ULONGLONG at; };
struct TimeFix { gameclock::Clock clock; ULONGLONG wall; bool paused; };
std::uint32_t MissionForCensus() noexcept;
CameraFix CameraForCensus() noexcept;
TimeFix TimeForCensus() noexcept;
bool PlayerPosition(float (&out)[3]) noexcept;
}  // namespace crew::perfbodies
