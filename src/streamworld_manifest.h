// An immutable mission footprint is separate from a reusable block pool.
// The pool trailer commits to the map, all samples and the shared object plan.
#pragma once
#include "streamworld_fringe.h"
#include <cstdint>
#include <cstring>
#include <cmath>
#include <memory>
#include <vector>

namespace crew::streamworld::manifest {
constexpr std::size_t kMaxValues=48u*1024u*1024u;
constexpr std::size_t kLimit=kMaxValues*5u+112u;
constexpr std::size_t kHead=104;
struct Metadata {
    unsigned kind=0;
    std::uint64_t objects=0;
    double x0=0,z0=0,x1=0,z1=0;
    bool full=false;
    bool Original() const noexcept {return kind>=1 && kind<=4 && !full;}
};
template<class T> T Get(const unsigned char* data,std::size_t offset) noexcept {
    T v;
    std::memcpy(&v,data+offset,sizeof v);
    return v;
}
inline std::uint64_t Identifier(const wchar_t* name) noexcept {
    unsigned char buf[128]{};
    std::size_t n=0;
    if(!name)return 0;
    for(;*name;++name) {
        auto c=*name;
        if(c>=L'a' && c<=L'z')c=static_cast<wchar_t>(c-L'a'+L'A');
        if(n==127 || !((c>=L'A' && c<=L'Z') || (c>=L'0' && c<=L'9') || c==L'_' || c==L'-'))return 0;
        buf[n++]=static_cast<unsigned char>(c);
    }
    return n ? terraindig::Fnv1a64(buf,n) : 0;
}
inline bool Binding(const std::vector<unsigned char>& stream,std::uint64_t& checksum) noexcept {
    const auto* p=stream.data();
    if(stream.size()<56 || std::memcmp(p,"EDSW",4) || Get<std::uint16_t>(p,38)!=kStreamPool)return false;
    const std::size_t count=Get<std::uint32_t>(p,8);
    if(count>kFleetPoolSlots || stream.size()!=56+count*112)return false;
    const auto* tail=p+stream.size()-16;
    if(std::memcmp(tail,"AFEX",4) || Get<std::uint32_t>(tail,4)!=1)return false;
    checksum=Get<std::uint64_t>(tail,8);
    return true;
}
inline bool Parse(const std::vector<unsigned char>& bytes,const wchar_t* name,
                  const std::uint64_t* expected,Metadata& meta,fringe::Profile& out) {
    if(bytes.size()<kHead+8 || bytes.size()>kLimit)return false;
    const unsigned char* p=bytes.data();
    const auto checksum=Get<std::uint64_t>(p,bytes.size()-8);
    const auto id=Identifier(name);
    if(!id || std::memcmp(p,"AFGR",4) || Get<std::uint32_t>(p,4)!=1 ||
       Get<std::uint64_t>(p,88)!=id || (expected && checksum!=*expected))return false;
    const unsigned kind=Get<unsigned>(p,8),flags=Get<unsigned>(p,16),full=flags&1u,mask=Get<unsigned>(p,20);
    if(kind<1 || kind>5 || flags>3 || ((flags&2) && kind!=4) || (kind==5 && full) || ((kind!=5)!=(expected!=nullptr)))return false;
    fringe::Profile q{};
    q.seed=Get<unsigned>(p,12);q.streamedCore=full!=0;q.urbanCoast=(flags&2)!=0;
    q.x0=Get<double>(p,24);q.z0=Get<double>(p,32);q.x1=Get<double>(p,40);q.z1=Get<double>(p,48);
    q.sea=Get<double>(p,56);
    for(double v:{q.x0,q.z0,q.x1,q.z1,q.sea})if(!std::isfinite(v) || std::fabs(v)>1.e7)return false;
    if(q.x0>=q.x1 || q.z0>=q.z1)return false;
    q.cols=Get<unsigned>(p,80);q.rows=Get<unsigned>(p,84);
    if(q.cols>16385 || q.rows>16385 || q.cols==1 || q.rows==1 || ((!q.cols)!=(!q.rows)) || (full && !q.cols))return false;
    const std::size_t interior=std::size_t(q.cols)*q.rows;
    if(mask && (mask!=interior || full || kind==5))return false;
    std::size_t count=interior;
    for(unsigned j=0;j<4;++j) {
        const unsigned n=Get<unsigned>(p,64+4*j);
        if(n>131073 || (kind!=5 && n<2))return false;
        count+=n;
    }
    const auto objects=Get<std::uint64_t>(p,96);
    if((kind==5 && objects) || count>kMaxValues || bytes.size()!=kHead+4*count+mask+8 ||
       terraindig::Fnv1a64(p,bytes.size()-8)!=checksum)return false;
    auto* cursor=p+kHead;
    auto take=[&](std::vector<float>& a,std::size_t n){
        if(!n)return true;
        a.resize(n);std::memcpy(a.data(),cursor,n*sizeof(float));cursor+=n*sizeof(float);
        for(float v:a)if(!std::isfinite(v) || std::fabs(v)>1.e6f)return false;
        return true;
    };
    if(!take(q.west,Get<unsigned>(p,64)) || !take(q.east,Get<unsigned>(p,68)) ||
       !take(q.south,Get<unsigned>(p,72)) || !take(q.north,Get<unsigned>(p,76)) || !take(q.core,interior))return false;
    if(mask) {
        q.mask.assign(cursor,cursor+mask);
        for(auto v:q.mask)if(v>1)return false;
    }
    if(kind!=5)q.kind=static_cast<fringe::Kind>(kind);
    meta={kind,objects,q.x0,q.z0,q.x1,q.z1,q.streamedCore};
    out=std::move(q);
    return true;
}
} // namespace crew::streamworld::manifest
