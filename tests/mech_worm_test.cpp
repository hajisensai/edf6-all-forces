#include "mech_worm_logic.h"
#include "mech_worm_net.h"
#include <cstdio>
using namespace crew::worm;
int main(){
#define CHECK(x) if(!(x)){std::printf("failed at %d",__LINE__);return 1;}
    {
        Transit t{};
        CHECK(t.take(1000))
        float hp=1000;bool lethal=false;unsigned count=0;
        for(unsigned observed:{1u,1u,3u,2u,3u,5u,5u})
            while(net::ConsumePulse(t,observed,hp,lethal)>0)++count;
        CHECK(hp==200 && count==5 && !lethal && t.pulse==5)
        t=Transit{};CHECK(t.take(1000))
        hp=99;
        CHECK(net::ConsumePulse(t,6,hp,lethal)==0 && t.pulse==0)
        CHECK(net::ConsumePulse(t,1,hp,lethal)==98 && hp==1 && lethal)
        CHECK(net::ConsumePulse(t,1,hp,lethal)==0 && hp==1)
        net::Pose source{},copy{};
        source.origin=7;source.seq=1;source.live=true;source.jaw=.25f;
        source.spine.start({100,2,300},{1,0,0});
        source.broken=3;source.cores=1;
        for(auto& m:source.mini){m.live=true;m.spine.start({1,4,7},{0,0,1});}
        source.ride.serial=1;source.ride.slot=3;source.ride.phase=net::Ride::held;source.ride.pulse=4;
        source.mini[1].shot=91;source.mini[1].victim=3;
        unsigned char packet[1024]{};
        auto n=net::Encode(source,packet,sizeof(packet));
        CHECK(n && n+20<=sizeof(packet))
        CHECK(net::Decode(packet,n,copy))
        CHECK(net::AcceptPose(0,0,copy) && net::AcceptPose(7,0,copy))
        CHECK(!net::AcceptPose(8,0,copy) && !net::AcceptPose(7,1,copy))
        CHECK(copy.mini[1].shot==91 && copy.mini[1].victim==3)
        CHECK(copy.ride.pulse==4 && copy.ride.slot==3 && copy.mini[3].live && copy.cores==1)
        CHECK((copy.spine.at(tailJoint)-source.spine.at(tailJoint)).len()<.02f)
        const V offset{1024.f,2.f,-1024.f};
        copy.Shift(offset);
        CHECK((copy.spine.head-source.spine.head-offset).len()<.01f)
        CHECK((copy.mini[0].spine.at(8)-source.mini[0].spine.at(8)-offset).len()<.01f)
        CHECK((copy.ride.position-source.ride.position-offset).len()<.01f)
        CHECK((copy.mini[0].direction-source.mini[0].direction).len()<.001f)
        for(std::size_t k=0;k<n;++k)CHECK(!net::Decode(packet,k,copy))
        CHECK(!net::Decode(packet,n+1,copy))
        CHECK(!net::Encode(source,packet,n-1))
        CHECK(net::Newer(1,0xffffffffu) && !net::Newer(2,2) && !net::Newer(1,2))
        source.ride.phase=net::Ride::released;
        CHECK(!net::Encode(source,packet,sizeof(packet)))
        source.ride.pulse=5;
        CHECK(net::Encode(source,packet,sizeof(packet)))
        source.ride.slot=1024;
        CHECK(!net::Encode(source,packet,sizeof(packet)))
        source.ride.slot=3;source.mini[1].shot=0;
        CHECK(!net::Encode(source,packet,sizeof(packet)))
        source.mini[1].shot=91;
        source.jaw=std::numeric_limits<float>::quiet_NaN();
        CHECK(!net::Encode(source,packet,sizeof(packet)))
    }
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
