// The black hole call (EDF6VC_CALL_BLACKHOLE, the map's bar: airstrike.cpp SupportStrikeAt): a black core opens over the
// target, pulls the caller's enemies within blackhole::kReach toward it for 9 s, crushes what is in its core, collapses and
// flings it all outward with a great blast. The look is the one described for Small Magic's 「Singularity」 (a black core, a
// tilted spinning accretion disc, streaks drawn in, a summoning circle, a collapse flash); none of that mod's code or files
// is used: the core, disc, circles, streaks and flashes are gpufx shapes (gpufx/gpufx_shapes.h), the sounds stock cues,
// the blasts stock GrenadeBullet01 rounds (edf41classes.h Blast).
// The show is a function of its frame and seed (blackhole_plan.h): every machine plays it itself from one message
// (blackhole_net_protocol.h: start, keep, end). What moves and hurts is the caller's machine's alone: its pulls and the
// fling go through gravity::net::Radial (every peer's copies moved the same, the damage of what they hit dealt here), its
// crushes and the burst are Blast rounds of the caller (its team, its kills; a peer draws a stock explosion where they
// go off, for the looks). Game thread only (BlackholeTick: SharedFrameTick).
#include "blackhole_net.h"
#include "blackhole_net_protocol.h"
#include "blackhole_plan.h"
#include "command_identity.h"
#include "edf41classes.h"
#include "gpufx/gpufx_shapes.h"
#include "gravity_net.h"
#include "heli.h"          // MapRay
#include "ground_snap.h"
#include "memory.h"
#include "objref.h"
#include "plugin_log.h"
#include "plugin_net.h"
#include "scene.h"
#include "strikes.h"
#include "streamworld.h"
#include "support_warning.h"
#include "origin_shift.h"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace crew {

