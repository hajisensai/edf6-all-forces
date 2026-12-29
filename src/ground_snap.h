// Where on the ground a thing goes: one place for the plugin's ground finders (docs/plans/plan-2026-11-29-map-redesign.md A5,
// docs/re/map-redesign-re-spawns.md §1 / §4). Pure arithmetic over injected rays (no game, no Windows): the callers hand in
// heli.h's MapGroundNear / MapGroundRay / MapFixedRay / MapRay / SeaAt; tools/ground_snap_check.cpp drives it on made-up
// worlds.
//  - Find: a spot a unit can stand on at (x, z): of the floors there the one nearest a height asked about, with room to
//    stand over it (MapGroundNear standable), dry or wadeable, open for `height` over it. The support calls'
//    (support_dispatch.cpp) and the Vehicler's (zw_vehicle_dispatch.cpp) planners; it was two word-for-word Foot()s.
//  - Correct: a soldier put down in the floor lifted onto it (was exit_ground.h; the user, 2026-10-07: "after getting
//    out you can even fall under the ground, maybe because it stood tilted on uneven ground"). The stock get-off
//    (docs/re/boarding-re.md, 0x5701B0) puts the rider on the seat's point turned with the whole vehicle and casts one ray
//    1 m up from it (a hit puts them 1 m under that): a point under the surface takes the floor's underside and they fall
//    through. First a ray from the feet down: any floor below keeps them where they are (a nearer floor over them may be
//    a bridge or a ceiling; a ray from under the ground sees nothing below, body506.cpp GroundClearance). Only with none,
//    the floor nearest their own height, lifted onto when more than kSunk and no more than kMostLift under it. Deeper is
//    reported (Fix::deep), never moved: the terrain's underlay (plan A3, pylib/map_underlay.py: a height field surface
//    just under the lowest collision of every spot) catches whatever falls through the ground at its surface, so a
//    soldier that deep is not under the ground but somewhere the underlay leaves open (a tunnel, a basement, a hole), or
//    the floor found is another one over them (a deck, a roof). The underlay is a surface, not a solid (dispatch
//    COMPOSITE: docs/re/map-redesign-re-underlay-crash.md); what is already under it is not pushed back up.
//  - Over: a point put / raised `clear` over the first fixed surface down from over it (roofs too): a jet's or a drone's
//    start (jet_spawn.cpp), the Primer creatures' goals (primer.cpp), the debug spawn (debug_spawn.cpp); Height the same
//    for an effect's or a round's ground point (barrage, ultimate, black hole, Andryusha, the supports' warnings).
// The ground rays the callers hand in pass the moving bodies (map_floor.h FixedHit / Fixed): the map ray also meets
// layer 17 (ragdolls, an Earth Eater's parts, a UfoRobo's corpse), none of which is ground.
// Planning only: a plan's matrices are made once (on the host online) and every machine builds them as they are
// (support_dispatch.cpp SpawnDeployment, jet_spawn.cpp PrepareDrone); a second ground query there would put each
// machine's copy at its own height.
#pragma once
// No parameter is called `near` (or `far`): <Windows.h> defines both as nothing, so `near(...)` would compile to a comma
// expression in every plugin file and the call would never be made.
#include <cmath>

