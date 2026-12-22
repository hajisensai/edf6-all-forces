// src/bigworld_logic.h: the physics window follows the map.
#include "../src/bigworld_logic.h"
#include <cstdio>

int main() {
    using namespace crew::bigworld;
    int bad=0;
    const auto check=[&](bool ok,const char* what) { if(!ok){std::printf("FAIL %s\n",what);++bad;} };
    check(HalfFor(true,0.0f)==6000.0f,"a streamed map: +-6000 with the ini off");
    check(HalfFor(true,20000.0f)==6000.0f,"a streamed map: never past +-6000");
    check(HalfFor(false,0.0f)==3000.0f && HalfFor(false,2500.0f)==3000.0f,"any other map: the stock +-3000");
    check(HalfFor(false,6000.0f)==6000.0f,"any other map: ini BigWorld when raised");
    // A session: the game starts, a stock map, the streamed one, its retry, a stock map again. Each mission's world is built with
    // the last map's box, then its script names the map.
    float built=HalfFor(false,0.0f);
    int rebuilt=0;
    const auto map=[&](bool streamed) {
        const float want=HalfFor(streamed,0.0f);
        const Step s=StepFor(built,want,true,0);
        if(s==Step::kRebuild){built=want;++rebuilt;}
        return built;
    };
    check(map(false)==3000.0f && rebuilt==0,"a stock map after the start: nothing rebuilt");
    check(map(true)==6000.0f && rebuilt==1,"the streamed map widens the world");
    check(map(true)==6000.0f && rebuilt==1,"again: nothing to do");
    check(map(false)==3000.0f && rebuilt==2,"the next stock map has the stock world back");
    check(StepFor(3000.0f,6000.0f,true,3)==Step::kInUse,"a world with bodies is not swapped");
    check(StepFor(3000.0f,6000.0f,false,0)==Step::kNextWorld,"no world yet: the next one takes the box");
    std::printf("bigworld_window: %s\n",bad ? "failed" : "ok");
    return bad ? 1 : 0;
}
