// Frame rate above the game's 59.94 Hz with the simulation left at 59.94 Hz (docs/re/unlimited-fps-re.md): the pure parts,
// checked offline by tools/frame_rate_check.cpp. Nothing here touches the game; the game-side wiring (the frame gate in
// the main loop, the cadence guards, the presentation interpolation) is the plan's later stages.
//
// The model (docs/re/unlimited-fps-re.md §1–§3, verified on EDF.dll 0x678CCB46):
//  - the main loop (0x11A2F4F) asks the tick clock 0x11DAE60 for n = whole 1/59.94 s ticks since the last boundary and
//    waits while n == 0; Application::Update then gets {dt, n} and System::Update (0x1198DA0) renders first
//    (0x1198FA4 -> 0x11978D0) and steps the scene n times after (0x1198FB0 test r12d; loop 0x1198FD0..0x119972E, the
//    viewport cameras' step 0x118DF40 inside it). A frame with n == 0 therefore renders the state as it is and steps
//    nothing: the presentation frames this file schedules.
//  - so the picture a frame renders is the state after the last step; with the pair (previous step, last step) a
//    presentation frame at phase a since the last boundary shows previous + a*(last - previous), and a tick frame
//    (render before its step) shows the last step, a = 1: the shown time runs one tick behind, without a jump (but
//    for the part of a slot a step may have waited for its slot, see Ready).
#pragma once
#include <cmath>
#include <cstdint>
#include <xmmintrin.h>

