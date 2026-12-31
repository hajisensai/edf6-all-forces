#pragma once
#include "aircraft_obstacle_logic.h"
#include "hull_boxes.h"
#include <cstdint>
#include <cstring>

namespace crew::hullbox {
constexpr unsigned kFullEvery=8;   // A new body in an untracked reused slot waits at most this many steps.
struct Bodies { const unsigned char* base; std::uint32_t count; const unsigned char* props; };
struct Kept { std::uint32_t index,id,filter,motion; const void* owner; std::int32_t big,map; };

class Index {
    static constexpr std::size_t kBodySize=0xB0,kBodyId=0x50,kBodyFlags=0x54,kAdded=0x88,kFilter=0x8C;
    static constexpr std::size_t kHiX=0x60,kHiY=0x64,kHiZ=0x68,kLoZ=0x6C,kLoX=0x70,kLoY=0x74,kFilterLine=0x80;
    static constexpr float kPad=1.0f;
    struct Pick { std::uint32_t index; bool wantMap,wantObj; };
    std::vector<Pick> picks;
    std::vector<Kept> kept;
    std::uint32_t scanned=0;

    template<class T> static T Read(const unsigned char* base,std::size_t offset) noexcept {
        T value;
        std::memcpy(&value,base+offset,sizeof value);
        return value;
    }
    struct Properties {
        const std::uint32_t* bits;
        std::uint32_t count;
        const void* const* values;
        explicit Properties(const unsigned char* p) noexcept :
            bits(p ? Read<const std::uint32_t*>(p,0x08) : nullptr),
            count(p ? Read<std::uint32_t>(p,0x18) : 0),
            values(p ? Read<const void* const*>(p,0x20) : nullptr) {}
        const void* Owner(std::uint32_t i) const noexcept {
            return bits && values && i<count && ((bits[i>>5]>>(i&31u))&1u) ? values[i] : nullptr;
        }
    };
    static bool LayerHits(std::uint32_t queryLayer,std::uint32_t bodyFilter,const std::uint32_t* l) noexcept {
        if(bodyFilter&0x7FFF8000u)return true;
        const unsigned b=bodyFilter&0x1Fu;
        return ((l[queryLayer]>>b)&1u)!=0 || ((l[b]>>queryLayer)&1u)!=0;
    }
    static Box Bounds(const unsigned char* b,bool* big=nullptr) noexcept {
        // hknpBody stores lo.z before lo.x (0xDB0F5B..0xDB0F72).
        const float rawBox[6]={
            Read<float>(b,kLoX),Read<float>(b,kLoY),Read<float>(b,kLoZ),
            Read<float>(b,kHiX),Read<float>(b,kHiY),Read<float>(b,kHiZ),
        };
        const bool valid=obstacle::ValidBox(rawBox);
        if(big)*big=!valid || (rawBox[3]-rawBox[0]>=obstacle::kBigBody-0.5f) ||
                              (rawBox[4]-rawBox[1]>=obstacle::kBigBody-0.5f) ||
                              (rawBox[5]-rawBox[2]>=obstacle::kBigBody-0.5f);
        if(!valid)return {{-1e30f,-1e30f,-1e30f},{1e30f,1e30f,1e30f}};
        return {{rawBox[0]-kPad,rawBox[1]-kPad,rawBox[2]-kPad},
                {rawBox[3]+kPad,rawBox[4]+kPad,rawBox[5]+kPad}};
    }

public:
    Boxes bigHulls,movingMaps;
    void Clear() noexcept {
        scanned=0;
        kept.clear();
        bigHulls.Clear();
        movingMaps.Clear();
    }
    std::uint32_t Scanned() const noexcept { return scanned; }

    template<class Keep> __declspec(noinline) void Scan(const Bodies& w,const std::uint32_t (&layers)[32],
            std::uint32_t mapLayer,std::uint32_t objectLayer,Keep keep) noexcept {
        if(scanned==w.count)return;
        picks.clear();
        for(std::uint32_t i=scanned;i<w.count;++i) {
            const unsigned char* const b=w.base+i*kBodySize;
            if(i+8<w.count)_mm_prefetch(reinterpret_cast<const char*>(b+8*kBodySize+kFilterLine),_MM_HINT_T0);
            if(!b[kAdded])continue;
            const std::uint32_t flags=Read<std::uint32_t>(b,kBodyFlags);
            if(!(flags&3u))continue;
            const std::uint32_t filter=Read<std::uint32_t>(b,kFilter);
            const bool wantMap=!(flags&1u) && LayerHits(mapLayer,filter,layers);
            const bool wantObj=LayerHits(objectLayer,filter,layers);
            if(wantMap || wantObj)picks.push_back({i,wantMap,wantObj});
        }
        const Properties props(w.props);
        for(std::size_t j=0;j<picks.size();++j) {
            if(j+4<picks.size()) {
                const Pick& ahead=picks[j+4];
                _mm_prefetch(reinterpret_cast<const char*>(w.base+ahead.index*kBodySize+kHiX),_MM_HINT_T0);
                if(ahead.wantObj && props.values && ahead.index<props.count)
                    _mm_prefetch(reinterpret_cast<const char*>(props.values+ahead.index),_MM_HINT_T0);
            }
            const auto [i,wantMap,wantObj]=picks[j];
            const unsigned char* const b=w.base+i*kBodySize;
            bool isBig=false;
            const Box hb=Bounds(b,&isBig);
            const void* owner=props.Owner(i);
            const bool wantBig=wantObj && owner && (isBig || keep(owner));
            if(!wantMap && !wantBig)continue;
            kept.push_back({i,Read<std::uint32_t>(b,kBodyId),Read<std::uint32_t>(b,kFilter),
                            Read<std::uint32_t>(b,kBodyFlags)&3u,owner,
                            wantBig ? static_cast<std::int32_t>(bigHulls.Size()) : -1,
                            wantMap ? static_cast<std::int32_t>(movingMaps.Size()) : -1});
            if(wantMap)movingMaps.Add(hb,nullptr);
            if(wantBig)bigHulls.Add(hb,owner);
        }
        scanned=w.count;
    }

    // A body growing in an existing slot may enter up to 7 steps late, acceptable with 1.2-3.5 s of forward probing.
    bool Refresh(const Bodies& w) noexcept {
        if(scanned>w.count)return false;
        const Properties props(w.props);
        for(const Kept& k:kept) {
            const unsigned char* const b=w.base+k.index*kBodySize;
            if(!b[kAdded] || Read<std::uint32_t>(b,kBodyId)!=k.id ||
               (Read<std::uint32_t>(b,kBodyFlags)&3u)!=k.motion || Read<std::uint32_t>(b,kFilter)!=k.filter ||
               props.Owner(k.index)!=k.owner)return false;
            const Box hb=Bounds(b);
            if(k.big>=0)bigHulls.Set(k.big,hb);
            if(k.map>=0)movingMaps.Set(k.map,hb);
        }
        return true;
    }
};
}  // namespace crew::hullbox
