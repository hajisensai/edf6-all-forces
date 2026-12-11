#pragma once

// Opt-in output of the Fushi desktop player and its child processes only.
// Renew Enable(true) every active game frame. Calling Enable(false) discards queued audio and invalidates the current stream.
namespace disc_capture {
void Enable(bool enabled) noexcept;
// One 20 ms, 16 kHz mono PCM frame. No frame on silence or unsupported systems.
bool Pop(short (&samples)[320]) noexcept;
}
