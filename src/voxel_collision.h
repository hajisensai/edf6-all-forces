// Voxel buildings: the collision (docs/plan-2026-12-22-voxel-buildings.md §6). A chunk's matter as boxes
// (voxel_core.h Solids), each box one hknpConvexShape in a hknpCompoundShape; a standing building one static body a chunk,
// a fallen body one dynamic body.
//
// Why boxes and not a triangle mesh: a mesh has no inside. Somebody past its face is pushed on into the wall, never out;
// a box pushes the shortest way out. Boxes also need no format of ours: EDF.dll builds both shapes itself at run time.
//
// Two layers, so the order of things can be tested without the game:
//  - Port: what Havok does, one call each (voxel_havok.cpp the game's, tests/voxel_collision_test.cpp a recorder);
//  - Collider: when it is done (voxel_collision.cpp).
//
// Threads: Port::MakeShape may run on the worker under a HavokThread; everything else on the game thread outside the
// physics steps (TickPhase::kAfterHudPublish), where the stock's own object updates create bodies too.
#pragma once
#include "collision_group_logic.h"
#include "voxel_core.h"
#include "voxel_origin.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace crew::voxel {

// ---- The port ----
struct ShapeHandle { void* shape=nullptr; };    // an hknpShape* with one reference held by whoever has the handle
struct BodyHandle { std::uint32_t id=0xFFFFFFFFu; };
inline bool Valid(ShapeHandle h) noexcept { return h.shape!=nullptr; }
inline bool Valid(BodyHandle h) noexcept { return h.id!=0xFFFFFFFFu; }
struct Pose { float position[3]{};float rotation[4]{0,0,0,1}; };   // local m (the current origin), a unit quaternion

struct Motion { float linear[3]{};float angular[3]{}; };             // m/s of its centre of mass, rad/s; world

// A box of the collision, in the body's frame, m. Its faces need not lie on cell lines: a roof that ends inside a cell
// ends there (voxel_types.h Forms). With `forms`, no box but what lies askew in it: forms->plates[plate], its first corner `at`.
struct Block {
    float low[3]{};float high[3]{};
    std::shared_ptr<const Forms> forms;std::uint32_t plate=0;float at[3]{};
};
// A Block's matter as a convex body: its corners, and the planes round it (dot(normal, p) <= the fourth). A plate's: the polygon,
// then the same corners along its depth.
struct Prism {
    float corners[2*kCorners][3];int count=0;
    float planes[kCorners+2][4];int sides=0;    // a plate's: the surface first, the other face, then a side for each edge
};
Prism PrismOf(const Block& block) noexcept;

// ---- Whose a body is, and what it meets ----
// Every body of a building, standing or fallen, has the same owner: the building's GameObject (body property 0, what 0x108260
// answers a hit with). So the owner never says which of the two was hit, and neither does the filter: Port::Fallen does, by
// the body's id.
//
// What it meets is its layer (the stock's table, 0x105510), and nothing else: a block is in no collision group, so it meets
// the building's other blocks as well, moving or not. They stand face on face when they leave, never one in another
// (tests/voxel_motion_test.cpp ManyAtOnce): there is nothing to push apart, and none can come to rest inside another. All of it
// holds only while the world has the game's collision filter (docs/voxel-havok-re.md): without one everything meets everything.
//  - standing: the stock body's own filter, unchanged (BodyLook::filter; a building of the stock's is in kStandingLayer), so
//    what met the wall before meets it now;
//  - a block that moves (kFallenLayer, a guest's keyframed one too): the ground, buildings and other fallen blocks, but not
//    people, vehicles, bullets or the map's rays. Whom it hits is the host's sum (plan §7), not a contact;
//  - one that lies (Port::Freeze): static, its filter as it was, so whatever comes down later meets it and stays on top;
//  - one that lies and has nobody in it (Port::Harden): in kStandingLayer. It is a wall for everything then: people, vehicles,
//    bullets, and every ray that is held to the map's fixed bodies (heli.h MapFixedRay). Not before: a person or a vehicle inside
//    would be thrown out or held.
// The stock's: a map building's (0x157BBF -> 0x1060C0; 0x11 is the ground's and that of a building's parts of type 1), and a
// MapObject_CrashModel's.
constexpr std::uint32_t kStandingLayer=0xF,kFallenLayer=0x18;
enum class Fall : std::uint8_t { moving=0, soft=1, hard=2 };
// A block's filter, the only place that says which layer it is in. Group 0: the layer table is always asked.
constexpr std::uint32_t FallenFilter(Fall fall) noexcept {
    return collisiongroup::Compose(fall==Fall::hard ? kStandingLayer : kFallenLayer,0,0,0);
}

