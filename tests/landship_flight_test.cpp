#include "../native/landship_flight.h"
#include <cmath>
#include "../native/landship_deck.h"
#include <cstdio>

int main() {
    using namespace landship;
    const auto burn=sample(ignition);
    Deck deck{};
    int counts[3]{};
    for(int i=0;i<247;++i) {
        const auto id=deck.Take(100u);
        if(id<0)return 16;
        ++counts[ports[id].row<16?0:ports[id].row<24?1:2];
    }
    if(counts[0]!=125 || counts[1]!=61 || counts[2]!=61 || deck.Take(10899u)>=0 || deck.Take(10900u)<0)return 17;
    for(int j=0;j<8;++j) {
        if(cellOpen(touchdown,j%8)<.999f || cellOpen(release,j%8)>0.f)return 14;
        for(int k=0;k<100;++k) {
            const auto a=pad(k*.85f,j),b=pad(k*.85f-beltLength,j);
            if(std::hypot(a.y-b.y,a.z-b.z)>.001f || std::abs(a.c*a.c+a.s*a.s-1.f)>.001f)return 15;
        }
    }
    if(std::abs(burn.height-40.5f)>.01f || std::abs(touchdown-release-6.f)>.001f)return 9;
    const float dt=1.f/60;
    for(int pair=0;pair<3;++pair) {
        const float start=touchdown+.8f*pair;
        const auto sealed=bay(start,pair), ready=bay(start+2.35f,pair);
        if(sealed.open>0.f || sealed.height+2.34f>=34.6f)return 10;
        if(ready.open<.999f || ready.height<38.99f || ready.outward<17.99f)return 11;
        if(bay(stowed,pair).open>0.f)return 12;
        for(int tick=0;tick<140;++tick) {
            const auto lift=bay(start+tick*dt,pair);
            if(lift.height+2.34f>=34.6f && lift.open<.999f)return 13;
        }
    }
    auto prev=sample(0);
    for(int i=1;i<=60*70;++i) {
        const float t=i*dt;
        const auto f=sample(t);
        if(std::abs((f.plane-prev.plane)/dt-speed)>.025f)return 1;
        if(t<=ignition && (std::abs(f.plane-f.ship)>.001f || std::abs((f.ship-prev.ship)/dt-speed)>.01f))return 2;
        if(f.height<0.f || f.height>prev.height+.001f || f.ship<prev.ship-.001f)return 3;
        if(t>=touchdown && (f.ship!=0.f || f.height!=0.f))return 4;
        if(t<=release && (f.cable!=1.f || f.height!=altitude))return 5;
        if(t>=release+1.25f && f.cable!=0.f)return 6;
        if(f.flame>0.f && f.swing<.999f)return 7;
        prev=f;
    }
    for(float e:{release,ignition,touchdown}) {
        const auto l=sample(e-dt), c=sample(e), r=sample(e+dt);
        if(std::abs(l.height+r.height-2.f*c.height)/dt>.2f ||
           std::abs(l.ship+r.ship-2.f*c.ship)/dt>.2f)return 8;
    }
    std::puts("Carrier speed, release inertia, descent, braking and touchdown verified.");
}
