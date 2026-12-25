// EDF4.1 Hector's sway: a hit pushes and tilts the whole upper body about the waist while the feet stay where the walk puts
// them (src/edf41ai.cpp hooks the game with it, tools/hector_ai_check.cpp checks it offline). No game, no Windows. Read in
// EDF41.exe, class Hector (docs/notes/edf41-hector-sway.md): the hit 0x220980, the step 0x21F790, the pose 0x21FA10.
//  - A hit (a = damage / full HP): a bullet (a x 200) throws the body along its impulse at once, tips its up axis and, by where
//    it lands, turns it; a blast (a x 40 x its radius) gives it a speed away from the blast. Above the waist the tilt goes
//    with the push, below it against.
//  - Every frame the offset and the turn lose 5 %, the up axis eases 5 % back to upright and the speeds lose 10 %.
//  - The pose: every bone turned and moved about the `リアクション中心` locator (waist, 0 -0.05 0.75), then each leg solved
//    from its moved hip to the foot's old place, segment by segment, four times.
// 4.1 sends the speeds a hit gave to the other machines; the offset and the up axis a bullet moves at once stay on the
// shooter's. Here all five travel (Impulse), so every machine shows the same sway.
#pragma once
#include "hector_ai.h"
#include "object_net.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace hector {
constexpr float kSwayBullet=200.0f,kSwayBlast=40.0f;
constexpr float kSwayUp=0.08f,kSwayLean=0.02f,kSwaySpin=0.02f;             // of a bullet's push
constexpr float kSwayBlastSpeed=0.06f,kSwayBlastLean=0.01f;                // of a blast's push x its radius
constexpr float kSwayEase=0.05f,kSwayDamp=0.9f,kSwayReach=5.0f,kSwaySink=2.0f;
constexpr float kReactionCentre[3]={0.0f,-0.05f,0.75f};                    // on the waist bone, the same in all 4.1 variants
constexpr int kLegs=2,kLegBones=6,kLegPasses=4;

inline float Dot3(const float* a,const float* b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }

// What hits add to the sway: the messages' payload.
struct Impulse {
    float offset[3]{},velocity[3]{},up[3]{},lean[3]{},spin=0.0f;
};
constexpr int kImpulseFloats=13;
static_assert(sizeof(Impulse)==kImpulseFloats*sizeof(float),"plain floats");
inline void Add(Impulse& to,const Impulse& d) noexcept {
    float a[kImpulseFloats],b[kImpulseFloats];
    std::memcpy(a,&to,sizeof(a)); std::memcpy(b,&d,sizeof(b));
    for(int i=0;i<kImpulseFloats;++i)a[i]+=b[i];
    std::memcpy(&to,a,sizeof(a));
}
constexpr float kImpulseMost=1.0e5f;   // no hit adds more: the pose is clamped far below it
inline bool Sane(const Impulse& d) noexcept {
    float v[kImpulseFloats];
    std::memcpy(v,&d,sizeof(v));
    for(const float x:v)if(!std::isfinite(x) || std::fabs(x)>kImpulseMost)return false;
    return true;
}
inline bool Nothing(const Impulse& d) noexcept {
    float v[kImpulseFloats];
    std::memcpy(v,&d,sizeof(v));
    for(const float x:v)if(x!=0.0f)return false;
    return true;
}

struct Sway {
    float offset[3]{},velocity[3]{};
    float up[3]{0.0f,1.0f,0.0f},lean[3]{};
    float yaw=0.0f,spin=0.0f;
};
inline void Add(Sway& s,const Impulse& d) noexcept {
    for(int i=0;i<3;++i) { s.offset[i]+=d.offset[i]; s.velocity[i]+=d.velocity[i]; s.up[i]+=d.up[i]; s.lean[i]+=d.lean[i]; }
    s.spin+=d.spin;
}

