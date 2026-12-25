// The Primer creatures' moving parts (primer.cpp PoseDragonfly / PoseCentipede; tools/primer_pose_sim.cpp runs the
// same code offline and tools/primer_pose_view.py renders what it writes). Both models are the plugin's own
// (pylib/dragonfly_model.py, pylib/centipede_model.py): their moving parts are bones under `body`, bound level,
// which the V506 animation leaves alone, so the plugin writes their local matrices (bone record +0x70, as the
// jets' elevons: docs/notes/mdb-format.md §3); the engine makes world = local x parent's world each frame.
// Dragonfly:
//   wings wing_fl / wing_fr / wing_bl / wing_br: about local z (their roots), + lifts a right wing's tip, so a left
//     one takes the opposite sign; the hind pair changes phase smoothly as the abdomen curls;
//   abdomen abd1 -> abd4 (a chain): about local x, - bends the tail down; armed it curls down under the body (each
//     segment kCurl), a stinger brought to bear: the warning before it fires.
// Centipede (one segment a creature, a chain of them one long centipede):
//   legs leg_l / leg_r: about local y (fore and aft), the two in opposition, a linked one a step behind the one
//     ahead (the wave down the chain); dead, also about local z: folded in under it, kicking ever weaker;
//   head / tail: shrunk to their joints (kHidden) when it is linked into a longer creature, so that one shows a
//     single head at its front and a single tail at its end. Split, they grow back (GrowScale: over kRegrowSec for
//     the head of the part behind, half that for the tail of the part ahead, ending with a small overshoot), and
//     while the head grows the headless one writhes (`writhe`: its legs faster and wider, stump and tail jerking);
//     dead, the head droops and the tail curls up;
//   gun / sting: aimed mounts (AimLocal) for its barbs and its stinger.
// Plain math, no game memory: header only, so the simulator compiles it unchanged.
#pragma once
#include <cmath>

