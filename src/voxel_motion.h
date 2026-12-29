// Voxel buildings: what fell (docs/plan-2026-12-22-voxel-buildings.md §7): a fallen body from the moment it leaves to the
// rubble it ends as. The rules are pure (voxel_motion_rules.cpp); Havok moves the bodies (voxel_motion.cpp through
// voxel_collision.h's Port). The host simulates, a guest follows poses (voxel_net.h): its bodies are keyframed.
//
// Never upwards. A body leaves with no velocity. It meets the standing part, the
// ground and every other block. The stock's pieces threw whole storeys up that way (building_wreck_group.h), because they lay
// one in another; these are cells, each in one body alone, so they leave face on face at the most. A moving one meets no
// soldier, vehicle or bullet; one that lies is a wall for all of them as soon as none is inside it (voxel_collision.h "Whose a
// body is, and what it meets"). After every step Tame holds a body to the energy it had when it left, so no overlap the solver
// resolves can throw it.
//
// One origin for everything: a body's frame is its grid's, which is the building's where the body left it (Extract keeps the
// origin). Its Pose is where that frame is, the picture is drawn with it and the boxes are in it; its centre of mass is
// of the same matter (voxel_core.h MassOf), and only the velocity is given there.
#pragma once
#include "voxel_collision.h"
#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace crew::voxel {

constexpr float kGravity=14.7f;                 // m/s^2, the game's world (0x1AE3220)

// What the rules need to know of a body's form, worked out once for its grid.
struct Form {
    std::vector<Block> blocks;                  // voxel_collision.h Blocks: all the rest is of these
    Mass mass;                                  // what Havok is told; kg, centre, inertia: the same for the rules
    float kg=0;
    float centre[3]{};                          // of mass, the body's frame, m
    float inertia[6]{};                         // about the centre, for each kg: xx yy zz xy xz yz
    std::vector<std::array<float,3>> corners;   // of its blocks, the body's frame: all of its hull's among them
    std::vector<std::array<float,3>> cells;     // the middles of its outer cells
    float cell[3]{};
};
Form FormOf(const Grid& grid);
void Turn(const float rotation[4],const float v[3],float out[3]) noexcept;
void Place(const Pose& pose,const float point[3],float out[3]) noexcept;       // of the body's frame, into the world
void Extent(const Form& form,const Pose& pose,float* low,float* high) noexcept; // its lowest and highest point, world y
// A pose in the building's frame, as the messages have it, and back.
PackedPose Pack(const Pose& building,const Pose& body) noexcept;
Pose Unpack(const Pose& building,const PackedPose& at) noexcept;

struct Flight {                                 // kept from the moment a body left; world y, m
    float topAtStart=0;                         // the building's highest point before the event
    float centreAtStart=0;                      // the body's centre of mass then: all it can have won is the way down from here
    std::uint32_t frames=0;
    std::uint32_t still=0;                      // frames in which it stayed within kStillMoves and kStillTurns of one place
};
constexpr float kMostFall=40.0f;                // m/s
constexpr float kMostSpin=2.5f;                 // rad/s
constexpr std::uint32_t kStillFrames=30;
constexpr float kStillMoves=0.025f,kStillTurns=0.025f;     // m of its centre, rad: 0.05 a second over kStillFrames
// After a physics step: `m` cut to kMostFall / kMostSpin, to what no corner of the body rises over topAtStart with, and to the
// body's energy (kinetic never over g x how far its centre has come down). Only ever cut, never added to. True: something was.
bool Tame(const Flight& flight,const Form& form,const Pose& pose,Motion* m) noexcept;

// A hard landing, told from the velocity a step took off the body (no contact callback is needed): the point is the middle of
// what is furthest along the lost velocity (of a slab that comes down flat, its middle; of one on edge, that edge's).
struct Landing { float point[3]{};float speed=0;float kg=0; };   // the point in the body's grid frame, m
constexpr float kLandingSpeed=2.0f;             // m/s lost in one step: less is lying, sliding, rolling
// `before`: the motion the last step left it with; `now`: what the physics made of it, untamed. False: it met nothing.
bool LandingOf(const Form& form,const Pose& pose,const Motion& before,const Motion& now,float seconds,Landing* out) noexcept;
// It as an event on the body (kind impact; building, seq, body the caller's). False: too soft to break anything.
bool BreakBy(const Landing& landing,const Grid& grid,Carve* out) noexcept;

