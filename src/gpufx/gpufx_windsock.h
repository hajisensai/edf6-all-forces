// Steel Tide airport and forward refuelling point. An original, scene-lit
// tubular fabric mesh on a ground-confirmed mast. All motion is visual-only.
#pragma once
#include "../combined_arms_logic.h"
#include "../wind_sound.h"
#include "gpufx_disturb.h"
#include "gpufx_shapes.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace crew::gpufx::sock {
using disturb::F3;
using disturb::Dot;
using disturb::Cross;
using disturb::Len;
constexpr int kLinks=10,kSides=10,kSites=5;
constexpr float kHeight=6.5f,kLength=3.6f;
inline F3 Unit(F3 v,F3 fallback) noexcept {
    const float n=Len(v);
    return std::isfinite(n) && n>.0001f ? v*(1.f/n) : fallback;
}
inline F3 Site(int i,bool wide) noexcept {
    using namespace combined_arms;
    // Markers at x=240 and the threshold paint on x=268..372
    // (tools/steel_airfield.py) leave the apron shoulder at x=250 clear.
    const float shift=Shift(wide);
    switch(i) {
    case 0:return {kFarpMinX+14.f,0.f,kFarpCenterZ-34.f};
    case 1:return {kFieldPadX-43.f,kFieldHeight,kFieldPadZ+shift};
    case 2:return {kStripX-70.f,kFieldHeight,kStripZ-kStripLength*.5f+105.f+shift};
    case 3:return {kStripX-70.f,kFieldHeight,kStripZ+kStripLength*.5f-105.f+shift};
    default:return {kStripX-53.5f,kFieldHeight,kForwardZ+125.f};
    }
}
inline void Put(float (&dst)[3],F3 v) noexcept {dst[0]=v.x;dst[1]=v.y;dst[2]=v.z;}
inline void Quad(std::vector<ShapePrim>& out,F3 a,F3 b,F3 c,F3 d,F3 colour,float fade,float cloth) {
    // Bilinear form of all four corners. pos is the face centre, so the
    // ordinary far-to-near shape sort works around the open tube as well.
    ShapePrim shape{};
    shape.type=static_cast<unsigned>(ShapeType::fabric);
    Put(shape.pos,(a+b+c+d)*.25f);
    const F3 horizontal=(b+d-a-c)*.25f,vertical=(c+d-a-b)*.25f;
    Put(shape.u,horizontal);Put(shape.v,vertical);
    const F3 twist=(a+d-b-c)*.25f;
    shape.core[0]=twist.x;shape.core[1]=twist.y;shape.core[2]=twist.z;
    shape.color[0]=colour.x;shape.color[1]=colour.y;shape.color[2]=colour.z;
    const F3 normal=Unit(Cross(horizontal,vertical),{0,1,0});
    shape.p[0]=normal.x;shape.p[1]=normal.y;shape.p[2]=normal.z;shape.p[3]=cloth;
    shape.fade=fade;shape.soft=.015f;
    out.push_back(shape);
}
struct Ring {F3 point[kSides];};
inline Ring Section(F3 centre,F3 right,F3 up,float radius,float openness,float flutter,int sides) noexcept {
    Ring ring{};
    for(int i=0;i<sides;++i) {
        const float angle=6.283185307f*i/sides;
        const float r=radius*(1.f+flutter*std::sin(3.f*angle));
        ring.point[i]=centre+right*(r*std::cos(angle))+up*(r*std::sin(angle)*openness);
    }
    return ring;
}
inline void Join(std::vector<ShapePrim>& out,const Ring& a,const Ring& b,int sides,F3 colour,float fade,float cloth) {
    for(int i=0;i<sides;++i) {
        const int j=(i+1)%sides;
        Quad(out,a.point[i],a.point[j],b.point[i],b.point[j],colour,fade,cloth);
    }
}
inline void Pole(std::vector<ShapePrim>& out,F3 bottom,F3 top,float radius,float fade,F3 colour) {
    const auto axis=Unit(top-bottom,{0,1,0});
    const auto right=Unit(Cross(axis,{0,0,1}),{1,0,0});
    const auto up=Unit(Cross(right,axis),{0,0,1});
    Join(out,Section(bottom,right,up,radius,1,0,6),Section(top,right,up,radius,1,0,6),6,colour,fade,0);
}