namespace crew::framerate {
// ini FrameRateCap (170 shipped): 0 the game's own 59.94 Hz (nothing installed), 1 the display's refresh rate (
// no slots, the swap chain's sync interval 1 holds the frames to the refresh), -1 no cap (the GPU and the sync interval
// are the limit: the game has no vsync setting, 0x11A3098's `sete dl` passes 1 except for the 8 frames after a catch-up,
// docs/re/unlimited-fps-re.md §1), 61..1000 at most that many frames a second. 2..60 is no more than the game already gives
// and is taken as 0; anything under -1 as 0; over 1000 as 1000.
constexpr int kOff=0,kRefresh=1,kUnlimited=-1,kMinCap=61,kMaxCap=1000;
constexpr int FixCap(int raw) noexcept {
    if(raw==kUnlimited || raw==kRefresh)return raw;
    if(raw<kMinCap)return kOff;
    return raw>kMaxCap ? kMaxCap : raw;
}

// QPC counts between two presentation slots, rounded up so the rate never passes the cap. 0 for off / no cap.
constexpr std::uint64_t PresentPeriod(std::uint64_t freq,int cap) noexcept {
    if(cap<=0 || !freq)return 0;
    const auto c=static_cast<std::uint64_t>(cap);
    return (freq+c-1)/c;
}

// On a running gate, 0 uses the same tick-only path as loading. Only a cold 0 leaves the hooks out.
struct Limit {
    int slots;
    std::uint64_t period;
    bool vsync;
};
constexpr Limit LimitFor(int cap,int refresh,std::uint64_t freq) noexcept {
    const int slots=cap==kRefresh ? kUnlimited : cap;
    return {slots,PresentPeriod(freq,slots),cap==kOff || cap==kRefresh || (cap>1 && refresh>1 && cap<=refresh)};
}

// The presentation slots. The loop's count of ticks (0x11DAE60) moves the game's last boundary on, so it is asked only
// once a frame is going to run: first the slot, then the count, and the frame steps whatever ticks the count gives (0 on
// a presentation frame). A step may so wait for the next slot, never more than one slot period; 0x11DAE60 counts from
// boundary to boundary, so the simulation keeps the game's 59.94 Hz over time whatever the slots are. A frame that runs
// takes the slot it came for (the slots keep their phase); one that comes more than a period late (a long frame, a load)
// starts them over from now instead of letting a burst through to catch up.
struct Gate {
    std::uint64_t next=0;   // QPC of the next slot
    bool armed=false;
};
// `cap` as FixCap gives it (not kOff: then the game's own loop runs; kRefresh is passed as kUnlimited, the sync interval
// paces it), `period` PresentPeriod(freq, cap).
constexpr bool Ready(Gate& g,std::uint64_t now,int cap,std::uint64_t period) noexcept {
    if(cap==kUnlimited)return true;
    const auto late=static_cast<std::int64_t>(now-g.next);
    if(g.armed && late<0)return false;
    g.next=(g.armed && late<static_cast<std::int64_t>(period) ? g.next : now)+period;
    g.armed=true;
    return true;
}

// How long the loop may wait before it asks again (a frame that was not ready): to the slot; 0 to ask at once.
constexpr std::uint64_t WaitCounts(const Gate& g,std::uint64_t now,int cap) noexcept {
    if(cap==kUnlimited || !g.armed)return 0;
    const auto toSlot=static_cast<std::int64_t>(g.next-now);
    return toSlot>0 ? static_cast<std::uint64_t>(toSlot) : 0;
}

// Loads (docs/re/unlimited-fps-re.md §4.1.1). The game's load count (0x2139AB0+0x34, `lock xadd` at 0x1133FC0) is above 0
// from a mission script's BeginLoading to its EndLoading; the game's own job thread (0x1133950) holds its queue while it
// is. A 0-tick frame then only renders the loading screen again (nothing to interpolate) and takes CPU and GPU from the
// load, so the gate keeps the game's own cadence: the frame counts its ticks first and runs only when it has some (the
// loop waits to the next tick boundary in between), every frame that runs steps. The count is not asked before the slot
// here as Ready has it, so nothing waits for a slot with ticks counted; and the slots are left disarmed, so the first
// frame after the load starts them over from now (no burst for the load's time).
constexpr bool Loading(std::int32_t count) noexcept { return count>0; }
// Whether a frame runs while loading, given the ticks the clock just counted.
constexpr bool LoadingRuns(Gate& g,std::uint64_t ticks) noexcept {
    g.armed=false;
    return ticks!=0;
}

// The phase a frame renders at, between the step before the last and the last (see the top): 1 on a frame that steps
// (its render comes before its steps), else the part of a tick since the last boundary, held to [0, 1].
inline float RenderAlpha(std::uint64_t ticksThisFrame,std::uint64_t now,std::uint64_t base,std::uint64_t last,
                         std::uint64_t tickPeriod) noexcept {
    if(ticksThisFrame || !tickPeriod)return 1.0f;
    const std::uint64_t since=now-base-last;
    if(since>=tickPeriod)return 1.0f;
    return static_cast<float>(static_cast<double>(since)/static_cast<double>(tickPeriod));
}

// Sustained-overload catch-up clamp (EDF.dll main loop 0x11A2EDA / 0x11A2F80: n = min(n, 3)):
// When a single simulation step persistently exceeds one tick period (16.683 ms), running 2-3 steps before
// rendering one frame can never catch up to 59.94 Hz: it locks onto 3 steps/frame, cutting displayed FPS by
// nearly 3x and tripling input latency while saving only a few percent of simspeed.
//
// Isolated transient spikes MUST still catch up so normal 60 Hz play and online clocks do not drift.
// NoteWork() records actual System::Update work duration (independent of VSync / frame-cap waits). We enter
// overloaded mode only when sustained overload is confirmed (either two consecutive stepped frames ran over
// budget, or two consecutive stepped frames arrived late with rawTicks >= 2), clamp ticks to 1 while overloaded,
// and exit cleanly on a 0-tick frame or kRecoverFastSteps consecutive fast 1-tick frames.
struct OverloadPace {
    static constexpr unsigned kRecoverFastSteps=8;
    unsigned slowStreak=0;
    unsigned lateStreak=0;
    unsigned fastStreak=0;
    bool overloaded=false;

    constexpr void Reset() noexcept {
        slowStreak=0;lateStreak=0;fastStreak=0;overloaded=false;
    }