// What a body at rest becomes. Decided by the host (RestOf), sent as Carve{settle} with the pose.
// `heap` only when most of it fits the building's own grid (voxel_core.h Fits, given the lost ground and the ground's row the
// event will carry: on lost ground nothing fits, so it lies) and nobody is within half a metre of it; as long as somebody is,
// it lies there as it is.
enum class Rest : std::uint8_t {
    lie=0,       // stays a body of its own, static now (a whole wall or slab that lies there)
    heap=1,      // becomes rubble of the building
    gone=2       // too small to lie, and no room for it as rubble: GPU chips and dust only
};
struct Limits;
// Of its `cells`, `fits` have a place of their own as rubble (Fits) and `stays` one at all, there or beside it (Stays): the rest would be
// gone before everybody's eyes. A heap when most fit and all but a few stay (kMostGone); else it lies there as it is.
// `lying`: how many lie already. At the limit a heap needs only a quarter to fit and half to stay; one that still lies is one too many, and
// PickLying says which goes.
constexpr std::uint32_t kMostGone=10;           // one cell in so many
Rest RestOf(std::uint32_t cells,std::uint32_t fits,std::uint32_t stays,bool somebodyNear,std::uint32_t lying,const Limits& limits) noexcept;
struct Limits {
    std::uint32_t moving=24;                    // dynamic bodies, all buildings together
    std::uint32_t movingOfOne=8;                // of one building
    std::uint32_t lying=64;                     // Rest::lie bodies, all together; past it the smallest with nobody near goes
    std::uint32_t leastCells=12;                // a smaller island never becomes a body
    // A smaller body does not stay one. Far under leastCells: what lands breaks, and what is left of a slab seen coming down, two tons
    // of it, stays where it came down, whoever stands by.
    std::uint32_t leastLying=4;
    std::uint32_t boxesOfBody=512;              // a dynamic body's; over it the island is cut in two along its longest side
    std::uint32_t mostFrames=1200;              // still moving after 20 s: put to rest where it is
};
struct LyingRow { std::uint32_t cells=0;bool somebodyNear=false; };
// Which lying body goes (Rest::gone): the smallest with nobody near, when there are more than the limit. kNoLying: none.
constexpr std::size_t kNoLying=~std::size_t{0};
std::size_t PickLying(const std::vector<LyingRow>& rows,const Limits& limits) noexcept;
// Whether a body has come to rest: still for kStillFrames, or in the air for longer than the limit has.
bool AtRest(const Flight& flight,const Limits& limits) noexcept;
// Whether two bodies are clear of each other: a separating axis between their turned bounds. True is certain; false may be near.
bool Apart(const Form& a,const Pose& poseA,const Form& b,const Pose& poseB) noexcept;
// Which of a building's moving bodies may be put to rest now, by lying or as a heap. What is put to rest is fixed
// where it is, and one that leans on another that still moves would hang there when that one goes on. So: those at rest that no
// other is up against, or only such as go to rest with them. Rows of other buildings' may be among them: they count alike.
struct MovingRow { const Form* form=nullptr;Pose pose{};Flight flight{}; };
std::vector<std::size_t> PickResting(const std::vector<MovingRow>& moving,const Limits& limits);

// Somebody a lying block must not close round: a person's or a vehicle's bounds in the world.
struct Somebody { float low[3]{};float high[3]{};std::uint32_t body=0xFFFFFFFFu; };      // body: Havok's, for the log
constexpr float kElbow=0.1f;                    // m round it
// Whether any of the block's matter is in there. False is certain, true may be near.
bool Inside(const Form& form,const Pose& pose,const Somebody& somebody) noexcept;
bool Inside(const std::vector<Block>& blocks,const Pose& pose,const Somebody& somebody,float elbow) noexcept;

// An island that would be one body too many. Never left hanging and never refused: the islands are taken by mass, and past
// the limit each one goes straight to where it would have come down, as rubble (`drop`): it vanishes into its own dust and
// is a heap on the ground under it in the same event. So a limit costs a visible fall, never a floating piece.
// Somebody under a column of it: `chips`, so that no rubble appears on a person.
enum class Leave : std::uint8_t { fall=0, drop=1, chips=2 };
// `cells`: the islands' sizes (Solved::falling's order). The host decides and says so in the event stream (voxel_net.h). The
// largest get the room there is. Chips: one smaller than leastCells, and any past the message's kMostIslands. The caller turns
// a `drop` into `chips` where somebody or a moving block is under it, or DropRow says no.
constexpr std::size_t kMostIslands=32;          // as many as net::LeaveOf tells apart
std::vector<Leave> Admit(const std::vector<std::uint32_t>& cells,std::uint32_t moving,std::uint32_t movingOfThis,
                         const Limits& limits);

