// Debug readback after the frame fence, never in the draw loop. No game
// pointer survives the read. Layout: docs/re/fp-render-re.md §§1,3.
#pragma once
#include "edf/layout.h"
#include <cmath>
#include <cstdint>

namespace crew::modelprobe {
using Byte=unsigned char;
struct Sample {
    unsigned lod=0,levels=0,bones=0,opaque=0,translucent=0,indices=0;
    float distance=0,firstSwitch=0;
    bool drawn=false,valid=false,indicesValid=false;
};

// 0x1103DA0 uses +B0/C0 and +D0/E0 for the two lists. 0x1103E50
// obtains mesh from entry+8, 0x10FF522 takes its descriptor's +18.
// Index totals describe the chosen geometry, not per-pass GPU draw counts.
inline bool SumIndices(const Byte* lod,unsigned list,unsigned n,unsigned& total) noexcept {
    using edf::At;
    if(!n)return true;
    const auto* entries=At<const Byte*>(lod,list);
    if(!entries)return false;
    for(unsigned i=0;i<n;++i) {
        const auto* entry=At<const Byte*>(entries,sizeof(void*)*i);
        const auto* mesh=entry ? At<const Byte*>(entry,8) : nullptr;
        const auto* descriptor=mesh ? At<const Byte*>(mesh,0) : nullptr;
        if(!descriptor)return false;
        const auto count=At<unsigned>(descriptor,0x18);
        if(!count || count>8'000'000u || total>100'000'000u-count)return false;
        total+=count;
    }
    return true;
}

// 0x6BFB16 records the minimum squared LOD metric of the colour passes
// actually drawn this frame. 0x6C07DD rolls it over on the next recording.
// Replay 0x6BFA40's strict comparison, including equality at a threshold.
// In split screen this reports the most detailed colour pass across views.
inline Sample Read(const Byte* model) noexcept {
    using edf::At;
    Sample s{};
    if(!model || !model[0x4D0])return s;
    s.drawn=true;
    const float d2=At<float>(model,0x4D4);
    const auto count=At<std::uint64_t>(model,0x260);
    const auto* levels=At<const Byte*>(model,0x250);
    if(!(d2>=0.f && d2<1.e12f) || count>8 || (count && !levels))return s;
    s.distance=std::sqrt(d2);
    s.levels=static_cast<unsigned>(count)+1u;
    const auto* lod=model+0x160;
    for(unsigned i=0;i<count;++i) {
        const auto* entry=levels+i*0xF0;
        const float at=At<float>(entry,0xE8);
        if(!(at>=0.f && std::isfinite(at)))return s;
        if(!i)s.firstSwitch=std::sqrt(at);
        if(at>d2)break;
        lod=entry;s.lod=i+1;
    }
    const auto* inst=At<const Byte*>(lod,0x58);
    const auto bones=inst ? At<std::uint64_t>(inst,0x20) : 0;
    const auto opaque=At<std::uint64_t>(lod,0xC0),translucent=At<std::uint64_t>(lod,0xE0);
    if(!bones || bones>1024 || opaque>256 || translucent>256 || !(opaque+translucent))return s;
    s.bones=static_cast<unsigned>(bones);
    s.opaque=static_cast<unsigned>(opaque);
    s.translucent=static_cast<unsigned>(translucent);
    s.valid=true;
    s.indicesValid=SumIndices(lod,0xB0,s.opaque,s.indices) && SumIndices(lod,0xD0,s.translucent,s.indices);
    if(!s.indicesValid)s.indices=0;
    return s;
}
} // namespace crew::modelprobe
