// Emit the actual mission planner's ground impacts on the simulator's flat map.
#include "steel_tide_support.h"
#include <cstdio>

int main() {
    using Timer = crew::combined_arms::SteelSupport;
    namespace b = crew::barrage;
    Timer schedule;
    for (unsigned ms=0; ms<=245000; ms+=1000) {
        schedule.Step(ms, true, [ms](Timer::Kind kind, float x, float z) {
            b::Setup setup;
            setup.steel = true;
            setup.worldHalf = 3800;
            setup.target[0] = x;
            setup.target[2] = z;
            const int index = static_cast<int>(kind);
            setup.seed = b::Seed(setup.target, setup.heading, index);
            b::Round rounds[b::kMaxRounds];
            const int count = b::Plan(kind, setup, [](float,float,float){return 0.f;}, rounds, b::kMaxRounds);
            for (int i=0; i<count; ++i) {
                const auto& r = rounds[i];
                if (r.splitAt >= 0) continue; // the carrier expires without a ground explosion
                std::printf("%s %.4f %.3f %.3f %.2f %.2f\n", b::kKindNames[index],
                            ms/1000.0 + (r.launch+r.flight)/60.0, r.to[0], r.to[2],
                            r.blast, Timer::Damage(kind)*r.share);
            }
            return true;
        });
    }
    return schedule.next == 9 ? 0 : 1;
}