namespace {
using namespace blackhole;
namespace sh=gpufx::shapes;
constexpr float kUp[3]={0.0f,1.0f,0.0f};
constexpr float kCrushBlast=10.0f;   // m: each crush blast's radius (round the core: its sphere reaches the ground under it)
constexpr int kCrushBlasts=2;        // blasts a crush, at seeded points in the core
constexpr float kTail=6.0f;          // frames a streak's tail lags its head

struct Show {
    bool on=false;
    bool remote=false;       // another machine's player's call
    Key key{};
    WeakRef caller{};        // held weakly (ultimate.cpp's way): gone, no more pulls or blasts, the looks play out
    const unsigned char* by=nullptr;
    bool live=false;
    unsigned char callerRef[32]{};
    int callerSlot=-1;
    float at[3]{};           // the target on the ground
    float core[3]{};         // the core: kHover over it
    float normal[3]{0.0f,1.0f,0.0f};   // the accretion disc's
    float damage=0.0f;
    std::uint64_t seed=0;
    ULONGLONG start=0;       // GameFrame() at frame 0
    int done=-1,seekTo=-1,sought=-1;
    sh::Handle hole=0,ring=0,circle=0,speck=0;
    sh::Handle streak[kStreakLife][kStreaks]{};
    int streakBorn[kStreakLife]{};
    bool burstDone=false;
    ULONGLONG keptAt=0;
    int pulses=0,moved=0,crushes=0,blastsLost=0;
};
Show shows[kMaxShows];
// The room's origin moved: the positions kept here over a frame move with it.
OriginShiftHook originShift([](const float* off) noexcept {
    for(Show& s:shows)if(s.on){AddOffset(s.at,off);AddOffset(s.core,off);}
});
Table table;
std::uint32_t origin=0,serial=0;
bool shapesMissing=false;    // a shape not made (the GpuFx module off): said once a mission

void Said(sh::Handle h,const char* what) noexcept {
    if(h || shapesMissing)return;
    shapesMissing=true;
    Log("BLACKHOLE the %s shape was not made (GpuFx off: its module is not on): the black hole plays without its drawing",what);
}

// ---- the sounds: stock cues of the always-loaded TIKYUUX_SE.ACB (edf41classes.h PlayCue) ----
void Cue(const wchar_t* cue,const float* pos,float volume,float pitch) noexcept {
    edf41c::SeParams sp{};
    sp.volume=volume;sp.pitch=pitch;sp.inner=60.0f;sp.reference=700.0f;sp.cull=20.0f;
    edf41c::PlayCue(cue,pos,nullptr,sp);
}

float GroundAt(float x,float y,float z) noexcept { return groundsnap::Height(x,y,z,400.0f,400.0f,&MapFixedRay); }

// ---- the drawing (gpufx shapes) ----
void Drop(sh::Handle& h,bool now=false) noexcept {
    if(!h)return;
    if(now)sh::Kill(h);else sh::Release(h);
    h=0;
}
void DropStreaks(Show& s) noexcept {
    for(int r=0;r<kStreakLife;++r) {
        for(sh::Handle& h:s.streak[r])Drop(h,true);
        s.streakBorn[r]=-1;
    }
}
void DropShapes(Show& s) noexcept {
    Drop(s.hole);Drop(s.ring);Drop(s.circle);Drop(s.speck);
    DropStreaks(s);
}
float Sec(int frames) noexcept { return static_cast<float>(frames)/kFps; }

// What lasts at frame `f`, made when missing (a seek lands anywhere): the summoning circle to the burst, the core and its
// disc ring to the collapse, the collapsing speck in the collapse.
void Lasting(Show& s,int f) noexcept {
    if(f<kBurstAt && !s.circle) {
        sh::RuneDisc d;
        std::memcpy(d.center,s.at,12);d.center[1]+=0.3f;
        d.radius=kCircleRadius;d.lineWidth=0.006f;
        d.color[0]=0.55f;d.color[1]=0.2f;d.color[2]=1.0f;
        d.core[0]=0.9f;d.core[1]=0.75f;d.core[2]=1.0f;
        d.intensity=5.0f;d.spin=-0.35f;d.revealTime=f<kOpenEnd ? 1.2f : 0.0f;
        d.seed=static_cast<std::uint32_t>(s.seed)|1u;d.soft=0.5f;
        d.env=sh::Envelope{sh::kForever,f<kOpenEnd ? 0.4f : 0.05f,1.8f};
        s.circle=sh::Spawn(d);Said(s.circle,"summoning circle");
    }
    if(f>=kBurstAt)Drop(s.circle);
    if(f<kPullEnd && !s.hole) {
        sh::DarkCore d;
        std::memcpy(d.center,s.core,12);
        d.radius=kCoreLook;d.lensRadius=3.2f;d.lensStrength=1.4f;
        std::memcpy(d.diskNormal,s.normal,12);
        d.diskInner=1.4f;d.diskOuter=kDiskOuter/kCoreLook;
        d.diskColor[0]=1.0f;d.diskColor[1]=0.42f;d.diskColor[2]=0.12f;
        d.diskCore[0]=1.0f;d.diskCore[1]=0.88f;d.diskCore[2]=0.7f;
        d.intensity=6.0f;d.spin=2.2f;
        d.rimColor[0]=1.0f;d.rimColor[1]=0.65f;d.rimColor[2]=0.35f;
        d.glowRadius=6.0f;d.glowColor[0]=0.55f;d.glowColor[1]=0.2f;d.glowColor[2]=0.95f;d.glowIntensity=0.8f;
        d.soft=1.5f;
        d.env=sh::Envelope{sh::kForever,f<kOpenEnd ? Sec(kOpenEnd-f) : 0.05f,Sec(kBurstAt-kPullEnd)};
        s.hole=sh::Spawn(d);Said(s.hole,"dark core");
        sh::RuneDisc r;   // a ring of runes in the disc's plane, round the disc
        std::memcpy(r.center,s.core,12);std::memcpy(r.normal,s.normal,12);
        r.radius=kDiskOuter*1.35f;r.lineWidth=0.005f;
        r.color[0]=0.75f;r.color[1]=0.3f;r.color[2]=1.0f;
        r.intensity=3.5f;r.spin=0.9f;r.revealTime=f<kOpenEnd ? 1.0f : 0.0f;r.seed=static_cast<std::uint32_t>(s.seed>>32)|1u;r.soft=1.0f;
        r.env=sh::Envelope{sh::kForever,f<kOpenEnd ? Sec(kOpenEnd-f) : 0.05f,Sec(kBurstAt-kPullEnd)};
        s.ring=sh::Spawn(r);Said(s.ring,"rune ring");
    }
    if(f>=kPullEnd){Drop(s.hole);Drop(s.ring);}
    if(f>=kPullEnd && f<kBurstAt && !s.speck) {
        sh::DarkCore d;   // the collapse: a small core, its rim white hot, gone at the burst
        std::memcpy(d.center,s.core,12);
        d.radius=kCoreLook*0.3f;d.lensRadius=4.0f;d.lensStrength=2.0f;d.diskOuter=0.0f;
        d.rimColor[0]=1.0f;d.rimColor[1]=0.95f;d.rimColor[2]=1.0f;d.intensity=12.0f;
        d.glowRadius=9.0f;d.glowColor[0]=0.8f;d.glowColor[1]=0.5f;d.glowColor[2]=1.0f;d.glowIntensity=2.5f;
        d.env=sh::Envelope{Sec(kBurstAt-f),0.08f,0.05f};
        s.speck=sh::Spawn(d);Said(s.speck,"collapse");
    }
    if(f>=kBurstAt)s.speck=0;   // its life ended there
}

// The streaks drawn into the core: kStreaks born a frame (StreaksAt), each flying in over kStreakLife frames, a capsule
// from its tail to its head; a dark mote at the head of every third (stock particles: the debris drawn in).
void StreaksFrame(Show& s,int f) noexcept {
    const int row=f%kStreakLife;
    if(s.streakBorn[row]>=0){for(sh::Handle& h:s.streak[row])Drop(h,true);s.streakBorn[row]=-1;}
    if(StreaksAt(f)) {
        for(int j=0;j<kStreaks;++j) {
            const Streak k=StreakBorn(s.seed,f,j);
            sh::Beam b;
            for(int c=0;c<3;++c){b.from[c]=s.core[c]+k.from[c];b.to[c]=s.core[c]+k.from[c]*0.98f;}
            b.radius=k.width;b.coreWidth=0.35f;
            const bool hot=(j&1)!=0;
            b.color[0]=hot ? 1.0f : 0.6f;b.color[1]=hot ? 0.5f : 0.25f;b.color[2]=hot ? 0.2f : 1.0f;
            b.intensity=4.0f;b.flicker=0.1f;b.farFade=0.0f;b.seed=static_cast<std::uint32_t>(f*kStreaks+j)|1u;b.soft=0.3f;
            b.env=sh::Envelope{Sec(kStreakLife),0.1f,0.15f};
            s.streak[row][j]=sh::Spawn(b);
        }
        s.streakBorn[row]=f;
    }
    static const float kMote[4]={0.25f,0.08f,0.4f,1.0f};
    for(int r=0;r<kStreakLife;++r) {
        const int born=s.streakBorn[r];
        if(born<0)continue;
        const int age=f-born;
        const float head=1.0f-StreakAlong(age),tail=1.0f-StreakAlong(age-static_cast<int>(kTail));
        for(int j=0;j<kStreaks;++j) {
            if(!s.streak[r][j])continue;
            const Streak k=StreakBorn(s.seed,born,j);
            float a[3],b[3];
            for(int c=0;c<3;++c){a[c]=s.core[c]+k.from[c]*tail;b[c]=s.core[c]+k.from[c]*head;}
            if(!sh::SetBeam(s.streak[r][j],a,b))s.streak[r][j]=0;
            if(j%3==0)edf41c::Particle(b,3,1.6f*k.width+0.8f,kMote,L"Particle3_k.dds");
        }
    }
}

// ---- what moves and hurts: the caller's machine's ----
bool Acts(const Show& s) noexcept { return !s.remote && s.live && s.by; }
void Pull(Show& s,int f) noexcept {
    if(!Acts(s))return;
    s.moved+=gravity::net::Radial(s.core,kReach,PullSpeed(f),s.by,1.0f,kPulls);   // its caller live (CheckCaller, this frame)
    ++s.pulses;
}
// Crush `f`'s blast points: kCrushBlasts in the core's lower part (the frame's own seeded stream), the same on every machine.
void CrushPoint(const Show& s,int f,int b,float* p) noexcept {
    Rng r=FrameRng(s.seed^0xC0A5C0A5ull,f*kCrushBlasts+b);
    const float a=6.2831853f*r.Unit(),d=kCore*0.6f*std::sqrt(r.Unit()),y=kCore*0.6f*(0.3f-1.3f*r.Unit());
    p[0]=s.core[0]+d*std::cos(a);p[1]=s.core[1]+y;p[2]=s.core[2]+d*std::sin(a);
}
void Crush(Show& s,int f) noexcept {
    ++s.crushes;
    const float each=CrushDamage(s.damage)/static_cast<float>(kCrushBlasts);
    for(int b=0;b<kCrushBlasts;++b) {
        float p[3];CrushPoint(s,f,b,p);
        bool fired=false;
        if(Acts(s)) {
            fired=edf41c::Blast(const_cast<unsigned char*>(s.by),p,kCrushBlast,each);
            if(!fired)++s.blastsLost;
        }
        if(!fired)edf41c::Explosion(p,kUp,kCrushBlast*0.5f);   // a peer's (or a caller gone): the looks alone
    }
    static const float kViolet[3]={0.7f,0.3f,1.0f};
    edf41c::StencilLight(s.core,kViolet,60.0f,12);
    if((s.crushes&1)!=0)Cue(L"common_damages_impactWD_ThunderCluster",s.core,0.8f,0.55f);
}
void BurstDamage(Show& s) noexcept {
    if(s.burstDone)return;
    s.burstDone=true;
    if(!Acts(s)) {
        if(!s.remote)return;
        edf41c::Explosion(s.core,kUp,kBurstRadius*0.5f);
        return;
    }
    s.moved+=gravity::net::Radial(s.core,kFlingReach,kFlingSpeed,s.by,1.0f,kPulls);
    const bool fired=edf41c::Blast(const_cast<unsigned char*>(s.by),s.core,kBurstRadius,blackhole::BurstDamage(s.damage));
    if(!fired){++s.blastsLost;edf41c::Explosion(s.core,kUp,kBurstRadius*0.5f);}
}
// The burst's looks, every machine: the flash, the scorch under it, the light, the sounds, the shake.
void BurstLooks(Show& s) noexcept {
    sh::GlowSphere g;
    std::memcpy(g.center,s.core,12);
    g.radius=kBurstRadius*0.8f;g.color[0]=0.75f;g.color[1]=0.45f;g.color[2]=1.0f;g.intensity=9.0f;g.hardness=0.55f;g.soft=2.0f;
    g.env=sh::Envelope{1.6f,0.03f,1.3f};
    Said(sh::Spawn(g),"burst flash");
    sh::GlowSphere w=g;   // the white heart of it, shorter
    w.radius=kBurstRadius*0.35f;w.color[0]=w.color[1]=w.color[2]=1.0f;w.intensity=16.0f;w.hardness=0.8f;w.env=sh::Envelope{0.6f,0.02f,0.5f};
    sh::Spawn(w);
    sh::GroundCrack c;
    std::memcpy(c.center,s.at,12);
    c.radius=kBurstRadius*0.8f;c.thickness=4.0f;c.cells=7.0f;
    c.color[0]=0.6f;c.color[1]=0.25f;c.color[2]=1.0f;c.intensity=5.0f;c.glowLife=3.0f;c.scorch=0.8f;
    c.seed=static_cast<std::uint32_t>(s.seed>>17)|1u;c.env=sh::Envelope{10.0f,0.05f,3.0f};
    sh::Spawn(c);
    static const float kWhite[3]={0.9f,0.8f,1.0f};
    edf41c::StencilLight(s.core,kWhite,220.0f,45);
    edf41c::Quake(s.core,2.2f,kReach*6.0f);
    Cue(L"common_damages_kuubakuGenocideBlaster",s.core,1.0f,0.8f);
    Cue(L"vhc_common_explode2_XL",s.core,1.0f,0.7f);
    Cue(L"common_damages_explode_LL",s.core,1.0f,0.6f);
}

// The frame's events (not on the frame a seek lands on, the open's and collapse's sounds: they were before it).
void Events(Show& s,int f) noexcept {
    const bool fresh=f!=s.sought;
    if(f==0 && fresh) {
        Cue(L"weapon_gimmick_Engineer_genocide_open",s.core,1.0f,0.55f);
        edf41c::Quake(s.at,0.4f,kReach*3.0f);
    }
    if(f==kOpenEnd && fresh)Cue(L"weapon_fencer_HM_gimmick_genocideExtend",s.core,1.0f,0.6f);
    if(f>=kOpenEnd && f<kPullEnd && (f-kOpenEnd)%120==0)Cue(L"weapon_Fencer_HM_chargeLv3",s.core,0.9f,0.45f);   // the hum
    if(f>=kOpenEnd && f<kBurstAt && (f-kOpenEnd)%45==0)edf41c::Quake(s.at,0.25f+0.4f*CoreScale(f),kReach*3.0f);
    if(PulseAt(f))Pull(s,f);
    if(CrushAt(f))Crush(s,f);
    if(f==kPullEnd && fresh) {
        Cue(L"weapon_fencer_HM_gimmick_genocideExtend",s.core,1.0f,0.4f);
        static const float kHot[3]={1.0f,0.85f,1.0f};
        edf41c::StencilLight(s.core,kHot,90.0f,36);
    }
    if(f==kBurstAt) {
        DropStreaks(s);   // flung out with the rest
        BurstDamage(s);
        BurstLooks(s);
    }
}

void Play(Show& s,int f) noexcept {
    s.done=f;
    Lasting(s,f);
    if(f<kAfterEnd) {
        Events(s,f);
        StreaksFrame(s,f);
    }
}
// Seek to `frame`: the streaks of the frames before it dropped, its lasting state made (Play: Lasting), the frames between
// never played (their pulls, crushes, sounds dropped; the burst's damage is dealt all the same: Tick).
void Seek(Show& s,int frame) noexcept {
    DropStreaks(s);
    s.sought=frame;
    s.start=GameFrame()-static_cast<ULONGLONG>(frame);
    Play(s,frame);
}

// ---- online (blackhole_net_protocol.h) ----
bool Message(const Show& s,blackhole_net::Kind kind,blackhole_net::Msg& m) noexcept {
    m=blackhole_net::Msg{};
    m.kind=kind;m.origin=s.key.origin;m.serial=s.key.serial;
    m.frame=s.done<0 ? 0 : s.done>kAfterEnd ? kAfterEnd : s.done;
    m.seed=s.seed;m.damage=s.damage;
    std::memcpy(m.at,s.at,12);
    if(!netref::IsPlayer(s.callerRef))return false;
    std::memcpy(m.caller,s.callerRef,32);
    return true;
}
void Send(Show& s,blackhole_net::Kind kind,std::uint32_t peer=0) noexcept {
    if(s.remote || !plugin_net::Ready())return;
    blackhole_net::Msg m;
    unsigned char bytes[blackhole_net::kWire];
    if(!Message(s,kind,m) || !blackhole_net::Encode(m,bytes,sizeof(bytes)))return;
    if(kind==blackhole_net::Kind::keep) {
        const auto key=plugin_net::StateKey(plugin_net::StateStream::blackholeKeep,static_cast<std::uint32_t>(&s-shows));
        if(peer)plugin_net::SendState(peer,key,bytes,sizeof(bytes));
        else plugin_net::BroadcastState(key,bytes,sizeof(bytes));
    } else if(peer)plugin_net::Send(peer,bytes,sizeof(bytes));
    else plugin_net::Broadcast(bytes,sizeof(bytes));
    s.keptAt=GetTickCount64();
}

// ---- a show's life ----
void Clear(Show& s) noexcept {
    s.caller.Reset();
    s=Show{};
    for(int& b:s.streakBorn)b=-1;
}
void Finish(int i,const char* why) noexcept {
    Show& s=shows[i];
    if(!s.on)return;
    if(!s.remote)Send(s,blackhole_net::Kind::end);
    DropShapes(s);
    Log("BLACKHOLE %s show %08X:%u over (%s): %d pulls moved %d, %d crushes%s, %d blasts not made",s.remote ? "a peer's" : "this machine's",
        s.key.origin,s.key.serial,why,s.pulses,s.moved,s.crushes,s.burstDone ? ", the burst" : "",s.blastsLost);
    table.Release(i);
    Clear(s);
}
void CheckCaller(Show& s) noexcept {
    bool live=false;
    __try { live=objref::Exists(s.caller); } __except(EXCEPTION_EXECUTE_HANDLER){live=false;}
    if(live || !s.live)return;
    s.live=false;s.by=nullptr;
    Log("BLACKHOLE show %08X:%u: its caller is gone (left, or deleted): no more pulls or blasts, its looks play out",s.key.origin,s.key.serial);
}
void Tick(int i) noexcept {
    Show& s=shows[i];
    CheckCaller(s);
    if(s.seekTo>=0) {
        const int to=s.seekTo;
        s.seekTo=-1;
        if(to>s.done)Seek(s,to);
    }
    const int frame=static_cast<int>(GameFrame()-s.start);
    const TickPlan p=PlanTick(s.done,frame);
    if(p.seek && p.from<kAfterEnd)Seek(s,p.from);
    else for(int f=p.from;f<=p.to && f<kAfterEnd;++f)Play(s,f);
    // A stall the caller's machine sought over the burst: its damage is the call's, dealt all the same.
    if(!s.remote && s.done>=kBurstAt && !s.burstDone)BurstDamage(s);
    if(frame>=kAfterEnd || s.done>=kAfterEnd-1){s.done=kAfterEnd;Finish(i,"its time");}
}
Show& Begin(int i,bool remote,const Key& k,const unsigned char* caller,const float* at,float damage,std::uint64_t seed,int frame) noexcept {
    Show& s=shows[i];
    Clear(s);
    s.on=true;s.remote=remote;s.key=k;
    s.caller=ObjRef::Of(caller);
    s.live=objref::Exists(s.caller);
    s.by=s.live ? caller : nullptr;
    std::memcpy(s.at,at,12);
    s.core[0]=at[0];s.core[1]=at[1]+kHover;s.core[2]=at[2];
    DiskNormal(seed,s.normal);
    s.damage=std::isfinite(damage) && damage>0.0f ? damage : 0.0f;
    s.seed=seed;
    s.start=GameFrame()-static_cast<ULONGLONG>(frame);
    if(frame<kBurstAt)WarnBlackhole(s.at,static_cast<ULONGLONG>(kBurstAt-frame)*1000/kFps);
    return s;
}
}  // namespace

