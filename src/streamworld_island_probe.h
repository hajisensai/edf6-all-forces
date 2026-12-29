// Opt-in offline observations and checked command routing. No
// subscriber for ordinary play, even on streamed or network maps.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstddef>

namespace crew::streamworld {
struct Window;
struct FootingScan;
struct Occupancy;
namespace islands {struct Directory;struct Body;struct Residence;}
}
namespace crew::islandprobe {
using BodyId=std::uint32_t;
// A refused transfer is 0. A successful empty ray has its own status,
// never available for a shape cast or an unverified coverage gap.
inline constexpr unsigned kVerifiedEmpty=~0u;
struct Emission {
    const unsigned char* core;
    const unsigned char* command;
    const unsigned char* wrapper;
    const BodyId* ids;
    unsigned count,step;
    bool sphere;
};
struct Dispatch {
    bool (*verify)(unsigned first,unsigned& site,unsigned char* original) noexcept;
};
inline std::atomic<const Dispatch*> installed{nullptr};
struct Observer {
    bool (*residency)() noexcept;
    void (*claim)(streamworld::islands::Residence&,const streamworld::Window&,const unsigned char*,double,double,bool) noexcept;
    void (*commit)(streamworld::islands::Residence&,const streamworld::Window&,streamworld::FootingScan&,
                   streamworld::Occupancy&,bool) noexcept;
    unsigned (*route)(const Emission&,BodyId*) noexcept;
    void (*loaded)(const Emission&,const BodyId*,unsigned) noexcept;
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
