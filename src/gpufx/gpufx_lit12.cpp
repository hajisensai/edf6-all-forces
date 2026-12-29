#include "gpufx_lit12.h"
#include <cstring>

namespace crew::lit12 {
namespace {
constexpr GUID marker{0x52f37f57,0x7ec9,0x4cc6,{0xb0,0x32,0xdc,0x63,0x6d,0x6c,0x29,0x4f}};
}
bool Strip::Valid() const noexcept {
    if(!vertices || !indices || !count || count>4000 || (count&3) || elements!=(count/4)*6-2)return false;
    constexpr UINT pattern[]{0,1,2,3,3,4};
    for(UINT i=0;i<elements;++i)if(indices[i]!=(i/6)*4+pattern[i%6])return false;
    return true;
}
bool Layout(const void* table,std::uintptr_t imageBase) noexcept {
    if(!table || !imageBase)return false;
    constexpr UINT names[]{0x1769638,0x178BB20,0x1769644,0x178BB28},ids[]{4,1,4,4},offset[]{0,12,28,40};
    for(UINT i=0;i<4;++i) {
        const auto* p=static_cast<const BYTE*>(table)+i*40;
        UINT64 address=0;UINT data[6]{};
        std::memcpy(&address,p,8);std::memcpy(data,p+8,sizeof data);
        // The next object immediately follows the fourth 32-byte record.
        if(address!=imageBase+names[i] || data[0] || data[1]!=ids[i] || data[2]!=offset[i] ||
           data[3] || data[4] || data[5])return false;
    }
    return true;
}
const Program* Identify(const void* data,SIZE_T bytes) noexcept {
    if(!data)return nullptr;
    bool candidate=false;
    for(const auto& profile:profiles)if(bytes==profile.vs.size || bytes==profile.ps.size){candidate=true;break;}
    if(!candidate || std::memcmp(data,"DXBC",4))return nullptr;
    UINT hash=2166136261u;
    for(UINT i=0;i<bytes;++i)hash=(hash^static_cast<const BYTE*>(data)[i])*16777619u;
    for(const auto& profile:profiles) {
        if(hash==profile.vs.hash && bytes==profile.vs.size)return &profile.vs;
        if(hash==profile.ps.hash && bytes==profile.ps.size)return &profile.ps;
    }
    return nullptr;
}
const Material* Pair(UINT vertex,UINT pixel) noexcept {
    for(const auto& profile:profiles)if(vertex==profile.vs.hash && pixel==profile.ps.hash)return &profile;
    return nullptr;
}
void Remember(ID3D11DeviceChild* shader,const void* data,SIZE_T length) noexcept {
    if(!shader)return;
    if(const auto* p=Identify(data,length))shader->SetPrivateData(marker,sizeof(UINT),&p->hash);
}
UINT Shader(ID3D11DeviceChild* shader) noexcept {
    UINT hash=0,n=sizeof hash;
    return shader && SUCCEEDED(shader->GetPrivateData(marker,&n,&hash)) && n==sizeof hash?hash:0;
}
}
