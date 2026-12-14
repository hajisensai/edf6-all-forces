#pragma once
// EDF 0x1151330, the ordered material pass on the context that owns
// the game's binding cache. A single sampler or SRV that matches
// exactly has no side effects in the original handler.
#include "edf/layout.h"

namespace crew::material {
using Byte=unsigned char;
using BindFn=void(*)(Byte*,Byte*,Byte*);
using MaterialFn=void(*)(Byte*,Byte*,std::uint64_t,std::uint64_t);
constexpr unsigned kMaterials=0x1151330,kSampler=0x1145000,kResource=0x1145180;
inline bool Matches(const Byte* base) noexcept {
    const auto signature=[base](unsigned a,unsigned end,unsigned want) {
        unsigned h=2166136261u;
        for(;a<end;++a)h=(h^base[a])*16777619u;
        return h==want;
    };
    return signature(kMaterials,0x11513AD,0x30D1530E) && signature(kSampler,kResource,0x3FF71187) &&
           signature(kResource,0x11452A0,0xFA8715A6) && signature(0x111F3E0,0x111F56C,0x5C67DF68);
}
inline void Apply(Byte* base,Byte* ctx,Byte* material,std::uint64_t technique,std::uint64_t pass) {
    using edf::At;
    const auto* techniques=At<Byte*>(At<Byte*>(material,0x110),8);
    const auto* row=At<Byte*>(techniques,technique*32+8)+pass*32;
    const auto* list=At<Byte*>(row,8);
    const auto count=At<std::uint64_t>(row,24);
    // Re-read the dispatch slot for every command. Changed values, arrays,
    // UAVs and third-party handlers still use the original virtual call.
    for(std::uint64_t i=0;i<count;++i) {
        auto* cmd=At<Byte*>(list,i*16);
        auto* fn=At<Byte*>(At<Byte*>(cmd,0),8);
        if(fn==base+kSampler && At<std::uint64_t>(cmd,32)==1) {
            const auto stage=At<unsigned>(cmd,8);
            const auto first=At<std::uint64_t>(cmd,24);
            if(stage<6 && first<16) {
                auto* group=At<Byte*>(At<Byte*>(material,0x78),8*At<std::uint64_t>(cmd,16));
                auto* ptr=At<Byte*>(At<Byte*>(group,8),8);
                auto* value=ptr ? At<void*>(ptr,0) : nullptr;
                if(At<void*>(ctx,0x9C8+(stage*16+first)*8)==value)continue;
            }
        }
        if(fn==base+kResource && At<std::uint64_t>(cmd,32)==1) {
            const auto stage=At<unsigned>(cmd,8);
            const auto first=At<std::uint64_t>(cmd,24);
            if(stage<6 && first<128) {
                auto* group=At<Byte*>(At<Byte*>(material,0xB8),8*At<std::uint64_t>(cmd,16));
                if(At<int>(group,0)==0) {
                    auto* ptr=At<Byte*>(At<Byte*>(group,16),16);
                    auto* value=ptr ? At<void*>(ptr,16) : nullptr;
                    if(At<void*>(ctx,0xF68+(stage*128+first)*8)==value)continue;
                }
            }
        }
        reinterpret_cast<BindFn>(fn)(cmd,ctx,material);
    }
}
} // namespace crew::material
