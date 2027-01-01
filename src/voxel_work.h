// Voxel buildings: what the worker does to one building (docs/plan-2026-12-22-voxel-buildings.md §2): events in, one Result out.
// Pure but for the Port (Havok's shapes, voxel_collision.h) and what it is given to queue the surfaces with. Implementation:
// voxel_work.cpp; who calls it when: voxel_yard.h.
//
// One Works a building, used by one thread at a time: the game thread gives it away with a Job and has it again with the
// Result. All of the building's truth is in it; the game thread keeps the last Result's grids, immutable, for its questions.
#pragma once
#include "ground_known.h"
#include "voxel_litter.h"
#include "voxel_motion.h"
#include "voxel_net.h"
#include "voxel_origin.h"
#include "voxel_surface.h"
#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace crew::voxel {

// The ground under a building as the game thread found it, its frame, 1/256 m: heights at the points of a lattice of its own,
// straight between them.
struct Heights {
    std::int32_t x=0,z=0,step=0,wide=0,deep=0;  // the first point, their distance, how many each way
    std::vector<std::int32_t> rows;             // x fastest; kNoHeight: none known
    std::vector<std::uint8_t> dug;              // by point: World::Ground's
    std::array<std::uint32_t,kGroundWhys> is{};                        // how many of them were what (GroundKnown)
    std::int32_t At(std::int32_t px,std::int32_t pz) const noexcept;   // kNoHeight: past them, or next to a point without
    bool Dug(std::int32_t px,std::int32_t pz) const noexcept;          // of any of the points round it
    std::size_t Known() const noexcept;
};

// This machine's floor when each body broke away. A local reload must not
// sample later terrain for an older fall. Never included in Pack or Hash.
using Footings=std::map<BodyId,std::shared_ptr<const Buried>>;

struct Works {
    net::BuildingState state;
    struct Body {
        std::shared_ptr<const Shell> shell;
        SurfaceMemory memory;
        std::shared_ptr<Surface> surface;
        std::uint32_t planned=0;                // the last version queued for the surface
        std::shared_ptr<const Form> form;       // a fallen one's
        std::shared_ptr<const Buried> buried;   // a fallen one's, in the building's frame at separation
        std::shared_ptr<const Grid> seen;       // a fallen one's as it is drawn and met: the state's without those that stay (voxel_motion.h Without)
        std::uint64_t hash=0;
    };
    std::map<BodyId,Body> bodies;               // kStanding among them
    std::shared_ptr<const std::vector<StockMesh>> meshes;
    VertexLayout inside{};
    Litter litter;                              // no part of the state: a picture (voxel_litter.h)
    std::map<int,Body> litterDrawn;             // its bands
    std::uint32_t was=0,shot=0,dust=0;          // Account's
};
// Where a building's cells have gone. `lost`: what neither stands nor lies as a block or a heap; of it `shot`, taken by what hit it, and
// `dust`, what came down and was too small, too much or too deep to stay (as far as this machine has seen it happen).
struct Account { std::uint32_t was=0,stands=0,blocks=0,rubble=0,lost=0,shot=0,dust=0,litter=0; };

// Carve::rest of a settle whose end the worker says (it takes all the building's cells: RestRow, RestOf): the host's game thread has seen the
// block come to rest, and whether somebody is by it. Never in what comes back; voxel_net.h takes neither off the wire.
inline constexpr std::uint8_t kRestAsked=0xFE,kRestAskedNear=0xFF;

struct Job {
    std::shared_ptr<Works> works;
    // All of it made anew: from `kept` (net::Pack's), or, that empty, from the source alone.
    bool whole=false;
    std::vector<net::Bytes> kept;
    Footings footings;                         // only for our own kept state; a remote replacement brings none
    Origin::Source source;                      // the building as its origin has it
    std::shared_ptr<const StockParts> parts;    // its stock's, of a building of parts: Result::loose of these
    // What stands there now, met and drawn (null: nothing of ours), and the cells of it that are drawn and not met yet, by chunk.
    std::shared_ptr<const Grid> now;
    std::map<ChunkId,std::vector<std::uint32_t>> soft;
    bool bare=false;                            // met only: no model is asked for, no surface made (the picture has failed)
    bool shown=true;                            // false: only the state is worked out (the building is not here)
    std::vector<net::Event> events;             // in their order
    // Host: how each island leaves and where its ground is are decided here, into the events. Guest: as they say.
    bool host=false;
    std::shared_ptr<const Heights> ground;
    std::shared_ptr<const Heights> floor;       // the same, whether host or guest: what the litter comes down on
    std::shared_ptr<const Litter> litter;       // whole: as it lay (null: made of what is missing)
    bool unlittered=false;                      // what draws it came to nothing: a surface anew
    std::vector<Block> people;                  // people, vehicles and blocks on the move, the building's frame: no rubble on them
    std::uint32_t moving=0;                     // of all other buildings
    std::uint32_t lying=0;                      // of all buildings, for the settles that ask
    Limits limits{};
    struct Made {
        std::shared_ptr<Grid> source;
        std::shared_ptr<const Shell> model;     // none: not asked for, or `why`
        std::string why;                        // not empty: the building is not one for us
        double sourceMs=0,cutMs=0;
    };
    std::shared_ptr<const Made> made;           // Prepare's
};

// Of a whole job, what needs no Port: the building's cells, and its model cut to them. Work does it when nobody has.
void Prepare(Job& job) noexcept;

