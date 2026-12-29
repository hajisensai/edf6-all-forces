#pragma once
#include <atomic>
#include <cstdint>

namespace crew::geometry12 {
constexpr bool MeshSettings(bool field,bool shadow,bool shared,bool multi,bool colour) noexcept {
    return field && shadow && shared && multi && colour;
}

// Permission belongs to one render view. Off -> on between callbacks
// still changes the generation, so a new mission cannot reuse old seals.
// Zero is reserved for independent offline fixtures and the pre-existing
// standalone terrain mode. Install the gate before redirecting any draw.
class Session {
    std::atomic<std::uint64_t> generation{0};
public:
    void RequireOffline() noexcept {
        std::uint64_t zero=0;
        generation.compare_exchange_strong(zero,2,std::memory_order_acq_rel);
    }
    void Set(bool allowed) noexcept {
        auto before=generation.load(std::memory_order_acquire);
        while(before && bool(before&1u)!=allowed) {
            const auto after=((before>>1)+1)*2+std::uint64_t(allowed);
            if(generation.compare_exchange_weak(before,after,std::memory_order_acq_rel,
                                                std::memory_order_acquire))return;
        }
    }
    bool Refresh(std::uint64_t& view) const noexcept {
        const auto now=generation.load(std::memory_order_acquire);
        if(view==now)return false;
        view=now;return true;
    }
    bool Current(std::uint64_t view) const noexcept {
        const auto now=generation.load(std::memory_order_acquire);
        return !now || ((now&1u) && now==view);
    }
};
inline Session session;
inline thread_local std::uint64_t ticket=0;
inline bool Current() noexcept {return session.Current(ticket);}
inline bool Refresh() noexcept {return session.Refresh(ticket);}
} // namespace crew::geometry12
