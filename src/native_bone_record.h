#pragma once
// System_RecordDraw walks a contiguous array of live object pointers.
// The slot may change a later object or its dispatch table and publishes
// Umbra placements and attachment updates. Every call remains on the
// owner thread, in native order. Only cache-line fetches run ahead.
#include "native_bone_range.h"
#include "edf/memory.h"
#include "edf/patch.h"
#include <atomic>
#include <immintrin.h>
#include <memory>
#include <new>

namespace crew::native_bones::record {
using Address=std::uintptr_t;
using Object=unsigned char*;
using Visit=void(__fastcall*)(Object);
inline void Warm(Address at) noexcept {
    _mm_prefetch(reinterpret_cast<const char*>(at),_MM_HINT_T0);
}
inline void Invoke(Object obj) {
    const auto* table=edf::At<const unsigned char*>(obj,0);
    edf::At<Visit>(table,0x18)(obj);
}

// These are hints for PREFETCHT0 only. A recycled address, an old row,
// or a collision cannot supply a pointer for a load, a write or a call.
// No game reference is held. Only SyncPose can publish a known span.
struct Hints {
    struct Row {
        Address object=0,inst=0,bones=0,pose=0,model=0;
        unsigned count=0;
    };
    Row rows[4096]{};
    Address current=0;
    Row& Index(Address object) noexcept {
        return rows[((object>>4)*0x9E3779B97F4A7C15ull)>>52];
    }
    void Note(Object inst,const unsigned char* records,float* pose,const unsigned char* model,unsigned count) noexcept {
        if(!current)return;
        Index(current)={current,reinterpret_cast<Address>(inst),reinterpret_cast<Address>(records),
                        reinterpret_cast<Address>(pose),reinterpret_cast<Address>(model),count};
        current=0;
    }
    void Prepare(Address object) noexcept {
        Warm(object);
        const Row& h=Index(object);
        if(h.object!=object || !h.inst)return;
        // inst is AnimationModel+0xA0. Stage its Umbra owner, pose,
        // bounds flag, draw bit and attachment list, then the first
        // records before BoundsPoseAvx takes over within this model.
        Warm(h.inst-0x90);
        Warm(h.inst);
        Warm(h.inst+0x30);
        Warm(h.inst+0xB0);
        Warm(h.inst+0x27C);
        Warm(h.inst+0x3E8);
        Warm(h.model+0xF0);
        Warm(h.pose);
        for(unsigned i=0;i<4 && i<h.count;++i) {
            Warm(h.bones+i*kStride+9);
            Warm(h.bones+i*kStride+kWorld);
            Warm(h.bones+i*kStride+kWorld+64);
        }
    }
};
inline std::unique_ptr<Hints> history;
inline std::atomic_flag busy=ATOMIC_FLAG_INIT;
inline thread_local Hints* active=nullptr;

inline void __fastcall Walk(Object const* first,Object const* end) {
    constexpr std::ptrdiff_t lead=8;
    auto* const prior=active;
    const bool owner=end-first>lead && !busy.test_and_set(std::memory_order_acquire);
    auto* const hints=owner ? history.get() : nullptr;
    active=hints;
    __try {
        if(hints) {
            const auto* const stop=end-lead;
            while(first!=stop) {
                hints->Prepare(reinterpret_cast<Address>(first[lead]));
                auto* const object=*first++;
                hints->current=reinterpret_cast<Address>(object);
                Invoke(object);
            }
            while(first!=end) {
                auto* const object=*first++;
                hints->current=reinterpret_cast<Address>(object);
                Invoke(object);
            }
        } else {
            for(;first!=end;++first)Invoke(*first);
        }
    } __finally {
        active=prior;
        if(owner)busy.clear(std::memory_order_release);
    }
}

// The two cursors are in RBX and RSI. Both branches of the following
// viewport loop write RBX before its next use, at 0x11979A7 / 0x119801F.
// Keep the original empty-list branch, stack frame and shadow space.
constexpr unsigned kSite=0x1197950;
constexpr unsigned char kLoop[]={0x48,0x8B,0x0B,0x48,0x8B,0x01,0xFF,0x50,0x18,
                                 0x48,0x83,0xC3,0x08,0x48,0x3B,0xDE,0x75,0xEE};
inline bool Install(unsigned char* base) noexcept {
    if(history)return false;
    history.reset(new(std::nothrow) Hints);
    if(!history)return false;
    unsigned char code[]={0x48,0x8B,0xCB,0x48,0x8B,0xD6,0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xD0};
    static_assert(sizeof(code)==sizeof(kLoop));
    edf::Put(code,8,&Walk);
    if(edf::PatchCode(base+kSite,kLoop,code,sizeof(code)))return true;
    history.reset();
    return false;
}
} // namespace crew::native_bones::record