struct BodyLook {                               // read from the stock body it stands in for
    std::uint32_t filter=0;                     // its layer and group: what met the wall before meets it now
    std::uint16_t material=0;                   // impact sounds, sparks
    void* owner=nullptr;                        // the building's GameObject: body property 0, what 0x108260 answers a hit with
    std::shared_ptr<const StockParts> parts;    // of a building of parts: which of them it stands in for (null: all). The others' bodies stay
};
struct StockBody { std::uint32_t id=0,filter=0;bool in=false,met=false; };      // in: of the world, or to be with the next step; met: rays and bodies meet it
struct RayMet { std::uint32_t body=0;void* owner=nullptr;float point[3]{}; };
class Port {
public:
    virtual ~Port()=default;
    // The blocks as one compound. Convex radius kBoxRadius, taken off each box (less for a thin one:
    // voxel_havok_logic.h RadiusOf) so its faces stay where they are given. Null: refused; none and more than kMostBoxes are.
    // A plate's own shape is made once for its Forms and kept as long as these are: a building's chunks all stand its plates.
    virtual ShapeHandle MakeShape(const std::vector<Block>& boxes) noexcept=0;
    virtual void Release(ShapeHandle shape) noexcept=0;
    virtual BodyHandle MakeStatic(ShapeHandle shape,const Pose& pose,const BodyLook& look) noexcept=0;
    // A block that fell, at rest. Its filter is FallenFilter(moving), never look.filter: that one is the standing
    // part's. Its owner is look.owner. `keyframed`: a guest's, moved by Keyframe alone.
    virtual BodyHandle MakeDynamic(ShapeHandle shape,const Pose& pose,const Mass& mass,const BodyLook& look,
                                   bool keyframed) noexcept=0;
    // The body's shape changed in place (write interface slot 34, 0xE51380): same id, the bounds updated, the body's
    // collision caches rebuilt by the call itself (it ends in slot 47, 0xE4F1D0). No step sees neither shape or both.
    virtual bool SetShape(BodyHandle body,ShapeHandle shape) noexcept=0;
    virtual void Destroy(BodyHandle body) noexcept=0;
    // A body, between the physics steps. False: it is gone.
    virtual bool Read(BodyHandle body,Pose* pose,Motion* motion) noexcept=0;
    virtual void SetMotion(BodyHandle body,const Motion& motion) noexcept=0;
    virtual void SetMass(BodyHandle body,const Mass& mass) noexcept=0;          // after a SetShape
    // Static from now on, at `at` (where it is but for what the message's rounding and a guest's lag make of it), in the
    // same layer. The owner stays. Not while it lies on one that still moves: it would hang there (voxel_motion.h PickResting).
    virtual void Freeze(BodyHandle body,const Pose& at) noexcept=0;
    // A frozen one: FallenFilter(hard). Nobody is in it (voxel_motion.h Falling::Harden).
    virtual void Harden(BodyHandle body) noexcept=0;
    // Whether this is a block that fell (made by MakeDynamic), whatever it does now. Any thread, any body's id: a ray's hit. The
    // part that stands is VoxelRay's body 0, a block is not.
    virtual bool Fallen(BodyHandle body) const noexcept=0;
    // A guest's body: moved to `target` over the next step, so that what it meets is pushed, not passed through.
    virtual void Keyframe(BodyHandle body,const Pose& target,float seconds) noexcept=0;
    // The stock building's own bodies: out of the world / back in it. Taken off once, when the voxel bodies are all in; only
    // those that were in it then come back, each asked for afterwards. `owner`: BodyLook::owner. False: they are not off, or not
    // all back (the log says which); ask again. Back is met from the next physics step on (Stock's `met`), not before.
    virtual bool ShowStock(const BodyLook& look,bool shown) noexcept=0;
    // Those bodies now, whatever became of them. False: they cannot be gone through.
    virtual bool Stock(const BodyLook& look,std::vector<StockBody>* out) noexcept=0;
    // The first body of a building's on the way, as a round's ray has it (layer 0x1B). False: none.
    virtual bool Ray(const float from[3],const float to[3],RayMet* out) noexcept=0;
    // Whose a body of ours is from now on (BodyLook::owner). Null: nobody's, a hit on it is a hit on the map.
    virtual void SetOwner(BodyHandle body,void* owner) noexcept=0;
    // Wakes what rests on or leans on this volume (a wall under a parked tank went).
    virtual void WakeNear(const float low[3],const float high[3]) noexcept=0;
};
Port& GamePort() noexcept;                      // voxel_havok.cpp
// Every address it calls checked, byte by byte. One that differs: false, a line in the log, and nothing of it may be called.
bool GamePortReady() noexcept;
// Whether the world there is now has the game's collision filter: a line the first time it is asked of a world and whenever the
// filter is another. A world without one asks nobody, and every layer meets every other (docs/voxel-havok-re.md); nothing here can
// put that right, the line says why walls and blocks then meet all there is. Every frame, whatever is taken over; GamePortReady.
void SayWorldFilter() noexcept;
// The look of a stock building's own collision (`owner`, a Structure), read before Take. False, and why: it has none in a wall's
// layer (voxel_stock_look.h).
bool StockLook(void* owner,const std::shared_ptr<const StockParts>& parts,BodyLook* out,std::string* why) noexcept;
constexpr float kBoxRadius=0.015f;              // m: what the stock's own box maker uses (0x176AFFC)
// The most boxes one compound may have. Its constructor (0xDC3CF0) keeps an instance's place in 16 bits, and 0xFFFF is its
// "none"; it does not check. A chunk with more (over 16 in every cell of it) is refused, and the whole set with it.
constexpr std::size_t kMostBoxes=0xFFFF;

