// One owner of the *completed* simulation step. Installation and the
// listeners run only on the game thread. A frame consumes at most one
// lease, shared by all picture stages for that window.
#pragma once
#include "snapshot.h"
#include "picture_modes.h"
#include "plugin_log.h"

namespace crew::snapshot::feed {
using AfterStep=void(*)(void* system,void* step,std::int64_t end) noexcept;
bool Install() noexcept;
bool Add(AfterStep fn) noexcept;

// Called by the recording owner after latching the mode, before the
// recording touches any model. The probe uses its own recorder instead.
bool Select(bool poses,bool probe) noexcept;
bool Captured(std::uint64_t& tick) noexcept;
bool Open(const void* system,std::uint64_t tick,float alpha) noexcept;
const FrameView& View() noexcept;  // borrowed until Close, empty on any miss
void Close() noexcept;
void Reset() noexcept;

// A probe is a separate reader. Remove unavailable modes, including the
// dependent modes, before any observer can touch the snapshot buffer.
inline picture::Modes Resolve(picture::Modes requested,picture::Modes ready,bool probe) noexcept {
    static bool conflict=false;
    const bool refused=probe && picture::Close(requested).poses;
    if(refused && !conflict)Log("PICTURE poses off: SnapshotProbe");
    conflict=refused;
    if(probe)ready.poses=false;
    return picture::Available(requested,ready);
}
}  // namespace crew::snapshot::feed
