// Native area callbacks are synchronous (0x5427BC forwards the
// caller's GDI unchanged to 0x542860). A returning shell constructs a
// fresh local GDI for that invocation only. Two different shells can
// reuse the same stack address on the same frame, at the same point.
#pragma once
#include "terrain_destruct_logic.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace terraindig::blast {

class Dispatch {
    inline static thread_local Dispatch* top=nullptr;
    Dispatch* previous;
    const void* packet;
public:
    bool accepted=false,suppressed=false;
    bool Handled() const noexcept {return accepted || suppressed;}

    explicit Dispatch(const void* gdi) noexcept:previous(top),packet(gdi){top=this;}
    Dispatch(const Dispatch&)=delete;
    Dispatch& operator=(const Dispatch&)=delete;
    ~Dispatch() noexcept {top=previous;}

    static Dispatch* Current(const void* gdi) noexcept {
        if(gdi)for(auto* scope=top;scope;scope=scope->previous)if(scope->packet==gdi)return scope;
        return nullptr;
    }
};

// Stock calls keep the established (GDI, exact centre, frame) test.
// An index over the address and frame only remains correct when an
// origin shift translates the centre in place. Collisions cost more
// comparisons and never evict a different live receipt.
class Recent {
    static constexpr unsigned kBuckets=1024u;
    struct Row {Seen event;std::size_t next;};
    std::vector<Row> rows;
    std::array<std::size_t,kBuckets> first{};
    std::size_t& Head(const Seen& event) noexcept {
        const auto address=reinterpret_cast<std::uintptr_t>(event.gdi);
        const auto mix=(address>>4)^(address>>14)^(address>>24)^event.frame;
        return first[mix&(kBuckets-1u)];
    }
public:
    bool Contains(const Seen& event) noexcept {
        for(auto i=Head(event);i;i=rows[i-1].next)if(Same(rows[i-1].event,event))return true;
        return false;
    }
    void Add(const Seen& event) {
        auto& head=Head(event);
        rows.push_back(Row{event,head});
        head=rows.size();
    }
    template<class Fn> void Each(Fn visit) noexcept {
        for(auto& row:rows)visit(row.event);
    }
    void Expire(std::uint64_t now) noexcept {
        if(rows.empty())return;
        first.fill(0);
        std::size_t used=0;
        for(const auto& row:rows) {
            const auto recorded=row.event.frame;
            if(now>recorded && now-recorded>1)continue;
            auto& head=Head(row.event);
            rows[used]=Row{row.event,head};
            head=++used;
        }
        rows.resize(used);
        if(!used && rows.capacity()>4096)std::vector<Row>{}.swap(rows);
    }
    void clear() noexcept {
        first.fill(0);
        std::vector<Row>{}.swap(rows);
    }
    std::size_t Size() const noexcept {return rows.size();}
};

enum class Result {Added,Duplicate,NoMemory};
template<class Queue,class Event>
Result Record(Queue& queue,Recent& recent,const Event& event,const Seen& key) noexcept {
    auto* scope=Dispatch::Current(key.gdi);
    if(scope ? scope->Handled() : recent.Contains(key))return Result::Duplicate;
    const auto size=queue.size();
    try {
        queue.push_back(event);
        if(scope)scope->accepted=true;
        else recent.Add(key);
        return Result::Added;
    } catch(...) {
        if(queue.size()!=size)queue.pop_back();
        return Result::NoMemory;
    }
}
} // namespace terraindig::blast
