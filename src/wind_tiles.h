// Detail domains for a streaming world. All sampling beyond the survey
// boundary uses immutable data in persistent room coordinates.
#pragma once
#include "map_wind.h"
#include "wind_ground_sources.h"

namespace crew::windflow {
constexpr unsigned kWindTileSide=16;       // 16 x 16 columns per 1024 m block
constexpr unsigned kWindSleepLimit=128;   // ~5 MiB of dormant atmospheric state
using TileProbe=windground::Result(*)(double,double,windground::Cell&) noexcept;

class TileSurvey {
public:
    TileSurvey();
    ~TileSurvey();
    TileSurvey(const TileSurvey&)=delete;
    TileSurvey& operator=(const TileSurvey&)=delete;
    // The optional split view and both camera coordinates are local.
    // The probe always receives room x,z and runs on the caller's thread.
    void Update(const float* first,const float* second,const float* moved,TileProbe probe,
                bool preparing=false);
    void Prepare(Input& frame);
    void Reset() noexcept;
private:
    struct State;
    std::unique_ptr<State> state_;
};

class TileSolver {
public:
    TileSolver();
    ~TileSolver();
    TileSolver(const TileSolver&)=delete;
    TileSolver& operator=(const TileSolver&)=delete;
    // Worker only. Passing no tiles keeps the single-field implementation.
    std::shared_ptr<const Snapshot> Step(const Input& in);
private:
    struct State;
    std::unique_ptr<State> state_;
};

// There is one volume texture. If the two players are far apart, both
// must see the shared background instead of clamping to another eye's tile.
std::shared_ptr<const Grid> ViewGrid(const Snapshot& frame) noexcept;
} // namespace crew::windflow