    constexpr void NoteWork(std::uint64_t workCounts,std::uint32_t steppedTicks,std::uint64_t tickPeriod) noexcept {
        if(!steppedTicks || !tickPeriod)return;
        const std::uint64_t budget=tickPeriod*static_cast<std::uint64_t>(steppedTicks);
        if(workCounts>=budget) {
            if(slowStreak<1024u)++slowStreak;
            fastStreak=0;
        } else {
            slowStreak=0;
            if(overloaded) {
                // 15/16 hysteresis (~15.6 ms) avoids ping-pong right at the 16.68 ms tick boundary.
                if(workCounts*16u < budget*15u) {
                    if(++fastStreak>=kRecoverFastSteps) {
                        overloaded=false;
                        fastStreak=0;
                        lateStreak=0;
                    }
                } else {
                    fastStreak=0;
                }
            }
        }
    }

    constexpr std::uint32_t Apply(std::uint32_t rawTicks,bool enabled,std::uint32_t& clampedTicks) noexcept {
        clampedTicks=0;
        const std::uint32_t vanilla=rawTicks>3u ? 3u : rawTicks;
        if(!enabled) {
            Reset();
            return vanilla;
        }
        if(rawTicks==0u) {
            // Spare time before the next tick boundary -> not overloaded.
            Reset();
            return 0u;
        }
        if(rawTicks>=2u) {
            if(lateStreak<1024u)++lateStreak;
            fastStreak=0;
            if(lateStreak>=2u || slowStreak>=2u)overloaded=true;
        } else {
            lateStreak=0;
        }
        const std::uint32_t out=(overloaded && vanilla>1u) ? 1u : vanilla;
        clampedTicks=vanilla-out;
        return out;
    }
};

// A rigid world matrix in the game's row layout (the player camera's cam+0x220, docs/re/camera-re.md: rows right, up,
// forward, position; the fourth column copied through): interpolated by a shortest-arc slerp of the rotation and a
// straight line of the position. False (render the last step as it is) when either is not a rotation with a
// translation, when they are mirrored differently, or when the move between them is a cut (more than `maxMove` metres
// or `maxTurn` radians in one tick: a teleport, a camera switch), not motion.
struct Quat { double x,y,z,w; };

inline bool RotationOf(const float m[16],double sign,Quat& q) noexcept {
    double r[3][3];
    for(int i=0;i<3;++i)for(int j=0;j<3;++j)r[i][j]=static_cast<double>(m[i*4+j])*(i==2 ? sign : 1.0);
    // Row vectors: v' = v R. The quaternion of R^T (column convention) from the larger of trace and the diagonal.
    const double t=r[0][0]+r[1][1]+r[2][2];
    if(t>0.0) {
        const double s=std::sqrt(t+1.0)*2.0;
        q={(r[1][2]-r[2][1])/s,(r[2][0]-r[0][2])/s,(r[0][1]-r[1][0])/s,0.25*s};
    } else if(r[0][0]>r[1][1] && r[0][0]>r[2][2]) {
        const double s=std::sqrt(1.0+r[0][0]-r[1][1]-r[2][2])*2.0;
        q={0.25*s,(r[1][0]+r[0][1])/s,(r[2][0]+r[0][2])/s,(r[1][2]-r[2][1])/s};
    } else if(r[1][1]>r[2][2]) {
        const double s=std::sqrt(1.0+r[1][1]-r[0][0]-r[2][2])*2.0;
        q={(r[1][0]+r[0][1])/s,0.25*s,(r[2][1]+r[1][2])/s,(r[2][0]-r[0][2])/s};
    } else {
        const double s=std::sqrt(1.0+r[2][2]-r[0][0]-r[1][1])*2.0;
        q={(r[2][0]+r[0][2])/s,(r[2][1]+r[1][2])/s,0.25*s,(r[0][1]-r[1][0])/s};
    }
    const double n=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);
    if(!(n>0.0))return false;
    q={q.x/n,q.y/n,q.z/n,q.w/n};
    return true;
}

