// Immutable exchange between the map solver and consumers.
// Positions in Grid are in persistent mission coordinates. Add moved[] only
// at the boundary with the current local world. No native or device handles.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace crew::gpufx::boundary {struct Mask;}
namespace crew::windflow {
constexpr unsigned kMaxX=96,kMaxZ=96,kLevels=10;
struct Value {
    float x=0,y=0,z=0,heat=0; // velocity m/s, temperature anomaly K
};
static_assert(sizeof(Value)==16);
// The GPU view remains float4. Only a cell which has actually exchanged
// heat across a solver boundary can have a sub-float thermal state.
// Both low words are joules. The saved one includes room ventilation,
// unlike the published measurement. Slot=(z*nx+x)*kLevels+layer.
struct HeatRemainder {
    unsigned slot=0;
    double sampleJ=0,savedJ=0;
};
struct Grid {
    std::uint64_t serial=0;            // unique per publication including across missions
    unsigned nx=0,nz=0;
    float minX=0,minZ=0,dx=0,dz=0;    // horizontal OUTER corner and cell widths, metres
    float datum=0;                    // altitude of mission Y=0 at the time of publication
    // First nx*nz records: x is ground altitude in metres. Followed by kLevels
    // planes at 6*2^i-4 metres above that ground. At each horizontal neighbour
    // use the same AGL, relative to bilinear ground. Absolute air velocity.
    // At or above last layer sample the top layer. Outside, use outermost cell.
    std::vector<Value> values;
    std::vector<HeatRemainder> remainder;
    bool Valid() const noexcept {
        return serial && nx>1 && nz>1 && nx<=kMaxX && nz<=kMaxZ && dx>0 && dz>0 &&
               values.size()==(kLevels+1)*nx*nz;
    }
};
struct Jet {
    float center[3]{},halfWidth=0;    // LOCAL position, +Y up
    float normal[3]{},halfHeight=0;   // unit outward horizontal normal
    float speed=0,heat=0,reach=0,pad=0; // m/s along normal (negative inflow), outflow anomaly, jet length m
};
static_assert(sizeof(Jet)==48);
struct Ventilation {
    std::vector<Jet> jets;
    void MoveOrigin(const float* off) noexcept {
        for(auto& jet:jets)for(int k=0;k<3;++k)jet.center[k]+=off[k];
    }
};
// Explicit offline observation. This never occupies a human listener
// slot, a terrain patch, a renderer view or an audio readback row.
enum class WindowMode {off,secondary,player};
struct WindowProbe {
    std::uint64_t serial=0,building=0;
    std::uint32_t part=0;
    bool paired=false,ready=false,player=false;
    int cell[3]{16,7,16};
    Jet target{};
    Ventilation local;
    std::shared_ptr<const gpufx::boundary::Mask> walls;
};
inline constexpr unsigned kActivityPatches=4,kWindRegions=2+kActivityPatches;
struct Environment {
    std::shared_ptr<const Grid> grid;
    std::array<std::shared_ptr<const Grid>,kWindRegions> detail{}; // camera regions and active distant fires
    float moved[3]{}; // local = mission + moved
    Ventilation windows[2]{};
    std::shared_ptr<const WindowProbe> probe;
    void MoveOrigin(const float* off) noexcept {
        for(int i=0;i<3;++i)moved[i]+=off[i];
        for(auto& v:windows)v.MoveOrigin(off);
        probe.reset(); // reacquire the verified target in the new local frame
    }
};
} // namespace crew::windflow
