// Extra map resource packs mounted mid-mission (docs/streamworld-objects-re.md §5.6): a pack is a MAC / RAB / MAD triple in
// Mods\MAP laid out the way a stock map's are (tools/swobj_pack.py makes one), opened into a MapResource of its own by the
// map load's own open (0x190770) on a worker thread, and found by every map resource lookup: the 40 calls of the
// lookup 0x18DD30 go through Find, which asks the map's own cache first and each open pack's on a miss. Closed (the
// MapResource let go: its dtor 0x116460 frees the archive, the models, the collision table) when its last user lets it
// go. Nothing of it runs while no pack is open but one atomic load a lookup.
#pragma once
#include <cstddef>
#include <cstdint>

namespace crew::mappacks {
// A shared_ptr as the game lays it out.
struct Ref { void* ptr; unsigned char* ctrl; };

enum class State : std::uint8_t { kNone,kOpening,kOpen,kFailed };

// IP::kMission: the lookup's 40 call sites taken (all or none). False (logged) when any is not what this was written for.
bool InstallMapPacks() noexcept;
bool Installed() noexcept;

// Game thread. Pack `name` ([A-Za-z0-9_], Mods\MAP\<name>.MAC / .RAB / .MAD) asked for by one more user: opened on a
// worker when it is not open yet. The id, or -1 (logged: the hooks are not in, a file is missing, every slot is taken).
int Request(const char* name) noexcept;
// Game thread: the pack's state. The worker's finish is taken here (the pack published to Find on kOpen).
State Poll(int id) noexcept;
// Game thread: one user less; the last one closes the pack at once (nothing of it may be referenced any more: the
// Preloads built from it released). A pack still opening is closed once its worker is done (Poll / the next Request).
void Release(int id) noexcept;

// What the last open / close of `id` cost (µs; working set / private MB before and after), for the caller's log.
struct Cost { double openUs=0.0,warmUs=0.0,closeUs=0.0,wsBefore=0.0,privBefore=0.0,wsAfter=0.0,privAfter=0.0; int models=0; };
Cost CostOf(int id) noexcept;

// The lookup (0x18DD30's own arguments: the map's resource cache, the out shared_ptr, the name, the type L"mb" /
// L"hkt" / ...): the cache's own answer, else the first open pack's. Any thread.
Ref* Find(void* cache,Ref* out,const wchar_t* name,const wchar_t* type,bool flag) noexcept;

// The Havok memory router a thread that builds map resources needs (WorkThread_MapPreLoad 0x11D820's own set-up):
// `router` kRouterSize bytes, 16-aligned. Up false: the memory system is not there (nothing done).
constexpr std::size_t kRouterSize=0x100;
bool RouterUp(unsigned char* router) noexcept;
void RouterDown(unsigned char* router) noexcept;
bool RouterPrintsOk() noexcept;
}  // namespace crew::mappacks
