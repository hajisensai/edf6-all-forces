#include "mech_worm_logic.h"
#include <cstdio>
using namespace crew::worm;
int main(){
#define CHECK(x) if(!(x)){std::printf("failed at %d",__LINE__);return 1;}
    Spine s;s.start({},V{1,0,0});
    for(int i=1;i<=300;i++)s.step({i*3.25f,0,0});
    CHECK(std::abs(s.at(307.5f).x-667.5f)<.001f)
    s.step({975,0,13}); CHECK(s.at(13).x==975 && s.at(13).z==0)
    const Spine before=s;
    const V delta{-65536.f,256.f,32768.f};
    s.shift(delta);
    CHECK(s.index==before.index)
    for(float d=0;d<=pathLength;d+=.5f)
        CHECK((s.at(d)-(before.at(d)+delta)).len()<.01f)
    s.shift(delta*(-1.f));
    CHECK((s.head-before.head).len()<.001f)
    for(unsigned i=0;i<512;i++)CHECK((s.trail[i]-before.trail[i]).len()<.001f)
    CHECK(hit({-9,0,0},{9,0,0},{},1)<.5f)
    CHECK(hit({-9,2,0},{9,2,0},{},1)>1)
    for(int i=0;i<segments;++i){
        CHECK(std::abs(segmentCentre(i)+6.5f*sizeAt(i)-joint(i+1))<.001f)
    }
    CHECK(fits(11.5f,9.2f,29.5f) && !fits(76,64,468))
    CHECK(cutDepth(12,0)==0 && cutDepth(4,0)==7 && cutDepth(-20,0)==16)
    for(float dt:{.005f,.017f,.099f,.7f,7.f}){
        Transit t;CHECK(!t.take(0) && t.take(1000) && !t.take(1200))
        const float expected[]={400,180,120,70,30};
        CHECK(t.nextDamage()==400 && t.nextDamage()==0)
        int count=1;float total=400;
        for(float time=0;time<12;time+=dt){
            CHECK(!t.step(dt,false))
            while(float d=t.nextDamage()){
                CHECK(count<5 && d==expected[count])
                CHECK(t.distance>=crushAt[count])
                ++count;total+=d;
            }
        }
        CHECK(t.held && count==5 && total==800 && t.nextDamage()==0)
        CHECK(t.step(.01f,true) && !t.take(500))
        t.step(7,true); CHECK(t.take(500) && t.nextDamage()==200)
    }
    Health h;h.damage(1,3500);CHECK(h.life==97000 && h.speed()==.92f)
    h.damage(1,700);h.damage(1,100000);CHECK(h.life==91000)
    h.damage(2,3200);CHECK(h.stagger>0 && h.drill()==.96f)
    return 0;
}
