#include "../native/landship_flight.h"
#include <cmath>
#include <cstdio>

int main() {
    using namespace landship;
    const auto burn=sample(ignition);
    if(std::abs(burn.height-40.5f)>.01f || std::abs(touchdown-release-6.f)>.001f)return 9;
    const float dt=1.f/60;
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
