// Included once, at file scope by streamworld.cpp. The route planner and
// spawn checks run on the game thread, in advance of the streaming pass.
#include "stream_navigation.h"
#include "stream_navigation_domain.h"
#include "streamworld.h"
#include "streamworld_logic.h"
#include "streamworld_origin.h"
#include "streamworld_props.h"
#include "plugin_net.h"

namespace crew::streamnav {
static_assert(kTile==streamworld::kBlock);
inline MapFrame CurrentFrame() noexcept {
    const auto& tag=plugin_net::CurrentOrigin();
    return {tag.run,tag.x,tag.z};
}
inline void Install() noexcept {
    access={&StreamWorldRouteReady,&StreamWorldNativeRoute,&CurrentFrame,&StreamWorldStreams,&StreamWorldPropsOpenGround};
}
// Called with the stream's writer lock held. Only read the already captured
// world positions and the independent route request list here. Footing,
// player safety and the original pinned regions retain their own priority.
inline void Approaches(const std::vector<StreamBody>& bodies,const streamworld::Window& window,
                       const streamworld::Occupancy& occupied,std::vector<streamworld::Focus>& foci,
                       std::uint64_t ms,const streamworld::Extent* actorBounds=nullptr) {
    namespace sw=streamworld;
    const auto begin=foci.size();
    // Most actors in a wave share the same few prospective tiles. Cache
    // the occupied and the requested answers for this pass only. A hash
    // conflict falls through to the exact tests.
    std::uint64_t hits=0;
    std::int32_t cols[64],rows[64];
    const auto issue=[&](int x,int z) {
        const auto slot=(static_cast<unsigned>(x)&7u)|((static_cast<unsigned>(z)&7u)<<3);
        const auto bit=std::uint64_t{1}<<slot;
        if((hits&bit) && cols[slot]==x && rows[slot]==z)return;
        hits|=bit;cols[slot]=x;rows[slot]=z;
        const sw::BlockKey key{x,z};
        if(foci.size()-begin>=kMaxNeeded || !sw::InWindow(window,key) || occupied.actors.count(key))return;
        const auto px=sw::BlockCentreX(key),pz=sw::BlockCentreZ(key);
        for(std::size_t i=begin;i<foci.size();++i)
            if(foci[i].x==px && foci[i].z==pz)return;
        foci.push_back({px,pz,0.,sw::kLive});
    };
    requests.Drain(CurrentFrame().run,ms,issue);
    // When every non-player actor lies strictly inside one 1024 m block with >= 64 m clearance
    // from all four edges, Neighbours() cannot emit any adjoining block for any body.
    if(actorBounds && actorBounds->any &&
       std::fabs(actorBounds->lo[0])<1.e9 && std::fabs(actorBounds->hi[0])<1.e9 &&
       std::fabs(actorBounds->lo[1])<1.e9 && std::fabs(actorBounds->hi[1])<1.e9) {
        constexpr double look=64.;
        if(Index(actorBounds->lo[0]-look)==Index(actorBounds->hi[0]+look) &&
           Index(actorBounds->lo[1]-look)==Index(actorBounds->hi[1]+look))return;
    }
    for(const auto& body:bodies) {
        if(foci.size()-begin>=kMaxNeeded)break;
        if(!body.player)Neighbours(body.x,body.z,issue);
    }
}
} // namespace crew::streamnav
