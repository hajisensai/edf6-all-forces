#pragma once
#include "airdrop_probe.h"

namespace autopilot {
enum class MushroomAction : LONG { none, status, hit, kill, protect, aim };
// The caller has checked the active offline mission, its save-skipping cycle, and the game thread.
void MushroomSample(unsigned char* image,LogFn log,MushroomAction action) noexcept;
}
