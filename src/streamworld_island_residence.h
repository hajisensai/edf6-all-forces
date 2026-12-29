// The same authoritative floor claims feed the shared planner and
// pre-physics contact pass. Group by actual island, not by camera.
// A ground cell is published only after exact actor and player set
// equality; on any exception the caller already has its direct scan.
#pragma once
#include "streamworld_island_plan.h"

namespace crew::streamworld::islands {
struct Residence {
    struct Claim {BlockKey key;bool player;};
    std::array<std::vector<Claim>,kLimit+1> lanes;
    unsigned routed=0,plain=0,players=0,riders=0,groups=0,blocks=0;
    bool invalid=false;
    void Push(const Window& window,double wx,double wz,bool player,unsigned group,
              const Area* area,bool seated) noexcept {
        if(invalid || !(std::abs(wx-window.origin.x)<=window.half && std::abs(wz-window.origin.z)<=window.half))return;
        const auto original=BlockOf(wx,wz);
        if(!InWindow(window,original))return;
        auto where=original;
        if(group<kLimit) {
            if(!area || !area->size || !std::isfinite(area->x+area->z) ||
               std::fmod(area->x,kBlock)!=0. || std::fmod(area->z,kBlock)!=0. ||
               std::abs(area->x)>=1.e9 || std::abs(area->z)>=1.e9) {invalid=true;return;}
            // Relative floor, including negative coordinates and shared
            // edges. The anchor moves by whole integer terrain blocks.
            where=BlockOf(wx-area->x,wz-area->z);
            where.x+=BlockIndex(area->x);where.z+=BlockIndex(area->z);
            if(where!=original){invalid=true;return;}
            ++routed;players+=player;riders+=seated;
        } else {group=kLimit;++plain;}
        try {lanes[group].push_back({where,player});}
        catch(...){invalid=true;}
    }
    bool Commit(const Window& window,FootingScan& direct,Occupancy& extra) noexcept {
        if(invalid || !routed)return false;
        try {
            FootingScan merged;
            Occupancy spill;
            for(unsigned g=0;g<=kLimit;++g) {
                const auto& parts=lanes[g];
                groups+=g<kLimit && !parts.empty();
                for(const auto& part:parts)
                    merged.Add(spill,window,BlockCentreX(part.key),BlockCentreZ(part.key),part.player);
            }
            bool same=merged.count==direct.count;
            if(spill.actors.empty() && extra.actors.empty()) {
                for(unsigned i=0;same && i<merged.count;++i) {
                    const auto& row=merged.rows[i];
                    bool found=false;
                    for(unsigned j=0;j<direct.count;++j)
                        if(direct.rows[j].key==row.key){found=direct.rows[j].player==row.player;break;}
                    same=found;
                }
            } else {
                auto combined=spill,oracle=extra;
                merged.Materialize(combined);direct.Materialize(oracle);
                same=combined.actors==oracle.actors && combined.players==oracle.players;
            }
            if(!same){invalid=true;return false;}
            blocks=merged.count+static_cast<unsigned>(spill.actors.size());
            direct=merged;
            extra.actors.swap(spill.actors);extra.players.swap(spill.players);
            return true;
        } catch(...){invalid=true;return false;}
    }
};
} // namespace crew::streamworld::islands
