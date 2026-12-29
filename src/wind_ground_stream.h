#pragma once
#include "streamworld_surface.h"
#include "wind_ground_sources.h"
#include <algorithm>
#include <cmath>

namespace crew::windground {
// Match the cover pack's near 8 m samples and distant 64 m water grid.
// The range has no cover pack; use the same procedural classes as Dress.
inline float CoverDrag(int kind) noexcept {
    using namespace streamworld::surface;
    switch(kind) {
        case kWater: return .012f;
        case kAsphalt: case kPaint: return .08f;
        case kSnow: return .09f;
        case kBare: return .19f;
        case kMoss: return .28f;
        case kWetland: return .35f;
        case kGrass: return .46f;
        case kCrop: return .53f;
        case kShrub: return .65f;
        case kBuilt: return .77f;
        case kTree: return .91f;
        default: return .22f;
    }
}
inline Result StreamCell(const streamworld::GroundState& edits,const streamworld::surface::Surface* cover,
                         double datum,double x,double z,Cell& out) noexcept {
    namespace sw=streamworld;
    namespace sf=streamworld::surface;
    if(!std::isfinite(datum) || !(std::fabs(x)<1.e9 && std::fabs(z)<1.e9))return Result::missing;
    int kind=sf::kGrass;
    std::uint8_t tint[3]{};
    double bed=0;
    const double ground=edits.Base(x,z);
    const auto* world=!cover ? sf::WorldData(edits) : nullptr;
    if(world) {
        sf::WorldLook(world,nullptr,x,z,ground,&kind,tint,false);
        // Free-coordinate OSM has a local riverbed, but no named EDWS
        // cover. Wind meets the water surface, not the collision floor.
        if(kind==sf::kWater && world->local)bed=world->local->Depth(x,z);
    } else if(!cover)sf::RangeLook(x,z,&kind,tint);
    else if(!sf::InAtlas(x,z))sf::WorldLook(edits,cover,x,z,ground,&kind,tint);
    else if(const auto* tile=cover->At(sw::BlockOf(x,z))) {
        const auto k=sw::BlockOf(x,z);
        const auto a=static_cast<unsigned>((x-sw::BlockOriginX(k))/sf::kNode);
        const auto b=static_cast<unsigned>((z-sw::BlockOriginZ(k))/sf::kNode);
        if(a>=sf::kNodes || b>=sf::kNodes)return Result::missing;
        const std::size_t index=b*sf::kNodes+a;
        if(index>=tile->cls.size())return Result::missing;
        kind=tile->cls[index];
        if(kind==sf::kWater)bed=cover->Depth(x,z);
    } else {
        sf::FarLook(cover,x,z,sf::kFarNode,&kind,tint,sf::WorldData(edits),false);
    }
    // This is a static map-wide boundary. Use the shipped base terrain,
    // including exteriors beyond the live block ring. Walking the unbounded
    // per-block edit history here would stall a long artillery barrage.
    const double y=ground-datum+(std::max)(0.0,bed-sf::kWaterDrop);
    if(!std::isfinite(y) || std::fabs(y)>1.e6)return Result::missing;
    out={static_cast<float>(y),CoverDrag(kind),true};
    return Result::found;
}
} // namespace crew::windground
