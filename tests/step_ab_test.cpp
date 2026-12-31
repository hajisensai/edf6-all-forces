#include "step_ab_logic.h"
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

namespace {
using namespace crew::stepab;
unsigned checks=0;
void Check(bool ok,int line) {
    ++checks;
    if(!ok){std::printf("failed line %d\n",line);std::exit(1);}
}
#define CHECK(x) Check((x),__LINE__)

void Rotation(unsigned mask,std::initializer_list<int> order) {
    constexpr std::uint32_t first=0xFFFFFF80u;
    for(unsigned elapsed=0;elapsed<20*300;++elapsed) {
        const std::uint32_t now=first+elapsed;
        const Turn t=TurnOf(now-first,mask);
        const unsigned segment=elapsed/300;
        CHECK(t.rotating==(mask!=0));
        CHECK(t.counted==(mask && elapsed%300>=60));
        CHECK(t.segment==(mask ? segment : 0));
        CHECK(t.on==(mask && (segment&1) ? order.begin()[(segment/2)%order.size()] : -1));
    }
}
}
int main() {
    Rotation(0,{});
    Rotation(1,{0});
    Rotation(5,{0,2});
    Rotation(15,{0,1,2,3});
    const Scale scale{10,100};
    Segment s{};
    const double first=scale.Wait(70-20,400-100),second=scale.Wait(95-75,900-500);
    CHECK(first==2);
    CHECK(second==0);
    scale.Accumulate(s,150-10,1000-100,first+second);
    CHECK(s.cost==11 && s.cpu==9 && s.blocked==2 && s.wall==14 && s.steps==1);
    scale.Accumulate(s,300-200,1500-1200,0);
    CHECK(s.cost==14 && s.cpu==12 && s.blocked==2 && s.wall==24 && s.steps==2);
    std::printf("step_ab: %u assertions\n",checks);
}
