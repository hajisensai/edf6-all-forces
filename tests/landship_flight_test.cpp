#include "../native/landship_flight.h"
#include "../native/landship_ground.h"
#include <cmath>
#include "../native/landship_deck.h"
#include <cstdio>

int main() {
    using namespace landship;
    {
        unsigned axles[]={2,4,6,8},parents[]={1,1,1,1};
        if(!terrain::Independent(axles,parents,9) || terrain::Independent(axles,parents,8))return 20;
        parents[3]=axles[0];
        if(terrain::Independent(axles,parents,9))return 21;
        parents[3]=1;axles[3]=axles[1];
        if(terrain::Independent(axles,parents,9))return 22;
        float pose[16]{};pose[12]=135.1f;pose[13]=-2.25f;pose[14]=-125.3f;
        for(int heading=-36;heading<=36;++heading) {
            const float c=std::cos(.1f*heading),s=std::sin(.1f*heading);
            terrain::Sample points[terrain::kPerAxle]{};
            terrain::Footprint(points,pose,c,s);
            unsigned j=0;
            for(int k=-4;k<=4;++k)for(float x:{-10.7f,-2.72f,2.72f,10.7f}) {
                const auto& p=points[j++];
                const float z=4.375f*k;
                if(p.x!=pose[12]+c*x+s*z || p.y!=pose[13] || p.z!=pose[14]-s*x+c*z || p.hit)return 23;
            }
            if(j!=terrain::kPerAxle)return 24;
        }
        std::puts("Axle dependencies and 2628 terrain sample coordinates verified.");
    }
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
    }
    {
        // Ten metres ahead, then a pivot of .1 rad: the outer belts turn against each other.
        const float ahead=roll(0.f,.01f,10.f,0.f,6.7f),left=roll(0.f,.01f,0.f,.1f,31.8f),right=roll(0.f,.01f,0.f,.1f,-31.8f);
        if(std::abs(ahead-.1f)>1e-5f || std::abs(left+right)>1e-6f || std::abs(right-.0318f)>1e-5f)return 15;
        if(std::abs(roll(.95f,.01f,10.f,0.f,0.f)-.05f)>1e-4f)return 15;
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
