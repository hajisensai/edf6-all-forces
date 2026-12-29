#pragma once
// EDF 0x1151330, the ordered material pass on the context that owns
// the game's binding cache. An entirely unchanged series of samplers or
// read-only views has no side effects in the original handlers.
#include "edf/layout.h"

namespace crew::material {
using Byte=unsigned char;
using BindFn=void(*)(Byte*,Byte*,Byte*);
using MaterialFn=void(*)(Byte*,Byte*,std::uint64_t,std::uint64_t);
using ResourceFn=void(*)(Byte*,unsigned,unsigned,unsigned,void* const*);
constexpr unsigned kMaterials=0x1151330,kSampler=0x1145000,kResource=0x1145180,kBuffer=0x1144D80;
constexpr unsigned kSetResource=0x111F3E0,kConstant=0x1144EA0,kVsPs=0x11452A0;
inline bool Matches(const Byte* base) noexcept {
    const auto signature=[base](unsigned a,unsigned end,unsigned want) {
        unsigned h=2166136261u;
        for(;a<end;++a)h=(h^base[a])*16777619u;
        return h==want;
    };
    return signature(kMaterials,0x11513AD,0x30D1530E) && signature(kSampler,kResource,0x3FF71187) &&
           signature(kResource,0x11452A0,0xFA8715A6) && signature(kSetResource,0x111F56C,0x5C67DF68) &&
           signature(kBuffer,0x1144EA0,0xD2E7F63A) && signature(kConstant,0x1144FF8,0x927D20E0) &&
           signature(kVsPs,0x11453E0,0x9518F9A6);
}

// The two read-only handlers (0x1144E3B and 0x1145242) both call
// 0x111F3E0 with exactly one view at a time, in increasing slot order.
// Check the same live cache and let that function perform every change.
template<bool Buffer>
__declspec(noinline) inline bool BindViews(Byte* base,Byte* ctx,Byte* material,Byte* cmd) {
    using edf::At;
    constexpr unsigned groups=Buffer ? 0xF8 : 0xB8;
    constexpr unsigned stride=Buffer ? 40 : 32;
    constexpr unsigned field=Buffer ? 32 : 16;
    constexpr unsigned view=Buffer ? 8 : 16;
    const auto stage=At<unsigned>(cmd,8);
    const auto first=At<std::uint64_t>(cmd,24),count=At<std::uint64_t>(cmd,32);
    if(stage>=6 || first>=128 || count==0 || count>128-first)return false;
    auto* group=At<Byte*>(At<Byte*>(material,groups),8*At<std::uint64_t>(cmd,16));
    if(At<int>(group,0)!=0)return false;
    auto* entries=At<Byte*>(group,16);
    const auto offset=0xF68+(stage*128+first)*8;
    for(std::uint64_t i=0;i<count;++i) {
        auto* ptr=At<Byte*>(entries,field+stride*i);
        auto* value=ptr ? At<void*>(ptr,view) : nullptr;
        if(At<void*>(ctx,offset+i*8)!=value)
            reinterpret_cast<ResourceFn>(base+kSetResource)(ctx,stage,static_cast<unsigned>(first+i),1,&value);
    }
    return true;
}
__declspec(noinline) inline bool SameSamplers(Byte* ctx,Byte* material,Byte* cmd) noexcept {
    using edf::At;
    const auto stage=At<unsigned>(cmd,8);
    const auto first=At<std::uint64_t>(cmd,24),count=At<std::uint64_t>(cmd,32);
    if(stage>=6 || first>=16 || count==0 || count>16-first)return false;
    auto* group=At<Byte*>(At<Byte*>(material,0x78),8*At<std::uint64_t>(cmd,16));
    auto* entries=At<Byte*>(group,8);
    const auto offset=0x9C8+(stage*16+first)*8;
    for(std::uint64_t i=0;i<count;++i) {
        auto* ptr=At<Byte*>(entries,8+24*i);
        auto* value=ptr ? At<void*>(ptr,0) : nullptr;
        if(At<void*>(ctx,offset+i*8)!=value)return false;
    }
    return true;
}
// Constant buffers have two independent effects: a dirty upload before
// the binding check and a possible SetConstantBuffers. Leave every dirty
// command to the original, including when it is already bound.
inline bool SameConstant(const Byte* ctx,const Byte* material,const Byte* cmd) noexcept {
    using edf::At;
    const auto stage=At<unsigned>(cmd,8);
    const auto first=At<std::uint64_t>(cmd,24);
    if(stage>=6 || first>=14)return false;
    const auto* group=At<const Byte*>(At<const Byte*>(material,0x38),8*At<std::uint64_t>(cmd,16));
    if(group[0x48])return false;
    const auto* ptr=At<const Byte*>(group,0x20);
    const auto* value=ptr ? At<const void*>(ptr,0) : nullptr;
    return At<const void*>(ctx,0xCC8+(stage*14+first)*8)==value;
}

// A VS/PS pair also unbinds hull, domain and geometry shaders. Short
// circuit before reading the PS if a VS change could call into the driver.
inline bool SameShaders(const Byte* ctx,const Byte* material,const Byte* cmd) noexcept {
    using edf::At;
    if(At<const void*>(ctx,0x998) || At<const void*>(ctx,0x9A0) || At<const void*>(ctx,0x9A8))return false;
    const auto* table=At<const Byte*>(At<const Byte*>(material,0),0xB8);
    const auto matches=[&](unsigned index,unsigned slot) {
        const auto* shader=At<const Byte*>(table,0x10+0xB8*At<std::uint64_t>(cmd,index));
        const auto* ptr=At<const Byte*>(shader,8);
        return At<const void*>(ctx,slot)==(ptr ? At<const void*>(ptr,0) : nullptr);
    };
    return matches(8,0x990) && matches(16,0x9B0);
}
inline void Apply(Byte* base,Byte* ctx,Byte* material,std::uint64_t technique,std::uint64_t pass) {
    using edf::At;
    const auto* techniques=At<Byte*>(At<Byte*>(material,0x110),8);
    const auto* row=At<Byte*>(techniques,technique*32+8)+pass*32;
    const auto* list=At<Byte*>(row,8);
    const auto count=At<std::uint64_t>(row,24);
    // Re-read the dispatch slot for every command. UAVs and third-party
    // handlers still use the original virtual call. Keep the common single
    // bindings outside the array loops.
    for(std::uint64_t i=0;i<count;++i) {
        auto* cmd=At<Byte*>(list,i*16);
        auto* fn=At<Byte*>(At<Byte*>(cmd,0),8);
        if(fn==base+kConstant) {
            if(SameConstant(ctx,material,cmd))continue;
        } else if(fn==base+kVsPs) {
            if(SameShaders(ctx,material,cmd))continue;
        } else if(fn==base+kSampler) {
            if(At<std::uint64_t>(cmd,32)==1) {
                const auto stage=At<unsigned>(cmd,8);
                const auto first=At<std::uint64_t>(cmd,24);
                if(stage<6 && first<16) {
                    auto* group=At<Byte*>(At<Byte*>(material,0x78),8*At<std::uint64_t>(cmd,16));
                    auto* ptr=At<Byte*>(At<Byte*>(group,8),8);
                    auto* value=ptr ? At<void*>(ptr,0) : nullptr;
                    if(At<void*>(ctx,0x9C8+(stage*16+first)*8)==value)continue;
                }
            } else if(SameSamplers(ctx,material,cmd))continue;
        } else if(fn==base+kResource) {
            if(At<std::uint64_t>(cmd,32)==1) {
                const auto stage=At<unsigned>(cmd,8);
                const auto first=At<std::uint64_t>(cmd,24);
                if(stage<6 && first<128) {
                    auto* group=At<Byte*>(At<Byte*>(material,0xB8),8*At<std::uint64_t>(cmd,16));
                    if(At<int>(group,0)==0) {
                        auto* ptr=At<Byte*>(At<Byte*>(group,16),16);
                        auto* value=ptr ? At<void*>(ptr,16) : nullptr;
                        if(At<void*>(ctx,0xF68+(stage*128+first)*8)!=value)
                            reinterpret_cast<ResourceFn>(base+kSetResource)(ctx,stage,static_cast<unsigned>(first),1,&value);
                        continue;
                    }
                }
            } else if(BindViews<false>(base,ctx,material,cmd))continue;
        } else if(fn==base+kBuffer && BindViews<true>(base,ctx,material,cmd))continue;
        reinterpret_cast<BindFn>(fn)(cmd,ctx,material);
    }
}
} // namespace crew::material
