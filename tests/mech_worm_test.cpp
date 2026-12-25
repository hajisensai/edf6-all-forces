#include "mech_worm_logic.h"
#include <cstdio>
using namespace crew::worm;
int main(){
#define CHECK(x) if(!(x)){std::printf("failed at %d",__LINE__);return 1;}
    Spine s;s.start({},V{1,0,0});
    for(int i=1;i<=300;i++)s.step({i*3.25f,0,0});
    CHECK(std::abs(s.at(307.5f).x-667.5f)<.001f)
    s.step({975,0,13}); CHECK(s.at(13).x==975 && s.at(13).z==0)
    CHECK(hit({-9,0,0},{9,0,0},{},1)<.5f)
    CHECK(hit({-9,2,0},{9,2,0},{},1)>1)
    Transit t;CHECK(t.take() && !t.take() && biteDamage(1000)==800)
    CHECK(!t.step(3,true) && !t.step(5,false) && t.held)
    CHECK(t.step(.01f,true) && !t.take())
    t.step(7,true); CHECK(t.take())
    Health h;h.damage(1,3500);CHECK(h.life==97000 && h.speed()==.92f)
    h.damage(1,700);h.damage(1,100000);CHECK(h.life==91000)
    h.damage(2,3200);CHECK(h.stagger>0 && h.drill()==.96f)
    return 0;
}
