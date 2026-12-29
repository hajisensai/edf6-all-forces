#pragma once
#include "step_fresh.h"
#include "gpufx/gpufx_shapes.h"
#include <array>
#include <mutex>

// EDF4.1 PaleWing emits energy from hair_l/r, not geometry skinned to hair_rear.
// Each emitter has 15 links. Ground and thrust endpoints use the two sets of
// lengths, colour and diameter from pale_hair_physics_setting.
namespace crew::wingenergy {
struct V {float x,y,z;};
inline V operator+(V a,V b){return {a.x+b.x,a.y+b.y,a.z+b.z};}
inline V operator-(V a,V b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
inline V operator*(V a,float k){return {a.x*k,a.y*k,a.z*k};}
inline float Square(V a){return a.x*a.x+a.y*a.y+a.z*a.z;}
inline V Unit(V a,V alt){
    const float n=Square(a);
    return n>1.e-10f && std::isfinite(n) ? a*(1.f/std::sqrt(n)) : alt;
}
constexpr int links=15;
struct Profile {
    float rgba[4]{};
    float length=0,width=0,tip=0,pulse=0,launch=0,inertia=0,gravity=0,drag=0,noise=0,decay=0,carry=0;
    int iterations=0,source=0;
};
struct Profiles {Profile ground{},flight{};bool loaded=false;};
inline Profiles settings{};
struct Chain {
    V p[links+1]{},last[links+1]{};
    V impulse[links+1]{},tangent{0,0,-1};
    unsigned seed=19;
    void Solve(V root,V axis,const Profile& profile,bool reset) noexcept {
        // The native first link is capped. The remaining links are relaxed in
        // pairs for the SGO iteration count (EDF41 1C0CA7, 1C0E87, 1C0F5D).
        const float length=profile.length;
        const V delta=root-p[0];
        reset=reset || !std::isfinite(Square(delta)) || Square(delta)>1.f;
        const V launch=Unit(axis,V{0,0,-1});
        last[0]=p[0];p[0]=root;
        // EDF41 1C0748..1C0990. Only the emitter receives the original kick;
        // its contribution decays at each successive point. Position already
        // contains velocity, so never add the root displacement a second time.
        V force=launch*profile.launch+delta*(profile.carry*.5f);
        for(int j=1;j<=links;++j){
            force=force*profile.inertia;
            const V v=reset ? V{} : (p[j]-last[j])*profile.drag;
            const V initial=root+launch*(length*j);
            const V next=reset ? initial : p[j]+v+force+impulse[j]+V{0,-profile.gravity,0};
            last[j]=reset ? next : p[j];p[j]=next;
        }
        for(int j=links;j>1;--j)impulse[j]=reset ? V{} : impulse[j-1]*profile.decay;
        const auto noise=[&](){
            seed=1664525u*seed+1013904223u;
            return (static_cast<float>(seed>>8)*(2.f/16777216.f)-1.f)*profile.noise*.1f;
        };
        impulse[1]={noise(),noise(),noise()};
        for(int pass=0;pass<profile.iterations;++pass){
            const V first=p[1]-root;
            if(Square(first)>length*length)p[1]=root+Unit(first,launch)*length;
            for(int j=2;j<=links;++j){
                const V d=p[j]-p[j-1];
                const float dist=std::sqrt(Square(d));
                if(dist<=length)continue;
                const V share=d*(.5f*(dist-length)/dist);
                p[j-1]=p[j-1]+share;p[j]=p[j]-share;
            }
        }
        // Anchor the launch tangent in the current head frame. Compensate for
        // the larger EDF6 movement steps so the strand does not cut through the pack.
        tangent=launch;
        const V correction=root+launch*length-p[1];
        for(int j=1;j<=links;++j){
            const V move=correction*std::pow(.70f,static_cast<float>(j-1));
            p[j]=p[j]+move;last[j]=last[j]+move;
            const V d=p[j]-p[j-1];
            const float len=std::sqrt(Square(d));
            const float keep=std::fmax(0.f,.84f-.13f*j);
            tangent=Unit(tangent*keep+Unit(d,launch)*(1.f-keep),launch);
            const auto next=p[j-1]+tangent*std::fmin(2.35f*length,len);
            last[j]=std::isfinite(len) ? last[j]+(next-p[j]) : next;
            p[j]=next;
        }
    }
};
struct Pair {
    const void* owner=nullptr;
    const void* palette=nullptr;
    stepfresh::Step tick=0;
    Profile profile{};
    Chain chain[2]{};
    float pulse=0.f;
    V jets[2]{},exhaust{};
    int markers[2]{-1,-1},hub=-1;
    V rendered[2]{};
    float unit[16]{};
    stepfresh::Step drawn=0;
};
inline std::mutex guard;
inline std::array<Pair,32> sources{};
inline void Clear() noexcept {std::lock_guard<std::mutex> lock(guard);sources={};}
inline void Update(const void* owner,const void* palette,const float* left,const float* right,bool thrust,
                   const float* booster,float pulse,int l=-1,int r=-1,int hub=-1,const Profile* style=nullptr) noexcept {
    const auto now=stepfresh::Now();
    if(!now)return;
    std::lock_guard<std::mutex> lock(guard);
    Pair* slot=nullptr;
    for(auto& p:sources){
        if(p.owner==owner){slot=&p;break;}
        if(!slot && !stepfresh::Fresh(p.tick,now,2))slot=&p;
    }
    if(!slot)return;
    auto& s=*slot;
    const bool reset=s.owner!=owner || s.palette!=palette || !stepfresh::Fresh(s.tick,now,2);
    if(!reset && s.tick==now)return;
    if(reset)s.drawn=0;
    s.owner=owner;s.palette=palette;s.tick=now;
    s.markers[0]=l;s.markers[1]=r;s.hub=hub;
    s.pulse=booster ? pulse : 0.f;
    if(booster){
        // Original booster_l/r are on booster_center at +/- .05, -.15, -.05
        // rotated 90 degrees around local X. Both plumes point down its -Y.
        const V up{booster[4],booster[5],booster[6]},side{booster[0],booster[1],booster[2]};
        const V back{booster[8],booster[9],booster[10]},o{booster[12],booster[13],booster[14]};
        s.exhaust=up*(-0.8f*s.pulse);
        s.jets[0]=o+side*0.05f-up*0.15f-back*0.05f;
        s.jets[1]=s.jets[0]-side*0.10f;
    }
    s.profile=style ? *style : (thrust ? settings.flight : settings.ground);
    if(!s.profile.iterations){s.tick=0;return;}
    for(int i=0;i<2;++i){
        const float* m=i ? right : left;
        V root{m[12],m[13],m[14]};
        if(!std::isfinite(Square(root))){s.tick=0;return;}
        const V axis=Unit(V{-m[8],-m[9],-m[10]},V{0,0,-1});
        s.chain[i].Solve(root,axis,s.profile,reset);
    }
}
// The simulation is a step ahead of the draw queue. Use the same interpolated
// head sockets as the skin pass, never a prediction of the displayed position.
inline void Capture(const void* records,const float* pose,int count) noexcept {
    if(!pose || !records || count!=141)return; // 99 P506 + 40 equipment + two anchors
    std::lock_guard<std::mutex> lock(guard);
    for(auto& s:sources)if(s.palette==records && s.owner){
        for(int i=0;i<2;++i){
            const int k=s.markers[i];
            if(k<0 || k>=count)return;
            const float* p=pose+16*k+12;
            s.rendered[i]={p[0],p[1],p[2]};
            if(!std::isfinite(Square(s.rendered[i])))return;
        }
        if(s.hub>=0 && s.hub<count)std::memcpy(s.unit,pose+16*s.hub,64);
        s.drawn=stepfresh::Now();
        return;
    }
}
inline void Append(std::vector<gpufx::ShapePrim>& out) {
    const auto now=stepfresh::Now();
    std::lock_guard<std::mutex> lock(guard);
    for(const auto& s:sources){
        if(!s.owner || !stepfresh::Fresh(s.tick,now,2))continue;
        const auto& style=s.profile;
        const bool drawn=stepfresh::Fresh(s.drawn,now,2);
        if(s.markers[0]>=0 && !drawn)continue;

        if(s.pulse>0.02f){
            constexpr float blue[]={0.22f,0.81f,1.f},white[]={0.8f,1.f,1.f};
            for(int j=0;j<2;++j){
                V root=s.jets[j],jet=s.exhaust;
                if(drawn && s.hub>=0 && s.unit[15]>0.9f){
                    const auto* m=s.unit;
                    const V axis{m[4],m[5],m[6]};
                    root=V{m[12],m[13],m[14]}+V{m[0],m[1],m[2]}*(j ? -.05f : .05f)
                        -axis*.15f-V{m[8],m[9],m[10]}*.05f;
                    jet=axis*(-.76f*s.pulse);
                }
                const V end=root+jet;
                const float a[]={root.x,root.y,root.z},b[]={end.x,end.y,end.z};
                gpufx::shapes::EmitCapsule(a,b,0.095f,0.38f,blue,white,2.4f*s.pulse,0.75f,0.02f,1.f,out);
            }
        }
        for(int side=0;side<2;++side)for(int segment=0;segment<links*2;++segment){
            const auto& line=s.chain[side];
            const V correction=drawn ? s.rendered[side]-line.p[0] : V{};
            const int i=segment/2;
            const V p0=line.p[i ? i-1 : 0],p1=line.p[i],p2=line.p[i+1],p3=line.p[i+1<links ? i+2 : links];
            const V mid=(p1+p2)*.5625f-(p0+p3)*.0625f;
            const V dm=Unit((p2-p1)*11.f+(p0-p3),p2-p1);
            const bool second=segment%2!=0;
            const V a=second ? mid : p1,b=second ? p2 : mid;
            const V u=b-a;
            const V prev=second ? dm : Unit(p2-p0,u);
            const V next=second ? Unit(p3-p1,u) : dm;
            const float start=static_cast<float>(segment)/(2*links);
            const float pos[]={a.x+correction.x,a.y+correction.y,a.z+correction.z};
            auto q=gpufx::shapes::Blank(gpufx::ShapeType::plasmaStrip,pos,0.014f,1.f);
            q.u[0]=u.x;q.u[1]=u.y;q.u[2]=u.z;
            q.v[0]=prev.x;q.v[1]=prev.y;q.v[2]=prev.z;
            q.core[0]=next.x;q.core[1]=next.y;q.core[2]=next.z;
            q.p[0]=start;q.p[1]=static_cast<float>(segment+1)/(2*links);
            q.p[2]=style.width;q.p[3]=style.tip;
            const float time=static_cast<float>(now%3600u);
            // EDF41 1C0583..1C066B modulates vertex colour, not one constant per quad.
            const auto flux=[&](float u){
                return 1.f+std::fmax(0.f,std::sin((time*style.pulse-u*links)*.734566f)-.5f);
            };
            q.fade=flux(q.p[0]);q.core[3]=flux(q.p[1]);
            for(int k=0;k<4;++k)q.color[k]=style.rgba[k];
            out.push_back(q);
        }
    }
}
}
