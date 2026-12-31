#pragma once
// MapMgr reuses a Structure's Preload on a retry. Its three render groups keep the hidden bits from the
// previous destruction, while 0x159310 attaches the collision of a whole building again. Remember each
// placement at the stock factory site only. A hit, reattachment of a body, or streamed tile is not a retry.
#include "map_spawn.h"
#include <array>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace crew::buildingretry {
class Visibility {
    using Byte=unsigned char;
    static constexpr std::size_t kItems=0x88,kMaxItems=8192;
    struct Group {
        Byte* items=nullptr;
        std::size_t count=0;
        bool operator==(const Group& other) const noexcept { return items==other.items && count==other.count; }
        volatile SHORT* Flags(std::size_t i) const noexcept {
            return reinterpret_cast<volatile SHORT*>(items+i*mapspawn::kItemStride+mapspawn::kItemFlags);
        }
    };
    using Groups=std::array<Group,3>;
    struct Initial {
        const Byte* preload=nullptr;
        Groups groups{};
        // Stock items start visible (0x172C07). Preserve exceptions instead of making an
        // intentionally hidden item visible. No allocations for this list on a stock map.
        std::vector<std::size_t> hidden;
    };
    std::unordered_map<std::uint32_t,Initial> placed_;
public:
    // Called at the beginning of every Preload_Structure ctor, even for a new map with
    // the same record number and allocation addresses. Never dereference a saved pointer.
    void NewPreload(std::uint32_t record,const Byte* p) {
        const auto old=placed_.find(record);
        // Streamed placements can have the same local number during construction.
        if(old!=placed_.end() && old->second.preload==p)placed_.erase(old);
    }

    // Immediately after the factory returns a new object, before 0x11B65F attaches its bodies.
    // The caller serializes this with NewPreload, not with any game call.
    std::size_t Placed(const void* info,const void* preloadTable) {
        if(!Readable(info,mapspawn::kCinfoPreload+8))return 0;
        const Byte* const p=At<const Byte*>(info,mapspawn::kCinfoPreload);
        const auto record=At<std::uint32_t>(info,0x58);
        if(record>=mapspawn::kMostRecords || !Readable(p,mapspawn::kPreloadSpan) || At<const void*>(p,0)!=preloadTable ||
           !At<const void*>(p,8) || !At<const void*>(p,0x20) || !At<const void*>(p,0x18) ||
           At<std::uint32_t>(p,0x3C)!=record || At<const void*>(p,8)!=At<const void*>(info,mapspawn::kCinfoMgr) ||
           At<const void*>(p,0x20)!=At<const void*>(info,mapspawn::kCinfoRecord) ||
           At<const void*>(p,0x18)!=At<const void*>(info,0x50))return 0;
        Groups groups{};
        for(std::size_t k=0;k<groups.size();++k) {
            const Byte* const group=p+mapspawn::kPreloadRender[k];
            auto& g=groups[k];
            g={At<Byte*>(group,mapspawn::kRenderItems),At<std::size_t>(group,kItems)};
            if(g.count>kMaxItems || (g.count && ((reinterpret_cast<std::uintptr_t>(g.items)&1) ||
                !Readable(g.items,g.count*mapspawn::kItemStride,true))))return 0;
        }
        auto& first=placed_[record];
        if(first.preload!=p || first.groups!=groups) {
            Initial next{p,groups,{}};
            std::size_t ordinal=0;
            for(const Group& g:groups)for(std::size_t i=0;i<g.count;++i,++ordinal)
                if(!(*g.Flags(i)&1))next.hidden.push_back(ordinal);
            first=std::move(next);
            return 0;
        }
        auto hidden=first.hidden.begin();
        std::size_t ordinal=0,restored=0;
        for(const Group& g:groups)for(std::size_t i=0;i<g.count;++i,++ordinal) {
            if(hidden!=first.hidden.end() && *hidden==ordinal){++hidden;continue;}
            volatile SHORT* const flags=g.Flags(i);
            // Only bit zero, as in 0x171E30(group,item,true). Leave material and other flags alone.
            if(!(*flags&1)){InterlockedOr16(flags,1);++restored;}
        }
        return restored;
    }
};
} // namespace crew::buildingretry
