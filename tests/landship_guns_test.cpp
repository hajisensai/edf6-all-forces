// The land battleship's turrets on the measured table: every bearing is reached
// without a barrel dropping into the ship or into another turret's barrels.
#include "../native/landship_guns.h"
#include <cstdio>

using namespace landship;

namespace {
guns::Vec at(int gun,float yaw,float up,float range) {
    const auto& g=layout::guns[gun];
    const float a=yaw*guns::kDegree,flat=g.forward+range*std::cos(up*guns::kDegree);
    return {std::sin(a)*flat,g.up+range*std::sin(up*guns::kDegree),std::cos(a)*flat};
}
int fail(const char* what,int gun,float yaw,const guns::Pose& p) {
    std::printf("FAILED %s: gun %d wanted %.0f, stands at %.2f / %.2f\n",what,gun,yaw,p.yaw,p.up);
    return 1;
}
}

int main() {
    long steps=0;
    for(int gun=0;gun<layout::gunCount;++gun) {
        const guns::Turret none[layout::gunCount]{};
        const auto rate=guns::rate(gun);
        if(guns::stowed(gun).up>15.f)return fail("stowed barrels stand up",gun,0,guns::stowed(gun));
        for(float yaw=-180.f;yaw<180.f;yaw+=3.f) {
            const float up=guns::floorAt(gun,yaw)+1.5f;
            const auto target=at(gun,yaw,up,900.f);
            const auto want=guns::toward(gun,target);
            if(std::abs(guns::wrap(want.yaw-yaw))>.01f || std::abs(want.up-up)>.01f)return fail("aim",gun,yaw,want);
            const bool open=up<=layout::guns[gun].high;
            if(guns::reachable(gun,target)!=open)return fail("reach",gun,yaw,want);
            if(guns::reachable(gun,at(gun,yaw,guns::floorAt(gun,yaw)-1.5f,900.f)))return fail("fires into the ship",gun,yaw,want);
            if(!open)continue;
            auto pose=guns::stowed(gun);
            int n=0;
            for(;n<2400 && (std::abs(guns::wrap(want.yaw-pose.yaw))>.01f || std::abs(want.up-pose.up)>.01f);++n,++steps) {
                const auto next=guns::step(gun,pose,want,none);
                if(next.up<guns::floorAt(gun,next.yaw)-.001f)return fail("barrel in the hull",gun,yaw,next);
                if(std::abs(guns::wrap(next.yaw-pose.yaw))>rate.yaw+.001f || std::abs(next.up-pose.up)>rate.up+.001f)
                    return fail("jumps",gun,yaw,next);
                float q[4];
                guns::encode(next,q);
                const auto back=guns::decode(q);
                if(std::abs(guns::wrap(back.yaw-next.yaw))>.05f || std::abs(back.up-next.up)>.05f)return fail("codec",gun,yaw,back);
                pose=back;
            }
            if(n==2400)return fail("never gets there",gun,yaw,pose);
        }
    }
    // All of them at once, each with a target of its own that changes sides.
    guns::Turret all[layout::gunCount];
    for(int gun=0;gun<layout::gunCount;++gun)all[gun]={guns::stowed(gun),true};
    unsigned seed=7;
    const auto random=[&](float low,float high) {
        seed=seed*1664525u+1013904223u;
        return low+(high-low)*static_cast<float>(seed>>16)/65535.f;
    };
    guns::Pose want[layout::gunCount]{};
    float least=1000.f;
    int held[layout::gunCount]{},reached[layout::gunCount]{};
    for(int tick=0;tick<120000;++tick)for(int gun=0;gun<layout::gunCount;++gun) {
        if((tick+gun*60)%900==0) {
            const float yaw=random(-180.f,180.f);
            want[gun]={yaw,(std::min)(layout::guns[gun].high,(std::max)(guns::floorAt(gun,yaw),random(-5.f,25.f)))};
        }
        all[gun].pose=guns::step(gun,all[gun].pose,want[gun],all);
        const auto& p=all[gun].pose;
        if(p.up<guns::floorAt(gun,p.yaw)-.001f)return fail("barrel in the hull",gun,want[gun].yaw,p);
        least=(std::min)(least,guns::clearance(gun,p,all));
        if((tick+gun*60)%900==899)
            ++(std::abs(guns::wrap(want[gun].yaw-p.yaw))<1.f && std::abs(want[gun].up-p.up)<1.f ? reached : held)[gun];
    }
    int blocked=0,done=0;
    for(int gun=0;gun<layout::gunCount;++gun) {
        std::printf("gun %2d: %d targets reached, %d given up to another turret\n",gun,reached[gun],held[gun]);
        blocked+=held[gun];done+=reached[gun];
    }
    std::printf("%ld steps. Least air between two turrets' barrels %.2f m.\n",steps,least);
    if(least<.3f || blocked*10>done)return 1;
    return 0;
}
