// Cross-thread revocation for optional observations only. The native
// owner and game thread slot stay outside this type. A collision in the
// small revision table can only discard an additional observation.
#pragma once
#include <algorithm>
#include <array>
#include <bitset>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace crew::gpufx::rays {
struct ObservationStamp {
    static constexpr unsigned kLanes=4096;
    static inline std::array<std::atomic<std::uint64_t>,kLanes> revisions{};
    static inline std::atomic<std::uint64_t> epoch{1},changes{1};
    unsigned record=0;
    std::uint64_t mission=0,version=0;
    static ObservationStamp Read(unsigned index) noexcept {
        return {index,epoch.load(std::memory_order_acquire),
            revisions[index%kLanes].load(std::memory_order_acquire)};
    }
    static void Revoke(unsigned index) noexcept {
        revisions[index%kLanes].fetch_add(1,std::memory_order_release);
        changes.fetch_add(1,std::memory_order_release);
    }
    static void Reset() noexcept {
        epoch.fetch_add(1,std::memory_order_release);
        changes.fetch_add(1,std::memory_order_release);
    }
    bool Current() const noexcept {
        return mission==epoch.load(std::memory_order_acquire) &&
            version==revisions[record%kLanes].load(std::memory_order_acquire);
    }
    bool Replace() noexcept {
        // A damage event racing the inspection always wins. The next
        // ordinary observation will make a new candidate.
        auto expected=version;
        if(!revisions[record%kLanes].compare_exchange_strong(expected,version+1,std::memory_order_acq_rel))
            return false;
        ++version;
        changes.fetch_add(1,std::memory_order_release);
        return Current();
    }
};
struct ObservedOwner {
    explicit ObservedOwner(ObservationStamp identity):stamp(identity){}
    ObservationStamp stamp;
    std::atomic<std::uint64_t> ownerUntil{0},poseUntil{0};
    void Confirm(std::uint64_t now,bool pose) noexcept {
        // Map slots are swept every second. An owner-only match never
        // renews the independent draw/body/standing observation.
        if(pose)poseUntil.store(now+6000,std::memory_order_release);
        ownerUntil.store(now+2500,std::memory_order_release);
    }
    std::uint64_t Deadline() const noexcept {
        return (std::min)(ownerUntil.load(std::memory_order_acquire),poseUntil.load(std::memory_order_acquire));
    }
    bool Current(std::uint64_t now) const noexcept {return stamp.Current() && now<Deadline();}
    bool Admit(std::uint64_t now) const noexcept {
        // A near-expiry owner must not invalidate a whole optional batch
        // immediately after the 200 ms survey hands off to the worker.
        const auto end=Deadline();
        return stamp.Current() && now<end && end-now>=350;
    }
};
using ObservedIdentity=std::shared_ptr<const ObservedOwner>;
inline constexpr unsigned kTrackedOwners=512;
using OwnerMask=std::bitset<kTrackedOwners>;
struct ObservationGuard {
    std::vector<ObservedIdentity> identities;
    mutable std::atomic<std::uint64_t> checked{0},until{0};
    bool Current(std::uint64_t now) const noexcept {
        const auto start=ObservationStamp::changes.load(std::memory_order_acquire);
        if(start==checked.load(std::memory_order_acquire) && now<until.load(std::memory_order_relaxed))return true;
        std::uint64_t limit=UINT64_MAX;
        for(const auto& id:identities) {
            if(!id || !id->stamp.Current())return false;
            limit=(std::min)(limit,id->Deadline());
        }
        if(now>=limit || start!=ObservationStamp::changes.load(std::memory_order_acquire))return false;
        until.store(limit,std::memory_order_relaxed);
        checked.store(start,std::memory_order_release);
        return true;
    }
    OwnerMask Live(std::uint64_t now) const noexcept {
        OwnerMask live;
        if(identities.size()>live.size())return live;
        if(Current(now))live.set();
        else for(std::size_t i=0;i<identities.size();++i)
            if(identities[i] && identities[i]->Current(now))live.set(i);
        return live;
    }
    bool Covers(const OwnerMask& used,std::uint64_t now) const noexcept {
        return used.none() || Current(now) || (used&~Live(now)).none();
    }
};
using ObservationGuardRef=std::shared_ptr<const ObservationGuard>;
} // namespace crew::gpufx::rays
