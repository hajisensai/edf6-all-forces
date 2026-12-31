// Per-view exact duplicate suppression for skinning constant buffers.
// Never carry GPU ownership across a view, a context switch or a re-entry.
// The game and the driver retain all resources. This table holds addresses
// only for equality checks and owns a byte copy of each confirmed write.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::native_bones {
struct UploadStats {
    unsigned attempts=0,eligible=0,duplicates=0,full=0;
    std::uint64_t saved=0;
    void Add(const UploadStats& row) noexcept {
        attempts+=row.attempts;
        eligible+=row.eligible;
        duplicates+=row.duplicates;
        full+=row.full;
        saved+=row.saved;
    }
};
struct UploadHistory {
    static constexpr unsigned kEntries=8192;
    static constexpr unsigned kArena=16u<<20;
    struct Entry {
        const void* buffer;
        const void* holder;
        const void* owner;
        unsigned epoch,offset,size;
    };
    Entry entries[kEntries]{};
    alignas(64) unsigned char arena[kArena];
    UploadStats stats{},rigid{},constants{};
    std::uint64_t generation=0,writes=0;
    unsigned epoch=0,used=0;
    bool updating=false,assembling=false;
    const void* context=nullptr;
    const void* deviceContext=nullptr;

    void Begin(std::uint64_t serial) noexcept {
        if(!++epoch){std::memset(entries,0,sizeof entries);++epoch;}
        used=0;
        context=deviceContext=nullptr;
        generation=serial;
        stats={};rigid={};constants={};
    }
    static unsigned Key(const void* buffer) noexcept {
        static_assert((kEntries&(kEntries-1))==0);
        return static_cast<unsigned>(((reinterpret_cast<std::uintptr_t>(buffer)>>4)*0x9E3779B97F4A7C15ull)>>51)&(kEntries-1);
    }
    bool Select(const void* ctx,const void* immediate) noexcept {
        if(!ctx || !immediate)return false;
        if(!context){context=ctx;deviceContext=immediate;}
        return context==ctx && deviceContext==immediate;
    }
    Entry& For(const void* buffer) noexcept {return entries[Key(buffer)];}
    void Invalidate(const void* buffer) noexcept {
        ++writes;
        auto& slot=For(buffer);
        if(slot.buffer==buffer)slot.epoch=0;
    }
    bool Same(const void* buffer,const void* holder,const void* owner,const void* src,unsigned bytes,UploadStats& cost) noexcept {
        const auto& slot=For(buffer);
        if(slot.epoch!=epoch || slot.buffer!=buffer || slot.holder!=holder || slot.owner!=owner ||
           slot.size!=bytes || std::memcmp(arena+slot.offset,src,bytes))return false;
        ++cost.duplicates;
        cost.saved+=bytes;
        return true;
    }
    void Remember(const void* buffer,const void* holder,const void* owner,const void* src,unsigned bytes,
                  unsigned offset,UploadStats& cost) noexcept {
        if(bytes>kArena-offset){++cost.full;return;}
        // Live palettes and material snapshots can be built at this
        // exact offset. Publish only after the native writer returned.
        if(src!=arena+offset)std::memcpy(arena+offset,src,bytes);
        // Field by field, in place. A braced Entry is built on the stack by 8-byte stores and copied by 16-byte loads:
        // no store holds a whole load, so the load waits until every store before it has left the store buffer, and
        // those are the driver's own, the palette just uploaded. That wait was most of this function (0.4 ms a frame).
        auto& slot=For(buffer);
        slot.buffer=buffer;
        slot.holder=holder;
        slot.owner=owner;
        slot.epoch=epoch;
        slot.offset=offset;
        slot.size=bytes;
        if(offset==used)used+=bytes;
    }
};
} // namespace crew::native_bones
