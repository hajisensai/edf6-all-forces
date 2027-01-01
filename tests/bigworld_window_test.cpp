// src/bigworld_logic.h: the physics window follows the map.
#include "../src/bigworld_logic.h"
#include <cstdio>

int main() {
    using namespace crew::bigworld;
    int bad=0;
    const auto check=[&](bool ok,const char* what) { if(!ok){std::printf("FAIL %s\n",what);++bad;} };
    check(KeepMissionBounds(Map::kStock,true),"4.1 without terrain beyond the boundary");
    check(!KeepMissionBounds(Map::kStock,false),"ordinary BigWorld map keeps its extension");
    check(!KeepMissionBounds(Map::kStream,true) && !KeepMissionBounds(Map::kPlace,true),
          "streamed 4.1 and place maps have a real outer floor");
    const auto half=[](Map m,float ini) { return BoxFor(m,ini).half; };
    check(half(Map::kStream,0.0f)==65636.0f && BoxFor(Map::kStream,0.0f).top==32768.0f,"streamed ground: +-65636, 32 km up, the ini off");
    check(half(Map::kPlace,0.0f)==61540.0f && BoxFor(Map::kPlace,0.0f).top==32768.0f,"a real place: its data's +-61440 and the margin");
    check(half(Map::kStream,10000.0f)==65636.0f && half(Map::kPlace,30000.0f)==61540.0f,"a streamed map: the ini does not matter");
    check(half(Map::kStock,0.0f)==3000.0f && half(Map::kStock,2500.0f)==3000.0f,"any other map: the stock +-3000");
    check(BoxFor(Map::kStock,6000.0f)==Box{6000.0f,6000.0f},"any other map: ini BigWorld's cube when raised");
    check(!BattleBlocks(0) && !BattleBlocks(64) && BattleBlocks(65) && BattleBlocks(127) &&
          BattleBlocks(128) && BattleBlocks(255) && !BattleBlocks(256) && BattleHalf(127)<131072.f && BattleHalf(255)<262144.f,
          "the extended tier preserves sub-centimetre projection error");
    check(StepFor(BoxFor(Map::kStream,0),{BattleHalf(96),kStreamTop},true,14000)==Step::kResize,
          "both worlds grow without dropping living or debris bodies");
    check(StepFor({BattleHalf(96),kStreamTop},BoxFor(Map::kStream,0),true,14000)==Step::kInUse,
          "never shrink a live battle");
    // A session: the game starts, a stock map, the streamed one, its retry, a place, a stock map again. Each mission's world is
    // built with the last map's box, then its script names the map.
    Box built=BoxFor(Map::kStock,0.0f);
    int resized=0;
    const auto map=[&](Map m) {
        const Box want=BoxFor(m,0.0f);
        if(StepFor(built,want,true,0)==Step::kResize){built=want;++resized;}
        return built.half;
    };
    check(map(Map::kStock)==3000.0f && resized==0,"a stock map after the start: nothing to do");
    check(map(Map::kStream)==65636.0f && resized==1,"the streamed map widens the world");
    check(map(Map::kStream)==65636.0f && resized==1,"again: nothing to do");
    check(map(Map::kPlace)==61540.0f && resized==2,"a place has its own");
    check(map(Map::kStock)==3000.0f && resized==3,"the next stock map has the stock box back");
    check(StepFor(BoxFor(Map::kStock,0.0f),BoxFor(Map::kStream,0.0f),true,3)==Step::kResize,"a wider box takes the bodies there already");
    check(StepFor(BoxFor(Map::kStream,0.0f),BoxFor(Map::kPlace,0.0f),true,3)==Step::kInUse &&
          StepFor(BoxFor(Map::kStream,0.0f),BoxFor(Map::kStock,0.0f),true,-1)==Step::kInUse,"a narrower one does not, nor with their number unknown");
    check(StepFor(Box{3000.0f,40000.0f},BoxFor(Map::kStream,0.0f),true,3)==Step::kInUse,"wider but lower is narrower");
    check(StepFor(BoxFor(Map::kStock,0.0f),BoxFor(Map::kStream,0.0f),false,0)==Step::kNextWorld,"no world yet: the next one takes the box");
    // Two worlds' own bounds read back (one of them moved with the origin): what they are, not what was last asked for.
    Box is{};
    const float lo[2][3]={{-61540.0f,-32768.0f,-61540.0f},{-61540.0f+8192.0f,-32768.0f,-61540.0f}},hi[2][3]={{61540.0f,32768.0f,61540.0f},{61540.0f+8192.0f,32768.0f,61540.0f}};
    check(BoxOf(lo,hi,is) && is==BoxFor(Map::kPlace,0.0f),"the worlds' own size read back");
    check(StepFor(is,BoxFor(Map::kPlace,0.0f),true,40)==Step::kNothing,"a place after a place: they serve");
    check(StepFor(is,BoxFor(Map::kStream,0.0f),true,0)==Step::kResize,"their own size decides");
    const float otherLo[2][3]={{-61540.0f,-32768.0f,-61540.0f},{-65636.0f,-32768.0f,-65636.0f}},other[2][3]={{61540.0f,32768.0f,61540.0f},{65636.0f,32768.0f,65636.0f}},none[2][3]={};
    check(!BoxOf(otherLo,other,is) && !BoxOf(none,none,is),"two sizes, or none: no answer");
    std::printf("bigworld_window: %s\n",bad ? "failed" : "ok");
    return bad ? 1 : 0;
}
