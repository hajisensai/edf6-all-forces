// Indoor pressure and heat balance. One instance belongs to the map
// solver's worker. The interface carries no game or graphics handles.
#pragma once
#include "map_wind.h"

namespace crew::windflow {
class VentSolver {
public:
    VentSolver();
    ~VentSolver();
    VentSolver(VentSolver&&) noexcept;
    VentSolver& operator=(VentSolver&&) noexcept;
    VentSolver(const VentSolver&)=delete;
    VentSolver& operator=(const VentSolver&)=delete;

    // pressure: kLevels planes of air pressure offsets (Pa), no ground
    // plane. output.grid already contains the outdoor velocity and heat.
    // Each emitted jet covers a half aperture. Positive flow points out.
    void Step(const Input& input,const std::vector<float>& pressure,Snapshot& output);
private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace crew::windflow
