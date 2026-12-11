#pragma once

namespace disc_output {
// One 20 ms frame of signed mono PCM at 16 kHz. The caller owns the samples only
// for this call. Each remote player's sequence wraps independently at 65536.
void Submit(int player,unsigned short seq,const short (&samples)[320],float gain) noexcept;
// Invalidate all pending audio and wake the device thread to stop playback.
void Reset() noexcept;
}  // namespace disc_output
