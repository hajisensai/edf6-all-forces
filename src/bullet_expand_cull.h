// The bullets' broadphase group expansion cut to the parts the sweep can reach (docs/bullet-expand-cull-re.md).
// Stock: a bullet's sweep (xgs World::CastShape 0x11A70B0 from the bullet step's three move types) hands each body
// the broadphase overlaps to the collector's addBody 0x109DA0; a body of a group (an enemy's parts) puts every active
// part of the group in the collector's list (core+0x818), whether the sweep goes near the part or not. That list is
// filtered into the ray's (0x8C8) and the step-3 sphere's (0x8D8) lists, each part fetched, a command built and the
// narrowphase run against it: a bullet through a swarm pays for thousands of parts it cannot touch.
// The cave at the walk (0x109F6F) appends, inside one of the three bullet casts and with no filter functor, only the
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
// SweepIndex (docs/bullet-sweep-index-re.md): the group lists' writers (a closed set: the constructor, destructor,
// Init, Clear, AddInstance; their six call sites hooked) bump a write counter per group, so a copy is trusted until
// the next write (checked against the live list every 64th use anyway, every use with debug; one changed without a
// write ends the trust: SWEEPINDEX CHANGED). A copy's parts go into the thread's grid of the generation (4 m cells);
// each cut cast queries it once for the parts its sweep touches; the broadphase hit callback (0x11AA760, vtable
// 0x1AE2B08 slot 6) does not hand addBody a group none of whose parts the sweep touches when the list is not empty
// (stock's chain up to the walk only ever leaves ids out), and the walk takes a group's touched parts from the query.
// With debug the samples' decisions come from the index, each checked against the box test (SWEEPINDEX MISMATCH).
// PerfProbe: the PERF SWEEPINDEX row.
#pragma once

namespace crew {
bool InstallBulletExpandCull() noexcept;
bool InstallBulletExpandCullSettle() noexcept;   // kLast: chains the settle call; arms the cut
void ReportBulletExpandCull(unsigned frames) noexcept;
}  // namespace crew
