// The bullets' broadphase group expansion cut to the parts the sweep can reach (docs/re/bullet-expand-cull-re.md).
// Stock: a bullet's sweep (xgs World::CastShape 0x11A70B0 from the bullet step) hands each body
// the broadphase overlaps to the collector's addBody 0x109DA0; a body of a group (an enemy's parts) puts every active
// part of the group in the collector's list (core+0x818), whether the sweep goes near the part or not. That list is
// filtered into the ray's (0x8C8) and the step-3 sphere's (0x8D8) lists, each part fetched, a command built and the
// narrowphase run against it: a bullet through a swarm pays for thousands of parts it cannot touch.
// The cave at the walk (0x109F6F) appends, inside a barrier or batched bullet cast and with no filter functor, only the
// parts whose world box (the shape's calcAabb in the body's transform, once a body a step: the batch step 0x237CF0's
// call bumps the cache's generation) touches the segment swept by max |extent| + kMargin: the ray and the sphere lie
// in it, so a part out of it gives no hit; the list keeps the others in stock's order. A group that would put parts
// in an empty list keeps its first active part (the list's emptiness decides the step's path). Left as stock: a blast
// bullet (core+0xAF4 bit 0x1000: its point query reads the 0x8D8 list), walks with a filter functor or outside the
// bullet casts, ExpandCull=0 (read every cast).
// A group's first cut walk in a generation on a thread flattens its list (the nodes, their next links, bodies and on
// bytes; the active parts' ids and boxes, struct of arrays); later walks in the generation check the live list against
// the copy node for node (every field stock's walk reads, no load waiting on another) and cut off the copy, 4 boxes at
// a time; a list that differs is copied again (counted, EXPANDCULL FLAT).
// Step 1 settles damage between bullets (0x23426F -> 0x543920): a death there may remove / move / reshape bodies, so
// a settle with entries ends the boxes' generation too (the casts after it fill their boxes again). That call is
// chained at the load's end (InstallBulletExpandCullSettle, over damagestats' redirect); until it is in, every cast
// is left whole. A box filled again in the same batch step is compared with the old (EXPANDCULL STALE).
// With debug, 1 bullet cast in 256 and the first after every 8th settle are left whole; the cut's decisions are
// recorded at the cast, and its ray build (0x238014) and step-3 build (0x2382B6) run the ray / the narrowphase on the
// whole list and on the cut one and compare the hit fields the game reads (EXPANDCULL MISMATCH; the whole list
// used). PerfProbe: the PERF EXPANDCULL row.
// SweepIndex (docs/re/bullet-sweep-index-re.md): a copy is trusted, without the per-use walk of the live list (Same),
// while the group's write counter is as it was: within one generation (a copy is never used across one), bumped by
// the list's writers (the constructor, destructor, Init, Clear, AddInstance; their six call sites hooked) and by the
// ragdoll's direct writes of a part's on byte through its part record (the mode switch 0x6ED480 and five more sites,
// eight writes, each a jump to a cave: kOnByteSites). Not proved for the whole binary (a write through some other
// copy of a node pointer), so a trusted use is checked against the live list with chance 1/64 (a thread's xorshift), debug or not;
// one changed without a write ends the trust for the session (SWEEPINDEX CHANGED). PerfProbe: the PERF
// SWEEPINDEX row. (A per-part grid queried per cast, skipping groups before addBody, measured slower in the game:
// the section 5 of the document.)
#pragma once
#include <cstdint>

namespace crew {
enum class BulletSample : unsigned char { none, tick, settle };   // why a cast is left whole and recorded
// Any thread. Cuts as the settings say; never records a sample, never feeds the island observer, never touches the
// shared counters: a thread flushes its own with FlushBulletCullStats() after its last cast.
std::uintptr_t CastBulletSweep(unsigned char* collector,void* world,const float* from,const float* to,const float* extent);
// Game thread: the same cast, recorded when `sample` says so, and shown to the island observer.
std::uintptr_t CastBulletSweepChecked(unsigned char* collector,void* world,const float* from,const float* to,const float* extent,
                                      BulletSample sample);
// Game thread. The one place a sample is decided: ask exactly once per bullet cast, in the bullets' order.
BulletSample TakeBulletSample(const unsigned char* core) noexcept;
void FlushBulletCullStats() noexcept;
// Called by the batch step around the stock step: begin(container) before it, end() after it, also when it throws.
// Null (the default): nothing to call. Set at load, before the first step.
struct BulletStepHooks { void (*begin)(void* container); void (*end)() noexcept; };
bool BulletBatchInstalled() noexcept;   // Load thread: the batch call at 0x704ED4 is ours, independent of settle.
void SetBulletStepHooks(const BulletStepHooks* hooks) noexcept;   // static lifetime

bool InstallBulletExpandCull() noexcept;
bool InstallBulletExpandCullSettle() noexcept;   // kLast: chains the settle call; arms the cut
void ReportBulletExpandCull(unsigned frames) noexcept;
}  // namespace crew
