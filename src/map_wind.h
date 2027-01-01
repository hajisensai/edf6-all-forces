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
    bool Expands(const Area& previous) const noexcept;
};
struct Force {
    float point[3]{};       // mission coordinates
    float radius=1.f;
    Value impulse{};        // integrated velocity change, integrated K
    float expansion=0.f;    // radial impulse from a pressure pulse
};
// The game thread accumulates impulses in emission order. The room
// assignment is known only after the worker receives the geometry for
// this step. Even centimetres can separate two noncommunicating rooms.
struct SourceBatch {
    std::vector<Force> data;
    unsigned skipped=0;
    void Add(const float* at,const float* moved,float radius,const float* dir,
             float push,float kelvin,float pulse) noexcept;
};
struct TileRequest;
struct Input {
    Area bounds{};
    std::uint64_t mission=0,serial=0;
    double seconds=0;
    float dt=0.f;
    float datum=0;             // mission-space reference, snapshotted on the simulation thread
    Value inflow{};
    float rain=0;
    std::shared_ptr<const windground::Map> ground;
    std::shared_ptr<const buildingair::Scene> buildings;
    std::vector<Force> forces;
    std::size_t deferred=0,replayed=0,expired=0;
    std::shared_ptr<const TileRequest> tiles; // only populated for streaming domains
    bool streamed=false; // even on a frame before the first camera tile
};
// The first actual rejection in a report interval. Counts refer to the
// fine columns reached by the real kernel, never the overlapping parent.
struct RejectedSource {
    std::uint64_t serial=0;
    Force pulse{};
    unsigned columns=0,known=0,below=0,above=0,vacuum=0,noOpenVolume=0;
    float minimum=0,maximum=0;
    bool overflow=false;
};
struct Diagnostics {
    unsigned cells=0,known=0,obstructed=0,hot=0,buildings=0,apertures=0,open=0,flowing=0;
    float divergenceBefore=0.f,divergenceAfter=0.f,peakSpeed=0.f,maxHeat=0.f;
    float maxWindowSpeed=0.f,maxImbalance=0.f;
    unsigned indoorLinks=0,pressureRooms=0;
    std::size_t spatialRooms=0,spatialFaces=0,irregularRooms=0;
    std::size_t alignedPairs=0,clearPairs=0,throughPairs=0;
    std::size_t sealedHalls=0,sealedPanes=0;
    double sealedVolume=0;
    double throughMassRate=0; // kg/s shared by the two ends, excluding lateral exchange
    unsigned varyingRows=0;
    std::size_t coefficientBytes=0; // reserved pressure factors and row lookup, excluding the fluid state
    double interRoomMass=0; // kg transported between rooms over this solve
    unsigned deckZones=0,rampLinks=0;
    double rampArea=0,rampMass=0; // m² normal to incline, kg exchanged this solve
    // Air volume exchanged with the exterior over this solver step, m^3.
    double intake=0,outflow=0;
    double costMs=0;
    unsigned tileRegions=0,tileActive=0,tileSurveyed=0,tileAsleep=0,tileRestored=0,tileRetained=0;
    // Coarse remapping only. Never add these values to the fine-source
    // ledger. Signed sensible heat before ordinary cooling/advection.
    float grewFromWidth=0,grewFromDepth=0;
    double carryInJ=0,carryOutJ=0,carryLimitedJ=0,carryAbsoluteJ=0;
    double tileMs=0;
    std::size_t extraSources=0,extraBlocks=0,uncovered=0,noReceiver=0,eligible=0;
    RejectedSource rejected;
    std::size_t deferred=0,replayed=0,expired=0;
    std::size_t seamColumns=0;
    double exchangedJ=0,exchangeErrorJ=0;
    double forwardJ=0,reverseJ=0; // lower to higher tile coordinates, and back
    double projectionErrorJ=0,lowChangeJ=0,chargeErrorJ=0,debitedJ=0,creditedJ=0;
    double returnedJ=0,storedJ=0,lowLimitJ=0,recoveryErrorJ=0;
    std::size_t transferCount=0;
    std::size_t extraStateBytes=0; // compact state plus one current publication, excluding common workspace
    double sourceJ=0,appliedJ=0,limitedJ=0; // absolute sensible heat, counted at fine resolution only
};
struct Sample {
    Value flow{};
    float whistle=0.f; // adjacent opening, 0..1
    bool isolated=false; // six measured solid boundaries around this sample
};
// A chamber bounded by measured spanning slabs. The room solver owns
// the mutable thermodynamics. Queries only need these immutable planes.
struct Chamber {
    float ax=1,az=0,x0=0,x1=0,z0=0,z1=0,bottom=0,top=0;
    float volume=1;
    bool Contains(float x,float y,float z) const noexcept {
        const float u=ax*x+az*z,v=ax*z-az*x;
        return y>=bottom && y<=top && u>=x0 && u<=x1 && v>=z0 && v<=z1;
    }
};
struct Released {
    std::uint64_t building=0;
    std::uint32_t part=0;
    Jet jet{};             // stored in mission coordinates; Nearby returns local coordinates
    bool internal=false;   // shared by adjacent rooms, never an exterior air source
    unsigned negative=0,positive=0; // one-based chamber on each side of the opening normal
};
// One measured inter-deck connection, in mission coordinates. Keep it
// separate from facade jets, pressure chambers and interior wall doors.
struct RampFlow {
    std::uint64_t building=0;
    std::uint32_t part=0;
    float x=0,z=0,low=0,lowRoof=0,high=0,highRoof=0;
    std::size_t lowOpen=0,highOpen=0;
    double area=0,up=0,down=0; // m² normal to the slope, kg over the step
    float ux=1,uz=0,ascending=1,width=0,height=0,run=0;
    float speed[2]{},heat[2]{}; // signed upslope speed and donor anomaly by half
};
class LocalIndex;
class FootprintIndex;
class RoomDistribution;
class ThroughField;
struct Snapshot {
    std::shared_ptr<const Grid> grid;
    std::uint64_t mission=0;
    std::uint64_t structureStamp=0,structureRevision=0;
    double seconds=0;
    Diagnostics stats{};
    std::vector<Released> vents;
    std::vector<RampFlow> ramps;
    std::shared_ptr<const FootprintIndex> rampIndex;
    std::shared_ptr<const LocalIndex> ventCells;
    std::shared_ptr<const std::vector<Chamber>> chambers;
    std::shared_ptr<const FootprintIndex> chamberIndex;
    std::vector<Value> roomAir; // volume mean and mixed temperature at this solve
    std::shared_ptr<const RoomDistribution> indoor;
    std::shared_ptr<const ThroughField> through;
    // Slots 0 and 1 belong to cameras, the rest to distant sources.
    std::array<std::shared_ptr<const Grid>,kWindRegions> detail{};
    std::vector<std::shared_ptr<const Grid>> overflow; // independent CPU refinements, no GPU slot limit
    std::vector<unsigned> starts; // flattened horizontal grid -> [first,last)
    // All arguments and results in persistent room space except explicitly
    // local coordinates in Nearby. Only Nearby grows its caller-owned buffer.
    Sample At(float x,float y,float z,bool windows=true) const noexcept;
    unsigned ChamberAt(float x,float y,float z) const noexcept;
    bool BlockedByHall(const float* a,const float* b) const noexcept;
    bool SharesAir(const float* listener,const float* cell) const noexcept;
    void Nearby(const float* local,const float* moved,Ventilation& out) const noexcept;
private:
    Sample BaseAt(float x,float y,float z,bool windows) const noexcept;
    const RampFlow* RampAt(float x,float y,float z,double (&q)[3]) const noexcept;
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
    // Only a nested solve uses these borrowed buffers. The exterior
    // supplies the previous ambient state. Openings are solved exactly
    // once by the parent field, including their indoor mass balance.
    // A pair of touching refinements exchanges heat before publication.
    // Only the tile worker sees these short-lived pointers. An overflow
    // patch rebinds its saved heat to compact storage before solver reuse.
    struct BoundaryColumn {
        unsigned x=0,z=0;
        int direction=0; // outward +X/-X = +/-1, +Z/-Z = +/-2
        Grid* grid=nullptr; // unpublished, valid until the worker settles all faces
        struct Flux {
            double joules=0,capacity=0;
            float* sample=nullptr;
            float* saved=nullptr;
        };
        std::array<Flux,kLevels> layer{};
    };
    // Compressed history is owned only by rolling tiles. Height
    // samples are kept on hot blocks, with a sparse list of non-unit
    // volume fractions. Never hold a whole old pressure field alive.
    struct ThermalTile {
        static constexpr unsigned side=16,cells=side*side;
        struct Cut {unsigned slot;float pore;};
        std::vector<float> levels;
        std::vector<Cut> cuts;
        struct Low {unsigned slot;double savedJ;};
        std::vector<Low> remainder;
        float reference=0;
        std::size_t Bytes() const noexcept {
            return levels.capacity()*sizeof(float)+cuts.capacity()*sizeof(Cut)+remainder.capacity()*sizeof(Low);
        }
    };
    using ThermalPatch=std::array<ThermalTile,(kMaxX/ThermalTile::side)*(kMaxZ/ThermalTile::side)>;
    struct Refinement {
        const Grid* exterior=nullptr;
        const std::vector<Released>* vents=nullptr;
        const std::vector<Force>* forces=nullptr; // borrow the parent's immutable list
        std::vector<BoundaryColumn>* neighbours=nullptr;
        std::vector<unsigned char>* received=nullptr; // OR across disjoint fine cells
        // When the active footprint changes, resume the old cells.
        // timeAway < 0 marks new ground that takes ambient conditions.
        const std::vector<Value>* initial=nullptr;  // y,z,x
        const std::vector<float>* timeAway=nullptr; // z,x
        const ThermalPatch* history=nullptr; // one per restored block
    };
    std::shared_ptr<const Snapshot> Step(const Input& in,const Refinement* detail=nullptr);
    // Copies the next step's internal air state after room exchange,
    // before adding the terrain-following velocity correction for display.
    bool CopyFlow(unsigned x,unsigned z,unsigned side,Value* out) const noexcept;
    void CopyPores(unsigned x,unsigned z,ThermalTile& block) const;
private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace crew::windflow
