// Worker-private, immutable base heights only. Edits, quantization,
// normals, coverage and meshes are computed from the current job.
#pragma once
#include "streamworld_logic.h"
#include <array>
namespace crew::streamworld {
class DeckCache {
    struct Entry {
        BlockBase base;
        std::uint64_t used=0;
    };
    static constexpr int kLimit=6,kRing=kSamples+2;
    std::array<Entry,kLimit> entries{};
    std::weak_ptr<const Terrain> owner;
    const Terrain* terrain=nullptr;
    std::uint64_t stamp=0;
public:
    static constexpr std::size_t kBytes=std::size_t(kLimit)*kRing*kRing*sizeof(double);
    const BlockBase* Read(const std::shared_ptr<const Terrain>& map,BlockKey key,bool& found) noexcept {
        found=false;
        if(!map)return nullptr;
        // Compare the control block as well as the address: an expired
        // scene can be replaced by another allocated at the same address.
        if(terrain!=map.get() || owner.owner_before(map) || map.owner_before(owner)) {
            for(auto& e:entries)e.used=0;
            owner=map;terrain=map.get();
        }
        Entry* next=&entries[0];
        for(auto& e:entries) {
            if(e.used && e.base.key==key){
                e.used=++stamp;found=true;
                return &e.base;
            }
            if(e.used<next->used)next=&e;
        }
        next->used=0;
        try {next->base.y.resize(kRing*kRing);} catch(...) {return nullptr;}
        const double x=BlockOriginX(key),z=BlockOriginZ(key);
        for(int j=0;j<kRing;++j)for(int i=0;i<kRing;++i)
            next->base.y[static_cast<std::size_t>(j)*kRing+i]=map->Deck(x+(i-1)*kCell,z+(j-1)*kCell);
        next->base.key=key;next->base.terrain=map.get();
        next->used=++stamp;
        return &next->base;
    }
};
} // namespace crew::streamworld