// One hit as the game describes it.
struct SwayHit {
    float share=0.0f;            // damage / full HP
    float at[3]{};               // where it lands (a blast: its centre)
    float impulse[3]{};          // a bullet's
    float blast=0.0f;            // the blast's radius, 0 for a bullet
    float surface[3]{},normal[3]{};  // a blast's first hit record: the point it reached and the surface's normal there
};

inline float WrapAngle(float a) noexcept {
    while(a>kPi)a-=2.0f*kPi;
    while(a<-kPi)a+=2.0f*kPi;
    return a;
}

// The impulse of `h` on a body whose reaction centre is `centre` (rows x, y, z, position).
inline Impulse HitImpulse(const SwayHit& h,const float* centre) noexcept {
    Impulse r;
    if(!(h.share>0.0f) || !std::isfinite(h.share))return r;
    const float rel[3]={h.at[0]-centre[12],h.at[1]-centre[13],h.at[2]-centre[14]};
    const bool above=Dot3(rel,centre+4)>0.0f;
    const bool blast=h.blast>1e-6f;
    float dir[3];
    if(blast) {
        // away from the blast: against the normal of the surface it reached (4.1), which faces the blast
        const float out[3]={h.surface[0]-h.at[0],h.surface[1]-h.at[1],h.surface[2]-h.at[2]};
        const float s=Dot3(h.normal,out)>0.0f ? 1.0f : -1.0f;
        for(int i=0;i<3;++i)dir[i]=s*h.normal[i];
    } else for(int i=0;i<3;++i)dir[i]=h.impulse[i];
    const float n=std::sqrt(Dot3(dir,dir));
    if(!(n>1e-6f) || !std::isfinite(n))return r;
    for(float& x:dir)x/=n;
    if(blast) {
        const float a=h.share*kSwayBlast*h.blast;
        for(int i=0;i<3;++i) {
            r.velocity[i]=dir[i]*kSwayBlastSpeed*a;
            r.lean[i]=dir[i]*kSwayBlastLean*a*(above ? 1.0f : -1.0f);
        }
    } else {
        const float a=h.share*kSwayBullet;
        for(int i=0;i<3;++i) {
            r.offset[i]=dir[i]*a;
            if(above) { r.up[i]=dir[i]*a*kSwayUp; r.lean[i]=dir[i]*a*kSwayLean; }
        }
        // turned the way the push carries the point it lands on round the body
        const float to[3]={rel[0]+h.impulse[0],rel[1]+h.impulse[1],rel[2]+h.impulse[2]};
        const float turn=WrapAngle(std::atan2(Dot3(to,centre),Dot3(to,centre+8))-std::atan2(Dot3(rel,centre),Dot3(rel,centre+8)));
        r.spin=turn>0.0f ? a*kSwaySpin : -a*kSwaySpin;
    }
    return Sane(r) ? r : Impulse{};
}

inline void StepSway(Sway& s) noexcept {
    for(int i=0;i<3;++i) {
        s.offset[i]+=s.velocity[i]-s.offset[i]*kSwayEase;
        s.velocity[i]*=kSwayDamp;
    }
    const float away[3]={s.offset[0],s.offset[1]+kSwaySink,s.offset[2]};
    const float far2=Dot3(away,away);
    if(far2>kSwayReach*kSwayReach) {
        const float k=kSwayReach/std::sqrt(far2);
        s.offset[0]=away[0]*k; s.offset[1]=away[1]*k-kSwaySink; s.offset[2]=away[2]*k;
    }
    for(int i=0;i<3;++i) {
        s.up[i]+=((i==1 ? 1.0f : 0.0f)-s.up[i])*kSwayEase+s.lean[i];
        s.lean[i]*=kSwayDamp;
    }
    const float n=std::sqrt(Dot3(s.up,s.up));
    if(n>1e-6f)for(float& x:s.up)x/=n;
    else { s.up[0]=0.0f; s.up[1]=1.0f; s.up[2]=0.0f; }
    s.yaw+=s.spin-s.yaw*kSwayEase;
    s.spin*=kSwayDamp;
    if(s.yaw>kPi)s.yaw=kPi;
    if(s.yaw<-kPi)s.yaw=-kPi;
}
// Nothing of it to see: the skeleton is left as it is.
inline bool AtRest(const Sway& s) noexcept {
    return Dot3(s.offset,s.offset)<1e-6f && s.up[0]*s.up[0]+s.up[2]*s.up[2]<1e-8f && s.up[1]>0.0f && std::fabs(s.yaw)<1e-4f;
}

