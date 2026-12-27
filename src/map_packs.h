// Extra map resource packs mounted mid-mission (docs/re/streamworld-objects-re.md §5.6, §5.7): a pack is a MAC / RAB / MAD
// triple in Mods\MAP laid out the way a stock map's are, with an index beside it (<name>.IDX: every name the pack
// answers, tools/map_pack.py writes both), opened into a MapResource of its own by the map load's own open (0x190770) on a
// worker thread, and found by every map resource lookup: the 40 calls of the lookup 0x18DD30 go through Find, which
// asks the map's own cache first and each open pack's on a miss; the terrain lookup of 0x1169B0 (0x18F720 at 0x117084)
// goes through the same fallback among the packs' MAC members.
//
// Callers name resources, not packs: Ensure(names) opens every pack whose index has one of them and holds it for the
// lease; Missing(names) is the hard gate before a Preload is built (every name found now: the open map's or an open
// pack's). A pack whose last lease / user let go is closed only once nothing outside it holds any of its resources (its
// cache entries' shared_ptr counts back to what the open left: Preloads, objects and debris built from it hold them),
// polled by Tick; it stays found meanwhile. A place's own packs (PlacePacks; 14 at most of the 45 places') are not closed in
// play at all: letting one of 15000 resources go is the game thread's work, and coming back to it a wait of seconds for the
// open. They go with the scene (SceneOver), or for a slot when none is free. Nothing of it runs while no pack is open but one atomic load a lookup.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace crew::gpufx::worldgeo {struct Shapes;}
namespace crew::mappacks {
// Game thread. Select only primary building parts before asking for a pack.
// Its worker captures the original CPU meshes while the game opens it.
void WantGeometry(int knownPack,const wchar_t* name,bool render) noexcept;
std::shared_ptr<const gpufx::worldgeo::Shapes> Geometry(int knownPack) noexcept;
// A shared_ptr as the game lays it out.
struct Ref { void* ptr; unsigned char* ctrl; };

enum class State : std::uint8_t { kNone,kOpening,kOpen,kClosing,kFailed };

// IP::kMission: the lookup's 40 call sites and the terrain lookup taken (all or none), the packs' indexes read. False
// (logged) when any is not what this was written for.
bool InstallMapPacks() noexcept;
bool Installed() noexcept;
// Game thread: the loaded map's own packs (its <map>.PACKS list, streamworld_packs.h; empty: none). Only the packs no list
// has are indexed at install; the last map's own are forgotten here (their leases were let go before).
void PlacePacks(const std::vector<std::string>& packNames) noexcept;
// Private indices for a geographic catalogue, constructed on its worker
// after the complete .PACKS check. Only ActivatePlacePacks touches live
// lookups. It swaps the old indices into the caller for deferred release.
struct PreparedPlace;
std::shared_ptr<PreparedPlace> PreparePlacePacks(const std::vector<std::string>& packNames,
                                                 const std::atomic<bool>& cancel);
void ActivatePlacePacks(PreparedPlace& prepared) noexcept;
// TP::kAfterHudPublish (game thread): packs no user holds closed once nothing holds their resources any more.
void Tick() noexcept;
// The mission's scene going (game thread, its users' resources let go before): every pack no user holds closed now. Tick does
// one a tick of a mission; the next place's packs, asked as its map loads, would find the slots still taken by the last one's.
void SceneOver() noexcept;

// Game thread. Pack `name` ([A-Za-z0-9_], Mods\MAP\<name>.MAC / .RAB / .MAD) asked for by one more user: opened on a
// worker when it is not open yet (taken back when it was closing). The id, or -1 (logged: the hooks are not in, a file
// is missing, every slot is taken).
int Request(const char* name) noexcept;
// Game thread: the pack's state. The worker's finish is taken here (the pack published to Find on kOpen).
State Poll(int id) noexcept;
// Game thread: one user less; after the last one the pack is kClosing (still found) until nothing holds any of its
// resources, then closed (Tick; kNone). A pack still opening is closed the same way once its worker is done.
void Release(int id) noexcept;

// What the last open / close of `id` cost and left (µs; working set / private / process heap MB before and after the
// close; the RAB archive's reference count before the MapResource was let go, 1 = the MapResource's own; whether the
// dtor ran), for the caller's log. The process heap only while MeasureHeap is on, else -1: reading it walks every block.
struct Cost {
    double openUs=0.0,warmUs=0.0,closeUs=0.0,wsBefore=0.0,privBefore=0.0,wsAfter=0.0,privAfter=0.0;
    double heapBefore=0.0,heapAfter=0.0,drainMs=0.0;
    int archiveRefs=-1,baseRefs=-1,refsAtClose=-1;
    bool dtor=false;
    int models=0;
};
Cost CostOf(int id) noexcept;
// Game thread: the objects' probe while it runs (it measures leaks); the walk stops the game for its time.
void MeasureHeap(bool on) noexcept;

// The lookup (0x18DD30's own arguments: the map's resource cache, the out shared_ptr, the name, the type L"mb" /
// L"hkt" / ...): the cache's own answer, else the first open pack's. Any thread.
Ref* Find(void* cache,Ref* out,const wchar_t* name,const wchar_t* type,bool flag) noexcept;

// --- resources by name (the packs' indexes) ---
// The kinds a pack index lists, by the lookup that finds them: kModel / kCollision / kTexture the cache lookup 0x18DD30
// (types L"mb" / L"hkt" / L"tex"), kMember a MAC member (0x1198D0: the terrain's <stem>.fmb).
enum class Kind : std::uint8_t { kModel,kCollision,kTexture,kMember };
struct Name { Kind kind; const wchar_t* name; };

// Game thread: every pack whose index names one of `names` requested for one lease (names no index has are the open
// map's own: Missing checks them). The lease id, or -1 (logged) when a pack could not be requested (the others let go).
int Ensure(const Name* names,int count) noexcept;
enum class LeaseState : std::uint8_t { kNone,kWaiting,kReady,kFailed };
LeaseState PollLease(int lease) noexcept;
// Game thread: the lease's packs let go (map_packs closes each once nothing holds its resources; a Preload whose terrain
// data is a pack's MAC member reads it raw, so the lease is held until such Preloads are released).
void ReleaseLease(int lease) noexcept;
// The same by pack: PackNumber is the number of the pack whose index has the name (-1: none, the open map's own), good
// until the next PlacePacks. For a caller that asks the same names again and again (a block's thousands).
int PackNumber(Kind kind,const wchar_t* name) noexcept;
int PackNumber(const PreparedPlace& prepared,Kind kind,const wchar_t* name);
void WantGeometry(PreparedPlace& prepared,int number,const wchar_t* name,bool render);
int EnsurePacks(const int* packs,int count) noexcept;
// The lease's pack ids (for Poll / CostOf), at most `most`; how many.
int LeasePacks(int lease,int* ids,int most) noexcept;
// The hard gate (any thread, the map open): null when every name is found now (the map's cache / members, or an open
// pack's), else the first missing one. `cache` the open map's resource cache (MapResource +0x60), `resource` the
// MapResource. Models and collision are asked the way the Preload ctor asks (the hit loads it into its cache: hold
// `held` until the Preloads are built; null: let go at once).
const wchar_t* Missing(void* cache,unsigned char* resource,const Name* names,int count,Ref* held) noexcept;
// The pack (index) answering `kind` / `name`, or null.
const char* PackOf(Kind kind,const wchar_t* name) noexcept;

// The Havok memory router a thread that builds map resources needs (WorkThread_MapPreLoad 0x11D820's own set-up):
// `router` kRouterSize bytes, 16-aligned. Up false: the memory system is not there (nothing done).
constexpr std::size_t kRouterSize=0x100;
bool RouterUp(unsigned char* router) noexcept;
void RouterDown(unsigned char* router) noexcept;
bool RouterPrintsOk() noexcept;
}  // namespace crew::mappacks
