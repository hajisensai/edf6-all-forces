#pragma once
#include "payload.h"
#include "sim_lod.h"

namespace crew::seat_turret {
// A seat may drive several bones. Try its weapons once, even on a cooldown.
inline void FireOnce(unsigned char* v,unsigned seat,unsigned& attempted) noexcept {
    const unsigned bit=1u<<seat;
    if(attempted&bit)return;
    attempted|=bit;
    if(UnmannedTurretsFire(v,seat))simlod::NoteFire(v);
}
}
