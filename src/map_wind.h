// A full mission-space solver. Its worker receives values and immutable
// geometry only. The application presents the most recent completed step.
#pragma once
#include "wind_grid.h"
#include "wind_ground.h"
#include "building_airflow.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace crew::windflow {
struct Area {
    float minX=0,minZ=0,width=0,depth=0,ground=0;
    unsigned nx=0,nz=0;
    bool Valid() const noexcept;
    bool SameDomain(const Area& other) const noexcept;
};
struct Force {
    float point[3]{};       // mission coordinates
    float radius=1.f;
    Value impulse{};        // integrated velocity change, integrated K
    float expansion=0.f;    // radial impulse from a pressure pulse
};
struct Input {
    Area bounds{};
    std::uint64_t mission=0,serial=0;
    double seconds=0;
    float dt=0.f;
    Value inflow{};
    float rain=0;
    std::shared_ptr<const windground::Map> ground;
    std::shared_ptr<const buildingair::Scene> buildings;
    std::vector<Force> forces;
};
struct Diagnostics {
    unsigned cells=0,known=0,obstructed=0,hot=0,buildings=0,apertures=0,open=0,flowing=0;
    float divergenceBefore=0.f,divergenceAfter=0.f,peakSpeed=0.f,maxHeat=0.f;
    float maxWindowSpeed=0.f,maxImbalance=0.f;
    double costMs=0;
};
struct Sample {
    Value flow{};
    float whistle=0.f; // adjacent opening, 0..1
};
struct Released {
    std::uint64_t building=0;
    std::uint32_t part=0;
    Jet jet{};             // stored in mission coordinates; Nearby returns local coordinates
};
struct Snapshot {
    std::shared_ptr<const Grid> grid;
    std::uint64_t mission=0;
    std::uint64_t structureStamp=0,structureRevision=0;
    double seconds=0;
    Diagnostics stats{};
    std::vector<Released> vents;
    std::vector<unsigned> starts; // flattened horizontal grid -> [first,last)
    // All arguments and results in persistent room space except explicitly
    // local coordinates in Nearby. Doesn't allocate or touch the simulation.
    Sample At(float x,float y,float z,bool windows=true) const noexcept;
    void Nearby(const float* local,const float* moved,Ventilation& out) const noexcept;
};
float AltitudeAboveGround(float layer) noexcept;
Value SampleGrid(const Grid& g,float x,float y,float z) noexcept;
Sample WindowFlow(const Jet& jet,float x,float y,float z) noexcept;

class Solver {
public:
    Solver();
    ~Solver();
    Solver(const Solver&)=delete;
    Solver& operator=(const Solver&)=delete;
    std::shared_ptr<const Snapshot> Step(const Input& in);
private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace crew::windflow
