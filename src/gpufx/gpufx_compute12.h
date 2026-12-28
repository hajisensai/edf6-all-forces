#pragma once
// The compute path consumes the same compiled bytecode and the same packed
// constants as ComputeSim. All GPU state is private to one owning device.
#include "gpufx_gpusim.h"
#include "../atmosphere.h"
#include <d3d11.h>
#include <array>
#include <memory>

namespace crew::gpufx::compute12 {
enum class Mode : unsigned { Off,Proof,Native };
// The game thread alone inspects session objects. An offline grant
// is revoked by Reset or online entry, even if no view ran in between.
bool Requested(bool debug,bool nativeCompute12) noexcept;
void SetOffline(bool allowed) noexcept;
Mode RequestedMode(bool debug,bool nativeCompute12) noexcept;
enum class Kernel : unsigned { Advect,Diverge,Jacobi,Project,Clear,Shift,Spawn,Simulate,Cull,Cap,SortLocal,SortGlobal,SortMerge,Gather,Count };
constexpr unsigned kKernels=static_cast<unsigned>(Kernel::Count);
enum class Stage : unsigned { Slots,Air,Advance,View,Count };
constexpr unsigned kStages=static_cast<unsigned>(Stage::Count);
struct Program {const void* data=nullptr;std::size_t bytes=0;};
struct Difference {
    const char *kernel=nullptr,*region=nullptr;
    unsigned stage=0,key=0,bytes=0,first=0,offset=0;
    unsigned value11=0,value12=0,changedBytes=0,changedWords=0,nonfinite=0;
    unsigned maxAt=0,maxUnits=0,max11=0,max12=0;
    double maxAbs=0;
};
struct Physics {
    // Per comparison, maxima over both domains. Conservation bounds
    // compare two solutions with the same open boundaries and sources.
    double position=0,velocity=0,temperature=0,potential=0,divergence=0;
    double massKg=0,heatJ=0,kineticJ=0,bias=0,drift=0,ratio=0;
    double massRatio=0,heatRatio=0,kineticRatio=0;
    unsigned invalid=0,discrete=0;
    const char* refused=nullptr;
    bool Accepted() const noexcept {return !refused;}
};
struct Stats {
    Mode mode=Mode::Off;
    const char* error=nullptr;
    long hr=0;
    unsigned epochs=0,refusals=0,mismatches=0;
    unsigned differences=0;
    Difference difference[8]{};
    Physics physics{},worst[kStages]{};
    std::uint64_t changedWords[kStages]{},changedBytes[kStages]{},bounded[kStages]{};
    unsigned shadowReads=0,recovered=0;
    std::uint64_t verifiedBytes=0,firstDifference=0;
    // CPU bookkeeping of actual handoffs. An already proved pair can
    // share one publication while keeping all dispatches and barriers.
    std::uint64_t handoffs=0,publishedBytes=0,joinedAir=0,joinedSlots=0;
    std::uint64_t compared[kStages]{},published[kStages]{};
    std::uint64_t proof[kKernels]{},native[kKernels]{};
    bool ready=false,blocked=false;
};
struct SimConstants {
    float now,prev;std::uint32_t count,records;float wind[3];std::uint32_t disturbers;
    float origin[3],flowDt,offset[3];std::uint32_t sources;
    heatfield::Spot spots[24];
    float second[3];unsigned domains;
    float shift2[3],pad;
    Advection travel;float travelPad[2];
    float mapCorner[4],mapScale[4];
    float fineCorner[windflow::kWindRegions][4],fineScale[windflow::kWindRegions][4];
};
struct ViewConstants {
    float view[16];
    float projScale;std::uint32_t lookNegZ;float budget;std::uint32_t n;
    std::uint32_t frames,live;float now;std::uint32_t pad;
    Advection travel;float travelPad[2];
};
struct SortConstants {std::uint32_t k,j,pad[2];};
struct BoundaryConstants {
    boundary::Mask grids[boundary::kViews];
    atmo::AirLayer layers[boundary::kViews][boundary::kHeight];
    std::uint32_t ranges[2][128][2];
};
constexpr unsigned kTextures=1+windflow::kWindRegions;
constexpr unsigned kChunk=8192,kCells=32*16*32;
struct Grids {const windflow::Grid* values[kTextures]{};};
// A narrowly scoped borrow. The plan, constant blocks and host endpoints
// live only until Run returns. Neither native storage nor a proof entry
// retains any game, wind, window or view pointers.
struct Plan {
    Stage stage;
    const SimConstants* sim=nullptr;
    const Plan* following=nullptr;
    bool* advanced=nullptr;
    const BoundaryConstants* walls=nullptr;
    const ViewConstants* view=nullptr;
    Grids grids{};
    bool clear=false,shift=false,controlled=false,secondary=false;
    float offset[3]{};
    const SpawnRecord* records=nullptr;
    unsigned recordCount=0;
    const Disturber* disturbers=nullptr;
    const windflow::Jet* jets=nullptr;
    unsigned jetCount=0,probeByte=0;
    ID3D11Buffer* particles=nullptr;
    ID3D11Buffer* air[4]{},*control=nullptr;
    ID3D11Buffer* sorted=nullptr,*arguments=nullptr,*keys=nullptr,*cover=nullptr,*hist=nullptr,*misc=nullptr;
};
class Solver final {
public:
    Solver() noexcept;
    ~Solver();
    Solver(const Solver&)=delete;
    Solver& operator=(const Solver&)=delete;
    bool Init(ID3D11Device* device,Mode mode,const Program (&shaders)[kKernels]) noexcept;
    void Descriptions(const GpuDesc* data,unsigned count) noexcept;
    void Remember(const BoundaryConstants& boundary) noexcept;
    bool Authorize(ID3D11DeviceContext* context,bool clear,ID3D11Buffer* particles,
                   ID3D11Buffer* air,unsigned domains) noexcept;
    void Block(const char* reason) noexcept;
    const Stats& Status() const noexcept {return stats_;}
    template<class Original>
    bool Run(ID3D11DeviceContext* context,const Plan& plan,Original&& original) noexcept {
        const auto state=Begin(context,plan);
        if(state==Path::Published)return true;
        const bool ok=original();
        if(state==Path::Compare)End(plan,ok);
        return ok;
    }
#ifndef EDF6VehicleCrew_EXPORTS
    void CorruptNextComparisonForTest(unsigned offset=73) noexcept;
#endif
private:
    enum class Path { Reference,Compare,Published };
    Path Begin(ID3D11DeviceContext*,const Plan&) noexcept;
    void End(const Plan&,bool) noexcept;
    struct Impl;
    Stats stats_{};
    std::unique_ptr<Impl> self_;
};
} // namespace crew::gpufx::compute12