inline void RowsOf(const Quat& q,double sign,float out[16]) noexcept {
    const double xx=q.x*q.x,yy=q.y*q.y,zz=q.z*q.z,xy=q.x*q.y,xz=q.x*q.z,yz=q.y*q.z,wx=q.w*q.x,wy=q.w*q.y,wz=q.w*q.z;
    const double r[3][3]={{1-2*(yy+zz),2*(xy+wz),2*(xz-wy)},
                          {2*(xy-wz),1-2*(xx+zz),2*(yz+wx)},
                          {2*(xz+wy),2*(yz-wx),1-2*(xx+yy)}};
    for(int i=0;i<3;++i)for(int j=0;j<3;++j)out[i*4+j]=static_cast<float>(r[i][j]*(i==2 ? sign : 1.0));
}

// The determinant's sign when the upper 3x3 is orthonormal to `tolerance`, else 0.
inline double RigidSign(const float m[16],double tolerance=1e-3) noexcept {
    for(int i=0;i<16;++i)if(!std::isfinite(m[i]))return 0.0;
    for(int i=0;i<3;++i)for(int j=i;j<3;++j) {
        double d=0.0;
        for(int k=0;k<3;++k)d+=static_cast<double>(m[i*4+k])*m[j*4+k];
        if(std::fabs(d-(i==j ? 1.0 : 0.0))>tolerance)return 0.0;
    }
    const double det=m[0]*(static_cast<double>(m[5])*m[10]-static_cast<double>(m[6])*m[9])
                    -m[1]*(static_cast<double>(m[4])*m[10]-static_cast<double>(m[6])*m[8])
                    +m[2]*(static_cast<double>(m[4])*m[9]-static_cast<double>(m[5])*m[8]);
    return det>0.0 ? 1.0 : -1.0;
}

// On a high refresh display several presentation frames share the very same
// sample pair. Only alpha, the final rotation and the translation change.
struct RotationPair {
    Quat a,b;
    double sign,angle,sine;
};
inline bool PrepareRotation(const float previous[16],const float current[16],float maxMove,float maxTurn,
                            RotationPair& pair) noexcept {
    const double sp=RigidSign(previous),sc=RigidSign(current);
    if(sp==0.0 || sp!=sc)return false;
    Quat a{},b{};
    if(!RotationOf(previous,sp,a) || !RotationOf(current,sc,b))return false;
    double dot=a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w;
    if(dot<0.0){b={-b.x,-b.y,-b.z,-b.w};dot=-dot;}
    if(dot>1.0)dot=1.0;
    const double angle=std::acos(dot);
    double move2=0.0;
    for(int k=0;k<3;++k){const double d=static_cast<double>(current[12+k])-previous[12+k];move2+=d*d;}
    if(2.0*angle>maxTurn || move2>static_cast<double>(maxMove)*maxMove)return false;
    pair={a,b,sc,angle,dot>0.9995 ? 0.0 : std::sin(angle)};
    return true;
}
inline void BlendRotation(const RotationPair& pair,const float previous[16],const float current[16],
                          float alpha,float out[16]) noexcept {
    const Quat& a=pair.a;
    const Quat& b=pair.b;
    const double t=alpha;
    Quat q{};
    if(pair.sine==0.0) {   // nearly the same: a normalised straight line is exact enough and has no 0/0
        q={a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,a.z+(b.z-a.z)*t,a.w+(b.w-a.w)*t};
        const double n=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);
        q={q.x/n,q.y/n,q.z/n,q.w/n};
    } else {
        const double wa=std::sin((1.0-t)*pair.angle)/pair.sine,wb=std::sin(t*pair.angle)/pair.sine;
        q={a.x*wa+b.x*wb,a.y*wa+b.y*wb,a.z*wa+b.z*wb,a.w*wa+b.w*wb};
    }
    RowsOf(q,pair.sign,out);
    for(int k=0;k<3;++k)out[12+k]=static_cast<float>(previous[12+k]+(static_cast<double>(current[12+k])-previous[12+k])*t);
    out[3]=current[3];out[7]=current[7];out[11]=current[11];out[15]=current[15];
}
inline bool InterpolateRigid(const float previous[16],const float current[16],float alpha,float out[16],
                             float maxMove,float maxTurn) noexcept {
    RotationPair pair;
    if(!(alpha>=0.0f && alpha<=1.0f) || !PrepareRotation(previous,current,maxMove,maxTurn,pair))return false;
    BlendRotation(pair,previous,current,alpha,out);
    return true;
}

