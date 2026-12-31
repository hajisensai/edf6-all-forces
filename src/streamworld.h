// The streamed world's terrain blocks at run time (streamworld.cpp; the pure part streamworld_logic.h; docs/re/streamworld-re.md
// §9.4, §9.7, §9.8). A map with Mods\MAP\<NAME>.STREAM (the installer's pool, pylib/streamworld.py) has a pool of flat blocks
// parked under it; this moves them under whatever needs ground (the player, the player's vehicle, the shells' landing
// points, other modules' foci), gives each the base ground plus the edit table's craters (render and collision one
// surface), and takes the map's blasts that land on them. No STREAM file: the map is not streamed (one log line), the
// rest of the plugin as before. The blocks live inside the physics world (world.h HavokHalf); on the
// open map the host moves the room's origin with the players (docs/re/streamworld-re.md §14). The host orders edits through TDIG.
#pragma once
#include "playarea.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <memory>
#include <vector>

namespace crew {
// terrain_destruct.cpp's hooks hand these on (one chain for the map's pieces):
// the map's preload (any thread): `name` the map's upper-case name, `dir` the game's folder.
void StreamWorldMapLoading(const wchar_t* dir,const wchar_t* name) noexcept;
// Pool identity lives as long as the last shared FieldRender. A map change
// must never match a new stream to geometry from the outgoing scene.
std::shared_ptr<const void> StreamPoolIdentity(const float* world) noexcept;
bool SharedPoolLeaf(const unsigned char* render,const unsigned char* chunk,const unsigned char* source) noexcept;
// A real place (docs/notes/streamworld-data.md §4.10): a script names AF_PLACE_<ID>, a map with no files of its own but its STREAM;
// the script's PreloadMap and Map are given its base map (AF_STREAM_RANGE: one pool on disk for every place) instead
// (streamworld.cpp StreamWorldRedirect). While that PreloadMap runs this is the place's map name, else empty.
std::wstring StreamWorldPlaceLoading();
namespace streamworld::site { class SiteTerrain; }
// The current offline EarthRange only. Retain a stable snapshot while
// projecting a verified place's installed models on the loading thread.
std::shared_ptr<const streamworld::site::SiteTerrain> StreamWorldEarthLoading() noexcept;
// Whether the map last loaded is streamed (its STREAM read): what the physics world's size goes by (world.h BigWorldForMap).
bool StreamWorldStreams() noexcept;
// A native mission can share its outer blocks with the streaming pool.
// Only the original inner surface is authoritative within a placed area.
bool StreamWorldKeepsPlacedTerrain() noexcept;
bool StreamWorldPlacedAt(double wx,double wz) noexcept;
bool StreamWorldForecastHeight(float localX,float localZ,float& currentY) noexcept;
bool StreamWorldSurfaceAt(float localX,float localZ,float& currentY,float& baseY,int& surface) noexcept;
bool StreamWorldRouteReady(const float* local,bool* blockReady=nullptr) noexcept;
// Lock-free: a ground ray may already hold the streaming lock.
bool StreamWorldParkedBody(std::uint32_t body) noexcept;
bool StreamWorldNativeRoute(const float* local) noexcept;
namespace streamworld::fringe { class Landscape; }
std::shared_ptr<const streamworld::fringe::Landscape> StreamWorldFringeLoading() noexcept;
// The creep probe's (creep_probe.h): the origin asked (x, z) m on from where it is, whole blocks, by the room's own way; done at the next
// tick. False: this map's origin does not move, or a player would stand outside the box there. `ask` false: only whether it could.
bool StreamWorldProbeOrigin(double x,double z,bool ask) noexcept;
// The base ground under the edit table at a world point, m: a real place's own, or the test range's. Game thread.
double StreamWorldBaseGround(double x,double z) noexcept;
// Whether the soldier rides a vehicle (the game's own ride; not human +0x380 0x80, which the map's command view sets on one on foot too).
bool StreamWorldAboard(const unsigned char* human) noexcept;
// The living units and players the last tick saw (world, their feet) and what players ride, but not this machine's own player while on
// foot. Game thread.
// `object`: the one it is, this tick's (null: the last whole look's place only). `player`: somebody plays it, on this machine or another:
// a player's soldier, or the vehicle one is aboard.
struct StreamBody { double x=0,y=0,z=0; unsigned char* object=nullptr; bool player=false; };
const std::vector<StreamBody>& StreamWorldBodies() noexcept;
// Whether `name` (upper case) is a real place's map.
bool StreamWorldIsPlace(const wchar_t* name) noexcept;
// The loaded place's objects are not what the installer wrote (StreamWorldPropsMapLoading): the hash the room compares this
// machine's ground by is no longer the others', so the host refuses its digs and states.
void StreamWorldObjectsBad() noexcept;
// The real places' data installed, one number for the room (terrain_destruct.cpp's fingerprint): every Mods\MAP\*.STREAM and
// *.PROPS / *.PACKS file and the sizes of what the lists name, and the tables of the height and the surface pack (PackFingerprint; their payloads are checked when a place
// loads). 0: none.
std::uint64_t StreamWorldDataFingerprint(const wchar_t* dir);
// A Preload_Fmex attached (slot 0, loader threads): true when it is one of the pool's blocks (the dig leaves it alone).
bool StreamWorldFmexAttached(unsigned char* fmex) noexcept;
// A Preload_Fmex destroyed (slot 2): its chunks drawn from themselves again, forgotten.
void StreamWorldFmexGone(unsigned char* fmex) noexcept;
// The render device a chunk build ran with (FieldRender's build: the device the blocks' vertex buffers are made on).
void StreamWorldSawDevice(void* device) noexcept;
// Game thread, TerrainDestructTick: true while the streamed ground is live; the frame's blasts / melts are then handed
// here (StreamWorldBlast / StreamWorldMelt) instead of the placed pieces' dig.
bool StreamWorldTakesBlasts() noexcept;
// Game thread. The streamed ground's height with its digs, local m (false: this map's is not streamed, or not laid yet), and whether
// a dig of this mission reaches into the box.
bool StreamWorldDugGround(float x,float z,float* height) noexcept;
bool StreamWorldDugIn(float lowX,float lowZ,float highX,float highZ) noexcept;
void StreamWorldBlast(const float centre[3],float radius,float damage,std::uint16_t demolitionFlags) noexcept;
void StreamWorldMelt(const float centre[3],float radius,float depth,bool opening,bool ridge,bool reuse) noexcept;
// The bursting shells taken over past the physics window (docs/re/streamworld-re.md §11.14) whose time to land has come: their
// if the impact is now live, restore native area damage, otherwise settle unloaded props and ground.
// The host alone resolves impacts, and `dig` controls terrain and remote prop changes. Game thread.
void StreamWorldFarShells(bool dig) noexcept;
// The room's edit table (streamworld_net.h) on the terrain destruction's channel (TDIG kinds 6..13, terrain_destruct.cpp
// routes them): false when the message is not one of the streamed ground's. Game thread.
bool StreamWorldNetReceive(std::uint32_t peer,const void* bytes,std::size_t size) noexcept;
void StreamWorldNetJoined(std::uint32_t peer) noexcept;
void StreamWorldNetReset() noexcept;
// Block state events (streamworld_net.h, docs/re/streamworld-re.md §11.12): a module's per-place records every machine of the room
// must agree on (a building broken, a prop taken), numbered by the host in the digs' own sequence, kept for the mission and
// handed to a late guest. `channel` is the module's (streamworld_net.h StateChannel). Game thread.
//  - Register once (at install): `apply` gets every event of the channel in the room's order (the host's own as it posts
//    them; a guest's as they arrive), `clear` a new run dropping them all. Both called outside the stream's lock (they may
//    call any of these). False: the channel is taken or 0.
//  - Post: the host (offline too) numbers it, applies it and broadcasts it, its seq; a guest reports it to the host and gets
//    it back numbered (0). `size` at most 256 bytes. Nothing (0) when the map is not streamed.
//  - StatesIn: the channel's events in block (bx, bz) in the room's order, handed to `visit` (a block laid again replays them).
using StreamStateFn=void(*)(std::uint32_t seq,double x,double z,const unsigned char* data,std::size_t size);
using StreamStatesClearFn=void(*)();
bool StreamWorldRegisterState(std::uint16_t channel,StreamStateFn apply,StreamStatesClearFn clear) noexcept;
std::uint32_t StreamWorldPostState(std::uint16_t channel,double x,double z,const void* data,std::size_t size) noexcept;
void StreamWorldStatesIn(std::uint16_t channel,std::int32_t bx,std::int32_t bz,StreamStateFn visit) noexcept;
// Another module's need for ground this frame, world x / z (= local while the origin is 0), radius m,
// streamworld::Priority. Game thread, before StreamWorldTick; cleared by it. (The living units, the shown view and the
// bursting rounds are the tick's own foci: streamworld.cpp AddUnits / AddCamera / AddShells.)
void StreamWorldAddFocus(double x,double z,double radius,int priority) noexcept;
// A place that will need ground for a while (a support call's target: a barrage's, a strike's, a delivery's), local
// coordinates, `radius` m, for `ms` of game time; the same place again renews it. Game thread; nothing when not streamed.
void StreamWorldHoldLocal(const float* local,float radius,unsigned ms) noexcept;
// playarea.cpp: kNone a map that is not streamed (measure it), kPending streamed but not laid yet (wait), kReady the
// window's ground (`out`: its blocks' rectangle less the walls' margin).
enum class StreamArea : int { kNone,kPending,kReady };
StreamArea StreamWorldPlayArea(PlayArea* out) noexcept;
// After terrain destruct (its hooks call in here). Also hooks the two physics steps of System::update (0x1199359 before the
// objects' update, 0x1199479 after it): before each, the block under the player and its vehicle is laid when it is not
// live (whatever moved them there: a warp of the game's or the plugin's, a respawn, a ride's end, a script).
bool InstallStreamWorld() noexcept;
void ResetStreamWorld() noexcept;     // the mission's start: the blocks parked, the edits cleared, laid again
void StreamWorldSceneOver() noexcept; // mission.cpp, before group 2's shapes go (and before TerrainDestructSceneOver)
void StreamWorldTick() noexcept;      // once a game frame, outside the physics step (TP::kAfterHudPublish)
}  // namespace crew
