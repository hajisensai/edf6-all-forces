// Optional read-only observations of the stock bullet batch. No
// subscriber for ordinary play, even on streamed or network maps.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstddef>

namespace crew::streamworld::islands {struct Directory;struct Body;}
namespace crew::islandprobe {
struct Observer {
    void (*begin)(const void*,const void*,unsigned) noexcept;
    void (*capture)(const unsigned char*,const void*,const float*,const float*,unsigned) noexcept;
    void (*witness)(const unsigned char*,const std::uint32_t*,const float*) noexcept;
    void (*complete)(unsigned) noexcept;
    streamworld::islands::Directory* (*directories)(std::uint64_t&) noexcept;
    void (*trace)(const unsigned char*,const streamworld::islands::Directory&,
                  const streamworld::islands::Body*,unsigned) noexcept;
    bool (*exchange)(bool,const streamworld::islands::Directory&,const float*,
                     unsigned char* const*,std::size_t) noexcept;
};
inline std::atomic<const Observer*> observer{nullptr};
} // namespace crew::islandprobe
