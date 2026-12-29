// Voxel buildings online (docs/plan-2026-12-22-voxel-buildings.md §8). Pure: the wire and the ledgers; voxel_runtime.cpp
// drives it, tests/voxel_net_test.cpp runs a host and its guests on tests/netbus_fixture.h. Implementation: voxel_net.cpp.
//
// The host alone turns blasts, rounds and landings into Carves; a guest carves nothing of its own (each machine hears every
// blast; a guest that carved too would carve twice: TDIG's rule). It tells the host what hit its buildings (hits), and the host
// goes by that for the ones it has not streamed in itself, which its own shells fly through. A building's grids are f(its source, its Carves in
// their order): every machine applies the same integers and gets the same bytes, body numbers and falls included, so no
// fall is sent, only how each island leaves and where the bodies are. That holds for the ground as well: which columns lost
// theirs (Carve{undermine}) and which row it is in (Carve::ground) are the host's integers, never this machine's terrain.
//
// Channel VOXB, laneBulk (plugin_net_logic.h), every message the 24-byte head first:
//  - carve (host -> all, reliable): one event, its seq the building's; `leaves` how its islands go (Leave, two bits each,
//    the first 32; the rest chips): the host's limits and load are not a guest's to guess; a settle has the body's pose too;
//  - poses (host -> all, state): the moving bodies of a building, 10 Hz while any moves; StateStream::voxelPose;
//  - hashes (host -> all, every kHashSeconds and at its mission's start): (building, seq, hash) of each damaged building; to one who
//    asked for a building nothing is broken of: that one, at seq 0;
//  - ask (guest -> host): a building's whole state: a hash that differs at the same seq, events the host's hashes tell of
//    that never came, or a gap that lasts;
//  - state (host -> one, who asked): a building's bodies (Pack) in parts, at a seq, and after the last part the events since
//    that seq: a big building is seconds on its way while the shooting goes on. What a guest asked for goes the nearest to
//    it first, all guests together at most kStateBytesSecond a second;
//  - hello (guest -> host, its mission's start; + u32 the run it left): as TDIG's;
//  - closed (host -> all, at once, with every round of hashes and to who comes): buildings that are the stock's, whole, for the
//    rest of the run, on every machine: the host gave them up, or its stock felled them. Nothing of them is heard any more;
//  - fate (guest -> host, every kAskAgainSeconds till it has an event of it or it is closed): the stock is about to fell a
//    building here. The host closes it when nothing of it is the voxels' there (Env::Spare); else it comes down by its events, and
//    the host makes them (Env::Raze). A guest never says a building cannot be had: what one machine cannot do is that machine's alone;
//  - hits (guest -> host, every kHitSeconds while there are any, reliable): what hit a building that stands there. The host takes them
//    for a building it has not streamed in, from one guest at a time (Env::Heard).
// A peer that joins (or whose link was renewed) or says hello is sent the hashes, and asks for what it has not: everything
// when it is new, only what it missed when it was here before. There is no other way a state is sent.
//
// Out of order: a carve ahead of its turn waits (the nearest kMostWaiting of a building); one already applied is dropped. A
// building not streamed in here keeps its events and applies them when it is (voxel_runtime.h BuildingIn, Ledger::Here).
//
// Runs. The host's mission has a run of its own, in every message. A guest takes its host's as it hears it and never again
// one it left: a guest that starts a mission before its host would else take the host's last one for it. A guest that hears
// of a newer run while it has one asks for every building it has something of, and keeps what it has till that is answered
// (Env::Over): the room has another host, and most of them are the same there. Messages of another map's data are nobody's here.
//
// A build without this channel never meets one with it: the room protocol (mod_room.h kAllForcesRoomProtocol) goes one up
// with the first build that sends VOXB, and the host turns other builds away. There is no version to agree on in here.
#pragma once
#include "voxel_core.h"
#include "voxel_motion.h"
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace crew::voxel::net {

constexpr std::uint32_t kMagic=0x42584F56u;     // 'VOXB'
constexpr std::uint32_t kVersion=1;
constexpr std::size_t kMaxPayload=1024;         // plugin_net::kMaxPayload
constexpr std::size_t kHead=24;                 // magic, version, u64 data, u32 run, u32 kind
enum class Kind : std::uint32_t { carve=1, poses=2, hashes=3, ask=4, state=5, hello=6, closed=7, fate=8, hits=9 };

constexpr std::size_t kCarveBytes=8+4+2+1+1+12+2*kMaterials+2+4+2+8; // the Carve, then u64 leaves
constexpr std::size_t kPoseBytes=2+2+12+8+6+6;  // body, frame, PackedPose, linear s16 cm/s, angular s16 mrad/s
constexpr std::size_t kPosesHead=kHead+8+4+4;   // u64 building, u32 seq, u32 count
constexpr std::size_t kHashRow=8+4+8;
constexpr std::size_t kStateHead=kHead+8+4+2+2+4+4;   // u64 building, u32 seq, u16 body, u16 bodies, u32 total, u32 first
constexpr std::size_t kPosesMost=(kMaxPayload-kPosesHead)/kPoseBytes;
static_assert(kHead+kCarveBytes+kPoseBytes<=kMaxPayload && kStateHead<kMaxPayload,"one event, one message");

constexpr float kPoseSeconds=0.1f;
constexpr float kHashSeconds=10.0f;
constexpr std::size_t kMostWaiting=32;
constexpr std::size_t kStateBytesSecond=64*1024;
constexpr std::uint32_t kMostStateBytes=4u<<20; // all bodies of a state; one said to be bigger is refused before anything is allocated
constexpr std::uint16_t kMostStateBodies=256;
constexpr std::size_t kPartBytes=kMaxPayload-kStateHead;   // of every part but a body's last
constexpr std::size_t kClosedMost=(kMaxPayload-kHead-4)/8;
constexpr std::size_t kHitsHead=kHead+8+4;      // u64 building, u32 count
constexpr std::size_t kHitBytes=2+1+12+2*kMaterials+2+4;            // body, kind, centre, reach, damage, seed
constexpr std::size_t kHitsMost=(kMaxPayload-kHitsHead)/kHitBytes;
constexpr double kHitSeconds=0.1;
constexpr double kHelloSeconds=1.0;             // a guest's hello is answered once in so long: all there is goes out for it
constexpr std::size_t kHashRows=(kMaxPayload-kHead-4)/kHashRow;
constexpr double kGapSeconds=1.0;               // a carve ahead of its turn waits so long before the building is asked for
constexpr double kAskAgainSeconds=3.0;          // nothing of an answer for so long: asked again

struct RunKey { std::uint64_t data=0;std::uint32_t run=0; };   // the map's data hash (the sources' too), the host's mission
inline bool operator==(RunKey a,RunKey b) noexcept { return a.data==b.data && a.run==b.run; }

inline Leave LeaveOf(std::uint64_t leaves,std::size_t island) noexcept {
    return island<32 ? static_cast<Leave>((leaves>>(2*island))&3u) : Leave::chips;
}
struct BodyPose { BodyId body=0;std::uint16_t frame=0;PackedPose pose{};Motion motion{}; };   // the building's frame
struct Event { Carve carve{};std::uint64_t leaves=0;BodyPose at{}; };                      // at: kind settle
struct HashRow { BuildingKey building=0;std::uint32_t seq=0;std::uint64_t hash=0; };        // HashOf, the lost ground in it
struct StatePart {
    BuildingKey building=0;std::uint32_t seq=0;BodyId body=0;std::uint16_t bodies=0;
    std::uint32_t total=0,first=0;              // of the body's bytes; `body` is its place in the list, not its number
    std::vector<unsigned char> bytes;           // of Pack's
};
struct Message {
    Kind kind=Kind::hello;
    RunKey key{};
    Event event{};
    BuildingKey building=0;                     // poses, ask, fate, hits
    std::uint32_t seq=0;
    std::vector<BodyPose> poses;                // poses
    std::vector<HashRow> hashes;
    StatePart part{};
    std::uint32_t left=0;                       // hello
    std::vector<BuildingKey> closed;
    std::vector<Carve> hits;                    // kind blast, round or impact on a body; undermine: its ground was dug under its foot, no more
};
using Bytes=std::vector<unsigned char>;

// ---- A building's whole state ----
// Everything of a building that decides what the next event does to it. Pack gives one string of bytes a body, the standing
// one first: u32 nextBody, u32 count, the columns of lost ground (u32 each), Encode's; a fallen one: its BodyPose (kPoseBytes
// as in a poses message), u8 lying, Encode's.
struct FallenBody {
    BodyPose at{};                              // the body's number in it
    bool lying=false;                           // Rest::lie: static, no poses come for it
    std::shared_ptr<const Grid> grid;
};
struct BuildingState {
    // The number the next body gets. Numbers are never used again, and the highest one given may belong to a body that is
    // gone (rubble, dust): nothing else in the state tells it, and a machine that guessed would name the next body wrongly.
    std::uint32_t nextBody=1;
    std::vector<std::uint32_t> lostGround;
    std::shared_ptr<const Grid> standing;
    std::vector<FallenBody> fallen;             // by number
};
// False: a state there cannot be (also: past kMostStateBytes or kMostStateBodies). Unpack believes nothing: grids by the
// core's Decode, columns ascending and of the standing grid, bodies in order and below nextBody, no anchor in a fallen one.
bool Pack(const BuildingState& state,std::vector<Bytes>* bodies);
bool Unpack(const std::vector<Bytes>& bodies,BuildingState* out);
// An unpacked state's grids given the building's forms (voxel_forms.h), before anything is made of them. False: one names others:
// this machine's data of the building are not those the state was made with, and it must not go on with it.
bool Attach(BuildingState* state,const std::shared_ptr<const Forms>& forms) noexcept;
// The hash of it that goes in a HashRow, made of each body's own (voxel_core.h HashOf, the standing one's with the lost
// ground), so a step hashes only the bodies it changed. Poses are not in it: a guest's bodies follow the host's.
struct BodyHash { BodyId body=0;bool lying=false;std::uint64_t hash=0; };      // the standing one first, then by number
std::uint64_t HashOfBodies(std::uint32_t nextBody,const std::vector<BodyHash>& bodies) noexcept;
std::uint64_t HashOfState(const BuildingState& state);

// ---- Messages ----
// Empty: a message that does not fit or is not one (a count past its bound, a number that is not finite).
Bytes Encode(const Message& message);
// False: another version, a wrong size, a value out of bounds. The bytes are a stranger's: nothing is believed.
bool Decode(const void* bytes,std::size_t size,Message* out);
// The channel's takesState (plugin_net_logic.h): poses, and nothing else, come as state messages.
bool StateKind(const void* bytes,std::size_t size) noexcept;

// What the ledger does to the machine it runs on. None of these calls the ledger.
class Env {
public:
    virtual ~Env()=default;
    virtual bool Host() const noexcept=0;                              // offline too
    virtual std::uint32_t HostPeer() const noexcept=0;                 // a guest's host (0: none): nobody else is believed
    virtual bool Send(std::uint32_t peer,const Bytes& bytes) noexcept=0;
    virtual void Broadcast(const Bytes& bytes) noexcept=0;
    // The newest of (building, part) is what counts: a building's poses past one message's are its next part.
    virtual void BroadcastState(BuildingKey building,std::uint32_t part,const Bytes& bytes) noexcept=0;
    virtual void SendHost(const Bytes& bytes) noexcept=0;
    // An event in its turn. False: the building is not here now (kept, asked again by Ledger::Here). True once it is taken:
    // the work may be the worker's, and Hashes and StateOf tell how far that is.
    virtual bool Apply(const Event& event)=0;
    virtual void Poses(BuildingKey building,const std::vector<BodyPose>& poses)=0;
    // The building is the stock's for the rest of the run: the host's word, or (host) no message holds it, or a guest asked its fate.
    virtual void Close(BuildingKey building) noexcept=0;
    // Host: whether this map has such a building, streamed in or not. What a guest says of another is not kept.
    virtual bool Known(BuildingKey building) const noexcept=0;
    // Host: whether nothing of the building is the voxels', nor about to be.
    virtual bool Spare(BuildingKey building) const noexcept=0;
    // Host: it is to come down, all of it, by a guest's stock (fate). Nothing for one that is streamed in here: it hears that itself.
    virtual void Raze(BuildingKey building)=0;
    // Host: what a guest says hit a building. False: there is no such building for the voxels, and it is closed.
    virtual bool Heard(std::uint32_t peer,BuildingKey building,const std::vector<Carve>& hits)=0;
    // Another run's from now on: all it has stays as it is till the host says of each what it is in this one, by Replace, Whole or Close. What
    // Close shut is open again.
    virtual void Over() noexcept=0;
    // The host has nothing broken of it: it is as its source has it.
    virtual void Whole(BuildingKey building) noexcept=0;
    // The whole building replaced by the host's (bodies: Unpack takes them); events given before that are not worked out yet
    // are void. False: not here now, as Apply. And this machine's (host: what is sent), as far as its worker is: at a seq
    // that is not before any Hashes told. No bodies and true: there is a state and it cannot be sent, so nobody goes on with it.
    virtual bool Replace(BuildingKey building,std::uint32_t seq,const std::vector<std::vector<unsigned char>>& bodies)=0;
    virtual bool StateOf(BuildingKey building,std::uint32_t* seq,std::vector<std::vector<unsigned char>>* bodies) const=0;
    // A guest that is the host from now on: what it has of the building is the room's. `seq`, `bodies`: a whole state it was not given yet (0:
    // none), `after`: the events behind that or behind the last it was given. What of all it was given it has not worked out is its own to do,
    // and to number anew. The seq of what it has; 0: nothing of the building is broken, as far as it knows.
    virtual std::uint32_t Own(BuildingKey building,std::uint32_t seq,const std::vector<std::vector<unsigned char>>& bodies,const std::vector<Event>& after)=0;
    // Every damaged building of the mission, at the seq its state is of. None for one whose Replace is not worked out yet.
    virtual void Hashes(std::vector<HashRow>* rows) const=0;
    // m from the peer's player to the building: the order the states go in.
    virtual float Distance(std::uint32_t peer,BuildingKey building) const noexcept=0;
};
struct Counts {
    std::uint32_t applied=0,repeated=0;         // guest: events given to Env, events it had
    std::uint32_t asks=0,states=0;              // guest: sent, taken; host: heard, sent whole
    std::uint32_t mismatches=0;                 // guest: a hash that differs at the same seq
    std::uint32_t refused=0;                    // messages that are none, or not their sender's to send; states that cannot be
    std::uint32_t elsewhere=0;                  // of a run left, or of another map
};
class Ledger {
public:
    explicit Ledger(Env& env);
    ~Ledger();
    void Begin(RunKey key,double now);                                 // this machine's mission start; the run: a guest's, should it come to host
    void Turned(double now);                                           // Env::Host may say another than it did; till this call the ledger goes on as before
    // Host: an event numbered (carve.seq set), applied here, sent. False: Apply refused it, or no message can hold it
    // (nothing done). `leaves` and carve.ground are in it already: the host's worker has solved the event by then.
    bool Commit(Event* event);
    // Host, every frame while bodies of the building move: goes out at 10 Hz. Not those a settle was committed for.
    void Poses(BuildingKey building,const std::vector<BodyPose>& poses,double now);
    void Receive(std::uint32_t peer,const void* bytes,std::size_t size,double now);
    void Joined(std::uint32_t peer);
    void Left(std::uint32_t peer) noexcept;
    // Host: the building is the stock's, for the room, at once. Guest: Refetch, for the whole of it from the host (what comes before
    // that is void, and Env drops it); Fate, that it is to come down: said again till Fated.
    void Close(BuildingKey building);
    void Refetch(BuildingKey building);
    void Fate(BuildingKey building);
    void Fated(BuildingKey building) noexcept;
    // Guest: what hit it, at most kHitsMost. False: the host cannot be told now.
    bool Hits(BuildingKey building,const std::vector<Carve>& hits);
    void Here(BuildingKey building);                                   // it is streamed in again: what waited is applied
    void Tick(double now);                                             // hashes, asks, the states' share of the lane
    // The room changed (the channel's reset): the peers' numbers mean others now. The buildings and their numbering stay.
    void RoomChanged() noexcept;
    void Reset() noexcept;                                             // the mission is over; until the next Begin nothing is heard
    const Counts& Counted() const noexcept;
private:
    struct State;
    std::unique_ptr<State> state_;
};

// The state messages' keys of the poses: 1..kMost, the one longest unused given away when all are. Those in use within one
// kPoseSeconds are as many as blocks move in the room, some tens at most.
class PoseKeys {
public:
    static constexpr std::uint32_t kMost=1023;      // plugin_net::kStateObjects, but 0
    std::uint32_t Of(BuildingKey building,std::uint32_t part);
    void Clear() noexcept { all_.clear();used_=0; }
private:
    struct One { std::uint32_t key=0;std::uint64_t used=0; };
    std::map<std::pair<BuildingKey,std::uint32_t>,One> all_;
    std::uint64_t used_=0;
};

}  // namespace crew::voxel::net