// The rotation of the shortest arc from `a` to `b` (any lengths) as a row-vector 3x3 (a R = b).
inline void ArcRotation(const float* a,const float* b,float* r) noexcept {
    const float na=std::sqrt(Dot3(a,a)),nb=std::sqrt(Dot3(b,b));
    for(int i=0;i<9;++i)r[i]=i%4==0 ? 1.0f : 0.0f;
    if(!(na>1e-6f) || !(nb>1e-6f))return;
    const float u[3]={a[0]/na,a[1]/na,a[2]/na},w[3]={b[0]/nb,b[1]/nb,b[2]/nb};
    const float c=Dot3(u,w);
    if(c<-0.99999f) {                 // half a turn: about any axis across `a`
        const bool x=std::fabs(u[0])<0.9f;
        float k[3]={x ? 0.0f : -u[2],x ? u[2] : 0.0f,x ? -u[1] : u[0]};
        const float n=std::sqrt(Dot3(k,k));
        for(float& e:k)e/=n;
        for(int i=0;i<3;++i)for(int j=0;j<3;++j)r[i*3+j]=2.0f*k[i]*k[j]-(i==j ? 1.0f : 0.0f);
        return;
    }
    const float v[3]={u[1]*w[2]-u[2]*w[1],u[2]*w[0]-u[0]*w[2],u[0]*w[1]-u[1]*w[0]};
    const float k=1.0f/(1.0f+c);
    r[0]=c+v[0]*v[0]*k;    r[1]=v[2]+v[0]*v[1]*k;  r[2]=-v[1]+v[0]*v[2]*k;
    r[3]=-v[2]+v[0]*v[1]*k; r[4]=c+v[1]*v[1]*k;    r[5]=v[0]+v[1]*v[2]*k;
    r[6]=v[1]+v[0]*v[2]*k; r[7]=-v[0]+v[1]*v[2]*k; r[8]=c+v[2]*v[2]*k;
}
inline void Turn3(const float* v,const float* r,float* out) noexcept {
    const float x=v[0],y=v[1],z=v[2];
    for(int j=0;j<3;++j)out[j]=x*r[j]+y*r[3+j]+z*r[6+j];
}
// The 3x3 part of the world matrix `m` turned by `r`.
inline void TurnAxes(float* m,const float* r) noexcept { for(int i=0;i<3;++i)Turn3(m+i*4,r,m+i*4); }

// The reaction centre of a waist bone's world.
inline void ReactionCentre(const float* waist,float* centre) noexcept {
    std::memcpy(centre,waist,16*sizeof(float));
    for(int j=0;j<3;++j)
        centre[12+j]=waist[12+j]+kReactionCentre[0]*waist[j]+kReactionCentre[1]*waist[4+j]+kReactionCentre[2]*waist[8+j];
}

// The rotation of the sway: the turn about the world's up, then the tilt.
inline void SwayRotation(const Sway& s,float* r) noexcept {
    const float c=std::cos(s.yaw),n=std::sin(s.yaw);
    const float turn[9]={c,0,-n, 0,1,0, n,0,c},upright[3]={0,1,0};
    float tilt[9];
    ArcRotation(upright,s.up,tilt);
    for(int i=0;i<3;++i)Turn3(turn+i*3,tilt,r+i*3);
}
inline void MoveBone(float* m,const float* r,const float* centre,const float* offset) noexcept {
    const float rel[3]={m[12]-centre[12],m[13]-centre[13],m[14]-centre[14]};
    float to[3];
    Turn3(rel,r,to);
    TurnAxes(m,r);
    for(int j=0;j<3;++j)m[12+j]=to[j]+centre[12+j]+offset[j];
}