// ---- The ground ----
// The terrain's height in the building's frame, 1/256 m, over a point of it (x, z likewise); kNoHeight: none there.
constexpr std::int32_t kNoHeight=INT32_MIN;
using HeightAt=std::function<std::int32_t(std::int32_t x,std::int32_t z)>;
// What of a body is in the ground where it leaves (no turn, no shift): its solid cells whose lower face is, by more than kInGround. Met with
// there, the ground would throw it up. `stay`: more of the cell is under the ground than over it, or it could not be cut there (a part of
// it lies askew, or wholly under): it goes on with the ground and is neither drawn nor met of the body. `cuts`: the others, drawn whole
// and met from the ground up. So no more than half a cell of what is drawn is ever not met, however the body turns.
constexpr std::int32_t kInGround=3;             // 1/256 m: about a centimetre
constexpr std::int32_t kCutStep=16;             // the levels cells are cut at, over their row: few boxes, on a slope too
struct Buried {
    std::vector<std::uint32_t> stay;
    std::vector<GroundCut> cuts;
    bool Any() const noexcept { return !stay.empty() || !cuts.empty(); }
};
Buried BuriedOf(const Grid& body,const HeightAt& height);
// The same of a piece of it, by where the cells are.
Buried BuriedOf(const Grid& piece,const Grid& body,const Buried& of);
// The body as it is drawn, met and weighed.
Grid Without(const Grid& body,const std::vector<std::uint32_t>& stay);
// The ground's row for a body at rest (Carve::ground, the last argument of Fits and Settle), with how many cells fit there.
// The row its touching cell's middle is in is asked first: the terrain's height alone lies next to the line between two rows
// as often as not, and a few millimetres then make nothing fit. Fits nothing: the rows next to it, each only if the body
// has a cell in it that lies against the terrain. kNoGround: it does not lie on the terrain; Fits may still have found room
// on the building.
struct GroundRest { std::int16_t row=kNoGround;std::uint32_t fits=0; };       // how many stay in all: Stays, of that row
GroundRest RestRow(const Grid& standing,const Grid& body,const PackedPose& at,const std::vector<std::uint32_t>& lostGround,
                   const HeightAt& height);
// The ground's row for an island that would go by Leave::drop. False: the terrain under it rises by more than about a cell (one
// row cannot be right for all of it: half of the rubble would hang or be buried), or there is none; it goes as chips then.
bool DropRow(const Grid& standing,const std::vector<std::uint32_t>& cells,const HeightAt& height,std::int16_t* row);

// One fallen body in the world. Game thread. A shape given to Begin or Reshape is its own from then on, whatever it answers.
class Falling {
public:
    Falling(Port& port,BuildingKey building,BodyId id) : port_(port),building_(building),id_(id),form_(std::make_shared<const Form>()) {}
    ~Falling();
    Falling(const Falling&)=delete;
    Falling& operator=(const Falling&)=delete;
    // `keyframed`: a guest's (moved by Follow alone). The body's filter is FallenFilter(moving), its owner look.owner, the building's GameObject, until it is gone.
    // It starts at rest, at `at`, where its cells stood: what turns it is where its weight lies over what it meets. It is
    // clear of everything then: the cells were its own, those already in the ground are out of `shape` (MakeBodyShape), and
    // the building's other blocks are face on face with it. `topAtStart`: Flight's. `form`: the grid's (FormOf), the worker's work:
    // a block of a stock building has thousands of boxes.
    bool Begin(std::shared_ptr<const Form> form,ShapeHandle shape,const Pose& at,const BodyLook& look,float topAtStart,bool keyframed) noexcept;
    // A landing broke something off it. Where it is and how every point of it moves stay as they were.
    bool Reshape(std::shared_ptr<const Form> form,ShapeHandle shape) noexcept;
    // Host, after the physics steps of a frame that took `seconds`: the landing it had, if any, added to `landings`; Tame.
    // Guest: only where it is now is read. Lying: nothing. False: it is no more in Havok's world, and there is no body here.
    bool Step(float seconds,std::vector<Landing>* landings) noexcept;
    // Guest: to be at `target` when `seconds` have gone by.
    void Follow(const Pose& target,float seconds) noexcept;
    // Both: static from now on, at the event's pose (Unpack), so that it lies the same on every machine; met by whatever comes
    // later (PickResting first).
    void Lie(const Pose& at) noexcept;
    // Both, every frame while it lies soft, each machine by whom it has there itself: a wall from now on, if nobody is in it. Those
    // who are can walk out of it as they could walk into it while it moved. True: it is one.
    bool Harden(const std::vector<Somebody>& there) noexcept;
    void Shift(const float offset[3]) noexcept; // the room's origin moved; the body itself was moved by shiftWorld
    bool There() const noexcept { return Valid(body_); }
    bool Lying() const noexcept { return fall_!=Fall::moving; }
    void Rehome(const BodyLook& look) noexcept { if(Valid(body_))port_.SetOwner(body_,look.owner); }     // Collider::Rehome
    bool Keyframed() const noexcept { return keyframed_; }
    bool Hard() const noexcept { return fall_==Fall::hard; }
    Pose Now() const noexcept { return pose_; } // as of the last Begin, Step or Shift: draw it here
    Motion Moving() const noexcept { return motion_; }
    const Flight& State() const noexcept { return flight_; }
    const Form& Shape() const noexcept { return *form_; }
    BuildingKey Building() const noexcept { return building_; }
    BodyId Id() const noexcept { return id_; }
    BodyHandle Body() const noexcept { return body_; }
private:
    Port& port_;
    BuildingKey building_=0;
    BodyId id_=0;
    BodyHandle body_{};
    std::shared_ptr<const Form> form_;
    Flight flight_{};
    Pose pose_{};
    Motion motion_{};
    Pose stillAt_{};                            // where it was last seen to stay: its centre, its turn
    bool keyframed_=false;
    Fall fall_=Fall::moving;
};

}  // namespace crew::voxel
