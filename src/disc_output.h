#pragma once
#include <cstddef>

namespace disc_output {
// One AAC packet (disc_codec.h) of a player's shared disc. The caller owns the bytes only for this call; they are
// decoded on the playback thread. Each remote player's sequence wraps independently at 65536.
void Submit(int player,unsigned short seq,const void* bytes,std::size_t size,float gain) noexcept;
// Invalidate all pending audio and wake the device thread to stop playback.
void Reset() noexcept;
}  // namespace disc_output
