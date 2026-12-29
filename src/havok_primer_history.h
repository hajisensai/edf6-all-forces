// Only the game thread consumes these histories, after graph completion.
// Atomic worker mailboxes and the root index must outlive this storage.
#pragma once
#include "havok_primer_watch.h"
#include "step_fresh.h"
#include <memory>
#include <new>

namespace crew::perfprobe::primerwatch {
struct Counterpart {
    unsigned id=0,owner=0,table=0;
    Trail poses{};
};
struct Histories {
    Track tracked[RootIndex::kCapacity]{};
    Counterpart targets[RootIndex::kCapacity]{};
};

class HistoryStore {
    std::unique_ptr<Histories> rows_;
    stepfresh::Step stamp_=0;
    static Histories* Allocate() noexcept {return new(std::nothrow) Histories{};}
public:
    // A failed first allocation also records its mission. Do not try to
    // allocate (or log the failure) again on every subsequent death.
    bool Pending() const noexcept {return stamp_!=0;}
    bool Expired(bool enabled,stepfresh::Step now) const noexcept {
        return Pending() && (!enabled || !stepfresh::Fresh(stamp_,now,stepfresh::kMissionGap-1));
    }
    bool Ensure(stepfresh::Step now,Histories* (*make)() noexcept=Allocate) noexcept {
        if(!Pending() && now) {
            stamp_=now;
            rows_.reset(make());
        }
        return rows_!=nullptr;
    }
    Histories* operator->() noexcept {return rows_.get();}
    explicit operator bool() const noexcept {return rows_!=nullptr;}
    // The caller removes the published body IDs before releasing the rows.
    void Clear() noexcept {rows_.reset();stamp_=0;}
};
} // namespace crew::perfprobe::primerwatch
