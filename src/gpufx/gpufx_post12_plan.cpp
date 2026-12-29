#include "gpufx_post12.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace crew::post12 {
bool Programs::Valid() const noexcept {
    for(unsigned i=0;i<kKernels;++i) {
        if(!bytes[i] || std::memcmp(bytes[i],"DXBC",4))return false;
        unsigned h=2166136261u;
        for(unsigned j=0;j<locations[i].length;++j)h=(h^bytes[i][j])*16777619u;
        if(h!=locations[i].signature)return false;
    }
    return true;
}
namespace {
struct Tap {int x,y;float weight,pad;};
struct Gaussian {Tap taps[15];unsigned width,height,pad[2];};
static_assert(sizeof(Gaussian)==256);
// 0x1176410 computes the offsets and normalizes the weights in exactly
// this order (centre, positive taps, negative taps), before the upload.
Gaussian MakeGaussian(bool vertical) noexcept {
    Gaussian g{};
    const float norm=1.f/std::sqrt(56.548667907714844f);
    g.taps[0].weight=norm;
    for(int i=1;i<=7;++i) {
        const float w=std::exp(-float(i*i)/18.f)*norm;
        g.taps[i]={vertical ? 0 : i,vertical ? i : 0,w,0};
        g.taps[7+i]={vertical ? 0 : -i,vertical ? -i : 0,w,0};
    }
    float total=0;
    for(const auto& tap:g.taps)total+=tap.weight;
    for(auto& tap:g.taps)tap.weight/=total;
    return g;
}
}

// 0x1131660. W and H are the actual HDR input. The bloom textures
// remain at their physical dimensions even when only a corner is used.
bool Plan::Build(unsigned w,unsigned h,unsigned sw,unsigned sh,const Settings* p) noexcept {
    count=0;
    if(!w || !h || w>16384 || h>16384)return false;
    auto add=[&](Kernel kernel,Image dst,Image src,unsigned x,unsigned y) -> Step& {
        Step& d=steps[count++];
        d=Step{};
        d.kernel=kernel;d.dst=dst;d.src[0]=src;d.x=(x+15)/16;d.y=(y+15)/16;
        return d;
    };
    if(!p) {
        add(Kernel::plain,Image::result,Image::scene,w,h);
        return true;
    }
    if(w<128 || h<128 || sw<w/2 || sh<h/2 || sw>16384 || sh>16384)return false;
    if(!(p->bloom[0].fade>0.f) || !(p->bloom[1].fade>0.f))return false;
    auto reduce=[&](Image dst,Image src,unsigned x,unsigned y,unsigned dx,unsigned dy) {
        const unsigned args[]={x,y,dx,dy};
        auto& d=add(dx==2 && dy==2 ? Kernel::halve : Kernel::reduce,dst,src,(x+dx-1)/dx,(y+dy-1)/dy);
        std::memcpy(d.b2,args,sizeof(args));
    };
    auto bloom=[&](Image dst,Image src,Image temp,unsigned x,unsigned y,const Bloom& b) {
        // 0x11768B0. Brightness uses the incoming exposure before the
        // adaptation pass updates it near the end of this same chain.
        const struct {unsigned x,y;float border,mul,add,maximum;} high{
            x,y,b.border,1.f/b.fade,-(b.border-b.fade)/b.fade,b.maximum};
        auto& d=add(Kernel::highPass,dst,src,x,y);
        d.src[1]=Image::exposure;
        std::memcpy(d.b2,&high,sizeof(high));
        static const Gaussian blur[2]={MakeGaussian(false),MakeGaussian(true)};
        for(unsigned i=0;i<2;++i) {
            auto& step=add(Kernel::blur,i ? dst : temp,i ? temp : dst,x,y);
            auto g=blur[i];g.width=x;g.height=y;
            std::memcpy(step.b2,&g,sizeof(g));
        }
    };
    reduce(Image::a,Image::scene,w,h,2,2);
    reduce(Image::b,Image::a,w/2,h/2,2,2);
    reduce(Image::a,Image::b,w/4,h/4,2,2);
    bloom(Image::bloom0,Image::a,Image::b,w/8,h/8,p->bloom[0]);
    reduce(Image::b,Image::a,w/8,h/8,4,4);
    bloom(Image::bloom1,Image::b,Image::a,w/32,h/32,p->bloom[1]);
    unsigned x=w/64,y=h/64;
    const struct {unsigned ox,oy,x,y;float maximum;} crop{w/128,h/128,x,y,p->maximum};
    std::memcpy(add(Kernel::crop,Image::a,Image::b,x,y).b2,&crop,sizeof(crop));
    Image src=Image::a,dst=Image::b;
    // At most three reductions at the D3D11 16K texture limit.
    while(x>1 || y>1) {
        const unsigned dx=(std::min)(8u,x),dy=(std::min)(8u,y);
        reduce(dst,src,x,y,dx,dy);
        std::swap(src,dst);
        x=(x+dx-1)/dx;y=(y+dy-1)/dy;
    }
    std::memcpy(add(Kernel::adapt,Image::exposure,src,1,1).b2,p->tone,sizeof(p->tone));
    auto& last=add(Kernel::combine,Image::result,Image::scene,w,h);
    last.src[1]=Image::bloom0;last.src[2]=Image::bloom1;last.src[3]=Image::exposure;
    for(unsigned i=0;i<2;++i) {
        const float width=float(w/(i ? 32 : 8)),height=float(h/(i ? 32 : 8));
        const float params[]={(width-.5f)/sw,(height-.5f)/sh,(width+.5f)/sw,(height+.5f)/sh,
                              p->bloom[i].brightness};
        std::memcpy(last.b2+32*i,params,sizeof(params));
    }
    return true;
}
}
