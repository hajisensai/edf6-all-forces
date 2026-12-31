// Voxel buildings: the damaged buildings of a mission and their frame (docs/plan-2026-12-22-voxel-buildings.md §2, §6-§9).
// Game thread but for Post's work. No Windows, no address of the game: what it needs of it comes through the four seams below,
// which tests/voxel_yard_test.cpp plays; voxel_runtime.cpp is the game's side of them. Implementation: voxel_yard.cpp.
//
// A building has one Job out at a time. Its Result is the building's word from the moment it is back (the host numbers and
// sends its events then); it is shown, collision and picture in one call, once its surfaces are built. Till then no other Job
// goes out, so what the worker has is never more than one step ahead of what stands there.
//
// A building the host has not streamed in (its player is far off, a guest's is not) is the host's to answer for all the same: it
// has the cells and the ledger, no body and no picture. What hits it one of the guests says who have it (Heard: the host's own
// shells find nothing there); what comes loose the host lets down straight, its poses sent like any (Lower), and lays it as Settle
// would. Streamed in there while something falls, that goes on from where it is.
#pragma once
#include "voxel_runtime.h"
#include "voxel_work.h"
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace crew::voxel {

// ---- The seams ----
class Screen {                                  // voxel_render.h, and the few calls on a Surface
public:
    virtual ~Screen()=default;
    virtual bool Ready() noexcept=0;                                   // false for good after a fault: the stock's are drawn again
    virtual Readback Fracture(VertexLayout* out) noexcept=0;            // the material of the inside; refused: the install has none
    virtual Readback Model(const Placement& at,std::shared_ptr<const std::vector<StockMesh>>* out) noexcept=0;
    virtual void Queue(std::shared_ptr<Surface> surface,SurfaceJob&& job) noexcept=0;                      // the worker
    virtual std::uint32_t Device() noexcept=0;                         // another number: another device, and every surface is worth nothing
    virtual std::uint32_t Built(const Surface& surface) noexcept=0;
    virtual std::uint32_t Failed(const Surface& surface) noexcept=0;                                        // Surface::FailedVersion
    virtual std::shared_ptr<const SurfaceDraws> Flip(Surface& surface) noexcept=0;                          // and what is shown then
    virtual bool Publish(std::shared_ptr<const DrawTable> table) noexcept=0;                               // false: again, next tick
    virtual void GrowCull(const void* renderObject,const float low[3],const float high[3]) noexcept=0;
};
class World {
public:
    virtual ~World()=default;
    virtual void Frame() noexcept=0;                                   // a Tick begins: whom Near knows of is asked of the game anew, once
    virtual bool Host() const noexcept=0;                              // offline too
    // The terrain's height at each of the points, holes in it included, local m, of the layer that is at `about` in the map as it was made:
    // what a building stands on. Not yes: none known there. `dug`: it is lower there than the map had it, by more than a crumb (a building
    // on a slope may hang over ground nobody has touched). All at once: the terrain is locked for each asking.
    virtual void Ground(float about,GroundPoint* points,std::size_t count) noexcept=0;
    // The same of whatever layer has its ground between `low` and `high` now, the highest of them: what comes down there meets.
    virtual bool Floor(float x,float z,float low,float high,float* height) noexcept=0;
    // This machine's own people and vehicles whose bounds touch the box.
    virtual void Near(const float low[3],const float high[3],std::vector<Somebody>* out)=0;
    virtual bool Look(const Placement& at,BodyLook* out,std::string* why) noexcept=0;   // voxel_collision.h StockLook
    // Of a building of parts (voxel_origin.h StockParts): one that is not the grid's comes down, as the stock's do. kEveryPart: whatever
    // of the stock's still stands there, said in the log if anything does.
    static constexpr std::uint32_t kEveryPart=~0u;
    virtual void Shed(const Placement& at,std::uint32_t part) noexcept=0;
    virtual bool Invincible(const Placement& at) const noexcept=0;     // nothing hurts it, by the mission's word or its class's: only Demolish
    virtual void Struck(BuildingKey building,const float point[3],float kg,float speed) noexcept=0;   // people there; host only
    virtual void Changed(const float low[3],const float high[3]) noexcept=0;                          // what stands here is another: paths
    virtual void Gone(const Placement& at) noexcept=0;                 // the stock's object says destroyed: nothing is left, or nothing will be
    virtual void Nothing(BuildingKey building) noexcept=0;            // host: nothing of it is left, whether it is here or not: the room's state of it
    virtual void Fell(const Placement& at) noexcept=0;                 // the stock's own collapse of it, whatever it says by now
    virtual bool Destroyed(const Placement& at) const noexcept=0;      // it says so
    virtual float Player(const float at[3]) const noexcept=0;          // m to the nearest player
    // Where a building stands that is not streamed in here (Placement: no objects), and its origin. False: none, or it is destroyed.
    virtual bool Site(BuildingKey building,Placement* at) noexcept=0;
    virtual int Working() const noexcept { return 0; }                 // threads of ours that are at a building now
    virtual void Say(const std::string& line) noexcept=0;              // the log
};
class Wire {                                    // plugin_net.h
public:
    virtual ~Wire()=default;
    virtual std::uint32_t HostPeer() const noexcept=0;
    virtual bool Send(std::uint32_t peer,const net::Bytes& bytes) noexcept=0;
    virtual void Broadcast(const net::Bytes& bytes) noexcept=0;
    virtual void BroadcastState(BuildingKey building,std::uint32_t part,const net::Bytes& bytes) noexcept=0;
    virtual void SendHost(const net::Bytes& bytes) noexcept=0;
    virtual float Distance(std::uint32_t peer,const float at[3]) const noexcept=0;
};
// Runs a job on the worker, one after the other in the order given, and what the job returns on the game thread, before the
// Tick that comes next (also in that order). `first`, if any: what the job needs that asks nothing of the Port; done before it, beside
// other jobs, which do not wait for it. None is run after End: whoever ends the mission lets the worker finish first.
using After=std::function<void()>;
using Post=std::function<void(std::function<After()> job,std::function<void()> first)>;

// A building that comes in with holes in it is not there at all till ours are made: neither drawn nor met, and never whole first. So long at
// most: it comes in at the edge of what is streamed, a kilometre off and more (streamworld.cpp kPlayerRadius, blocks of 512 m), and
// nothing a player rides goes half of that in this time. Past it the stock's stands there again till ours do.
constexpr double kMostVeiled=2.0;               // s
constexpr int kLongWaitFrames=600;              // a Result waits for its surfaces for so long: the log says so, once
constexpr int kMostWaitFrames=1800;             // and is given up for made anew
constexpr double kMostRetry=30;                 // s between two tries of a building that fails, at most
constexpr double kWitness=2.0;                  // s a guest's word on a building's hits holds against another's
constexpr float kThinRoom=0.5f;                 // m round somebody who is in the way of new matter, held back with what he is in: the worker takes a frame or a few
constexpr int kMostThin=8;                      // times he may outrun that; then all that is new in the chunk waits for him

// From a point (local m) straight down to where something solid begins, at most `most`; 0: it is in it.
using Below=std::function<float(const float point[3],float most)>;

// From where in a grid one finds a way out of it, on foot, up a step, down any height: worked out once, from outside in, for whoever asks.
// A frame or a few for a big building: the worker's to make.
// One such for each size that asks: what a man walks through stops a tank.
class Exits {
public:
    explicit Exits(std::shared_ptr<const Grid> standing,const Girth& who={});
    bool From(const float feet[3]) const;       // his feet, the building's frame, m; who is outside is out
    const std::shared_ptr<const Grid>& Of() const noexcept { return of_; }
private:
    std::shared_ptr<const Grid> of_;
    Girth who_;
    std::vector<bool> open_;
};
// The way out of it with the fewest walls in it, the same steps, walls only passed on the level and only such as a blast that breaks each
// material as far as `reach` opens: the cell in the middle of what is in his way at the first of them; none in it: where he comes out.
// False: he is not in it, or there is no such way.
bool WayOut(const Grid& standing,const float feet[3],const float reach[kMaterials],float at[3],const Girth& who={});
struct Bounds { float low[3]{1e30f,1e30f,1e30f},high[3]{-1e30f,-1e30f,-1e30f}; };       // local m

// What became of the buildings that were hit, since Begin: hit for the first time, ours alone for the first time, made anew after
// something failed, refused. `why`: the last thing that failed.
struct Course { std::uint32_t asked=0,stood=0,again=0,refused=0;std::string why; };

double SteadyMs() noexcept;                      // the machine's steady clock, ms

class Yard final : public net::Env {
public:
    // `clock`: ms, never back; what a tick may take is told by it. The tests give one that goes on by the work done.
    Yard(Port& port,Screen& screen,World& world,Wire& wire,Post post,double (*clock)() noexcept=&SteadyMs);
    ~Yard() override;

    // ---- The mission ----
    void Begin(net::RunKey key,double now);
    void End() noexcept;                        // the scene is over, its world still there: everything of ours out of it, all forgotten
    bool Live() const noexcept { return live_ && !fault_; }
    // Nothing goes on here for this mission: the worker is down, or the feature was switched off. Every building is the stock's again,
    // each as soon as nobody is where it would close about them (Leave): Tick goes on till Empty.
    void Abandon(const char* why) noexcept;
    bool Empty() const noexcept;                // of anything of ours that stands, or of a building whose stock is off

    // ---- Where the buildings are ----
    void In(const Placement& at);
    void Out(BuildingKey building,bool again=false);
    void Shift(const float offset[3]) noexcept;
    bool Marked(BuildingKey building) const noexcept;
    std::uint64_t Marks() const noexcept;       // another number whenever which are Marked is another
    // Whether one with his feet there (the world) is walled in by what still stands of a building broken by voxels, here or not. The first to
    // ask after it changed has the worker go through it, once for everybody: asked, till that is back.
    Room RoomIn(BuildingKey building,const float feet[3],const Girth& who={});
    // The probe's: where to shoot (the world) so that he gets out (WayOut), of what stands there now, whole or broken; whole, its cells are
    // made here and now, which takes a frame or a few.
    bool WayOutOf(BuildingKey building,const float feet[3],const float reach[kMaterials],float at[3],const Girth& who={});
    bool Stands(BuildingKey building) const noexcept;  // ours alone are there, and something is
    bool Idle(BuildingKey building) const noexcept;    // nothing of it is on its way

    // ---- What hits them: a guest's go to the host, who takes them for the buildings it has not here ----
    // Reaches by material, m (index: Material).
    // Each says how many it hit, buildings and blocks. `strong`: one that breaks buildings; else only what is frail (Placement).
    std::uint32_t Blast(const float centre[3],const float reach[kMaterials],std::uint32_t seed,bool strong=true);
    void Round(BuildingKey building,const float point[3],std::uint16_t damage,bool fallen);   // fallen: Port::Fallen of what it met
    std::uint32_t Melt(const float point[3],std::uint16_t damage);              // whatever of ours is there
    void Impact(BuildingKey building,const float point[3],const Carve& blow);
    void GroundChanged(const float low[2],const float high[2]);        // x, z
    bool Demolish(BuildingKey building);        // every machine; false: it is the stock's to fell
    // A building that is ours to answer for: the stock does nothing with a hit on it. It has cells to be made of, was not refused, and
    // the stock did not fell it first.
    bool Ours(BuildingKey building) const noexcept;
    // The stock's own stands there and plays what hits it. Neither: it was ours, and is on its way back.
    bool Stock(BuildingKey building) const noexcept;

    // ---- The frame: after the physics steps, `seconds` long ----
    void Tick(float seconds,double now);

    void Receive(std::uint32_t peer,const void* bytes,std::size_t size,double now);
    void Joined(std::uint32_t peer) { ledger_.Joined(peer); }
    void Left(std::uint32_t peer) noexcept { ledger_.Left(peer); }
    void RoomChanged() noexcept { ledger_.RoomChanged(); }
    void Turn(double now) noexcept;                                    // this machine may host the room now, or no more

    Totals Count() noexcept;
    const Course& Went() const noexcept { return course_; }
    std::uint32_t Flipped() const noexcept { return flipped_; }        // how many Results changed what is drawn, ever
    bool Ray(BuildingKey building,const float from[3],const float to[3],float* distance) const noexcept;
    // Whether the segment ends, in the grid, beside a break: a carved cell or rubble within a cell of where it meets what stands,
    // or anywhere on its way when it meets nothing. False: at the stock's own outside, whole there.
    bool Torn(BuildingKey building,const float from[3],const float to[3]) const noexcept;
    bool Torn(BodyHandle fallen,const float from[3],const float to[3]) const noexcept;       // the same of a block that fell, in the world; false: none of ours
    const net::Counts& Counted() const noexcept { return ledger_.Counted(); }

    // net::Env
    bool Host() const noexcept override { return host_; }             // as of the last Turn: one answer all through a tick
    std::uint32_t HostPeer() const noexcept override { return wire_.HostPeer(); }
    bool Send(std::uint32_t peer,const net::Bytes& b) noexcept override { return wire_.Send(peer,b); }
    void Broadcast(const net::Bytes& b) noexcept override { wire_.Broadcast(b); }
    void BroadcastState(BuildingKey k,std::uint32_t part,const net::Bytes& b) noexcept override { wire_.BroadcastState(k,part,b); }
    void SendHost(const net::Bytes& b) noexcept override { wire_.SendHost(b); }
    bool Apply(const net::Event& event) override;
    void Poses(BuildingKey building,const std::vector<net::BodyPose>& poses) override;
    void Close(BuildingKey building) noexcept override;
    bool Known(BuildingKey building) const noexcept override;
    bool Spare(BuildingKey building) const noexcept override;
    void Raze(BuildingKey building) override;
    bool Heard(std::uint32_t peer,BuildingKey building,const std::vector<Carve>& hits) override;
    void Over() noexcept override;
    void Whole(BuildingKey building) noexcept override;
    std::uint32_t Own(BuildingKey building,std::uint32_t seq,const std::vector<net::Bytes>& bodies,const std::vector<net::Event>& after) override;
    bool Replace(BuildingKey building,std::uint32_t seq,const std::vector<net::Bytes>& bodies) override;
    bool StateOf(BuildingKey building,std::uint32_t* seq,std::vector<net::Bytes>* bodies) const override;
    void Hashes(std::vector<net::HashRow>* rows) const override;
    float Distance(std::uint32_t peer,BuildingKey building) const noexcept override;

    struct Place;
private:
    struct Lump;
    struct House;struct Planning;struct Asker;
    struct Descent;
    House* Of(BuildingKey building,bool make);
    // Bodies and picture; the stock's stands again. False: it cannot be put back, and ours stay, met and drawn. `gone`: the
    // stock's is going away itself, so ours go whatever it says.
    bool Drop(House& h,bool gone) noexcept;
    bool Return(House& h) noexcept;             // Drop(h,false) for a mission that goes on: over some ticks, both standing (Collider::Return)
    void Strip(House& h) noexcept;              // everything of ours out of the world; of the stock's, nothing
    void Unstand(House& h) noexcept;            // first bodies that came to nothing: as before the first of them
    void Unready(House& h) noexcept;
    // Something of it could not be made. What stands there stands on, and it is tried again, ever more seldom: whole again is the last
    // resort, and never a guest's to ask of the room. A guest has the host's whole state anew first. A host shuts one of which
    // nothing ever stood (`never`: at once), and one that no message holds (Shut).
    void Fail(House& h,const char* why,bool never=false);
    void Again(House& h,const char* why);
    void Redraw() noexcept;                     // every surface was another device's: all of them anew, what is met stays
    // The building is the stock's from here on (host: for the room). What stands of ours stands till nobody is in the way of it: Leave.
    void Shut(House& h,const char* why) noexcept;
    void Leave(House& h) noexcept;
    void Mend(House& h);
    void Veil(House& h);
    bool Unveil(House& h) noexcept;
    bool Felled(const Place& p,const House* h) const noexcept;         // by the stock, before anything of ours was
    void Flag(House& h) noexcept;
    void Fell(House& h) noexcept;
    void Firm(House& h);
    bool Stand(House& h,bool* one);
    struct Held;
    bool Clear(House& h,bool first,Held* held);
    static bool PlaceOf(const Placement& at,Place* out);
    bool Away(const House& h) const noexcept;    // host: ours to answer for, and not streamed in here
    Pose Now(const House& h,const net::FallenBody& f) const noexcept;  // where a block is by now
    void Take(BuildingKey building,Carve c);     // a hit on this machine: an event to be, or word for the host
    void Tell();                                // guest: what was hit, to the host
    void Hit(House& h,Carve c);
    void Move(House& h,float seconds);
    void Loosen(const Bounds& where) noexcept;
    void Decide(House& h);
    void Settle(House& h);
    void Undo(House& h);
    void Done(std::unique_ptr<Result> result,BuildingKey building,std::uint32_t epoch);
    void Harden(Lump& b);
    void Undermined(House& h);
    void Plan(House& h);
    bool Planned(House& h);                     // true: every one of them has its place
    bool Rehome(House& h,const Place& p);
    void Whose(House& h,const BodyLook& look) noexcept;
    void Lower(House& h,float seconds);
    void Shelve(House& h) noexcept;
    void Shed(House& h,const std::vector<std::uint32_t>& loose) noexcept;
    bool Reviewing() const noexcept;
    void Review(House& h);
    net::Event Rested(const House& h,BodyId id,const Form& form,const Pose& at);
    void Near(const float low[3],const float high[3],std::vector<Somebody>* there);
    void Discard(std::unique_ptr<Result> r,std::shared_ptr<const Grid> was) noexcept;
    void Strike(const House& h,const Form& form,const Pose& at,float speed,float* struck);
    std::uint32_t Lying() const noexcept;       // blocks at rest, all buildings together
    void Dispatch(House& h);
    void Give(House& h,Job&& job);
    void Word(House& h,Result& r);
    void Ended(House& h,const Result& r) noexcept;
    bool Show(House& h,bool* one);
    void StandUp(House& h,Lump& b);
    void Freeze();
    void Table();
    // What is under a box. `but`: not that block itself (its Lump, or its FallenBody). `stopped`: by blocks too that have stopped and
    // are not laid down yet. Good until anything moves.
    Below Under(const float low[3],const float high[3],const void* but,bool stopped=false) const;
    float Foot(const House& h) const noexcept;
    // Under all the ground there is, below where the building stood: nothing will ever stop it.
    bool Sunk(const House& h,const Form& form,const Pose& at) const;
    bool Sounded(House& h,double until);                 // whether the ground round it is known; asks on, a tick's share, if not
    std::shared_ptr<const Heights> GroundOf(House& h);
    void Sound(House& h);
    Readback Model(House& h,std::shared_ptr<const std::vector<StockMesh>>* out);
    void SoundSome(House& h);                   // the next kSoundBatch points
    std::uint32_t Moving(const House* but) const noexcept;
    void Row(const House& h,std::uint32_t seq,std::uint64_t hash,const char* why) noexcept;

    Port& port_;
    Screen& screen_;
    World& world_;
    Wire& wire_;
    Post post_;
    double (*const clock_)() noexcept;
    net::Ledger ledger_;
    std::map<BuildingKey,Place> places_;
    std::map<BuildingKey,std::unique_ptr<House>> houses_;
    std::map<BuildingKey,std::vector<Carve>> told_;double tellAt_=0;    // guest: hits the host has not been told of
    Limits limits_{};
    bool live_=false,host_=false,fault_=false,table_=false,full_=false;
    std::uint32_t device_=0;                    // Screen::Device: all that is drawn is its
    double now_=0;
    std::uint64_t ticks_=0;                     // of this run of the game, not of a mission
    double Ms() const noexcept { return clock_(); }
    double tick_=0;                             // ms, when this tick began
    std::shared_ptr<const DrawTable> none_=std::make_shared<const DrawTable>();
    double reviewed_=0;                         // ms of this tick spent asking blocks whether they still lie
    double sounded_=0;                          // and asking for the ground
    double asked_=0,decided_=0,decidedCpu_=0;   // and at the stock models, and at what the buildings have to say themselves: by the clock, of the processor
    // Of this tick, for the log: who is near, the blocks' steps, the cull box; of the changes, what is met and the blocks.
    // And of what is heard (`hear`): the draws asked, the ledger, what is told, and what of all three was the processor's.
    struct Took { double near_=0,step=0,cull=0,met=0,blocks=0,ready=0,ledger=0,tell=0,hear=0; };
    Took took_{};
    bool filled_=false;                         // bodies of a building taken over were made in this tick
    bool fresh_=false;                          // a building's model was asked for this tick
    int slowSaid_=0;
    std::uint32_t flipped_=0;
    std::uint32_t serial_=0;                    // of the jobs
    struct LyingOne { House* house;Lump* lump; };
    std::vector<LyingOne> lying_;bool lyingKnown_=false;       // every block that lies, asked for once a tick
    Totals worst_{};
    Course course_;
};

// ---- Sums of its own, for the test ----
Int3 ToBuilding(const Pose& building,const float point[3]) noexcept;   // local m to the frame of a pose, 1/256 m
// How far a body may come down, straight, before a part of it is against something. At most `most`.
float FallTo(const Form& form,const Pose& pose,float most,const Below& below);
// How far it comes down, straight, till it is carried: past what it only catches on, which would turn it off. A block nobody simulates.
float LowerTo(const Form& form,const Pose& pose,float most,const Below& below);
// The same a few points at a time.
class Lowering {
public:
    Lowering(const Form& form,const Pose& pose,float most);
    bool Ask(const Below& below,int points);    // so many more; true: Fall says
    float Fall() const noexcept { return fall_; }
private:
    struct Point { float p[3];float down; };
    std::vector<Point> all_;
    std::size_t next_=0;
    float centre_[3]{},most_=0,fall_=0;
};
// Whether what is under it carries it: parts of it with something solid right under them, and its weight over those.
bool Carried(const Form& form,const Pose& pose,const Below& below);
// The same a few points at a time, for a frame that has not the time for all of a big block's. What is found under it only ever adds up, so it is
// carried as soon as that is under its weight, and is not only when every point was asked.
class Bearing {
public:
    // `most`: how far down it is asked for what is under it, where Fall is asked for.
    Bearing(const Form& form,const Pose& pose,float most=0);
    bool Ask(const Below& below,int points);    // so many more; true: it is known
    bool Carried() const noexcept { return carried_; }
    // How far it comes down, straight, till a part of it is against something, once it is known not to be carried. `most`: there is nothing.
    float Fall() const noexcept { return fall_; }
    const Pose& At() const noexcept { return at_; }     // where it was asked for
private:
    struct Point { float p[3]; };
    std::vector<Point> all_;
    std::size_t next_=0,step_=1;
    Pose at_{};
    float fall_=0;
    float centre_[3]{},low_[2]{},high_[2]{};    // of what bears it so far
    bool any_=false,carried_=false;
};

}  // namespace crew::voxel
