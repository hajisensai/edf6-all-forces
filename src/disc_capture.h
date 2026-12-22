#pragma once
#include "disc_codec.h"

// Opt-in output of the one app picked as the disc's source (disc_source.h) and its child processes only.
// Renew Enable(true) every active game frame. Calling Enable(false) discards queued audio and invalidates the current
// stream: a new source needs it (disc.cpp Share).
namespace disc_capture {
void Enable(bool enabled) noexcept;
// One encoded 21 ms frame, made on the capture thread. None in a pause or on unsupported systems.
bool Pop(disc_codec::Packet* out) noexcept;
}
