// Optional read-only observations of the stock bullet batch. No
// subscriber for ordinary play, even on streamed or network maps.
#pragma once
#include <atomic>

namespace crew::islandprobe {
struct Observer {
    void (*capture)(const unsigned char*,const void*,const float*,const float*,unsigned) noexcept;
    void (*complete)(unsigned) noexcept;
};
inline std::atomic<const Observer*> observer{nullptr};
} // namespace crew::islandprobe