// A Havok memory router for this thread while it lives: mappacks::RouterUp / RouterDown (map_packs.h), which the props' worker
// uses too. Port::MakeShape on the worker needs one; Up() false: make the shape on the game thread instead.
class HavokThread {
public:
    HavokThread() noexcept;
    ~HavokThread();
    HavokThread(const HavokThread&)=delete;
    HavokThread& operator=(const HavokThread&)=delete;
    bool Up() const noexcept { return up_; }
private:
    alignas(16) unsigned char router_[0x100]{};   // mappacks::kRouterSize (asserted in voxel_havok.cpp)
    bool up_=false;
};

// ---- The order ----
struct ChunkShape { ChunkId chunk=0;ShapeHandle shape{};std::uint32_t boxes=0;Block bounds{}; };   // no boxes, no shape: the
                                                // chunk is empty; `bounds`: all of the chunk and a cell round it, in the body's frame
struct ShapeSet { std::uint32_t version=0;std::vector<ChunkShape> chunks; };
// A chunk's matter as boxes and plates in the grid's frame (voxel_core.h Solids: its forms and all). `out` is added to. False: the grid
// names forms it was not given (voxel_forms.h Attach), or there is no such chunk.
// The one place that knows where boxes come from: the shapes and the corners of a block are made of these, its mass (MassOf) of
// the same cells and forms.
bool Blocks(const Grid& grid,ChunkId chunk,std::vector<Block>* out);
std::vector<Block> Blocks(const Grid& grid);    // of every chunk
// Where the segment first meets the block: `at` 0..1 of the way, 0 when it begins inside. Not below the `at` it was given: false.
bool Meets(const Block& box,const float from[3],const float to[3],float* at) noexcept;
// What a grid's bodies are met with, asked with segments (the grid's frame, m). The boxes are Blocks', a chunk's made when the
// first segment comes near it. One thread.
class Met {
public:
    explicit Met(std::shared_ptr<const Grid> grid);
    const std::shared_ptr<const Grid>& Of() const noexcept { return grid_; }
    bool Ray(const float from[3],const float to[3],float* at);         // as Meets, of the nearest
private:
    std::shared_ptr<const Grid> grid_;
    std::vector<std::unique_ptr<std::vector<Block>>> chunks_;
};
// The worker: the dirty chunks' shapes. False: one was refused (all released, nothing to commit).
bool MakeShapes(Port& port,const Grid& grid,const std::vector<ChunkId>& cells,ShapeSet* out) noexcept;
// Cells of a body that stood a little in the ground when it left: they are met from `level` up (1/256 m, the body's frame), or the ground
// would push it up the moment it is let go. All of one row of cells.
struct GroundCut { std::int32_t level=0;std::vector<std::uint32_t> cells; };
// The worker: a fallen body's one shape, every chunk of it; of the grid that is drawn (voxel_motion.h Without). Null shape: refused, or
// nothing solid. `boxes`: how many it has.
ShapeHandle MakeBodyShape(Port& port,const Grid& grid,const std::vector<GroundCut>& cuts,std::uint32_t* boxes) noexcept;