namespace groundsnap {
constexpr float kNoFloor=-1e9f;

// ---- Find ----
constexpr float kOpenFrom=0.08f;   // m over the floor the open-air ray starts (the floor itself is no obstacle)
constexpr float kStandHeight=2.0f; // m of open air a soldier needs over a floor

// A floor at (x, z) near `level` a unit `height` tall can stand on: `nearest(x, z, y, &h, standable)` the floor nearest y
// (MapGroundNear), `sea(x, z, &surface)` whether there is water (SeaAt: an enum with unknown / land / water; unknown is
// no answer and refused), no more than `maxWater` of it over the floor, and `ray(from, to, hit)` (MapRay: < 0 with no
// hit) open from kOpenFrom to `height` over it. True with `*floor`; `*floor` untouched otherwise.
template<class Near,class Sea,class Ray>
bool Find(float x,float z,float level,float height,float maxWater,Near nearest,Sea sea,Ray ray,float* floor) noexcept {
    float h=kNoFloor;
    if(!nearest(x,z,level,&h,true) || !std::isfinite(h))return false;
    float surface=0.0f;
    auto wet=sea(x,z,&surface);
    using Wet=decltype(wet);
    if(wet==Wet::unknown || (wet==Wet::water && (!std::isfinite(surface) || surface-h>maxWater)))return false;
    const float from[3]={x,h+kOpenFrom,z},to[3]={x,h+height,z};
    float hit[3];
    if(ray(from,to,hit)>=0.0f)return false;
    *floor=h;
    return true;
}

// ---- Correct ----
constexpr float kSunk=0.15f;           // m under the floor that is in it (feet a few cm into a slope stand on it)
constexpr float kLift=0.05f;           // m over the floor they are put
// m: the most a soldier is lifted. Under the terrain the underlay holds them at its surface, a few cm under the ground
// (more where the ground's relief is finer than the field's samples: tools/make_map_underlay.py --check prints the gaps,
// p95 under a metre on open maps, a few metres on the cave maps' steep walls, tens of metres at the foot of a cliff);
// deeper is left alone and reported: it may be a tunnel, a lower floor, another floor over them.
constexpr float kMostLift=3.0f;
constexpr float kProbeDown=4000.0f;    // m the ray from the feet looks down
static_assert(kMostLift>kSunk,"a soldier sunk past kSunk can be lifted");

enum class Fix : unsigned char {
    keep,   // standing (a floor below the feet, at most kSunk in one, no floor at all): left where they are
    lift,   // in the floor: put on it (`*to`)
    deep,   // more than kMostLift under the nearest floor with nothing below: reported, not moved
};

// The height to put a soldier at `y` (their feet) with the floor at `floor` (kNoFloor: none found).
constexpr Fix LiftOnto(float y,float floor,float* to) noexcept {
    if(floor==kNoFloor || !(y<floor-kSunk))return Fix::keep;
    if(floor-y>kMostLift)return Fix::deep;
    *to=floor+kLift;
    return Fix::lift;
}

// A soldier at `at` (their feet): `ray(from, to, hit)` the floor along a segment (MapGroundRay: < 0 with none) and
// `nearest(x, z, y, &h, standable)` the floor nearest y (MapGroundNear). A nearer surface overhead is no evidence of being
// in the floor: only with no floor below is the one nearest them looked for. Ambiguous multi-level cases are left to the
// game's own movement rather than putting a legal exit through a ceiling.
template<class Ray,class Near>
Fix Correct(const float* at,Ray ray,Near nearest,float* to) noexcept {
    const float below[3]={at[0],at[1]-kProbeDown,at[2]};
    float hit[3];
    if(ray(at,below,hit)>=0.0f)return Fix::keep;
    float floor=kNoFloor;
    if(!nearest(at[0],at[2],at[1],&floor,false) || !std::isfinite(floor))return Fix::keep;
    return LiftOnto(at[1],floor,to);
}
static_assert([] { float t=0.0f; return LiftOnto(10.0f,10.1f,&t)==Fix::keep && LiftOnto(10.0f,kNoFloor,&t)==Fix::keep; }(),
              "a few cm into the slope, or no floor: left where they are");
static_assert([] { float t=0.0f; return LiftOnto(0.0f,10.0f,&t)==Fix::deep; }(),"10 m under a floor: not lifted, reported");
static_assert([] { float t=0.0f; return LiftOnto(9.0f,10.0f,&t)==Fix::lift && t==10.0f+kLift; }(),"a metre under: put on it");
static_assert([] { float t=0.0f; return LiftOnto(7.0f,10.0f,&t)==Fix::lift && LiftOnto(6.9f,10.0f,&t)==Fix::deep; }(),
              "lifted from as deep as the support bodies reach, no deeper");

// ---- Over ----
enum class Lay : unsigned char {
    raise,  // at least `clear` over the ground: lifted when lower, left when higher
    put,    // exactly `clear` over the ground (up or down)
};
constexpr float kReachUp=600.0f,kReachDown=1500.0f;   // m over / under a spawn point its ground is looked for
// The first surface `ray(from, to, hit)` (MapFixedRay) meets from `up` over `p` down to `down` under it, at `p`'s x, z:
// `p[1]` laid `clear` over it as `how` says. False with none (`p` untouched).
template<class Ray>
bool Over(float* p,float clear,Lay how,float up,float down,Ray ray) noexcept {
    const float top[3]={p[0],p[1]+up,p[2]},bottom[3]={p[0],p[1]-down,p[2]};
    float hit[3];
    if(!(ray(top,bottom,hit)>=0.0f) || !std::isfinite(hit[1]))return false;
    if(how==Lay::put || p[1]<hit[1]+clear)p[1]=hit[1]+clear;
    return true;
}
// The height of the first surface from `up` over (x, y, z) down to `down` under it; `y` with none.
template<class Ray>
float Height(float x,float y,float z,float up,float down,Ray ray) noexcept {
    float p[3]={x,y,z};
    return Over(p,0.0f,Lay::put,up,down,ray) ? p[1] : y;
}
}  // namespace groundsnap
