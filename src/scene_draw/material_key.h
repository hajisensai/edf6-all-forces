// What a material pass would bind, read from the game's own command list without running it (native_material.h Apply runs
// the same list). Two draws with equal `exact` and equal mesh bind the same shaders, views, samplers and constant values,
// whichever object each belongs to. Reads only. tests/material_key_test.cpp runs it on a made-up material.
#pragma once
#include "edf/layout.h"
#include "../native_material.h"
#include "measure_logic.h"
#include <bitset>

namespace crew::scenedraw {
inline constexpr unsigned kUserConstants=2;    // b2 xgl_user_param: the only block a material fills by itself

// The three shadow tables are contiguous (0x1145079, 0x1144EFB, 0x111F413).
struct Table {
    unsigned base,width;
    constexpr unsigned Offset(unsigned stage,unsigned slot) const noexcept {return base+(stage*width+slot)*8;}
};
constexpr Table kSamplers{0x9C8,16},kConstants{0xCC8,14},kResources{0xF68,128};
struct Bindings {
    static constexpr unsigned kSlots=(kResources.Offset(6,0)-kSamplers.base)/8;
    std::bitset<kSlots> present;
    const void* expected[kSlots];
    unsigned indices[kSlots],count=0;
    const unsigned char* shaders[2]{};
    static constexpr unsigned Index(unsigned offset) noexcept {return (offset-kSamplers.base)/8;}
    void Bind(unsigned offset,const void* value) noexcept {
        const unsigned i=Index(offset);
        if(!present[i]){present[i]=true;indices[count++]=i;}
        expected[i]=value;   // only the final assignment survives a second command for the slot
    }
    bool Wrong(const unsigned char* ctx) const noexcept {
        for(unsigned j=0;j<count;++j) {
            const unsigned i=indices[j];
            if(edf::At<const void*>(ctx,kSamplers.base+8*i)!=expected[i])return true;
        }
        return false;
    }
    std::uint64_t Extra(std::uint64_t state,const unsigned char* ctx,const std::vector<unsigned>& used) const noexcept {
        for(unsigned offset:used)if(!present[Index(offset)])
            state=Mix(Mix(state,offset),edf::At<std::uint64_t>(ctx,offset));
        return state;
    }
};
struct MaterialKey {
    std::uint64_t exact=kHashSeed,loose=kHashSeed,noPointers=kHashSeed;
    const void* vertex=nullptr;                 // ID3D11VertexShader*
    const void* pixel=nullptr;                  // ID3D11PixelShader*, null in the depth passes of opaque materials
    unsigned constantBytes=0;
    void All(std::uint64_t v) noexcept {exact=Mix(exact,v);loose=Mix(loose,v);noPointers=Mix(noPointers,v);}
};
enum class KeyResult : std::uint8_t { ok, passes, handler, range };   // all but ok: leave the draw to the game

inline std::uint64_t Bits(const void* p) noexcept {return reinterpret_cast<std::uintptr_t>(p);}

// `material` is what 0x1151330 takes as its second argument, `technique` what 0x10FFAC0 returned.
inline KeyResult KeyOf(const unsigned char* base,const unsigned char* material,std::uint64_t technique,MaterialKey& out,
                       Bindings* bindings=nullptr) noexcept {
    using edf::At;
    using Byte=const unsigned char;
    out={};
    if(bindings){bindings->present.reset();bindings->count=0;}
    Byte* const row=At<Byte*>(At<Byte*>(material,0x110),8)+technique*32;
    if(At<std::uint64_t>(row,24)!=1)return KeyResult::passes;
    Byte* const pass=At<Byte*>(row,8);
    Byte* const list=At<Byte*>(pass,8);
    const auto count=At<std::uint64_t>(pass,24);
    if(count>256)return KeyResult::range;
    for(std::uint64_t i=0;i<count;++i) {
        Byte* const cmd=At<Byte*>(list,i*16);
        Byte* const fn=At<Byte*>(At<Byte*>(cmd,0),8);
        if(fn==base+crew::material::kVsPs) {
            Byte* const table=At<Byte*>(At<Byte*>(material,0),0xB8);
            const auto shader=[&](unsigned index) {
                Byte* const record=table+0xB8*At<std::uint64_t>(cmd,index);
                if(bindings)bindings->shaders[index==8 ? 0 : 1]=record;
                Byte* const ptr=At<Byte*>(At<Byte*>(record,0x10),8);
                return ptr ? At<const void*>(ptr,0) : nullptr;
            };
            out.vertex=shader(8);out.pixel=shader(16);
            out.All(Bits(out.vertex));out.All(Bits(out.pixel));
            continue;
        }
        const auto stage=At<unsigned>(cmd,8);
        const auto index=At<std::uint64_t>(cmd,16),first=At<std::uint64_t>(cmd,24);
        if(stage>=6 || first>=128)return KeyResult::range;
        if(fn==base+crew::material::kConstant) {
            if(first>=kConstants.width)return KeyResult::range;
            const auto offset=kConstants.Offset(stage,unsigned(first));
            out.All(offset);
            Byte* const group=At<Byte*>(At<Byte*>(material,0x38),8*index);
            Byte* const ptr=At<Byte*>(group,0x20);
            const auto value=ptr ? At<const void*>(ptr,0) : nullptr;
            if(bindings)bindings->Bind(offset,value);
            Byte* const data=At<Byte*>(group,0x30);
            Byte* const holder=At<Byte*>(group,8);
            const auto bytes=holder ? At<unsigned>(holder,0x18) : 0u;
            if(first==kUserConstants && data && bytes && bytes<=4096) {
                out.exact=MixBytes(Mix(out.exact,bytes),data,bytes);
                out.noPointers=MixBytes(Mix(out.noPointers,bytes),data,bytes);
                out.loose=Mix(out.loose,bytes);
                out.constantBytes=bytes;
            } else {
                out.exact=Mix(out.exact,Bits(value));out.loose=Mix(out.loose,Bits(value));
                if(first==kUserConstants)out.noPointers=Mix(out.noPointers,Bits(value));
            }
            continue;
        }
        const auto views=At<std::uint64_t>(cmd,32);
        if(!views || views>128)return KeyResult::range;
        // group table in the material, entry array in the group, entry stride, pointer in the entry, view in what it points at
        struct Layout { unsigned groups,entries,stride,field,view; };
        Layout at{};
        if(fn==base+crew::material::kSampler)at={0x78,8,24,8,0};
        else if(fn==base+crew::material::kResource)at={0xB8,16,32,16,16};
        else if(fn==base+crew::material::kBuffer)at={0xF8,16,40,32,8};
        else return KeyResult::handler;
        const auto slots=fn==base+crew::material::kSampler ? kSamplers : kResources;
        if(first+views>slots.width)return KeyResult::range;
        out.All(slots.Offset(stage,unsigned(first)));out.All(views);
        Byte* const group=At<Byte*>(At<Byte*>(material,at.groups),8*index);
        if(fn!=base+crew::material::kSampler && At<int>(group,0)!=0)return KeyResult::handler;   // unordered access
        Byte* const entries=At<Byte*>(group,at.entries);
        for(std::uint64_t k=0;k<views;++k) {
            Byte* const ptr=At<Byte*>(entries,at.field+at.stride*k);
            const auto value=ptr ? At<const void*>(ptr,at.view) : nullptr;
            if(bindings)bindings->Bind(slots.Offset(stage,unsigned(first+k)),value);
            out.All(Bits(value));
        }
    }
    return out.vertex ? KeyResult::ok : KeyResult::handler;
}

// One mesh in one pass, as 0x10FF4E0 would draw it. Reads what 0x10FFAC0 reads and binds nothing.
struct MeshDraw {
    MaterialKey material;
    std::uint64_t exact=0,loose=0,noPointers=0;
    std::uint64_t technique=0;
    unsigned char* holder=nullptr;              // the material pass's second argument
    const void* layout=nullptr;                 // ID3D11InputLayout*
    const void* vertices=nullptr;               // the game's buffer objects (0x113E840 / 0x113E680 take them)
    const void* indices=nullptr;
    unsigned count=0,topology=0;
    bool skinned=false;                         // false: one rigid bone, its world matrix in the same register
};
enum class MeshResult : std::uint8_t { ok, absent, material };   // absent: the game draws nothing either
inline MeshResult ReadMesh(const unsigned char* base,unsigned char* mesh,int pass,bool late,MeshDraw& out,KeyResult& why,
                           Bindings* bindings=nullptr) noexcept {
    using edf::At;
    using Byte=unsigned char;
    out={};why=KeyResult::ok;
    Byte* const shape=At<Byte*>(mesh,0);
    if(pass==3 && !(At<Byte>(At<Byte*>(shape,0x68),0x21)&1))return MeshResult::absent;
    if(late)pass=2;
    const auto group=pass==1 ? 1u : pass==2 ? 2u : pass==0 || pass==3 || pass==4 ? 0u : ~0u;
    if(group==~0u)return MeshResult::absent;
    const auto technique=At<std::int64_t>(shape,(group+2)*0x10);
    if(technique<0)return MeshResult::absent;
    Byte* const streams=At<Byte*>(shape,0x58);
    Byte* const layout=At<Byte*>(streams,0x50+group*0x30);
    out.technique=static_cast<std::uint64_t>(technique);
    out.layout=layout ? At<const void*>(layout,0) : nullptr;
    out.vertices=At<const void*>(streams,0x20);out.indices=At<const void*>(streams,0x48);
    out.count=At<unsigned>(shape,0x18);out.topology=At<unsigned>(shape,0x60);
    out.skinned=At<signed char>(shape,8)>=1;
    out.holder=At<Byte*>(At<Byte*>(mesh,8),0);
    why=KeyOf(base,out.holder,out.technique,out.material,bindings);
    if(why!=KeyResult::ok)return MeshResult::material;
    std::uint64_t h=Mix(kHashSeed,Bits(out.layout));
    h=Mix(Mix(h,Bits(out.vertices)),Bits(out.indices));
    h=Mix(h,std::uint64_t(out.count)<<8|out.topology<<1|unsigned(out.skinned));
    out.exact=Mix(h,out.material.exact);out.loose=Mix(h,out.material.loose);
    out.noPointers=Mix(h,out.material.noPointers);
    return MeshResult::ok;
}
inline void CheckBindings(const unsigned char* ctx,const MeshDraw& draw,const Bindings& bindings,std::uint64_t& wrong) noexcept {
    if(edf::At<const void*>(ctx,0x990)!=draw.material.vertex || edf::At<const void*>(ctx,0x9B0)!=draw.material.pixel ||
       edf::At<const void*>(ctx,0x9C0)!=draw.layout || bindings.Wrong(ctx))++wrong;
}
}  // namespace crew::scenedraw
