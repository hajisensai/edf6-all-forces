// The physics world's half size by map (bigworld.cpp drives it; tests/bigworld_window_test.cpp): no Windows, no game.
#pragma once

namespace crew::bigworld {
constexpr float kStockHalf=3000.0f;    // EDF.dll's own box, +-3000 m
// A streamed map's box, each side. No physics depends on it but a body's own box having to touch it (0xE53A97: an overlap test;
// one wholly outside is not updated any more): no grid is spanned over it and nothing in it is quantised, so its size costs
// neither memory nor precision; precision is a float's at the place (2 mm at 32 km, 4 mm at 65 km). The parked vehicle that fell
// through the ground at +-10000 (2026-10-04) fell from the origin's own jet box, not from the size (docs/re/streamworld-re.md §14.1).
//  - open ground: 64 blocks each way and the margin the flyers' walls stand in: 65 km out before the origin has to move
//    (streamworld_origin.h);
//  - a real place starts with +-61440 m. With a complete Earth pack it can grow like any other stream.
//  - up: the whole of the layered air (atmosphere.h), 32 km.
constexpr float kStreamMargin=100.0f;
constexpr float kStreamHalf=65536.0f+kStreamMargin,kPlaceHalf=61440.0f+kStreamMargin,kStreamTop=32768.0f;
// The active envelope grows by whole terrain blocks only when the
// default origin solver can no longer keep both ends of a battle live.
// Keep the ordinary tier below 2^17 m (a float step of 7.8125 mm).
// Only when that tier would strand an actor use the outer band. The
// native shift preserves each body's high and residual words in double
// (0xE8484B..0xE848AE). A single nearest-float projection in this band
// has at most 7.8125 mm error. Never enter the next exponent at 2^18.
constexpr unsigned kBattleMin=65,kBattleInner=127,kBattleMax=255;
constexpr float kBattleBlock=1024.f;
constexpr float BattleHalf(unsigned blocks) noexcept {return blocks*kBattleBlock+kStreamMargin;}
constexpr bool BattleBlocks(unsigned blocks) noexcept {return blocks>=kBattleMin && blocks<=kBattleMax;}
static_assert(BattleHalf(kBattleInner)<131072.f && BattleHalf(kBattleMax)<262144.f && BattleHalf(kBattleMin)>kStreamHalf);
enum class Map { kStock,kStream,kPlace };
// More broadphase space is not more walkable ground. Imported 4.1
// missions without a terrain pool must retain their own movement box.
constexpr bool KeepMissionBounds(Map kind,bool campaign41) noexcept {
    return kind==Map::kStock && campaign41;
}
struct Box { float half,top; };
constexpr bool operator==(const Box& a,const Box& b) noexcept { return a.half==b.half && a.top==b.top; }
// What the map being loaded wants: a streamed one its own whatever the ini says, any other the stock box, or ini BigWorld's cube
// when raised.
constexpr Box BoxFor(Map map,float ini) noexcept {
    if(map==Map::kStream)return {kStreamHalf,kStreamTop};
    if(map==Map::kPlace)return {kPlaceHalf,kStreamTop};
    const float h=ini>kStockHalf ? ini : kStockHalf;
    return {h,h};
}
// The box of two worlds read back from their own bounds (lo, hi: x y z each): that of the first when both have it; false: they
// differ or are no box about a point.
inline bool BoxOf(const float (&lo)[2][3],const float (&hi)[2][3],Box& out) noexcept {
    Box b[2]{};
    for(int k=0;k<2;++k) {
        float half[3];
        for(int i=0;i<3;++i){half[i]=(hi[k][i]-lo[k][i])*0.5f;if(!(half[i]>0.0f && half[i]<1e7f))return false;}
        if(half[0]!=half[2])return false;
        b[k]={half[0],half[1]};
    }
    if(!(b[0]==b[1]))return false;
    out=b[0];
    return true;
}
// The world is built before its script names the map: what is left to do when the map's box is known. The standing worlds'
// own bounds are changed, the worlds are kept: what the game put into them since (world_fit_logic.h) stays.
enum class Step { kNothing,kNextWorld,kResize,kInUse };
constexpr Step StepFor(const Box& built,const Box& want,bool world,int bodies) noexcept {
    if(want==built)return Step::kNothing;
    if(!world)return Step::kNextWorld;       // none built yet: the box alone, the next world takes it
    if(want.half>=built.half && want.top>=built.top)return Step::kResize;   // wider: nothing in it is left outside
    return bodies==0 ? Step::kResize : Step::kInUse;   // narrower, with bodies in it: one left outside would not be updated any more
}
// Invoked on the game thread between physics steps. It neither allocates a
// replacement world nor modifies the bounds used by the next scene's ctor.
bool GrowBattle(unsigned blocks) noexcept;
}  // namespace crew::bigworld
