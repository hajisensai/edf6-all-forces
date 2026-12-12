// Offline stand-in for support_arrival.cpp's out-of-sight reap of departing aircraft (ArrivalAircraftGone/-At), for the
// tools and tests that link src/jet_flight.cpp without the plugin's support_arrival.cpp (jet_obstacle_sim,
// primer_flight_sim, jet_command_test): the same arrival::GoneDistance / GoneNow with the stock draw distance (3000 m) and
// no clouds. Included by exactly one translation unit of each executable (it defines the functions).
#pragma once
#include "../src/support_arrival.h"
#include "../src/support_arrival_logic.h"
#include "../src/world.h"
#include <cmath>

namespace crew {
namespace arrivalsim {
constexpr float kDraw=3000.0f;
inline float Room(const float* pos,const float* viewer) noexcept {
    float ux=pos[0]-viewer[0],uz=pos[2]-viewer[2];
    const float l=std::sqrt(ux*ux+uz*uz);
    if(l>1.0f){ux/=l;uz/=l;}else{ux=0.0f;uz=1.0f;}
    return arrival::SquareRoom(WorldHalf()-kArrivalRoom,viewer[0],viewer[2],ux,uz);
}
}  // namespace arrivalsim
float ArrivalAircraftGoneAt(const float* pos,const float* viewer) noexcept {
    return arrival::GoneDistance(arrivalsim::kDraw,arrivalsim::Room(pos,viewer));
}
bool ArrivalAircraftGone(const float* pos,const float* viewer,bool late) noexcept {
    if(!pos || !viewer)return true;
    const float dx=pos[0]-viewer[0],dz=pos[2]-viewer[2];
    return arrival::GoneNow(std::sqrt(dx*dx+dz*dz),arrivalsim::kDraw,arrivalsim::Room(pos,viewer),false,late);
}
}  // namespace crew
