// The native batch at 0x237D35 reads BulletSystem +0x10 before
// traversing the list rooted at +8. Keep collection and rebasing on
// that same roster, including salvos larger than either former limit.
#pragma once
#include <cstddef>
#include <cstdint>
#include <limits>
namespace crew::streamworld {
constexpr std::size_t kRoundListSize=0x10;
class RoundWalk {
    std::uint64_t limit_=0,visited_=0;
    const void* anchor_=nullptr;
    std::uint64_t span_=1,left_=1;
    bool truncated_=false;
public:
    explicit RoundWalk(std::uint64_t length) noexcept:limit_(length) {
        // The game counts its processed rows in signed 32-bit fields.
        // Do not start an enormous walk from a damaged list header.
        if(length>static_cast<std::uint64_t>((std::numeric_limits<int>::max)()))limit_=0;
    }
    bool Next(const void* node) noexcept {
        if(truncated_ || visited_==limit_ || node==anchor_) {
            truncated_=true;return false;
        }
        // A corrupt count alone must not allow a short cycle to spin.
        // Compare against a checkpoint at powers of two, using only
        // addresses the owning walk already obtained.
        if(!anchor_)anchor_=node;
        else if(!--left_) {
            anchor_=node;span_*=2;left_=span_;
        }
        ++visited_;
        return true;
    }
    bool Truncated() const noexcept {return truncated_;}
};
} // namespace crew::streamworld
