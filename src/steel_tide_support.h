#pragma once
#include "barrage_plan.h"

namespace crew::combined_arms {
// Mission seconds after deployment. Consume missed calls instead of dumping
// them all at once after a pause, authority change or unavailable caller.
struct SteelSupport {
    using Kind = barrage::Kind;
    static constexpr float Damage(Kind k) noexcept {
        return k == Kind::katyusha ? 650.0f : k == Kind::creeping ? 850.0f : 1000.0f;
    }
    unsigned next = 0;
    std::uint64_t start = 0, retry = 0;
    bool begun = false;

    template<class Fire>
    void Step(std::uint64_t now, bool authority, Fire fire) noexcept {
        if (!begun) { start = now; begun = true; }
        constexpr unsigned seconds[] = {96, 155, 227};
        constexpr float depth[] = {980, 1250, 1500};
        constexpr float lane[] = {0, -940, 940};
        constexpr Kind kinds[] = {Kind::katyusha, Kind::creeping, Kind::cluster};
        while (next < 9) {
            const unsigned wave = next / 3, side = next % 3;
            const auto due = start + 1000u * (seconds[wave] + 3u * side);
            if (now < due) return;
            if (!authority || now >= due + 2000u) { ++next; continue; }
            if (now < retry) return;
            if (fire(kinds[wave], lane[side], depth[wave])) ++next;
            else retry = now + 500u;
            return;
        }
    }
};
}