// Stage 4 (docs/re/unlimited-fps-re.md §4.3.3): a model's root bone is a world matrix whose three rows may share one length
// (a giant insect or a big mech is its kind's model drawn at a scale). Each row divided by the first row's length makes a
// rigid matrix, InterpolateRigid blends that, and the rows get the blend of the two lengths back. False as there, and
// when the rows' lengths differ (a squash, not one scale: RigidSign refuses it after the division) or one is 0.
inline bool UnitRows(const float m[16],float out[16],double& scale) noexcept {
    const double s=std::sqrt(static_cast<double>(m[0])*m[0]+static_cast<double>(m[1])*m[1]+static_cast<double>(m[2])*m[2]);
    if(!(s>1e-6) || !std::isfinite(s))return false;
    for(int i=0;i<16;++i)out[i]=m[i];
    for(int i=0;i<3;++i)for(int j=0;j<3;++j)out[i*4+j]=static_cast<float>(m[i*4+j]/s);
    scale=s;
    return true;
}
struct ScaledPair {RotationPair rotation;double from,to;};
inline bool PrepareScaled(const float previous[16],const float current[16],float maxMove,float maxTurn,
                          ScaledPair& pair) noexcept {
    float p[16],c[16];
    return UnitRows(previous,p,pair.from) && UnitRows(current,c,pair.to) && PrepareRotation(p,c,maxMove,maxTurn,pair.rotation);
}
inline void BlendScaled(const ScaledPair& pair,const float previous[16],const float current[16],float alpha,float out[16]) noexcept {
    BlendRotation(pair.rotation,previous,current,alpha,out);
    const double s=pair.from+(pair.to-pair.from)*static_cast<double>(alpha);
    for(int i=0;i<3;++i)for(int j=0;j<3;++j)out[i*4+j]=static_cast<float>(out[i*4+j]*s);
}
inline bool InterpolateScaled(const float previous[16],const float current[16],float alpha,float out[16],
                              float maxMove,float maxTurn) noexcept {
    ScaledPair pair;
    if(!(alpha>=0.0f && alpha<=1.0f) || !PrepareScaled(previous,current,maxMove,maxTurn,pair))return false;
    BlendScaled(pair,previous,current,alpha,out);
    return true;
}

// Why InterpolateRigid / InterpolateScaled refused a pair (the FRAMERATE log's summary): alpha out of [0, 1], not a
// rotation (a squash, a shear, NaN, beyond RigidSign's 1e-3), mirrored one way and not the other, a move or a turn over
// the cut; kNone when they take it.
enum class Refusal : int { kNone,kAlpha,kNotRigid,kMirrored,kMove,kTurn,kCount };
inline Refusal RigidRefusal(const float previous[16],const float current[16],float alpha,float maxMove,
                            float maxTurn) noexcept {
    if(!(alpha>=0.0f && alpha<=1.0f))return Refusal::kAlpha;
    const double sp=RigidSign(previous),sc=RigidSign(current);
    if(sp==0.0 || sc==0.0)return Refusal::kNotRigid;
    if(sp!=sc)return Refusal::kMirrored;
    Quat a{},b{};
    if(!RotationOf(previous,sp,a) || !RotationOf(current,sc,b))return Refusal::kNotRigid;
    double dot=std::fabs(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w);
    if(dot>1.0)dot=1.0;
    double move2=0.0;
    for(int k=0;k<3;++k){const double d=static_cast<double>(current[12+k])-previous[12+k];move2+=d*d;}
    if(move2>static_cast<double>(maxMove)*maxMove)return Refusal::kMove;
    if(2.0*std::acos(dot)>maxTurn)return Refusal::kTurn;
    return Refusal::kNone;
}
inline Refusal ScaledRefusal(const float previous[16],const float current[16],float alpha,float maxMove,
                             float maxTurn) noexcept {
    float p[16],c[16];
    double sp=0.0,sc=0.0;
    if(!UnitRows(previous,p,sp) || !UnitRows(current,c,sc))return Refusal::kNotRigid;
    return RigidRefusal(p,c,alpha,maxMove,maxTurn);
}