// One leg after the sway: `bone` the worlds from the thigh to the foot, `foot` where the foot's bone was before it. The foot is
// put back; the bones above it keep their lengths between the moved hip and it.
inline void SolveLeg(float* const* bone,const float* foot) noexcept {
    constexpr int n=kLegBones;
    float p[n][3],q[n][3],length[n-1];
    for(int i=0;i<n;++i)std::memcpy(p[i],bone[i]+12,sizeof(p[i]));
    for(int i=0;i+1<n;++i) {
        const float d[3]={p[i+1][0]-p[i][0],p[i+1][1]-p[i][1],p[i+1][2]-p[i][2]};
        length[i]=std::sqrt(Dot3(d,d));
    }
    const float from[3]={p[n-1][0]-p[0][0],p[n-1][1]-p[0][1],p[n-1][2]-p[0][2]};
    const float to[3]={foot[12]-p[0][0],foot[13]-p[0][1],foot[14]-p[0][2]};
    float r[9];
    ArcRotation(from,to,r);
    for(int i=1;i<n;++i) {
        const float d[3]={p[i][0]-p[0][0],p[i][1]-p[0][1],p[i][2]-p[0][2]};
        float t[3];
        Turn3(d,r,t);
        for(int j=0;j<3;++j)p[i][j]=p[0][j]+t[j];
    }
    for(int i=0;i+1<n;++i)TurnAxes(bone[i],r);
    std::memcpy(q,p,sizeof(q));
    std::memcpy(p[n-1],foot+12,sizeof(p[n-1]));
    for(int pass=0;pass<kLegPasses;++pass)
        for(int i=0;i+1<n;++i) {
            float d[3]={p[i+1][0]-p[i][0],p[i+1][1]-p[i][1],p[i+1][2]-p[i][2]};
            const float now=std::sqrt(Dot3(d,d));
            if(!(now>1e-6f))continue;
            for(float& x:d)x*=(now-length[i])/now;      // what the segment is too long by
            const float near_=i==0 ? 0.0f : i+2==n ? 1.0f : 0.5f;
            for(int j=0;j<3;++j) { p[i][j]+=d[j]*near_; p[i+1][j]-=d[j]*(1.0f-near_); }
        }
    for(int i=0;i+1<n;++i) {
        const float was[3]={q[i+1][0]-q[i][0],q[i+1][1]-q[i][1],q[i+1][2]-q[i][2]};
        const float is[3]={p[i+1][0]-p[i][0],p[i+1][1]-p[i][1],p[i+1][2]-p[i][2]};
        ArcRotation(was,is,r);
        TurnAxes(bone[i],r);
        std::memcpy(bone[i]+12,p[i],sizeof(p[i]));
    }
    std::memcpy(bone[n-1],foot,16*sizeof(float));
}

// ---- the message: what this machine's hits added since its last one, on the Hector's own NetworkObject --------------------
constexpr std::uint32_t kSwayMagic=0x59485753u,kSwayVersion=1;   // "SWHY"
constexpr std::uint64_t kSwaySendEvery=6;                        // frames between two messages of one Hector
struct SwayMessage {
    crew::object_net::Head head{kSwayMagic,kSwayVersion,0,0,-1};
    Impulse add;
    std::uint32_t reserved=0;
};
static_assert(sizeof(SwayMessage)==80,"fixed x64 little-endian wire layout");
inline bool DecodeSway(const void* bytes,std::size_t size,SwayMessage* out) noexcept {
    if(!bytes || !out || size!=sizeof(SwayMessage))return false;
    SwayMessage m;
    std::memcpy(&m,bytes,sizeof(m));
    if(!crew::object_net::HeadValid(m.head,kSwayMagic,kSwayVersion) || m.head.controller!=-1 || m.reserved || !Sane(m.add))return false;
    *out=m;
    return true;
}
}  // namespace hector