// A standing building's bodies. Contract, tested against a recording port:
//  - Take (once): every chunk's body made and added. A body refused: those made are destroyed, false. The stock's stay for
//    kOverlap more frames of physics and go in Step, once ours are sure to be met (a body is not in the broadphase before the
//    step after it was added). Both are there for that long, face on face, and neither moves: nobody is pushed. At no step and
//    at no ray is there neither. Should the stock's not go, ours do, and Step says so;
//  - Commit: SetShape for a chunk that has a body, MakeStatic for one that has none (rubble settled there), Destroy for one
//    that is empty now; never a body destroyed and made again for a change of shape. All of it or nothing: one refused, and
//    what was done is taken back, the bodies and Version() are as before, false. A set older than Version() is refused too;
//  - after a Commit what rested on a changed chunk is woken (WakeNear over its bounds), here and not by the caller;
//  - the shapes of a set given to Take or Commit are the collider's, whatever they answer: it lets go of each once;
//  - what is added is never put where somebody is: the caller asks (voxel_motion.h Inside) of the very cells that are new, and gives
//    the shape without them till he has gone;
//  - Drop: the voxel bodies destroyed; with `stock` the stock's put back first (if they went). The stock's cannot be put back:
//    false, and ours stand on, for a building met by nothing is the one thing that may not be;
//  - Return, once a frame, is Drop(true) in play: the stock's put back, ours gone kOverlap whole steps later. A body put back is as
//    little in the broadphase before the next step as a new one, and with ours gone at once a round of that frame would meet neither;
//  - Begin and Fill are Take in parts: a big building's hundreds of bodies are too many for one frame. Nothing of the stock's goes
//    before the last of ours is there, and what stands there to the hand is the stock's till then.
constexpr std::uint32_t kOverlap=1;             // frames; 0: the stock's go in Take itself
class Collider {
public:
    explicit Collider(Port& port,std::uint32_t overlap=kOverlap) noexcept : port_(port),overlap_(overlap) {}
    ~Collider();
    Collider(const Collider&)=delete;
    Collider& operator=(const Collider&)=delete;
    bool Take(Int3 chunks,const Pose& pose,const BodyLook& look,ShapeSet&& shapes) noexcept;
    // `bare`: the stock's bodies were taken off before (Port::ShowStock); they are this one's to put back once it returned true.
    bool Begin(Int3 chunks,const Pose& pose,const BodyLook& look,ShapeSet&& shapes,bool bare=false) noexcept;
    // Bodies made for as long as `more` says, at least one. False: one was refused, and ours are gone; the
    // stock's are as they were found (off, when `bare`).
    bool Fill(const std::function<bool()>& more) noexcept;
    bool Filled() const noexcept { return next_==todo_.size(); }
    // Once a frame, after its physics steps and before any Take of that frame. False: the stock's bodies could not be taken off; ours are gone, as if never taken.
    bool Step() noexcept;
    // `old`: what its bodies had till now, the caller's to let go: the last hold on a shape frees all of it, and a worker can do that as well
    // (Port::Release under a HavokThread). Null: let go here.
    bool Commit(ShapeSet&& shapes,ShapeSet* old=nullptr) noexcept;
    bool Drop(bool stock) noexcept;
    // `frame`: the caller's count of them. True: over. False: ask again next frame; the stock's are not back, or (Returning) both stand.
    bool Return(std::uint64_t frame) noexcept;
    bool Returning() const noexcept { return back_; }
    // The room's origin moved by `offset`: the bodies there are were moved by shiftWorld itself, the pose the next one is made
    // with is kept here.
    void Shift(const float offset[3]) noexcept;
    // The building has another object, its stock bodies off already; or none for now (no owner). Alone alone.
    void Rehome(const BodyLook& look) noexcept;
    bool Taken() const noexcept { return taken_; }
    bool Alone() const noexcept { return alone_; }     // and the stock's are off
    std::uint32_t Version() const noexcept { return version_; }
    std::size_t Bodies() const noexcept;
private:
    struct Chunk { BodyHandle body{};ShapeHandle shape{}; };     // the shape it has now, held: a Commit may have to put it back
    bool Usable(const ShapeSet& set) const;
    void Wake(const std::vector<ChunkShape>& changed) noexcept;
    Port& port_;
    Pose pose_{};
    BodyLook look_{};
    std::vector<Chunk> chunks_;
    std::vector<ChunkShape> todo_;std::size_t next_=0;           // of Begin, not yet bodies
    std::uint32_t version_=0;
    std::uint32_t overlap_=0,left_=0;           // frames the stock's still stand with ours
    std::uint64_t backAt_=0;                    // the frame the stock's were put back in
    bool taken_=false,alone_=false,bare_=false,back_=false;
};

}  // namespace crew::voxel
