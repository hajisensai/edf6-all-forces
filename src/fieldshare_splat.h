// FMB polygon leaves can have different vertices, indices, grid origins
// and layer maps but exactly the same 80-byte-per-cell weight array.
// One bank exists only during the synchronous build of a validated,
// non-editable, retired surface. Every mesh owns an ordinary native copy.
#pragma once
#include "content_hash.h"
#include "gpufx/gpufx_efs_d3d.h"
#include <array>
#include <atomic>
#include <cstdint>

namespace crew::terrain_splat {
using gpufx::efspool::Native;
using DestroyFn=void(__fastcall*)(Native*);
constexpr unsigned kStride=0x50;
struct Key {
    void* device=nullptr;
    unsigned count=0;
    std::array<unsigned char,32> digest{};
    bool Set(void* d,unsigned stride,unsigned n,const void* data) noexcept {
        if(!d || !data || stride!=kStride || !n || n>32768)return false;
        const auto hash=content::LoadHash();
        device=d;count=n;
        return hash && hash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,static_cast<PUCHAR>(const_cast<void*>(data)),
                            stride*n,digest.data(),static_cast<ULONG>(digest.size()))>=0;
    }
    bool operator==(const Key& other) const noexcept {
        return device==other.device && count==other.count && digest==other.digest;
    }
};

class Bank {
    struct Slot {Key key;Native held{};};
    static constexpr unsigned kSlots=1024;
    SRWLOCK guard_=SRWLOCK_INIT;
    Slot slots_[kSlots]{};
    DestroyFn destroy_;
    Slot* Find(const Key& key) noexcept {
        unsigned i=(key.digest[0]+(unsigned(key.digest[1])<<8))&(kSlots-1);
        for(unsigned k=0;k<kSlots;++k,i=(i+1)&(kSlots-1)) {
            auto& slot=slots_[i];
            if(!slot.held.ctrl || slot.key==key)return &slot;
        }
        return nullptr;
    }
public:
    unsigned saved=0;
    std::atomic<unsigned> hits{0},races{0};
    std::atomic<std::uint64_t> bytes{0};
    explicit Bank(DestroyFn destroy) noexcept : destroy_(destroy) {}
    Bank(const Bank&)=delete;
    Bank& operator=(const Bank&)=delete;
    ~Bank() {
        // The native initializer synchronizes all chunk workers. Releasing
        // these temporary references never occurs under a registry lock.
        for(auto& s:slots_)if(s.held.ctrl)destroy_(&s.held);
    }
    bool Borrow(const Key& key,Native& out) noexcept {
        if(out.ctrl || out.resource || out.renderer || out.alias)return false;
        AcquireSRWLockShared(&guard_);
        const auto* slot=Find(key);
        const bool ok=slot && slot->held.ctrl && slot->held.vt==out.vt;
        if(ok)gpufx::efspool::Copy(out,slot->held);
        ReleaseSRWLockShared(&guard_);
        if(ok) {
            hits.fetch_add(1,std::memory_order_relaxed);
            bytes.fetch_add(kStride*key.count,std::memory_order_relaxed);
        }
        return ok;
    }
    // Called between the synchronous native creation and returning the
    // finished mesh. Two workers can both have missed the same key. In
    // that case transfer our unpublished owner to the caller for release,
    // giving this mesh its own reference to the already validated result.
    Native Keep(const Key& key,Native& source) noexcept {
        Native release{};
        if(!source.ctrl || !source.resource || source.resource!=source.alias || !source.renderer)return release;
        AcquireSRWLockExclusive(&guard_);
        auto* slot=Find(key);
        if(slot && !slot->held.ctrl) {
            slot->key=key;
            gpufx::efspool::Copy(slot->held,source);
            ++saved;
        } else if(slot && slot->held.ctrl!=source.ctrl && slot->held.vt==source.vt &&
                  slot->held.renderer==source.renderer && slot->held.resource!=source.resource) {
            release=source;
            gpufx::efspool::Copy(source,slot->held);
        }
        ReleaseSRWLockExclusive(&guard_);
        if(release.ctrl) {
            hits.fetch_add(1,std::memory_order_relaxed);
            races.fetch_add(1,std::memory_order_relaxed);
            bytes.fetch_add(kStride*key.count,std::memory_order_relaxed);
        }
        return release;
    }
};
} // namespace crew::terrain_splat