namespace primer {
enum Axis { kAxisX, kAxisY, kAxisZ };
struct PoseBone { const wchar_t* name; Axis axis,axis2; };   // turned about axis, then axis2
constexpr float kPi=3.14159265f,kDeg=kPi/180.0f;

// local = R(axis, angle) x bind (row vectors, 4x4 row-major: rows right, up, forward, position), its three rows
// times `scale` (1: as is; kHidden: shrunk to its joint).
inline void TurnLocal(const float* bind,Axis axis,float angle,float* out,float scale=1.0f) {
    const float c=std::cos(angle),s=std::sin(angle);
    float r[9];
    if(axis==kAxisX){const float m[9]={1,0,0, 0,c,s, 0,-s,c};for(int i=0;i<9;++i)r[i]=m[i];}
    else if(axis==kAxisY){const float m[9]={c,0,-s, 0,1,0, s,0,c};for(int i=0;i<9;++i)r[i]=m[i];}
    else {const float m[9]={c,s,0, -s,c,0, 0,0,1};for(int i=0;i<9;++i)r[i]=m[i];}
    for(int row=0;row<3;++row)
        for(int col=0;col<4;++col)
            out[row*4+col]=(r[row*3]*bind[col]+r[row*3+1]*bind[4+col]+r[row*3+2]*bind[8+col])*scale;
    for(int col=0;col<4;++col)out[12+col]=bind[12+col];
}

// R(axis2, angle2) x R(axis, angle) x bind: turned about `axis`, then about `axis2` (its own, as turned), scaled.
inline void TurnLocal2(const float* bind,Axis axis,float angle,Axis axis2,float angle2,float* out,float scale=1.0f) {
    float once[16];
    TurnLocal(bind,axis,angle,once);
    TurnLocal(once,axis2,angle2,out,scale);
}

// The wing stroke comes from the thorax. Hind wings trail and the abdomen
// lifts to expose the two scale pouches during a pass.
inline constexpr PoseBone kMothBones[]={
    {L"wing_fl",kAxisZ,kAxisX},{L"wing_fr",kAxisZ,kAxisX},
    {L"wing_bl",kAxisZ,kAxisX},{L"wing_br",kAxisZ,kAxisX},
    {L"abd",kAxisX,kAxisX},{L"dust_l",kAxisX,kAxisZ},{L"dust_r",kAxisX,kAxisZ},
    {L"tip_fl",kAxisZ,kAxisX},{L"tip_fr",kAxisZ,kAxisX},
    {L"tip_bl",kAxisZ,kAxisX},{L"tip_br",kAxisZ,kAxisX},
    {L"rage_fl",kAxisZ,kAxisX},{L"rage_fr",kAxisZ,kAxisX},
    {L"rage_bl",kAxisZ,kAxisX},{L"rage_br",kAxisZ,kAxisX},
    {L"crown_l",kAxisZ,kAxisX},{L"crown_r",kAxisZ,kAxisX},{L"eclipse",kAxisY,kAxisX},
};
constexpr int kButterflyCount=static_cast<int>(sizeof(kMothBones)/sizeof(kMothBones[0]));
constexpr int kMothCount=kButterflyCount-7;
inline float MothRate(bool heavy) { return heavy ? 1.55f : 5.2f; }
inline void MothAngles(bool heavy,float phase,float open,float* a,float* b) {
    for(int i=0;i<4;++i) {
        const float t=phase-(i>=2 ? .53f : 0.0f);
        const float stroke=std::sin(t)*(heavy ? 34.0f : 27.0f)*(1.0f-.45f*open);
        a[i]=(i%2 ? 1.0f : -1.0f)*(10.0f+stroke+open*12.0f)*kDeg;
        b[i]=std::cos(t)*8.0f*kDeg;
        // Inertial bend opposes the root's angular velocity and relaxes at reversal.
        a[7+i]=(i%2 ? -1.f : 1.f)*std::cos(t-.22f)*(heavy ? 15.f : 11.f)*kDeg;
        b[7+i]=-std::sin(t)*5.f*kDeg;
    }
    a[4]=(open*14.0f-6.0f+3.0f*std::sin(phase-.8f))*kDeg;
    b[4]=0.0f;
    a[5]=a[6]=.5f*kPi;
    b[5]=b[6]=0.0f;
}

// The eclipse has its own slower beat. Integrate that frequency in
// MothFrame, so phase wrapping cannot introduce a partial-cycle jump.
inline float Bloom(float begin,float end,float t) {
    const float x=std::fmin(1.f,std::fmax(0.f,(t-begin)/(end-begin)));
    return x*x*(3.f-2.f*x);
}
inline void ButterflyPose(float phase,float t,float* a,float* b,float* scale) {
    const float fold=Bloom(0.f,.48f,t);
    for(int i=0;i<4;++i) {
        const float w=phase-(i>=2 ? .55f : 0.f);
        const float beat=(i>=2 ? .08f : .21f)+(i>=2 ? .48f : .62f)*std::sin(w);
        a[i]=(i%2 ? 1.f : -1.f)*(beat*(1.f-fold)+1.47f*fold);
        b[i]=.16f*std::cos(w);
        scale[i]=1.f-.996f*Bloom(.28f,.57f,t);
    }
    constexpr float start[]={.18f,.30f,.45f},end[]={.82f,.92f,1.f};
    constexpr float lag[]={0.f,.72f,1.38f},amp[]={.32f,.26f,.18f};
    constexpr float lift[]={.26f,.06f,.57f},twist[]={.24f,.20f,.14f};
    for(int layer=0;layer<3;++layer) {
        const float u=Bloom(start[layer],end[layer],t),w=phase-lag[layer];
        // Compress the downstroke into a short snap and hold the crest.
        const float snap=w+.72f*std::sin(w)+.12f*std::sin(3.f*w);
        const float wave=std::sin(snap)+.29f*std::sin(3.f*snap);
        const float kick=.24f*u*std::sin(5.f*w+.4f)*std::pow(.5f+.5f*std::cos(w),4.f);
        const int i=kMothCount+2*layer;
        a[i+1]=1.44f*(1.f-u)+u*(lift[layer]+amp[layer]*wave);
        a[i]=-a[i+1]+kick+.12f*u*std::sin(2.f*w);
        a[i+1]+=kick;
        b[i]=twist[layer]*u*std::cos(snap)-kick;
        b[i+1]=twist[layer]*u*std::cos(snap+.36f)+kick;
        scale[i]=scale[i+1]=.004f+.996f*u*(1.12f-.12f*u);
    }
    scale[kButterflyCount-1]=.004f+.996f*Bloom(.14f,.67f,t);
    a[kButterflyCount-1]=phase;
}

// --- The dragonfly ---
inline constexpr PoseBone kDragonflyBones[]={
    {L"wing_fl",kAxisZ,kAxisZ},{L"wing_fr",kAxisZ,kAxisZ},{L"wing_bl",kAxisZ,kAxisZ},{L"wing_br",kAxisZ,kAxisZ},
    {L"grip_l",kAxisZ,kAxisX},{L"grip_r",kAxisZ,kAxisX},
    {L"abd1",kAxisX,kAxisX},{L"abd2",kAxisX,kAxisX},{L"abd3",kAxisX,kAxisX},{L"abd4",kAxisX,kAxisX},
    {L"tip_fl",kAxisZ,kAxisX},{L"tip_fr",kAxisZ,kAxisX},
    {L"tip_bl",kAxisZ,kAxisX},{L"tip_br",kAxisZ,kAxisX},
};
constexpr int kDragonflyBoneCount=static_cast<int>(sizeof(kDragonflyBones)/sizeof(kDragonflyBones[0]));
enum DragonflyBone { kWingFL, kWingFR, kWingBL, kWingBR, kGripL, kGripR, kAbd1 };
// Wings: kBeatHz a second (a real one's 30 would alias at 60 frames), kBeatAmp deg each way about kWingRest up;
// armed (hovering at its target) kArmHz, kArmAmp.
constexpr float kWingRest=4.0f,kBeatHz=6.0f,kBeatAmp=30.0f,kArmHz=9.0f,kArmAmp=22.0f;
// Abdomen: a sway of kSway deg per segment at kSwayHz (a wave down the tail), plus the curl (0..1) kCurl deg per
// segment. The curl and the spreading forelegs telegraph the dive.
constexpr float kSway=3.0f,kSwayHz=0.7f,kCurl=-18.0f,kCurlRate=1.6f,kCurlFire=0.85f;

struct DragonflyInput { float t; bool arm; };   // seconds of game time; whether it is preparing a grab

inline float CurlStep(float curl,const DragonflyInput& in,float dt) {
    const float want=in.arm ? 1.0f : 0.0f,step=kCurlRate*dt;
    return curl+(want-curl>step ? step : want-curl<-step ? -step : want-curl);
}

// Integrate the wingbeat so changing speed cannot jump to another point in the stroke.
inline float BeatStep(float phase,float curl,float dt) {
    return std::fmod(phase+2.0f*kPi*(kBeatHz+(kArmHz-kBeatHz)*curl)*dt,2.0f*kPi);
}

inline void DragonflyAngles(const DragonflyInput& in,float curl,float phase,float* out) {
    const float two=2.0f*kPi;
    const float amp=kBeatAmp+(kArmAmp-kBeatAmp)*curl;
    const float fore=kWingRest+amp*std::sin(phase);
    const float hind=kWingRest+amp*std::sin(phase+kPi*(.82f-.24f*curl));
    out[kWingFR]=fore*kDeg;out[kWingFL]=-fore*kDeg;
    out[kWingBR]=hind*kDeg;out[kWingBL]=-hind*kDeg;
    for(int i=0;i<4;++i) {
        const float delay=i<2 ? 0.f : kPi*(.82f-.24f*curl);
        out[kAbd1+4+i]=(i%2 ? -1.f : 1.f)*std::cos(phase+delay-.2f)*amp*.33f*kDeg;
    }
    out[kGripL]=(.34f-.78f*curl);
    out[kGripR]=-out[kGripL];
    for(int s=0;s<4;++s)out[kAbd1+s]=(kSway*std::sin(two*kSwayHz*in.t-0.6f*static_cast<float>(s))+kCurl*curl)*kDeg;
}

// --- The centipede ---
// One segment a creature (pylib/centipede_model.py): its pair of legs, its head and tail (shown only at the chain's
// ends), the dorsal barbs' mount `gun` and the tail's stinger `sting` (aimed: AimLocal, primer.cpp).
inline constexpr PoseBone kCentipedeBones[]={
    {L"leg_l",kAxisY,kAxisZ},{L"leg_r",kAxisY,kAxisZ},{L"head",kAxisX,kAxisX},{L"tail",kAxisX,kAxisX},
};
constexpr int kCentipedeBoneCount=static_cast<int>(sizeof(kCentipedeBones)/sizeof(kCentipedeBones[0]));
enum CentipedeBone { kLegL, kLegR, kHead, kTail };
// Legs: kStride m a step (its frequency is speed / kStride, kStepMin..kStepMax Hz), kLegSwing deg each way on the
// ground, kLegAir in the air at kAirStepHz. A linked one steps kChainLag of a step behind the one ahead of it
// (primer.cpp): the wave that runs down a centipede's legs runs down the chain.
constexpr float kStride=2.2f,kStepMin=0.8f,kStepMax=4.0f,kLegSwing=24.0f,kLegAir=12.0f,kAirStepHz=1.3f,kChainLag=0.18f;
constexpr float kHidden=0.02f;   // a hidden head / tail's scale
// s a split's new front takes to grow its head back (primer.cpp holds it out of the fight meanwhile); its new
// tail's at the other side, kTailRegrowShare of that. Writhing, the legs' swing is (1 + kWritheLegs x writhe) times
// as wide and kWritheStep times as quick at most, the head stump and the tail jerk kWritheJerk deg.
constexpr float kRegrowSec=2.5f,kTailRegrowShare=0.5f,kWritheLegs=1.5f,kWritheStep=3.0f,kWritheJerk=18.0f;
// Dead (`dead` 0..1 over kDeathCurlSec): the legs fold in under it kDeathLegs deg and kick, ever weaker
// (kDeathKick deg at kDeathKickHz, gone by kDeathKickSec); the head droops kDeathHead deg, the tail curls up
// kDeathTail deg: a dead insect's curl, as the wreck falls.
constexpr float kDeathCurlSec=0.6f,kDeathLegs=70.0f,kDeathKick=25.0f,kDeathKickHz=5.0f,kDeathKickSec=3.0f,
                kDeathHead=30.0f,kDeathTail=50.0f;

// A head's / tail's scale grown `grown` (0: hidden, 1: whole) of the way back: an ease-out that overshoots ~10%
// before it settles (the part pops out of the joint).
inline float GrowScale(float grown) {
    const float g=grown<0.0f ? 0.0f : grown>1.0f ? 1.0f : grown,u=g-1.0f;
    const float e=1.0f+2.70158f*u*u*u+1.70158f*u*u;   // back-out easing
    return kHidden+(1.0f-kHidden)*e;
}

// Seconds of game time; m/s it moves; in the air; how much of its head and of its tail shows (0: hidden behind
// another / before one, 1: whole; between: growing back, GrowScale); how hard it writhes (0..1: a split's headless
// part while its head grows); seconds since it died (<0: alive).
struct CentipedeInput { float t,speed; bool flying; float head,tail,writhe,dead; };

// Each part's angle (rad: about its axis, then its axis2) and scale, kCentipedeBones order; `phase`: the legs' step
// phase (rad), stepped by CentipedeStep so its frequency can change without a jump.
inline void CentipedeAngles(const CentipedeInput& in,float phase,float* angle,float* angle2,float* scale) {
    const float two=2.0f*kPi;
    for(int i=0;i<kCentipedeBoneCount;++i){angle[i]=0.0f;angle2[i]=0.0f;scale[i]=1.0f;}
    scale[kHead]=in.head>=1.0f ? 1.0f : GrowScale(in.head);
    scale[kTail]=in.tail>=1.0f ? 1.0f : GrowScale(in.tail);
    if(in.dead>=0.0f) {
        const float curl=in.dead>=kDeathCurlSec ? 1.0f : in.dead/kDeathCurlSec;
        const float fade=in.dead>=kDeathKickSec ? 0.0f : 1.0f-in.dead/kDeathKickSec;
        const float kick=kDeathKick*fade*std::sin(two*kDeathKickHz*in.t);
        angle[kLegL]=kick*kDeg;angle[kLegR]=-kick*kDeg;
        angle2[kLegL]=kDeathLegs*curl*kDeg;angle2[kLegR]=-kDeathLegs*curl*kDeg;   // tips down and in, under it
        angle[kHead]=kDeathHead*curl*kDeg;
        angle[kTail]=kDeathTail*curl*kDeg;
        return;
    }
    const float swing=(in.flying ? kLegAir : kLegSwing)*(1.0f+kWritheLegs*in.writhe);
    // Opposite hip offsets already reverse the fore/aft motion of the same Y rotation.
    // Lift only the foot returning forward. In flight both legs sweep back.
    const float stride=in.flying || in.writhe>0.0f || in.speed>=3.0f ? 1.0f : in.speed/3.0f;
    const float sweep=swing*stride*std::sin(phase)*kDeg;
    const float trail=in.flying ? 23.0f*kDeg : 0.0f;
    angle[kLegL]=sweep-trail;
    angle[kLegR]=sweep+trail;
    const float lift=std::cos(phase)*stride;
    const float raise=(in.flying ? 4.0f : 11.0f)*kDeg*lift*lift;
    angle2[kLegL]=lift>0.0f ? -raise : 0.0f;
    angle2[kLegR]=lift<0.0f ? raise : 0.0f;
    if(in.writhe>0.0f) {
        const float jerk=kWritheJerk*in.writhe;
        angle[kHead]=jerk*std::sin(two*3.1f*in.t)*kDeg;
        angle[kTail]=jerk*std::sin(two*2.3f*in.t+1.0f)*kDeg;
    }
}

// The legs' phase after `dt` s at `in`'s speed.
inline float CentipedeStep(float phase,const CentipedeInput& in,float dt) {
    float hz=in.flying ? kAirStepHz : in.speed/kStride;
    hz=hz<kStepMin ? kStepMin : hz>kStepMax ? kStepMax : hz;
    hz*=1.0f+(kWritheStep-1.0f)*in.writhe;
    phase+=2.0f*kPi*hz*dt;
    return phase>200.0f*kPi ? phase-200.0f*kPi : phase;
}

// `bind` turned to point its forward (+z) along `dir` (its parent's frame), its up as near the parent's up as that
// allows; its position kept. An aimed mount: the gun's muzzles hang on it, so the barrel goes where it points.
inline void AimLocal(const float* bind,const float* dir,float* out) {
    float f[3]={dir[0],dir[1],dir[2]};
    float l=std::sqrt(f[0]*f[0]+f[1]*f[1]+f[2]*f[2]);
    if(!(l>1e-4f)){f[0]=0.0f;f[1]=0.0f;f[2]=1.0f;l=1.0f;}
    for(float& c:f)c/=l;
    float r[3]={f[2],0.0f,-f[0]};   // up x forward with up = +y
    l=std::sqrt(r[0]*r[0]+r[2]*r[2]);
    if(l<1e-4f){r[0]=1.0f;r[2]=0.0f;l=1.0f;}   // straight up or down: any right
    r[0]/=l;r[2]/=l;
    const float u[3]={f[1]*r[2]-f[2]*r[1],f[2]*r[0]-f[0]*r[2],f[0]*r[1]-f[1]*r[0]};
    const float rows[3][3]={{r[0],r[1],r[2]},{u[0],u[1],u[2]},{f[0],f[1],f[2]}};
    for(int row=0;row<3;++row){for(int c=0;c<3;++c)out[row*4+c]=rows[row][c];out[row*4+3]=0.0f;}
    for(int c=0;c<4;++c)out[12+c]=bind[12+c];
}

// The elevation (rad) that lobs a round of `speed` m/s falling at `g` m/s^2 onto a point `across` m away and `up` m
// higher: prefer the high arc (a mortar's: over cover), or the low arc when only it fits the mount's `most` angle.
// A clamped angle is not a trajectory to the target. False when neither solution is within reach and the limit.
inline bool LobElevation(float across,float up,float speed,float g,float most,float* out) {
    const double v2=static_cast<double>(speed)*speed,disc=v2*v2-g*(static_cast<double>(g)*across*across+2.0*up*v2);
    if(disc<0.0f || across<1.0f)return false;
    const double root=std::sqrt(disc),den=static_cast<double>(g)*across;
    double angle=std::atan2(v2+root,den);
    if(angle>most)angle=std::atan2(v2-root,den);
    if(angle>most)return false;
    *out=static_cast<float>(angle);
    return true;
}

// Where a hit's splash of blood comes out of an insect at `pos` and which way (`at` holds the hit's point; a unit `out`).
// A blast's damage message gives the blast's centre, sometimes the player's own muzzle: a point farther off than the
// insect's reach `span` (or not a number) is not on it, and the splash rises from its body. Returns its share of size:
// the splash is metres wide, so it fades out over the last 17..5 m to `eye` (null: nobody looks).
inline float Splash(const float* pos,float span,const float* eye,float* at,float* out) {
    float l=0.0f;
    for(int i=0;i<3;++i){out[i]=at[i]-pos[i];l+=out[i]*out[i];}
    if(!(l<=span*span)) {
        for(int i=0;i<3;++i)at[i]=pos[i];
        l=0.0f;
    }
    l=std::sqrt(l);
    for(int i=0;i<3;++i)out[i]=l>1e-4f ? out[i]/l : i==1 ? 1.0f : 0.0f;
    if(!eye)return 1.0f;
    const float x=at[0]-eye[0],y=at[1]-eye[1],z=at[2]-eye[2];
    const float share=(std::sqrt(x*x+y*y+z*z)-5.0f)/12.0f;
    return share<0.0f ? 0.0f : share>1.0f ? 1.0f : share;
}
}  // namespace primer
