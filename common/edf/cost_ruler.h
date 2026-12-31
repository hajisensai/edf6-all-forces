// A fixed amount of work, timed on the thread that asks: what the same work costs here, now (another process on this core's other
// half, the clock the cores hold, memory shared with others), against what it costs in the machine's standard state
// (tools/perf_ruler.cpp calibrate). tools/perf_standard.py turns a measured cost into the standard one with it.
//
// Four parts, each blind to what the others show:
//   kClock  one chain of multiplies: only the core's clock. The other half of the core barely slows it.
//   kCore   eight chains over a table in L1: the clock, and the execution units shared with the core's other half.
//   kL3     a 2 MB set read twice, the second time timed: past L2, inside L3.
//   kDram   lines of a 64 MB set, each read again only after minutes: memory, as loaded as it is.
// Changing any of it changes what every stored result means: raise kVersion.
#pragma once
#include <cstdint>

namespace edf::ruler {
constexpr unsigned kVersion=1;
enum Part : unsigned { kClock,kCore,kL3,kDram,kParts };
struct Reading { std::uint64_t cycles[kParts]; };

class Ruler {
public:
    Ruler()=default;
    ~Ruler();
    Ruler(const Ruler&)=delete;
    Ruler& operator=(const Ruler&)=delete;
    // Its two sets, touched (about 20 ms). False: no memory, Take gives nothing.
    bool Prepare() noexcept;
    // One reading on the calling thread in its own cycles (QueryThreadCycleTime: time off the processor is not in it), about
    // 0.2 ms. `*spent`: the cycles of the whole call, what the caller takes off its own account.
    bool Take(Reading* out,std::uint64_t* spent) noexcept;
private:
    unsigned char* set_=nullptr;     // kL3's, then kDram's
    std::uint32_t starts_[8]{},far_[4]{};
    std::uint64_t seed_=0x9E3779B97F4A7C15ull;
};
// The compiler the work was built with (_MSC_FULL_VER): another one may write other instructions for it.
unsigned Compiler() noexcept;
}  // namespace edf::ruler
