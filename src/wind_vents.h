// Indoor pressure and heat balance. One instance belongs to the map
// solver's worker. The interface carries no game or graphics handles.
#pragma once
#include "map_wind.h"

namespace crew::windflow {
// Sample the signed flux of every half-opening in a measured room.
// The mixed room temperature remains owned by the energy balance.
bool RoomVelocity(const Snapshot& snapshot,unsigned chamber,float x,float y,float z,Value& air) noexcept;

// The interior of a measured, unobstructed line between two verified
// openings. No assumption of a closed shell on the other sides.
bool ThroughVelocity(const Snapshot& snapshot,float x,float y,float z,Value& air) noexcept;

class VentSolver {
public:
    VentSolver();
    ~VentSolver();
    VentSolver(VentSolver&&) noexcept;
    VentSolver& operator=(VentSolver&&) noexcept;
    VentSolver(const VentSolver&)=delete;
    VentSolver& operator=(const VentSolver&)=delete;

    // Both sides of a measured opening use this same time span.
    // The outdoor transport CFL restriction does not truncate a window.
    static float Interval(float elapsed) noexcept;
    // pressure: kLevels planes of air pressure offsets (Pa), no ground
    // plane. output.grid already contains the outdoor velocity and heat.
    // Each emitted jet covers a half aperture. Positive flow points out.
    void Step(const Input& input,const std::vector<float>& pressure,Snapshot& output);
private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace crew::windflow
