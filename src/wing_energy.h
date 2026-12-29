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
struct Chain {
    V p[links+1]{},last[links+1]{};
    V flow{};
    void Solve(V root,V axis,float power,bool reset) noexcept {
        // The profile stores a half segment, giving 0.54 / 1.44 m total.
        const float len=2.f*(0.018f+0.030f*power);
        const V delta=root-p[0];
        const float drift=Square(delta);
        reset=reset || !std::isfinite(drift) || drift>1.f;
        flow=reset ? V{} : flow*0.80f+delta*0.20f;
        V wake=flow*(-8.f);
        wake.y=std::fmin(.55f,std::fmax(-1.25f,wake.y));
        const V outward=Unit({axis.x,0,axis.z},{0,0,-1});
        const V launch=Unit(outward+V{0,.10f,0},outward);
        last[0]=p[0];p[0]=root;
        V previous=launch;
        for(int j=1;j<=links;++j){
            const float t=static_cast<float>(j)/links;
            const float influence=std::fmin(1.f,t*3.8f);
            V desired=Unit(launch*(1.f-0.89f*influence)+
                           (wake+V{0,-0.73f,0})*influence,previous);
            // Keep a spread at the sockets even during a vertical burst.
            if(j==1)desired=launch;
            const V along=p[j-1]+desired*len;
            const V free=p[j]+(p[j]-last[j])*0.73f+delta*(0.45f-0.35f*t);
            const V predicted=reset ? along : free+(along-free)*(0.32f-0.15f*t);
            const V bend=Unit(predicted-p[j-1],desired);
            previous=Unit(bend*0.40f+previous*0.25f+desired*0.35f,desired);
            // Limit the turn per link so acceleration cannot fold the ribbon through its root.
            if(j==1)previous=launch;
            else if(j<6)previous=Unit(launch*(.70f-.12f*j)+previous*(.30f+.12f*j),previous);
            const V next=p[j-1]+previous*len;
            last[j]=reset ? next : p[j];
            p[j]=next;
        }
    }
};
struct Pair {
    const void* owner=nullptr;
    const void* palette=nullptr;
    stepfresh::Step tick=0;
    float power=0;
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
                   const float* booster,float pulse,int l=-1,int r=-1,int hub=-1) noexcept {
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
    const float target=thrust ? 1.f : 0.f;
    s.power=reset ? target : s.power+(target-s.power)*(thrust ? 0.30f : 0.16f);
    for(int i=0;i<2;++i){
        const float* m=i ? right : left;
        V root{m[12],m[13],m[14]};
        if(!std::isfinite(Square(root))){s.tick=0;return;}
        const V axis=Unit(V{-m[8],-m[9],-m[10]},V{0,0,-1});
        s.chain[i].Solve(root,axis,s.power,reset);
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
        const float power=s.power;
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
            q.p[2]=power;q.p[3]=static_cast<float>(now%180u)/180.f;
            out.push_back(q);
        }
    }
}
}
