#pragma once
#include "shield.h"
#include "netprobe.h"
#include <atomic>

namespace crew::bulletcandidates {
struct Facts { ShieldRules shield; bool session=false; };
inline std::atomic<const Facts*> published{nullptr};
// Without a sweep each candidate reads what it needs itself.
inline const Facts* Current() noexcept { return published.load(std::memory_order_acquire); }
// The game thread must join all workers before the sweep's facts go out of scope.
class Scope {
public:
    Scope() noexcept {
        TakeShieldRules(facts_.shield);
        facts_.session=InSession();
        before_=published.exchange(&facts_,std::memory_order_acq_rel);
    }
    ~Scope() { published.store(before_,std::memory_order_release); }
    Scope(const Scope&)=delete;
    Scope& operator=(const Scope&)=delete;
private:
    Facts facts_; const Facts* before_=nullptr;
};
}  // namespace crew::bulletcandidates
