// A placed terrain piece and the room ledger stay in the original map's
// coordinates. Physics, rendering and events from the game use the current
// local space. Streamed areas and placed pieces can share a single blast.
#pragma once
#include "terrain_scars.h"
#include <cmath>

namespace terraindig {
struct DigTargets {
    bool placed,streamed;
};
inline DigTargets Targets(bool live,bool keepsPlaced,bool enabled,bool host,bool refused) noexcept {
    const bool allowed=enabled && host && !refused;
    // A stream waiting for its first blocks cannot take edits yet. The
    // native terrain underneath a running mission remains available.
    return {allowed && (!live || keepsPlaced),allowed && live};
}

// As on a placed piece, a precise survey must be on the actual terrain
// layer. A bridge deck, an overhead floor or an airborne sample is not
// the surface below it. Burrowing follows the original layer even after
// another pass has disturbed its current height.
inline int StreamMaterial(float y,float current,float base,int material,bool strict,float* original,float tolerance) noexcept {
    if(!std::isfinite(current) || !std::isfinite(base))return -1;
    const float expected=original ? base : current;
    if(strict && !(std::fabs(y-expected)<=tolerance))return -1;
    if(original)*original=base;
    return material;
}

// Local = room + displacement. Accumulate whole-block steps in doubles so
// returning a long way to the native map preserves the original alignment.
struct PlacementFrame {
    double displacement[3]{};
    void MoveOrigin(const float* off) noexcept {
        for(int k=0;k<3;++k)displacement[k]+=off[k];
    }
    bool AtHome() const noexcept {
        return !displacement[0] && !displacement[1] && !displacement[2];
    }
    float Local(int axis,float w) const noexcept {return static_cast<float>(w+displacement[axis]);}
    float Room(int axis,float p) const noexcept {return static_cast<float>(p-displacement[axis]);}
    void ToLocal(float* local) const noexcept {
        for(int k=0;k<3;++k)local[k]=Local(k,local[k]);
    }
    void ToRoom(const float* local,float* room) const noexcept {
        for(int k=0;k<3;++k)room[k]=Room(k,local[k]);
    }
    void ToRoom(float& x,float& y,float& z) const noexcept {
        x=Room(0,x);y=Room(1,y);z=Room(2,z);
    }
};

// Keep the worker's immutable mission-space result, including during a
// move. Only a visible patch needs a second vertex buffer. Never copy gpu:
// its lifetime belongs to the renderer using the previous draw.
struct PlacedScar {
    std::shared_ptr<const crew::scars::Patch> room,local;
    const std::shared_ptr<const crew::scars::Patch>& ForView(const PlacementFrame& frame) {
        if(frame.AtHome())return room;
        if(!local) {
            auto p=std::make_shared<crew::scars::Patch>();
            p->indices=room->indices;p->moving=room->moving;
            p->vertices.reserve(room->vertices.size());
            for(auto v:room->vertices) {
                frame.ToLocal(v.xyz);
                p->Add(v);
            }
            local=std::move(p);
        }
        return local;
    }
};
inline crew::scars::Frustum RoomFrustum(crew::scars::Frustum f,const PlacementFrame& frame) noexcept {
    for(auto& plane:f.planes) {
        double d=plane[3];
        for(int k=0;k<3;++k)d+=plane[k]*frame.displacement[k];
        plane[3]=static_cast<float>(d);
    }
    return f;
}
} // namespace terraindig
