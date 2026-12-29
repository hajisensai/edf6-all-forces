// The player's notice of an online channel that does not come up (docs/notes/support-network.md 「玩家提示」): pure, no game
// (tests/support_net_runtime_test.cpp drives it through support_net.cpp). Until 2026-12-15 only the log said why
// ("SUPPORT NET transport: EDF6Coop extension room not ready"): the map's support, the Q marks, the commands and every
// other online feature just did nothing, and the player could not tell which machine lacked what.
// support_net.cpp RunSupportNetTick says each frame why the channel is down (Down) or that it is up (none); the HUD
// (hud.cpp NetBanner) shows the cause's text once the same cause has held kAfterMs (the transport's own blips are
// shorter), for kShowMs, again every kRepeatMs while it holds.
#pragma once
#include <cstdint>

namespace crew::net_notice {
enum class Down : std::uint8_t {
    none,       // up, offline, or the plugin off
    noCoop,     // this machine has no EDF6Coop.dll loaded
    oldCoop,    // this machine's EDF6Coop has no extension ABI 3 (older than 2.11.0, or its admission gate off)
    gate,       // this machine's EDF6Coop has not admitted this mission yet
    room,       // EDF6Coop's room has no participant list yet (the members still loading the mission)
    link,       // up, but a member's link is down (a guest: its host's; the host: a guest's), EDF6Coop reconnecting it
    rejected,   // the room's snapshot does not read (its peer list or host identity)
    reshaped,   // a member left or joined mid-mission: the online channels wait for the next mission
};
constexpr std::uint64_t kAfterMs=4000,kShowMs=10000,kRepeatMs=60000;

class Notice {
public:
    // This frame's cause at `now` (ms).
    void See(Down cause,std::uint64_t now) noexcept {
        if(cause!=cause_){cause_=cause;since_=now;}
    }
    // The cause to show at `now`, none when nothing is.
    Down Showing(std::uint64_t now) const noexcept {
        if(cause_==Down::none || now<since_+kAfterMs)return Down::none;
        return (now-since_-kAfterMs)%kRepeatMs<kShowMs ? cause_ : Down::none;
    }
    Down Cause() const noexcept { return cause_; }
    void Reset() noexcept { cause_=Down::none;since_=0; }
private:
    Down cause_=Down::none;
    std::uint64_t since_=0;
};
}  // namespace crew::net_notice