// Transform four columns together. Preserve all four products and their order,
// including the fourth column of non-affine matrices. Source may equal output.
inline void MulBonesTo(const float* bones,float* out,std::uint64_t count,const float d[16]) noexcept {
    if(!count)return;
    const __m128 a=_mm_loadu_ps(d),b=_mm_loadu_ps(d+4),c=_mm_loadu_ps(d+8),e=_mm_loadu_ps(d+12);
    for(std::uint64_t i=0;i<count*16;i+=4) {
        const __m128 v=_mm_loadu_ps(bones+i);
        const __m128 x=_mm_mul_ps(_mm_shuffle_ps(v,v,0x00),a);
        const __m128 y=_mm_mul_ps(_mm_shuffle_ps(v,v,0x55),b);
        const __m128 z=_mm_mul_ps(_mm_shuffle_ps(v,v,0xaa),c);
        const __m128 w=_mm_mul_ps(_mm_shuffle_ps(v,v,0xff),e);
        _mm_storeu_ps(out+i,_mm_add_ps(_mm_add_ps(_mm_add_ps(x,y),z),w));
    }
}
// Fused single-pass backup + transform: reads each bone row from `bones` once into SSE, stores
// the exact raw backup to `before` and the exact transformed pose to `after` before touching `bones`.
inline void BackupAndMulBones(const float* bones,float* before,float* after,std::uint64_t count,
                              const float d[16]) noexcept {
    if(!count)return;
    const __m128 a=_mm_loadu_ps(d),b=_mm_loadu_ps(d+4),c=_mm_loadu_ps(d+8),e=_mm_loadu_ps(d+12);
    for(std::uint64_t i=0;i<count*16;i+=4) {
        const __m128 v=_mm_loadu_ps(bones+i);
        _mm_storeu_ps(before+i,v);
        const __m128 x=_mm_mul_ps(_mm_shuffle_ps(v,v,0x00),a);
        const __m128 y=_mm_mul_ps(_mm_shuffle_ps(v,v,0x55),b);
        const __m128 z=_mm_mul_ps(_mm_shuffle_ps(v,v,0xaa),c);
        const __m128 w=_mm_mul_ps(_mm_shuffle_ps(v,v,0xff),e);
        _mm_storeu_ps(after+i,_mm_add_ps(_mm_add_ps(_mm_add_ps(x,y),z),w));
    }
}
inline void MulBones(float* bones,std::uint64_t count,const float d[16]) noexcept {
    MulBonesTo(bones,bones,count,d);
}
// A pose's contents in 64 bits (Fletcher over the 32-bit words: position matters, any rewrite of a bone changes it),
// what a frame wrote kept so the next one puts back only a pose nothing has written since.
inline std::uint64_t PoseSum(const float* bones,std::uint64_t count) noexcept {
    std::uint64_t a=1,b=0;
    const auto* const w=reinterpret_cast<const std::uint32_t*>(bones);
    for(std::uint64_t i=0;i<count*16;++i){a+=w[i];b+=a;}
    return (b<<32)^a^(b>>32);
}

}  // namespace crew::framerate