struct Socket {
    bool planted=false;
    float probeDue=0,airDue=0;
    F3 foot{};
    F3 velocity{};
    float density=atmo::kRho0;
    F3 swivel{1,0,0};
    F3 gust[kLinks]{};
    void Advance(float dt,F3 air) noexcept {
        if(!(dt>0) || !std::isfinite(air.x+air.y+air.z))return;
        // Cloth at the mouth reacts first. Each hanging segment follows
        // a little later, so a gust moves towards the free end.
        const float speed=Len(air);
        const float follow=1.f-std::exp(-dt*(15.f+(std::min)(speed*2.f,42.f)));
        for(int i=kLinks-1;i>=0;--i)gust[i]=gust[i]+((i ? gust[i-1] : air)-gust[i])*follow;
        const float horizontal=std::sqrt(gust[0].x*gust[0].x+gust[0].z*gust[0].z);
        if(horizontal>.15f) {
            const F3 desired{gust[0].x/horizontal,0,gust[0].z/horizontal};
            const float turn=std::atan2(swivel.x*desired.z-swivel.z*desired.x,Dot(swivel,desired));
            const float angle=std::clamp(turn,-dt*4.6f,dt*4.6f);
            const float sn=std::sin(angle),cs=std::cos(angle);
            swivel=Unit({swivel.x*cs-swivel.z*sn,0,swivel.x*sn+swivel.z*cs},{1,0,0});
        }
    }
    F3 Mast() const noexcept {return foot+F3{0,kHeight,0};}
    F3 Mouth() const noexcept {return Mast()+swivel*.63f;}
    F3 Link(int i,float clock) const noexcept {
        const auto air=gust[i];
        const float speed=std::sqrt(air.x*air.x+air.z*air.z);
        const float along=(i+1.f)/kLinks;
        const float q=.5f*density*speed*speed;
        const float upright=q/(q+5.5f);
        const auto yaw=Unit({air.x,0,air.z},swivel);
        const float swing=.18f*std::sin(8.f*clock-6.f*along)*along*upright;
        const auto heading=Unit(swivel*(1.f-.35f*along)+yaw*(.35f*along)+F3{-swivel.z,0,swivel.x}*swing,swivel);
        const float lift=std::clamp(air.y,-18.f,18.f)*.085f;
        const float drop=std::clamp(1.f-upright+.13f*along+std::sin(9.5f*clock-9.f*along)*.1f*upright-lift,-.64f,i==0 ? .48f : 1.f);
        const float extension=std::sqrt((std::max)(0.f,1.f-drop*drop));
        return heading*extension+F3{0,-drop,0};
    }
    void Draw(float clock,float fade,bool close,std::vector<ShapePrim>& out) const {
        if(!planted || !(fade>0))return;
        constexpr F3 steel{.21f,.23f,.25f},white{.82f,.82f,.75f},orange{.9f,.095f,.012f};
        const F3 mast=Mast();
        Pole(out,foot+F3{0,-.045f,0},mast,.068f,fade,steel);
        Pole(out,mast,Mouth(),.033f,fade,steel);
        if(close)Pole(out,foot,foot+F3{0,.39f,0},.15f,fade,orange);
        const int sides=close ? kSides : 6;
        auto centre=Mouth();
        const F3 side{-swivel.z,0,swivel.x};
        auto ring=Section(centre,side,{0,1,0},.41f,1,0,sides);
        for(int i=0;i<kLinks;++i) {
            const float at=(i+1.f)/kLinks;
            const F3 link=Link(i,clock);
            centre=centre+link*(kLength/kLinks);
            const float inflation=disturb::Smoothstep(.3f,6.f,Len(gust[i]));
            const float squeeze=1.f-(1.f-inflation)*(.34f+.32f*at);
            const F3 up=Unit(Cross(side,link),{0,1,0});
            const F3 right=Unit(Cross(link,up),side);
            const auto next=Section(centre,right,up,.41f-.235f*at,squeeze,
                at*.052f*std::sin(clock*10.f-7.f*at),sides);
            Join(out,ring,next,sides,(i/2)%2 ? white : orange,fade,1);
            ring=next;
        }
    }
};
struct Bank {
    Socket sockets[kSites]{};
    F3 shifted{};
    bool wide=false;
    float time=0;
    void MoveOrigin(const float* delta) noexcept {
        const F3 change=disturb::Make(delta);
        shifted=shifted+change;
        for(auto& s:sockets)if(s.planted)s.foot=s.foot+change;
    }
    template<class Ground,class Sample>
    void Tick(bool expanded,float now,float dt,const float* eye,const float* other,Ground ground,Sample sample) noexcept {
        if(!eye || !(dt>0))return;
        if(wide!=expanded)for(auto& s:sockets)s={};
        wide=expanded;time=now;
        for(int i=0;i<(wide ? kSites : kSites-1);++i) {
            auto& s=sockets[i];
            const F3 at=Site(i,wide)+shifted;
            const auto distance2=[&](const float* p) { const auto delta=disturb::Make(p)-at;return Dot(delta,delta); };
            const float d2=other ? (std::min)(distance2(eye),distance2(other)) : distance2(eye);
            if(!(d2<1500.f*1500.f)){s={};continue;}
            if(now>=s.probeDue) {
                s.probeDue=now+.8f+.07f*i;
                float h=0;
                s.planted=ground(at,h) && std::isfinite(h) && std::fabs(h-at.y)<(i==0 ? 35.f : 2.5f);
                if(s.planted)s.foot={at.x,h,at.z};
            }
            if(!s.planted)continue;
            if(now>=s.airDue) {
                s.airDue=now+(d2<100.f*100.f ? .032f : d2<360.f*360.f ? .09f : .25f);
                const auto mast=s.Mast();
                const auto field=sample(mast);
                const auto air=field.air+field.wake+field.blast;
                s.velocity={air.x,air.y,air.z};
                s.density=wind::AirDensity(atmo::Altitude(mast.y),field.excess);
            }
            s.Advance((std::min)(dt,.1f),s.velocity);
        }
    }
    void Draw(const float* view,const float* proj,std::vector<ShapePrim>& out) const {
        for(const auto& s:sockets)if(s.planted) {
            const auto at=s.Mast();
            const auto camera=[&](int i){return at.x*view[i]+at.y*view[i+4]+at.z*view[i+8]+view[i+12];};
            const float depth=camera(2)*(proj[11]<0 ? -1.f : 1.f);
            if(depth< -9.f || depth>1300.f ||
               (std::fabs(camera(0))-8.f)*std::fabs(proj[0])>depth+9.f ||
               (std::fabs(camera(1))-8.f)*std::fabs(proj[5])>depth+9.f)continue;
            s.Draw(time,1.f-disturb::Smoothstep(880,1300,depth),depth<170.f,out);
        }
    }
};
} // namespace crew::gpufx::sock