// Matter that comes to be where none was met: somebody may be there. The chunk's shape without it, and what it is.
struct Added {
    ShapeHandle bare{};std::uint32_t boxes=0;   // none: nothing of the chunk was there
    std::vector<Block> fresh,soft;              // the building's frame, m; soft: drawn already, and it was asked about before
    std::vector<std::uint32_t> cells;           // of both
};

struct Result {
    explicit Result(Port& p) noexcept : port(p) {}
    ~Result();                                  // shapes nobody took are let go
    Result(const Result&)=delete;
    Result& operator=(const Result&)=delete;

    std::string refused;                        // not empty: this building is not one for us, or nothing could be made
    std::vector<net::Event> events;             // with what the host decided
    std::vector<std::uint64_t> hashes;          // of the state after each
    std::uint64_t before=0,hash=0;              // of the state before them (whole: as it was taken up); of `state`
    net::BuildingState state;
    bool whole=false,shown=false;
    std::shared_ptr<const Litter> litter;       // null: as it was
    struct Strewn { int band=0;std::shared_ptr<Surface> surface;std::uint32_t planned=0; };
    std::vector<Strewn> strewn;                 // of its bands those that changed
    bool unlittered=false;                      // the game thread's: one of those came to nothing
    Account account;
    float topBefore=0;                          // of the standing part, the building's frame, m
    ShapeSet shapes;bool shaped=false;          // the standing part's chunks that changed
    std::map<ChunkId,Added> added;              // of those, the ones with matter that is new
    std::shared_ptr<Surface> surface;std::uint32_t planned=0;      // the standing part's
    struct Body {                               // a block that is new, or whose cells changed
        BodyId id=0;
        BodyId from=kStanding;                  // new: what it came off
        bool joined=false,woken=false;          // woken: it lay and must fall again
        ShapeHandle shape{};
        std::shared_ptr<const Grid> grid;       // of which its shape, its form and its surface are
        std::uint32_t cells=0;                  // solid ones
        std::shared_ptr<Surface> surface;std::uint32_t planned=0;
    };
    std::vector<Body> bodies;
    std::map<BodyId,std::shared_ptr<const Form>> forms;    // of all of `state.fallen`: what they are met with, made here and not in a frame
    Footings footings;
    struct Rested { BodyId id;Rest as;std::uint32_t cells,fits,stays;bool somebody; };
    std::vector<Rested> rested;                 // the settles that asked, answered
    std::vector<std::uint32_t> foot;            // the columns in which the building's own cells stand on ground it has not lost, ascending
    std::vector<Int3> overloaded;               // the middles of Solved::overloaded's cells, worst first
    bool grew=false;Block grown{};              // rubble came to lie in there
    bool lost=false;Block gone{};               // cells of the standing part went in there
    std::vector<std::uint32_t> loose;           // of Job::parts' rest: what nothing holds any more (Loosened), new or not
    std::uint32_t standing=0;                   // its solid cells
    std::uint64_t bytes=0;                      // the grids and the surfaces' memory
    double ms=0;
    // Of that: the building as its origin has it, its model cut to its cells, the events, Havok's shapes, what is to be drawn.
    struct Spent { double source=0,cut=0,events=0,shapes=0,plans=0; };
    Spent spent;
    std::uint32_t given=0;                      // the game thread's: in which order they came
    Port& port;
};

// The worker, under a HavokThread (voxel_collision.h) that is up. `queue`: voxel_render.h QueueBuild. Never throws: what fails is Result::refused.
std::unique_ptr<Result> Work(Port& port,Job&& job,const std::function<void(std::shared_ptr<Surface>,SurfaceJob&&)>& queue) noexcept;

// Chunks of a grid without some of their cells: somebody is in those. What is met of the chunk, and what is held back.
struct Thinned {
    explicit Thinned(Port& p) noexcept : port(p) {}
    ~Thinned();
    Thinned(const Thinned&)=delete;
    Thinned& operator=(const Thinned&)=delete;
    struct Chunk { ShapeHandle shape{};std::uint32_t boxes=0;std::vector<std::uint32_t> cells;std::vector<Block> held; };
    std::map<ChunkId,Chunk> chunks;
    Port& port;
};
// The worker's too. `cells`: by chunk, ascending. None: Havok refused a shape.
std::shared_ptr<Thinned> Thin(Port& port,const Grid& grid,const std::map<ChunkId,std::vector<std::uint32_t>>& cells) noexcept;

// One event taken to its end, the order voxel_core.h gives at Solve; the same bytes on every machine. `dirty`: the standing
// grid's. `told`: which bodies changed, came or went is the caller's to see by comparing.
struct Decide {                                 // the host's; null at Play: as the event says
    const Heights* ground=nullptr;
    const std::vector<Block>* people=nullptr;
    std::uint32_t moving=0;
    Limits limits{};
};
struct Told {
    std::map<BodyId,Dirty> dirty;               // by body; a new one's is all of it (its key is there, with nothing in it)
    std::map<BodyId,BodyId> from;               // a new body: what it came off
    std::vector<std::pair<BodyId,std::shared_ptr<const Grid>>> before;    // new bodies: the grid each was taken out of
    std::vector<BodyId> woken;
    std::vector<std::uint32_t> overloaded;
    bool grew=false;Block grown{};
    bool lost=false;Block gone{};
    std::vector<Int3> dust;                     // the middles of the cells that went for good, where they were: the building's frame
    std::uint32_t shot=0,crumbled=0;            // how many of them what hit it took, and how many what fell came to
};
void Play(net::BuildingState& state,net::Event& event,const Decide* decide,Told* told);
// A wake: an impact that takes nothing off a block that lies, so that it falls again.
bool Wakes(const Carve& c) noexcept;

}  // namespace crew::voxel
