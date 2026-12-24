// The lists of map_packs.cpp that need no game (tools/streamworld_props_check.cpp runs them).
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <functional>
#include <vector>

namespace crew::mappacks {
// The open packs a lookup falls back on. A lookup's first hit in a pack loads the model, tens of milliseconds: it runs outside
// the lock, its passes counted per pack, so the game thread putting another pack in or taking one out never waits for it. A
// pack out of the list (Remove) may be closed once no pass is in it (Idle): none can start in it any more.
template<int N> class LiveList {
public:
    struct Pass { int n=0; int ids[N]; void* caches[N]; };
    int Count() const noexcept { return count_.load(std::memory_order_acquire); }
    // The packs there are now, each held open until Leave. False (nothing held): `asker` is one of them (its own lookups stay in it).
    bool Enter(const void* asker,Pass& p) noexcept {
        p.n=0;
        AcquireSRWLockShared(&lock_);
        for(int i=0;i<N;++i) {
            if(!caches_[i])continue;
            if(caches_[i]==asker){p.n=0;ReleaseSRWLockShared(&lock_);return false;}
            p.ids[p.n]=i;p.caches[p.n++]=caches_[i];
        }
        for(int k=0;k<p.n;++k)passes_[p.ids[k]].fetch_add(1,std::memory_order_relaxed);
        ReleaseSRWLockShared(&lock_);
        return true;
    }
    void Leave(const Pass& p) noexcept { for(int k=0;k<p.n;++k)passes_[p.ids[k]].fetch_sub(1,std::memory_order_release); }
    // f(resource) for each under the lock until one returns true: for what only reads, never loads.
    template<class F> bool Any(F&& f) noexcept {
        bool hit=false;
        AcquireSRWLockShared(&lock_);
        for(int i=0;i<N && !hit;++i)if(caches_[i])hit=f(resources_[i]);
        ReleaseSRWLockShared(&lock_);
        return hit;
    }
    void Add(int id,void* cache,unsigned char* resource) noexcept {
        AcquireSRWLockExclusive(&lock_);
        if(!caches_[id])count_.fetch_add(1,std::memory_order_release);
        caches_[id]=cache;resources_[id]=resource;
        ReleaseSRWLockExclusive(&lock_);
    }
    void Remove(int id) noexcept {
        AcquireSRWLockExclusive(&lock_);
        if(caches_[id])count_.fetch_sub(1,std::memory_order_release);
        caches_[id]=nullptr;resources_[id]=nullptr;
        ReleaseSRWLockExclusive(&lock_);
    }
    bool Idle(int id) const noexcept { return passes_[id].load(std::memory_order_acquire)==0; }
private:
    SRWLOCK lock_=SRWLOCK_INIT;
    void* caches_[N]{};
    unsigned char* resources_[N]{};
    std::atomic<int> passes_[N]{};
    std::atomic<int> count_{0};
};

// The references held on resources from outside the tables listing them: over the distinct entries, uses(entry) less the times it
// is listed. However many there are (a real place's block of buildings has 7000-15000). Sorts `entries`.
template<class T,class F> int OutsideRefs(std::vector<T*>& entries,F&& uses) {
    std::sort(entries.begin(),entries.end(),std::less<T*>());
    int refs=0;
    for(std::size_t i=0;i<entries.size();) {
        std::size_t end=i+1;
        while(end<entries.size() && entries[end]==entries[i])++end;
        const int more=static_cast<int>(uses(entries[i]))-static_cast<int>(end-i);
        if(more>0)refs+=more;
        i=end;
    }
    return refs;
}

// The pack a tick looks at: of the closing ones not kept for the scene, whose last count is everyMs old, the one counted
// longest ago. One a tick, for a count walks all a pack has and a close takes milliseconds. -1: none.
struct Closing { bool closing=false,kept=false; unsigned long long counted=0; };
template<class F> int NextToClose(int slots,F&& at,unsigned long long now,unsigned long long everyMs) noexcept {
    int next=-1;
    unsigned long long oldest=0;
    for(int i=0;i<slots;++i) {
        const Closing c=at(i);
        if(!c.closing || c.kept || now-c.counted<everyMs || (next>=0 && c.counted>=oldest))continue;
        next=i;oldest=c.counted;
    }
    return next;
}

// The slot a new pack takes: a free one, else one whose pack no user holds, closed for it. free(i) / close(i) (true: closed
// now, nothing held its resources). -1: every pack is held.
template<class F,class C> int SlotFor(int slots,F&& free,C&& close) noexcept {
    for(int i=0;i<slots;++i)if(free(i))return i;
    for(int i=0;i<slots;++i)if(close(i))return i;
    return -1;
}
}  // namespace crew::mappacks
