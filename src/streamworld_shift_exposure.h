// EfsExposureBullet, type 1 in the native projectile dispatcher. This
// cache is a world transform with two LOCAL endpoints, not a second
// ballistic position. The non-collision native step and its two stock
// endpoint readers are exercised in streamworld_shift_exposure_test.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace swshift::exposure {
constexpr std::size_t kCore=0x140,kMode=0xAF0,kFlags=0xAF4,kEmitter=0x9E0,kStorage=0xBF0;
constexpr std::size_t kCacheBytes=0x80,kMatrixBytes=0x40,kObjectBytes=0x1090;
constexpr unsigned kTable=0x179ED48,kDispatch=0x233BD0,kStart=0x231910,kEnd=0x231AB0,kRefresh=0x2439B0;
constexpr std::uint32_t kAttached=0x2000,kDetached=0x4000,kInactive=0x8001;

struct Code {unsigned start,stop;std::uint64_t hash;};
// EDF.dll 0x678CCB46. The only call to 0x235280 is from the above
// class. It allocates 0x80 bytes, swaps out and frees its old buffer,
// and copies a normalized emitter transform into rows 0..3. The
// destructor frees that same allocation. No shared matrix is owned.
constexpr Code kSites[]{
    {0x2409E9,0x240A08,0x60815A740440BD3Cull}, // exclusive 0x1090-byte object
    {0x240C71,0x240C7B,0x7A7BCB52B4263CE5ull}, // subtype table at object +0
    {0x240E87,0x240E93,0x19075FDEA028636Eull}, // EfsExposureBullet constructor
    {0x235280,0x235540,0xE6A3CE2C4158F651ull}, // type tag, allocation, exclusive swap, first pose
    {0x2305A9,0x2305BF,0x10EDABF0DA35157Aull}, // matching free
    {0x233C53,0x233C97,0xDE02C562A6BBB2C7ull}, // mode 1 goes to 0x234420
    {0x234420,0x234982,0x2E992880F73B605Eull}, // refresh and both point transforms, before hooked cast
    {0x23499A,0x2349A9,0xC4B8E4DD3DCDFA6Cull}, // release when +D34 bit 0 is clear
    {0x2439B0,0x2439DC,0x1092BC596F8B4EEDull}, // reconnect only until detached step
    {0x231910,0x2319EC,0x9CDE578A69834FC0ull}, // independently readable start
    {0x231AB0,0x231B8C,0x178854F43EEAC85Aull}, // independently readable end
    {0x235F30,0x235F93,0x4ECD109F136D66C1ull}, // attached copy only
};
inline bool Version(const unsigned char* image) noexcept {
    for(const auto& site:kSites) {
        std::uint64_t h=0xCBF29CE484222325ull;
        for(unsigned i=site.start;i<site.stop;++i)h=(h^image[i])*1099511628211ull;
        if(h!=site.hash)return false;
    }
    return true;
}

// A roster is the complete registration list after removal of duplicate
// core addresses. Never touch a private range if any other core,
// emitter or private cache could refer to even a part of that range.
class Roster {
    struct Span {std::uintptr_t lo,hi;const void* owner;};
    std::vector<Span> spans_;
    bool complete_=true,sealed_=false;
    void Add(const void* address,std::size_t length,const void* owner=nullptr) {
        if(!address)return;
        const auto at=reinterpret_cast<std::uintptr_t>(address);
        if(at>(std::numeric_limits<std::uintptr_t>::max)()-length){complete_=false;return;}
        spans_.push_back({at,at+length,owner});
    }
public:
    void Register(const void* core,const void* object,const void* emitter,const void* data,bool exposure=true) {
        if(sealed_ || !core || !object){complete_=false;return;}
        Add(object,exposure ? kObjectBytes : kCore+0xD38);
        Add(emitter,kMatrixBytes);
        Add(data,kCacheBytes,core);
    }
    void Seal() noexcept {
        if(sealed_)return;
        std::sort(spans_.begin(),spans_.end(),[](const Span& a,const Span& b){return a.lo<b.lo;});
        std::uintptr_t end=0;
        for(std::size_t i=0;i<spans_.size();++i) {
            auto& row=spans_[i];
            if(row.lo<end || (i+1<spans_.size() && row.hi>spans_[i+1].lo))row.owner=nullptr;
            end=(std::max)(end,row.hi);
        }
        sealed_=true;
    }
    bool Owns(const void* core,const void* data) const noexcept {
        if(!core || !data || !sealed_ || !complete_)return false;
        const auto start=reinterpret_cast<std::uintptr_t>(data);
        const auto pos=std::lower_bound(spans_.begin(),spans_.end(),start,
            [](const Span& item,std::uintptr_t address){return item.lo<address;});
        return pos!=spans_.end() && pos->lo==start && pos->owner==core;
    }
};

enum class Result { Skipped, Unproven, Shared, Invalid, Moved };
inline bool Detached(std::uint32_t mode,std::uint32_t flags) noexcept {
    // On release bit 13 falls first. Bit 14 is set on the next
    // detached step, so testing only bit 14 would miss a whole tick.
    return mode==1u && !(flags&(kAttached|kInactive));
}
inline bool ValidPose(const float* cache) noexcept {
    for(int i=0;i<28;++i)if(!std::isfinite(cache[i]))return false;
    return cache[15]==1.f && cache[19]==1.f && cache[23]==1.f;
}
// The broadphase begins at the transformed local tail (0x231910).
// The ordinary projectile position is the head of the segment.
inline bool Start(const float* cache,float* out) noexcept {
    if(!cache || !ValidPose(cache))return false;
    for(int i=0;i<3;++i) {
        out[i]=cache[16]*cache[i]+cache[17]*cache[i+4]+cache[18]*cache[i+8]+cache[i+12];
        if(!std::isfinite(out[i]))return false;
    }
    return true;
}
inline Result Translate(const Roster& roster,const void* core,std::uint32_t mode,std::uint32_t flags,
                         bool verified,float* cache,const float* delta) noexcept {
    if(!Detached(mode,flags))return Result::Skipped;
    if(!verified || !cache || (reinterpret_cast<std::uintptr_t>(cache)&15u))return Result::Unproven;
    if(!roster.Owns(core,cache))return Result::Shared;
    // Only the fourth matrix row is a world position. The local start
    // and end must be homogeneous points. Neither these local offsets,
    // their W's nor the velocity at +60 are ever translated.
    if(!ValidPose(cache))return Result::Invalid;
    for(int i=0;i<3;++i)if(!std::isfinite(cache[12+i]+delta[i]))return Result::Invalid;
    for(int i=0;i<3;++i)cache[12+i]+=delta[i];
    return Result::Moved;
}
}  // namespace swshift::exposure
