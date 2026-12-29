// Immutable ABI of the stock efs::common::ren::quad::Texture pass.
// Only identifiers and public bindings are stored. The renderer reads
// shader bytes from the D3D11 objects created during this session.
#pragma once
#include "gpufx_instance12.h"
#include "gpufx_ui12_trails.h"

namespace crew::instance12::effect {
inline constexpr UINT site=0x10DD87E,table=0x1A09DC0,draw=0x10DD1F0;
inline constexpr extra_instances12::Region control[]={
    {0x10DCFD0,0xB7,0x31083B7Bu},{draw,0x6E8,0xC4E928C0u},{0x10DD8E0,0x500,0x3D26011Eu}
};
struct Code {UINT rva;Signature id;};
struct Profile {
    Code vs,ps;
    bool lit,soft;
    constexpr UINT Textures() const noexcept {return 1+UINT(lit)*2+UINT(soft);}
    constexpr UINT Samplers() const noexcept {return lit?2u:1u;}
    constexpr UINT Constants(UINT slot) const noexcept {
        return slot==0?576u:slot==1?160u:slot==2?608u:slot==3?(lit?192u:soft?160u:0u):slot==4&&lit?400u:0u;
    }
};
inline constexpr Profile profiles[]={
    {{0x19DE400,{7996,0xB4D0EC05u}},{0x19DD280,{3548,0xDFA6F2A5u}},false,false},
    {{0x19EC490,{9204,0x0D2EDDD8u}},{0x19E83C0,{15660,0xF1B54B05u}},true,false},
    {{0x19F5460,{7996,0xB4D0EC05u}},{0x19F3EF0,{4556,0x1C154D49u}},false,true},
    {{0x1A036F0,{9204,0x0D2EDDD8u}},{0x19FF520,{15916,0x01B7CB9Eu}},true,true}
};
inline const Profile* Pair(Signature vs,Signature ps) noexcept {
    for(const auto& p:profiles)if(p.vs.id==vs && p.ps.id==ps)return &p;
    return nullptr;
}
inline const Code* Recognize(const void* data,SIZE_T n) noexcept {
    if(!data || n<32 || n>15916)return nullptr;
    for(const auto& p:profiles)for(const auto& code:{&p.vs,&p.ps})
        if(code->id.bytes==n && code->id.stamp==Stamp(data,n))return code;
    return nullptr;
}
constexpr UINT Step(UINT index) noexcept {
    return !index?16u:index==1?48u:index==2?64u:index==3?16u:0u;
}
constexpr bool VertexRange(UINT index,UINT stride,UINT first,UINT count,UINT bytes,UINT instances) noexcept {
    return Step(index) && Step(index)==stride && count && instances && (UINT64(first)+count)*stride<=bytes &&
           ((index!=1 && index!=2) || count>=instances);
}
constexpr bool Request(UINT count,UINT instances,UINT first,int base,UINT start) noexcept {
    return count>=3 && instances && !first && !base && !start;
}
struct Result {
    Evidence packet{};
    ui12::TrailEvidence hdr{};
    UINT profile=UINT_MAX,format=0,topology=0,indexWidth=0,images=0,blend=0,depthFlags=0,mask=0;
    UINT structured[8]{},cb[5]{};
    bool consumed=false,checked=false;
};
void Tag(ID3D11DeviceChild* shader,const void* data,SIZE_T n) noexcept;
class Pass {
    struct State;
    std::unique_ptr<State> state_;
public:
    Pass() noexcept;
    ~Pass() noexcept;
    Pass(const Pass&)=delete;
    Pass& operator=(const Pass&)=delete;
    bool TryRetire(ID3D11DeviceContext* dc) noexcept;
    bool Take(ID3D11DeviceContext* dc,UINT count,UINT copies,bool allow,Result& result) noexcept;
};
} // namespace crew::instance12::effect
