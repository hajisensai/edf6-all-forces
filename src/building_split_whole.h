// A placed building whose every part was given a body of its own (building_parts.h BodyMode), as the stock would fell it whole.
//
// The stock keeps what does not break off by itself in one record, the root's (Preload +0x300), and both its questions hang on it:
//  - slot 16 (0x1432A0): a hit that meets the root's body is the building's, whatever else it meets; else each part met goes alone;
//  - slot 14 (0x143530), the collapse: the parts that were met, one by one, then the root, whose wreck is all that is still drawn.
// Of a building split here the root's record has no body: its release returns at once (0x17E7A0), the first question always says "alone",
// and a collapse leaves every part that was not met. So: what the root would have had says whose a hit is, and what a collapse
// would leave goes part by part, each with its own wreck.
#pragma once
#include "building_index.h"
#include "building_parts.h"
#include "memory.h"
#include "voxel_stock_look.h"
#include <cstdint>
#include <vector>

namespace crew::splitwhole {
using Byte=unsigned char;
constexpr std::size_t kContacts=0x78,kContactCount=0x88,kContactStride=0x30,kContactBody=0x20,kMostContacts=65536;

// Whether the damage names one of the record's bodies (0x197A20, 0x17E310).
inline bool Meets(const Byte* record,const Byte* gdi) noexcept {
    const Byte* const contacts=At<const Byte*>(gdi,kContacts);
    const std::size_t n=At<std::size_t>(gdi,kContactCount);
    if(n==0 || n>kMostContacts || !Readable(contacts,n*kContactStride))return false;
    const auto named=[&](const Byte* wrapper) noexcept {
        if(wrapper==nullptr || !Readable(wrapper,voxel::stock::kWrapperBody+4))return false;
        const std::uint32_t id=At<std::uint32_t>(wrapper,voxel::stock::kWrapperBody);
        for(std::size_t i=0;i<n;++i)if(At<std::uint32_t>(contacts+i*kContactStride,kContactBody)==id)return true;
        return false;
    };
    if(named(At<const Byte*>(record,voxel::stock::kPartFirst)))return true;
    const Byte* const head=At<const Byte*>(record,voxel::stock::kPartRest);
    if(!Readable(head,8))return false;
    std::size_t seen=0;
    for(const Byte* node=At<const Byte*>(head,0);node!=head && seen<voxel::stock::kMostParts && Readable(node,voxel::stock::kNodeWrapper+8);node=At<const Byte*>(node,0),++seen)
        if(named(At<const Byte*>(node,voxel::stock::kNodeWrapper)))return true;
    return false;
}
// f(record, its part's place in the entry's list; -1: the root's, or none of them).
template<class F> bool EachRecord(const Byte* preload,F&& f) {
    std::int32_t count=0;
    if(!Readable(preload,voxel::stock::kPreloadSpan))return false;
    const Byte* const list=voxel::stock::EntryParts(preload,&count);
    const std::size_t n=At<std::size_t>(preload,voxel::stock::kPartCount);
    Byte* const records=At<Byte*>(preload,voxel::stock::kPartTable);
    if(list==nullptr || n>voxel::stock::kMostParts || !Readable(records,n*voxel::stock::kPartStride))return false;
    buildingdata::AddressIndex parts;
    parts.Reserve(static_cast<std::size_t>(count));
    for(std::int32_t k=0;k<count;++k)parts.Add(voxel::stock::DescriptorOf(list,static_cast<std::uint32_t>(k)),static_cast<std::uint32_t>(k));
    parts.Close();
    for(std::size_t i=0;i<n;++i) {
        Byte* const record=records+i*voxel::stock::kPartStride;
        const Byte* const is=At<const Byte*>(record,voxel::stock::kPartDescriptor);
        const std::uint32_t k=is==nullptr || record==At<const Byte*>(preload,voxel::stock::kPreloadRoot) ? buildingdata::AddressIndex::kNone : parts.First(is);
        f(record,k==buildingdata::AddressIndex::kNone ? -1 : static_cast<int>(k));
    }
    return true;
}
// Whether the damage meets what the root's body would have been: a part the map does not have break off by itself. `authored(part)`: its
// mode as the map has it. As the stock's slot 16, which answers the opposite.
template<class M> bool MeetsRoot(const Byte* preload,const Byte* gdi,M&& authored) {
    bool met=false;
    EachRecord(preload,[&](const Byte* record,int part){met=met || ((part<0 || !buildingdata::Independent(authored(part))) && Meets(record,gdi));});
    return met;
}
// What a collapse leaves of it: every part still there. No body: only drawn (let go already, or never had one).
struct Left { Byte* record=nullptr;int part=-1;bool body=false; };
template<class W,class D> std::vector<Left> LeftOf(const Byte* preload,W&& inWorld,D&& drawn) {
    std::vector<Left> left;
    EachRecord(preload,[&](Byte* record,int part) {
        if(part<0)return;
        const bool body=inWorld(record);
        if(body || drawn(record))left.push_back({record,part,body});
    });
    return left;
}

}  // namespace crew::splitwhole