bool BlackholeStart(const unsigned char* caller,const float* at,float damage,std::uint64_t seed) noexcept {
    if(!caller || !at || !std::isfinite(at[0]+at[1]+at[2])){Log("BLACKHOLE not started: no caller / target");return false;}
    StreamWorldHoldLocal(at,256.0f,60000);   // the streamed ground under it while it plays
    if(!origin)origin=plugin_net::NewOrigin();
    const Key k{origin,serial+1};
    const int i=table.Claim(k,false);
    if(i<0){Log("BLACKHOLE not started: %d play already (the most at once)",kMaxShows);return false;}
    ++serial;
    const float ground[3]={at[0],GroundAt(at[0],at[1],at[2]),at[2]};
    Show& s=Begin(i,false,k,caller,ground,damage,seed,0);
    s.done=-1;
    __try {
        if(!EncodeNetRef(caller,s.callerRef) || !netref::IsPlayer(s.callerRef,&s.callerSlot)){std::memset(s.callerRef,0,32);s.callerSlot=-1;}
    } __except(EXCEPTION_EXECUTE_HANDLER){std::memset(s.callerRef,0,32);s.callerSlot=-1;}
    Log("BLACKHOLE show %08X:%u at (%.0f,%.0f,%.0f), damage %.0f seed %016llX (%d playing): open %d, pull %d, collapse %d, after %d frames",
        k.origin,k.serial,s.at[0],s.at[1],s.at[2],s.damage,static_cast<unsigned long long>(seed),table.Count(),kOpenEnd,
        kPullEnd-kOpenEnd,kBurstAt-kPullEnd,kAfterEnd-kBurstAt);
    if(plugin_net::Ready())Send(s,blackhole_net::Kind::start);
    return true;
}

