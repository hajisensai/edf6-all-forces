#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <limits>

// Fixed-size scalar observations. No velocity, activation or object updates
// are issued by this probe. The game thread alone owns the sample history.
namespace crew::perfwake {
constexpr unsigned kMost=64,kPerClass=4,kSteps=120,kWriters=4,kOps=6;
struct Track {
    std::uint32_t id=0;
    char cls[96]{},sgo[128]{};
    unsigned round=0,crowd=0,quality=0,layer=0;
    bool dead=false,owned=false;
    unsigned seen=0,asleep=0,never=0,resets=0,islandMates=0;
    unsigned lowest=255,highest=0,last=0;
    float fastest=0;
    bool gone=false;
};
struct Reading {
    bool live,active;
    std::uint8_t counter;
    std::int32_t island;
    unsigned mates;
    float speed2;
};
inline void Add(Track& t,const Reading& r) noexcept {
    if(t.gone || t.seen>=kSteps)return;
    if(!r.live){t.gone=true;return;}
    ++t.seen;
    t.asleep+=!r.active;
    t.never+=r.counter==0xFF;
    t.resets+=t.last!=0xFF && r.counter<t.last;
    t.islandMates+=r.mates!=0;
    t.fastest=(std::max)(t.fastest,r.speed2);
    t.last=r.counter;
    t.lowest=(std::min)(t.lowest,t.last);
    t.highest=(std::max)(t.highest,t.last);
}
enum class Fate : unsigned char { sleepable,islandHeld,written,alive,unknown };
inline Fate Judge(const Track& t,std::uint64_t writes) noexcept {
    if(t.owned && !t.dead)return Fate::alive;
    if(!t.seen)return Fate::unknown;
    if(writes>=(t.seen+9)/10)return Fate::written;
    if(t.never*2>=t.seen)return Fate::sleepable;
    if(t.resets*10>=t.seen && t.islandMates*2>=t.seen)return Fate::islandHeld;
    if(!t.resets && t.highest)return Fate::sleepable;
    return Fate::unknown;
}
inline const char* Name(Fate fate) noexcept {
    switch(fate) {
    case Fate::sleepable:return "sleepable";
    case Fate::islandHeld:return "island";
    case Fate::written:return "written";
    case Fate::alive:return "alive";
    default:return "unknown";
    }
}

// Contents are discarded immediately after selecting a cohort. A class's
// live and spent bodies never compete for the same four sample positions.
struct Candidate {std::uintptr_t table;unsigned index;bool spent;};
struct Selection {
    unsigned count=0;
    struct Item {unsigned index,crowd;};
    Item items[kMost]{};
};
inline Selection ChooseSlots(Candidate* candidates,unsigned count) noexcept {
    Selection selected{};
    if(!count)return selected;
    std::sort(candidates,candidates+count,[](const Candidate& x,const Candidate& y) {
        if(x.spent!=y.spent)return x.spent;
        return x.table!=y.table ? x.table<y.table : x.index<y.index;
    });
    struct Group {unsigned begin,size;};
    Group groups[kMost]{};
    unsigned used=0;
    // At most the first 64 groups can ever receive a slot. Accumulate
    // them by population, breaking ties independently of spawn order.
    for(unsigned i=0;i<count;) {
        const unsigned begin=i++;
        const auto& c=candidates[begin];
        while(i<count && c.table==candidates[i].table && c.spent==candidates[i].spent)++i;
        unsigned at=0;
        for(;at<used;++at) {
            const auto& g=groups[at];
            const auto& first=candidates[g.begin];
            if(c.spent!=first.spent ? c.spent : (i-begin)>g.size)break;
        }
        if(at==kMost)continue;
        if(used<kMost)++used;
        for(unsigned j=used-1;j>at;--j)groups[j]=groups[j-1];
        groups[at]={begin,i-begin};
    }
    for(unsigned i=0;i<used && selected.count<kMost;++i) {
        const auto& g=groups[i];
        const unsigned n=(std::min)((std::min)(g.size,kPerClass),kMost-selected.count);
        for(unsigned k=0;k<n;++k) {
            const unsigned offset=n==1 ? (g.size-1)/2 : unsigned(std::uint64_t(k)*(g.size-1)/(n-1));
            selected.items[selected.count++]={candidates[g.begin+offset].index,g.size};
        }
    }
    return selected;
}

// The write interface can run on several object workers. Every counter
// carries the selection epoch as well as the atomic ID. A worker suspended
// after looking up the ID cannot write through to the next cohort, even
// when a new world reuses the very same interface and full body ID.
class WriteCounts {
    using Word=std::uint64_t;
    using Atomic=std::atomic<Word>;
    static_assert(Atomic::is_always_lock_free);
    static constexpr unsigned capacity=kMost*2;
    struct Slot {
        Atomic key{};
        Atomic writes[kOps]{},writers[kWriters]{};
    };
    Slot slots[capacity]{};
    std::atomic<std::uintptr_t> owner{0};
    Atomic active{0};
    unsigned epoch=0;
    static constexpr unsigned Hash(unsigned id) noexcept {return (id*0x9E3779B1u)>>25;}
    static_assert(capacity==128);
    static constexpr Word Tag(unsigned epochValue) noexcept {return Word(epochValue)<<32;}
    static void Increment(Atomic& counter,Word tag) noexcept {
        auto value=counter.load(std::memory_order_relaxed);
        while((value&Tag(~0u))==tag && unsigned(value)!=~0u)
            if(counter.compare_exchange_weak(value,value+1,std::memory_order_relaxed))break;
    }
public:
    struct Counts {
        unsigned writes[kOps]{},writers[kWriters]{};
        std::uint64_t Total() const noexcept {
            std::uint64_t n=0;
            for(unsigned v:writes)n+=v;
            return n;
        }
    };
    void Stop() noexcept {active.store(0,std::memory_order_release);}
    void Begin() noexcept {
        Stop();
        if(!++epoch)++epoch;
        for(auto& slot:slots)slot.key.store(0,std::memory_order_release);
    }
    // One unique body per selected slot. Failure cancels the whole round.
    unsigned Register(std::uint32_t id) noexcept {
        for(unsigned k=0,i=Hash(id);k<capacity;++k,i=(i+1)&(capacity-1)) {
            auto& slot=slots[i];
            const auto key=slot.key.load(std::memory_order_relaxed);
            if(key==(Tag(epoch)|id))break;
            if(key)continue;
            for(auto& w:slot.writes)w.store(Tag(epoch),std::memory_order_relaxed);
            for(auto& w:slot.writers)w.store(Tag(epoch),std::memory_order_relaxed);
            slot.key.store(Tag(epoch)|id,std::memory_order_release);
            return i;
        }
        return ~0u;
    }
    void Publish(std::uintptr_t writer) noexcept {
        owner.store(writer,std::memory_order_relaxed);
        active.store(Tag(epoch),std::memory_order_release);
    }
    void Record(std::uintptr_t writer,std::uint32_t id,unsigned op,unsigned caller) noexcept {
        const auto tag=active.load(std::memory_order_acquire);
        if(!tag || owner.load(std::memory_order_relaxed)!=writer || op>=kOps)return;
        for(unsigned k=0,i=Hash(id);k<capacity;++k,i=(i+1)&(capacity-1)) {
            auto& slot=slots[i];
            const auto key=slot.key.load(std::memory_order_acquire);
            if(!key)return;
            if(key!=(tag|id))continue;
            Increment(slot.writes[op],tag);
            if(!caller)return;
            for(auto& target:slot.writers) {
                auto expected=tag;
                if(target.compare_exchange_strong(expected,tag|caller,std::memory_order_relaxed) ||
                   expected==(tag|caller))return;
            }
            return;
        }
    }
    Counts Read(unsigned i) const noexcept {
        Counts result{};
        for(unsigned k=0;k<kOps;++k)result.writes[k]=unsigned(slots[i].writes[k].load(std::memory_order_relaxed));
        for(unsigned k=0;k<kWriters;++k)result.writers[k]=unsigned(slots[i].writers[k].load(std::memory_order_relaxed));
        return result;
    }
};
} // namespace crew::perfwake