void BlackholeTick() noexcept {
    for(int i=0;i<kMaxShows;++i)if(shows[i].on)Tick(i);
}

// A new mission: every show forgotten (its shapes were the last mission's: gpufx clears them at the mission's reset too).
void ResetBlackhole() noexcept {
    int n=0;
    for(Show& s:shows) {
        if(!s.on)continue;
        ++n;
        if(!s.remote)Send(s,blackhole_net::Kind::end);
        DropShapes(s);
        Clear(s);
    }
    if(n)Log("BLACKHOLE a new mission: %d show(s) forgotten",n);
    table.Reset();
    shapesMissing=false;
    origin=plugin_net::NewOrigin();serial=0;
}

// ---- the channel (plugin_net.h: BHOL) ----
namespace {
int netLogs=0;
void UpdateBlackholeNetwork(const CommandNetworkContext&,std::uint64_t) noexcept {
    if(!plugin_net::Ready())return;
    const ULONGLONG now=GetTickCount64();
    for(Show& s:shows)
        if(s.on && !s.remote && s.done>=0 && now-s.keptAt>=blackhole_net::kKeepMs)Send(s,blackhole_net::Kind::keep);
}
void BlackholeNetworkJoined(std::uint32_t peer) noexcept {
    for(Show& s:shows)if(s.on && !s.remote && s.done>=0)Send(s,blackhole_net::Kind::keep,peer);
}
bool ReceiveBlackholeNetwork(std::uint32_t peer,const char* puid,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    blackhole_net::Msg m;
    if(!blackhole_net::Decode(bytes,size,m)) {
        if(netLogs++<16)Log("BLACKHOLE NET peer %u: a message that does not read (%zu bytes): dropped",peer,size);
        return true;
    }
    NetResolved who{};
    bool sender=false;
    __try { sender=ResolveNetRef(m.caller,NetLife::present,&who) && SenderOwns(who,puid); } __except(EXCEPTION_EXECUTE_HANDLER){sender=false;}
    if(!sender) {
        if(netLogs++<16)Log("BLACKHOLE NET peer %u: show %08X:%u names a caller that is not its sender's player: dropped",peer,m.origin,m.serial);
        return true;
    }
    const Key k{m.origin,m.serial};
    const unsigned char* const caller=who.found ? static_cast<const unsigned char*>(who.obj.obj) : nullptr;
    switch(table.Receive(k,m.kind==blackhole_net::Kind::end)) {
    case Act::none:
        if(m.kind==blackhole_net::Kind::end)table.Ended(k);
        break;
    case Act::begin: {
        const int i=table.Claim(k,true);
        if(i<0){Log("BLACKHOLE NET peer %u's show %08X:%u: %d play already: not played here",peer,m.origin,m.serial,kMaxShows);break;}
        const int from=StartFrame(m.frame);
        Show& s=Begin(i,true,k,caller,m.at,m.damage,m.seed,from);
        s.done=-1;
        std::memcpy(s.callerRef,m.caller,32);s.callerSlot=who.slot;
        Log("BLACKHOLE NET peer %u's show %08X:%u (%s at frame %d) at (%.0f,%.0f,%.0f), seed %016llX: played here from frame %d",
            peer,k.origin,k.serial,m.kind==blackhole_net::Kind::start ? "started" : "heard",m.frame,m.at[0],m.at[1],m.at[2],
            static_cast<unsigned long long>(m.seed),from);
        break;
    }
    case Act::follow: {
        Show& s=shows[table.Find(k)];
        if(!s.remote || s.callerSlot!=who.slot)break;
        if(Behind(s.done,m.frame)) {
            s.seekTo=StartFrame(m.frame);
            if(netLogs++<64)Log("BLACKHOLE NET show %08X:%u is at frame %d here, its caller at %d: catching up",k.origin,k.serial,s.done,m.frame);
        }
        break;
    }
    case Act::stop: {
        Show& s=shows[table.Find(k)];
        if(!s.remote || s.callerSlot!=who.slot)break;
        const int to=EndSeek(s.done,m.frame);
        if(to>s.done)s.seekTo=to;
        Log("BLACKHOLE NET peer %u ended show %08X:%u at its frame %d%s",peer,k.origin,k.serial,m.frame,to>=0 ? ": winding it down" : "");
        break;
    }
    }
    return true;
}
}  // namespace

plugin_net::Channel BlackholeNetChannel() noexcept {
    plugin_net::Channel c;
    c.local=true;c.name="black hole";c.magic=blackhole_net::kMagic;c.version=blackhole_net::kVersion;
    c.minSize=c.maxSize=blackhole_net::kWire;c.takesState=&blackhole_net::KeepState;
    c.receive=&ReceiveBlackholeNetwork;c.update=&UpdateBlackholeNetwork;c.joined=&BlackholeNetworkJoined;
    return c;
}
}  // namespace crew
