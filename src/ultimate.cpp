// The ultimate strike (docs/plan-2026-10-19-ultimate.md; the user, 2026-10-19: 「特效拉满 昏天暗地」「不怕性能问题，误伤也
// 没关系」「清一片区域的终极技能」): the satellite call EDF6VC_CALL_ULTIMATE's fire (airstrike.cpp, the satellite's fire
// state) starts it; UltimateTick plays it a frame at a time from src/ultimate_plan.h's timeline and seed.
//  - rounds: the plugin's DemoIndirectFire SGOs (jet_bay.cpp EmcFire, kEmcFiles ult*; tools/make_ultimate.py), owned by the
//    caller (its kills; friends inside the area are hit too: the user's 「误伤也没关系」 — the rounds' team filter is the
//    game's, as every other round of the caller's);
//  - the bursts on the ground (ultimate_plan.h BurstsAt: the bolts' landings, the rings' blasts, the ground shock waves'
//    fronts): each one a round and the explosion drawn with it, one point and one radius (BurstsFrame; the user, 2026-10-25:
//    「天罚的伤害和实际落点是不是不一样啊，感觉外面的闪电爆炸没伤害」);
//  - the looks on top (ultimate_plan.h LooksAt): a ring blast's plain explosion, the great shock wave's dust, the after's
//    fires and smoke, StencilLight flashes; and camera quakes;
//  - the rune column (ultimate_runes.h; the maintainer, 2026-11-28, of Small Magic's "Explosion": 「咱们的天罚换成这个特效，
//    这个帅多了」): gpufx shapes (gpufx/gpufx_shapes.h) drawn from the show frame (RunesFrame): the rune layers stacking up,
//    drawing together and crashing down, the beams, the impact's flash, the shock waves' rune rings, the seal and the
//    crater; only this machine's picture (every machine draws its own from the same frame), no damage;
//  - the sky: the game's own light fade manager, what the missions' EventLightTool_EnvFadeAnimation calls (EnvFade below),
//    faded into the dark at the start and back to what it was (a snapshot of the renderer's values) at the end;
//  - the circles and shock waves: flat disc objects of the plugin's (far_object.h, pylib/magic_circle.py);
//  - the sounds: the player's recordings (jetaudio.h UltClip) or else the game's own cues (Sound below); no speech.
// Several shows at once (ultimate_show.h Table: a second call while one plays is a show of its own), this machine's
// player's and every other machine's player's (online: ultimate_net_protocol.h; the user, 2026-10-20: 「所有功能都要支持
// 联机」). Every machine plays a show whole from its numbers; its rounds deal damage on the caller's machine alone
// (jet_bay.cpp ShellMake: OnlineShotCounts). A show whose caller is gone (left the room, deleted) fires no more rounds and
// plays its effects out.
#include "command_identity.h"
#include "preload_set.h"
#include "plugin_log.h"
#include "scene.h"
#include "bay_rounds.h"
#include "jet.h"
#include "sound.h"
#include "strikes.h"
#include "edf41classes.h"
#include "far_object.h"
#include "heli.h"          // MapRay
#include "hudtext.h"
#include "jetaudio.h"      // the recordings (UltClip)
#include "surround.h"
#include "memory.h"
#include "plugin_net.h"
#include "support_protocol.h"
#include "support_warning.h"   // WarnUltimate
#include "ultimate_net.h"
#include "ultimate_net_protocol.h"
#include "ultimate_plan.h"
#include "ultimate_runes.h"
#include "ultimate_show.h"
#include "gpufx/gpufx_shapes.h"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace crew {
int FaultLog(const char* where,const EXCEPTION_POINTERS* e) noexcept;   // jet.cpp
namespace {
using namespace ultimate;

// ---- the sky: the light fade manager (docs/plan-2026-10-19-ultimate.md §天色) ----
// The manager: *(EDF+0x20B34A0), made per scene (ctor 0x5BC830); 0x5BEFA0 would make one when there is none, so it is read,
// never asked for. EnvFade 0x5C1160(mgr, type, const float4* target, float seconds): the missions' EnvFadeAnimation (its
// script thunks 0x1A5FB0 / 0x1D4430 pass the seconds as they are; MISSION.AC calls it with 3, 5, 20 s). Its types write the
// renderer *(EDF+0x20B2958) (0x5C0A20's jump table 0x5C10E4) or, from SKY_COLOR on, the light environment
// *(*(EDF+0x20B2990)+0x258); read here for the snapshot the show fades back to.
constexpr unsigned kFadeMgr=0x20B34A0,kEnvFade=0x5C1160,kRenderer=0x20B2958,kEnvRoot=0x20B2990,kMgrGet=0x5BEFA0;
constexpr std::size_t kEnvOf=0x258;
const unsigned char kEnvFadeSig[]={0x4C,0x8B,0xDC,0x49,0x89,0x5B,0x18,0xF3,0x0F,0x11,0x5C,0x24,0x20,0x89,0x54,0x24};
// 0x5BEFA4: mov rax,[rip+0x1AF44F5] (= kFadeMgr), the global the getter reads
const unsigned char kMgrGetSig[]={0x48,0x83,0xEC,0x68,0x48,0x8B,0x05,0xF5,0x44,0xAF,0x01,0x48,0x85,0xC0};
enum FadeType : int { kLight0=0, kAmbient=12, kFogDistance=13, kFogColor=14, kFogBg=16, kSky=21 };
// Where the type's value lives (renderer or environment) and how many of its four floats mean something (the fog
// distance's last two and the fog background's last three are unused).
struct Slot { FadeType type; bool env; std::size_t at; int used; };
constexpr Slot kSlots[]={{kLight0,false,0xB50,4},{kAmbient,false,0xC00,4},{kFogDistance,false,0xC30,2},{kFogColor,false,0xC20,4},
                         {kFogBg,false,0xC3C,1},{kSky,true,0x130,4}};
constexpr int kSlotCount=static_cast<int>(sizeof(kSlots)/sizeof(kSlots[0]));
using EnvFadeFn=void(__fastcall*)(void*,int,const float*,float);
int skyOk=-1;   // the code is the one read (-1: not looked yet)

bool SkyOk() noexcept {
    if(skyOk<0) {
        skyOk=Matches(kEnvFade,kEnvFadeSig,sizeof(kEnvFadeSig)) && Matches(kMgrGet,kMgrGetSig,sizeof(kMgrGetSig)) ? 1 : 0;
        if(!skyOk)Log("ULTIMATE the light fade code (0x5C1160 / 0x5BEFA0) is not as known: the sky stays as it is");
    }
    return skyOk==1;
}
void* FadeMgr() noexcept {
    return SkyOk() && Readable(image+kFadeMgr,8) ? At<void*>(image,kFadeMgr) : nullptr;
}
// The manager made when the scene has none yet (the test range's scripts never fade, so none is made there): its getter
// 0x5BEFA0, as every script call of EventLightTool_EnvFadeAnimation does (0x1A5FDC). Only from a show, so inside a
// mission's scene (outside one the getter would make a manager no scene owns).
using MgrGetFn=void*(__fastcall*)();
void* FadeMgrMade() noexcept {
    if(void* const mgr=FadeMgr())return mgr;
    if(!SkyOk())return nullptr;
    void* const mgr=reinterpret_cast<MgrGetFn>(image+kMgrGet)();
    Log("ULTIMATE light fade manager: none in this scene, made %p",mgr);
    return mgr;
}
unsigned char* SlotBase(const Slot& s) noexcept {
    if(!s.env)return Readable(image+kRenderer,8) ? At<unsigned char*>(image,kRenderer) : nullptr;
    unsigned char* const root=Readable(image+kEnvRoot,8) ? At<unsigned char*>(image,kEnvRoot) : nullptr;
    return root && Readable(root+kEnvOf,8) ? At<unsigned char*>(root,kEnvOf) : nullptr;
}
// The value slot `i` has now, or false.
bool SlotNow(int i,float* out) noexcept {
    unsigned char* const b=SlotBase(kSlots[i]);
    if(!b || !Readable(b+kSlots[i].at,16))return false;
    std::memcpy(out,b+kSlots[i].at,16);
    return std::isfinite(out[0]+out[1]+out[2]+out[3]);
}
int SlotOf(FadeType t) noexcept {
    for(int i=0;i<kSlotCount;++i)if(kSlots[i].type==t)return i;
    return -1;
}

// The dark sky, one for every show (ultimate_show.h SkyRefs): the snapshot taken by the first show to darken it, what the
// shows last faded each value to (`wrote`: SkyBack fades back only the values still at it), brought back by the last.
struct Sky {
    SkyRefs refs;
    float snap[kSlotCount][4]{};
    float wrote[kSlotCount][4]{};
    bool ours[kSlotCount]{};   // the shows faded it since the snapshot
} sky;

void Fade(FadeType t,const float* to,float sec) noexcept {
    void* const mgr=FadeMgr();
    const int i=SlotOf(t);
    if(!mgr || i<0)return;
    alignas(16) const float v[4]={to[0],to[1],to[2],to[3]};
    reinterpret_cast<EnvFadeFn>(image+kEnvFade)(mgr,static_cast<int>(t),v,sec);
    std::memcpy(sky.wrote[i],v,16);
    sky.ours[i]=true;
}
bool Snap() noexcept {
    bool ok=FadeMgrMade()!=nullptr;
    for(int i=0;i<kSlotCount && ok;++i)ok=SlotNow(i,sky.snap[i]);
    for(bool& o:sky.ours)o=false;
    if(!ok)Log("ULTIMATE no light fade manager or its values this scene: the sky stays as it is");
    return ok;
}
// The snapshot's colour of `t` times (r, g, b), its alpha kept, faded to over `sec`.
void Tint(FadeType t,float r,float g,float b,float sec) noexcept {
    const int i=SlotOf(t);
    if(!sky.refs.HasSnapshot() || i<0)return;
    const float* const s=sky.snap[i];
    const float v[4]={s[0]*r,s[1]*g,s[2]*b,s[3]};
    Fade(t,v,sec);
}
void Darken(float sec) noexcept {
    if(!sky.refs.HasSnapshot())return;
    const float fog[4]={0.32f,0.03f,0.09f,1.0f};
    Fade(kFogColor,fog,sec);
    const float* const d=sky.snap[SlotOf(kFogDistance)];
    const float dist[4]={40.0f,d[1]>1800.0f ? 1800.0f : d[1],d[2],d[3]};
    Fade(kFogDistance,dist,sec);
    const float bg[4]={0.85f,0.0f,0.0f,0.0f};
    Fade(kFogBg,bg,sec);
    Tint(kAmbient,0.35f,0.12f,0.22f,sec);
    Tint(kLight0,0.45f,0.15f,0.3f,sec);
    Tint(kSky,0.55f,0.08f,0.18f,sec);
}
// Back to the snapshot over `sec`: only the values the shows faded and that are still where they left them. A value the
// mission's script faded since (its own EnvFade: a storm coming in mid-show) is the mission's now, and stays (before
// 2026-10-20 the snapshot was written over it). The shows' fades are all done by then (the last, a flash's way back,
// 1.5 s after the last ring; the sky comes back ~2.3 s later), so "where they left them" is their last target (推测: a fade
// ends on its target exactly; ultimate_show.h SkyStillOurs allows 2 %).
void SkyBack(float sec) noexcept {
    if(!sky.refs.HasSnapshot() || !FadeMgr())return;
    int back=0,kept=0;
    for(int i=0;i<kSlotCount;++i) {
        if(!sky.ours[i])continue;
        float now[4];
        if(SlotNow(i,now) && SkyStillOurs(now,sky.wrote[i],kSlots[i].used)){Fade(kSlots[i].type,sky.snap[i],sec);++back;}
        else ++kept;
        sky.ours[i]=false;
    }
    Log("ULTIMATE the sky comes back over %.0f s: %d values back to the snapshot, %d left as the mission faded them",sec,back,kept);
}
// The main beam's flash: the light and ambient white-violet at once, back to the dark over `sec`.
// (The way back: FlashBack, a few frames later; a new fade of a type replaces the one running.)
void Flash(float strength) noexcept {
    Tint(kLight0,1.6f*strength,1.2f*strength,2.0f*strength,0.08f);
    Tint(kAmbient,1.3f*strength,1.0f*strength,1.6f*strength,0.08f);
}
void FlashBack(float sec) noexcept {
    Tint(kLight0,0.45f,0.15f,0.3f,sec);
    Tint(kAmbient,0.35f,0.12f,0.22f,sec);
}

// ---- the shows ----
struct Show {
    bool on=false;
    bool remote=false;       // another machine's player's call
    Key key{};
    // The caller: a weak reference of the game's (its control block's weak count held, so the block outlives the object),
    // checked every frame: gone (its machine left, the object deleted), the show fires no more rounds and plays its
    // effects out. `by` the object, only while `live`.
    WeakRef caller{};
    const unsigned char* by=nullptr;
    bool live=false;
    // The caller's reference on the wire (net_object_ref.h: its slot), taken when the show began: every message of the
    // show carries it, the caller fallen or gone or not; a remote show's follow / stop go by its key and this slot.
    unsigned char callerRef[32]{};
    int callerSlot=-1;
    float at[3]{};           // the centre, on the ground
    float damage=0.0f;       // the weapon's (+0x89C), shared out below
    std::uint64_t seed=0;
    ULONGLONG start=0;       // GameFrame() at frame 0
    int done=-1;             // the last frame played
    int seekTo=-1;           // a seek asked for by a message (applied at the next tick), -1 none
    int sought=-1;           // the frame the last seek landed on (its lasting state made there, its one-offs dropped)
    RoundObj aims[kAims]{},gather[kGatherRays]{},beam{},core{};
    float plane[kGroundCircles]{};   // each ground circle's height: over the highest ground under it (CirclePlane)
    ObjRef circles[kCircleCount]{},waves[kWaveCount]{};
    bool circleTried[kCircleCount]{},waveTried[kWaveCount]{};
    bool skyHeld=false;      // this show holds the dark sky (sky.refs)
    bool heard=false;        // a recording of the show's played: the plugin's voices beat every frame (jetaudio.h Beat)
    int thunder=-100;        // the storm frame of the last thunder
    ULONGLONG keptAt=0;      // this machine's: when its last keep went out (GetTickCount64)
    int bursts=0,burstsLost=0;   // BurstsFrame: played, and of them not shown for want of their round (the caller there)
    bool craterMade=false;   // the crater's shapes spawned (once a show: they outlive it)
    bool runesSaid=false;    // the rune column could not be drawn (gpufx off): said once
};
Show shows[kMaxShows];
Table table;
std::uint32_t origin=0,serial=0;   // this machine's shows: this mission's run, the last show's number

// ---- the magic circles and the shock waves (pylib/magic_circle.py, tools/make_ultimate.py; ultimate_plan.h) ----
// Each a FarEventObject (far_object.h) preloaded with the mission (PreloadUltimate), its matrix written every frame
// (turned, its x and z rows scaled: the circle opens and closes, the wave runs out), deleted when it has closed or the show
// ends; forgotten at a new mission.
constexpr unsigned kPreloadFn=0x7A3780;
struct CircleFile { const wchar_t* sgo; const wchar_t* file; const char* name; };
const CircleFile kCircleFiles[]={   // CircleModel's order
    {L"app:/object/edf6vc_ult_circle_outer.sgo",L"EDF6VC_ULT_CIRCLE_OUTER.SGO","outer"},
    {L"app:/object/edf6vc_ult_circle_star.sgo",L"EDF6VC_ULT_CIRCLE_STAR.SGO","star"},
    {L"app:/object/edf6vc_ult_circle_core.sgo",L"EDF6VC_ULT_CIRCLE_CORE.SGO","core"},
    {L"app:/object/edf6vc_ult_circle_sky.sgo",L"EDF6VC_ULT_CIRCLE_SKY.SGO","sky"},
    {L"app:/object/edf6vc_ult_circle_shock.sgo",L"EDF6VC_ULT_CIRCLE_SHOCK.SGO","shock"},
};
static_assert(sizeof(kCircleFiles)/sizeof(kCircleFiles[0])==kModelCount,"a file a model");
bool circleReady[kModelCount]{};   // preloaded this mission

// A disc's matrix: turned by `angle` about the vertical, its x and z rows scaled by `scale`, at height `y`.
void DiscMatrix(const Show& s,float angle,float scale,float y,float* m) noexcept {
    const float c=std::cos(angle)*scale,n=std::sin(angle)*scale;
    const float out[16]={c,0,-n,0, 0,1,0,0, n,0,c,0, s.at[0],y,s.at[2],1};
    std::memcpy(m,out,sizeof(out));
}
// A disc this frame: made on its first shown frame (true then: the first try only, a disc that cannot be made is not
// tried again this show), put at `m`, deleted once not shown.
bool DiscFrame(ObjRef& d,bool& tried,CircleModel cm,bool shown,const float* m) noexcept {
    if(!shown) {
        if(d)farobj::Drop(d);
        return false;
    }
    if(d) {
        if(!farobj::Move(d,m))d=ObjRef{};
        return false;
    }
    if(tried)return false;
    tried=true;
    const int model=static_cast<int>(cm);
    if(!circleReady[model] || !scene::ObjectManager()) {
        Log("ULTIMATE %s disc not made: %s",kCircleFiles[model].name,!circleReady[model] ?
            "not preloaded this mission (python tools/make_ultimate.py, or the installer)" : "no object manager");
        return false;
    }
    farobj::Made why=farobj::Made::none;
    d=farobj::Make(kCircleFiles[model].sgo,m,&why);
    if(why==farobj::Made::faulted)circleReady[model]=false;   // off this mission
    if(!d)Log("ULTIMATE %s disc not made: %s",kCircleFiles[model].name,farobj::MadeText(why));
    return static_cast<bool>(d);
}
void DiscsDrop(Show& s) noexcept {
    for(ObjRef& d:s.circles)if(d)farobj::Drop(d);
    for(ObjRef& d:s.waves)if(d)farobj::Drop(d);
}
// The base height of circle `i`'s lift: the ground plane for a ground circle, the centre for a sky one.
float CircleBase(const Show& s,int i) noexcept { return kCircles[i].sky ? s.at[1] : s.plane[i]; }
// Circle `i`'s point at `rim` of its radius and `angle` on its turn on frame `frame`, in the world.
void CircleWorld(const Show& s,int i,int frame,float rim,float angle,float* out) noexcept {
    float p[3];
    CirclePoint(i,frame,rim,angle,p);
    out[0]=s.at[0]+p[0];out[1]=CircleBase(s,i)+p[1];out[2]=s.at[2]+p[2];
}
// Where the main beam starts on frame `frame`: the top sky circle's centre (coming down in the slam); from the impact on,
// the top of the column that fell (kColumnTop over the centre: the pillar's top).
void BeamTop(const Show& s,int frame,float* out) noexcept {
    out[0]=s.at[0];out[1]=s.at[1]+(frame>=kStormEnd ? kColumnTop : CircleAt(kSkyTop,frame).lift);out[2]=s.at[2];
}

// ---- the sounds: the player's recordings (jetaudio.h UltClip: tools/sound_pack.py) or the game's own cues ----
// The game's: cues of the always-loaded TIKYUUX_SE.ACB (src/edf41classes.h PlayCue), the stock satellite's and the
// genocide weapons' (the 2026-10-20 user: 「缺少音效」; no speech: 「没人说你用说话的语音啊」).
struct Sfx { const wchar_t* cue; float volume,pitch; };
const Sfx kSfx[audio::kUltClipCount]={   // UltClip's order
    {L"weapon_gimmick_Engineer_genocide_open",1.0f,0.7f},          // charge
    {L"weapon_fencer_HM_gimmick_genocideExtend",0.9f,0.8f},        // a circle opens
    {L"common_damages_impactWD_ThunderCluster",1.0f,0.8f},         // thunder
    {L"weapon_Fencer_HM_chargeLv3",1.0f,0.6f},                     // the gather
    {L"common_damages_kuubakuGenocideBlaster",1.0f,1.0f},          // the main beam
    {L"vhc_common_explode2_XL",1.0f,1.0f},                         // a ring's blasts
    {L"common_damages_explode_LL",1.0f,0.7f},                      // a shock wave
};
constexpr float kSfxNear=300.0f;   // m: a recording at full volume within this, falling off as 1/r past it
void Sound(Show& s,audio::UltClip c,const float* pos,float pitch=1.0f) noexcept {
    if(audio::UltClipThere(c)) {
        SoundPlace p{};
        const bool placed=SoundAt(pos,nullptr,&p);   // a still sound (no velocity: sound_place.h)
        const float d=placed ? p.distance : 0.0f,g=kSfx[c].volume*(d>kSfxNear ? kSfxNear/d : 1.0f);
        audio::Beat(GameEffectVolume());
        s.heard=true;
        // Not placed: ahead, as loud in each front speaker as it was in each ear.
        audio::PlayUlt(c,audio::Heard{g*(placed ? 1.0f : 1.41421356f),placed ? p.side : 0.0f,placed ? p.front : 1.0f,
                                      placed ? surround::SpreadAt(d,kSfxNear,0.0f) : 0.0f,pitch*(placed ? p.doppler : 1.0f),
                                      audio::AirCutoff(d/2500.0f),false});
        return;
    }
    edf41c::SeParams sp{};
    sp.volume=kSfx[c].volume;sp.pitch=kSfx[c].pitch*pitch;sp.inner=50.0f;sp.reference=600.0f;sp.cull=20.0f;
    edf41c::PlayCue(kSfx[c].cue,pos,nullptr,sp);
}

// Frame `frame`: the circles opened, turned, closed; a circle's opening sounds (not on the frame a seek lands on: the
// circles there were open already).
void CirclesFrame(Show& s,int frame) noexcept {
    for(int i=0;i<kCircleCount;++i) {
        const CirclePose pose=CircleAt(i,frame);
        alignas(16) float m[16];
        DiscMatrix(s,pose.angle,pose.scale,CircleBase(s,i)+pose.lift,m);
        if(DiscFrame(s.circles[i],s.circleTried[i],kCircles[i].model,pose.shown,m) && frame!=s.sought) {
            const float c[3]={s.at[0],CircleBase(s,i)+pose.lift,s.at[2]};
            Sound(s,audio::kUltCircle,c,1.0f-0.08f*static_cast<float>(i));
        }
    }
}

// The ground under (x, z) near the centre's height (the show's rounds land on it), else the centre's height.
float GroundAt(float x,float y,float z) noexcept {
    const float from[3]={x,y+400.0f,z},to[3]={x,y-400.0f,z};
    float hit[3];
    return MapRay(from,to,hit)>=0.0f ? hit[1] : y;
}
float GroundAt(const Show& s,float x,float z) noexcept { return GroundAt(x,s.at[1],z); }

// Ground circle `i`'s height over the centre `at` (on the ground): kPlaneOver over the highest ground under its disc as
// far as it opens out (the centre and rings out to kPlaneReach of its radius: a slope or a bump inside it does not cut
// through it), but never more than kPlaneMost over the centre (a cliff or a tower in the area: the circle cuts into it
// there). The caller's machine's (sent with the show): every machine's circles at the same heights.
float CirclePlane(const float* at,int i) noexcept {
    constexpr int kRingsOut=5,kRound=32;
    const float reach=kModelRadius[static_cast<int>(kCircles[i].model)]*kCircles[i].size*kPlaneReach;
    float top=at[1];
    for(int r=1;r<=kRingsOut;++r)
        for(int k=0;k<kRound;++k) {
            const float a=2.0f*kPi*(static_cast<float>(k)+0.5f*static_cast<float>(r&1))/kRound,d=reach*static_cast<float>(r)/kRingsOut;
            const float y=GroundAt(at[0]+d*std::cos(a),at[1],at[2]+d*std::sin(a));
            if(y>top)top=y;
        }
    top+=kPlaneOver;
    return top<at[1]+kPlaneMost ? top : at[1]+kPlaneMost;
}

void Drop(RoundObj& r) noexcept { if(r.obj)RoundDrop(r); }
void DropRounds(Show& s) noexcept {
    for(auto& a:s.aims)Drop(a);
    for(auto& g:s.gather)Drop(g);
    Drop(s.beam);Drop(s.core);
}
// A round of the show's, by its caller: none once the caller is gone.
RoundObj Fire(const Show& s,EmcRound kind,const float* from,const float* to,float damage) noexcept {
    return s.live ? EmcFire(kind,s.by,from,to,damage) : RoundObj{};
}
// Round `r` of `kind` from `from` at `to` this frame at `size`: fired when there is none yet, else steered.
void Steer(const Show& s,RoundObj& r,EmcRound kind,const float* from,const float* to,float size) noexcept {
    if(!r.obj)r=Fire(s,kind,from,to,0.0f);
    else if(!RoundSteer(r,from,to)){r=RoundObj{};return;}
    RoundSize(r,size);
}

const float kUp[3]={0.0f,1.0f,0.0f};
// The flashes' lights (StencilLight's raw colour: a stock explosion's helper scales its colour by 2.5): low, so the dark sky
// stays dark (2026-10-19 first run: 6.0 over 300 m turned the whole field pink, the beam's 5-6 washed the picture white).
const float kCrimson[4]={0.9f,0.08f,0.2f,1.0f},kBoltLight[4]={0.8f,1.0f,1.4f,1.0f},kViolet[4]={1.0f,0.3f,1.3f,1.0f};
const float kGold[4]={1.2f,0.9f,0.5f,1.0f};

// The dark sky as frame `frame` has it (ultimate_show.h LastingAt): taken (the snapshot by the first show to take it,
// darkened over what is left of the charge's fade) or let go (the last to let go brings it back).
void SkyFrame(Show& s,int frame) noexcept {
    const bool dark=LastingAt(frame).skyDark;
    if(dark && !s.skyHeld) {
        s.skyHeld=true;
        if(sky.refs.Acquire(GameFrame()))sky.refs.Snapped(Snap());
        Darken(DarkSecFrom(frame));
    } else if(!dark && s.skyHeld) {
        s.skyHeld=false;
        if(sky.refs.Release(GameFrame(),static_cast<std::uint64_t>(kSkyBackSec*kFps)))SkyBack(kSkyBackSec);
    }
}

void ChargeFrame(Show& s,int f) noexcept {
    if(f==0) {
        edf41c::Quake(s.at,0.6f,kRadius*4.0f);
        Sound(s,audio::kUltCharge,s.at);
    }
    for(int i=0;i<kAims;++i) {
        const Aim a=AimAt(i,f);
        if(!a.shown){Drop(s.aims[i]);continue;}
        const float from[3]={s.at[0]+a.from[0],s.at[1]+a.from[1],s.at[2]+a.from[2]};   // a sky circle's rim
        const float x=s.at[0]+a.at[0],z=s.at[2]+a.at[1];
        const float to[3]={x,GroundAt(s,x,z),z};
        Steer(s,s.aims[i],EmcRound::ultSight,from,to,a.size);
    }
    if(f%45==0)edf41c::Quake(s.at,0.25f+0.5f*f/kChargeEnd,kRadius*3.0f);
}

// The gather (show frame `frame`, kGatherAt..kStormEnd): each ray's pulse from its circle's rim to the beam's start.
void GatherFrame(Show& s,int frame) noexcept {
    float top[3];
    BeamTop(s,frame,top);
    const int g=frame-kGatherAt;
    if(g==0)Sound(s,audio::kUltGather,top);
    for(int k=0;k<kGatherRays;++k) {
        const GatherRay r=GatherAt(k,frame);
        float rim[3];
        CircleWorld(s,r.circle,frame,kGatherRim,r.angle,rim);
        const float d[3]={top[0]-rim[0],top[1]-rim[1],top[2]-rim[2]};
        const float len=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
        if(!(len>kGatherReach)){Drop(s.gather[k]);continue;}
        const float t=r.slide*(len-kGatherReach)/len;   // the pulse ends on the beam's start at the latest
        const float from[3]={rim[0]+d[0]*t,rim[1]+d[1]*t,rim[2]+d[2]*t};
        Steer(s,s.gather[k],EmcRound::ultGather,from,top,r.size);
    }
    const float t=static_cast<float>(g)/kGather;
    if(g%20==0)edf41c::Quake(s.at,0.3f+0.9f*t,kRadius*4.0f);
}

void StormFrame(Show& s,int f) noexcept {
    const int frame=f+kChargeEnd;
    if(f==0)for(auto& a:s.aims)Drop(a);
    Bolt bolts[kMaxBoltsAFrame];
    const int n=BoltsAt(s.seed,f,bolts);
    const float lift=s.at[1]+CircleAt(kSkyLow,frame).lift;   // the lowest sky circle
    for(int k=0;k<n;++k) {
        const float x=s.at[0]+bolts[k].at[0],z=s.at[2]+bolts[k].at[1];
        const float to[3]={x,GroundAt(s,x,z),z};
        const float from[3]={s.at[0]+bolts[k].from[0],lift,s.at[2]+bolts[k].from[1]};
        Fire(s,EmcRound::ultBolt,from,to,s.damage*kBoltShare/kBoltFrames);   // its burst and light where it lands: BurstsFrame
        if(k==0 && f-s.thunder>=9) {       // a thunder now and then, never on top of the last
            s.thunder=f;
            Rng g=FrameRng(s.seed^0x7A0Dull,f);
            Sound(s,audio::kUltThunder,to,0.85f+0.3f*g.Unit());
        }
    }
    if(frame>=kGatherAt) {
        GatherFrame(s,frame);
        return;
    }
    if(f%20==0)edf41c::Quake(s.at,0.5f,kRadius*3.0f);
    if(f%50==25) {   // the whole sky lights with the storm now and then
        Tint(kLight0,1.1f,1.2f,1.6f,0.05f);
    } else if(f%50==31) FlashBack(0.4f);
}

void CannonFrame(Show& s,int f) noexcept {
    float top[3];
    const int frame=f+kStormEnd;
    BeamTop(s,frame,top);
    const float scale=BeamScale(f);
    if(f==0) {
        for(auto& g:s.gather)Drop(g);
        Flash(1.0f);
        edf41c::Quake(s.at,1.5f,kRadius*5.0f);
        Sound(s,audio::kUltBeam,s.at);
    }
    // The main beam lasts the cannon: fired on its first frame, or on the frame a seek lands on inside it.
    if((f==0 || frame==s.sought) && LastingAt(frame).beam && !s.beam.obj) {
        s.beam=Fire(s,EmcRound::ultBeam,top,s.at,s.damage*kBeamShare);
        s.core=Fire(s,EmcRound::ultCore,top,s.at,s.damage*kCoreShare);
    }
    if(f==6)FlashBack(1.2f);
    if(scale>0.0f) {
        RoundSteer(s.beam,top,s.at);RoundSteer(s.core,top,s.at);
        RoundSize(s.beam,kBeamSize*scale);
        RoundSize(s.core,kCoreSize*scale);
    }
    const int k=RingAt(f);
    if(k>=0) {   // its blasts: BurstsFrame
        Sound(s,audio::kUltBlast,s.at,1.0f-0.02f*static_cast<float>(k));
        edf41c::Quake(s.at,1.2f,kRadius*4.0f);
        if(k%3==0) {   // the flash of every third ring
            Tint(kLight0,1.3f,0.9f,1.5f,0.05f);
        } else if(k%3==1) FlashBack(0.5f);
    }
}

// The shock waves on show frame `frame`: each disc run out; a ground wave sounds as it starts (its front's bursts:
// BurstsFrame); the great one shakes the world and flashes.
void WavesFrame(Show& s,int frame) noexcept {
    for(int w=0;w<kWaveCount;++w) {
        const WaveSpec& ws=kWaves[w];
        const WavePose p=WaveAt(w,frame);
        alignas(16) float m[16];
        DiscMatrix(s,p.angle,p.scale,(ws.sky ? s.at[1] : s.plane[0])+ws.lift,m);   // a ground wave: over the widest circle
        DiscFrame(s.waves[w],s.waveTried[w],CircleModel::shock,p.shown,m);
        if(frame==ws.at && !ws.sky) {
            Sound(s,audio::kUltShock,s.at,w==kGreatWave ? 0.85f : 1.0f);
            if(w==kGreatWave) {
                Flash(1.3f);
                edf41c::Quake(s.at,2.5f,kRadius*8.0f);
            }
        }
        if(frame==ws.at+8 && w==kGreatWave)FlashBack(1.5f);
    }
}

const float* LightColour(LightTint t) noexcept {
    switch(t) {
    case LightTint::crimson: return kCrimson;
    case LightTint::violet: return kViolet;
    case LightTint::gold: return kGold;
    case LightTint::bolt: case LightTint::none: break;
    }
    return kBoltLight;
}
// The looks of show frame `frame` (ultimate_plan.h LooksAt: what to draw on top of the bursts' rounds), each
// at its place; a burst's look only where its round is (`shown`), on the ground found for it (`ground`).
void LooksFrame(const Show& s,int frame,const Burst* bursts,int count,const bool* shown,const float* ground) noexcept {
    Look looks[kMaxLooksAFrame];
    const int n=LooksAt(s.seed,frame,bursts,count,looks,kMaxLooksAFrame);
    for(int k=0;k<n;++k) {
        const Look& l=looks[k];
        if(l.burst>=0 && !shown[l.burst])continue;
        float p[3]={s.at[0],s.at[1],s.at[2]};
        if(l.place==LookPlace::ground) {
            p[0]=s.at[0]+l.at[0];p[2]=s.at[2]+l.at[1];
            p[1]=l.burst>=0 ? ground[l.burst] : GroundAt(s,p[0],p[2]);
        } else if(l.place==LookPlace::beamTop) BeamTop(s,frame,p);
        switch(l.kind) {
        case LookKind::explosion: edf41c::Explosion(p,kUp,l.size); break;
        case LookKind::smoke: edf41c::Smoke(p,l.size); break;
        case LookKind::blaze: edf41c::Blazing(p,kUp,l.size); break;
        case LookKind::light: edf41c::StencilLight(p,LightColour(l.tint),l.size,l.frames); break;
        }
    }
}

// The bursts of show frame `frame` (ultimate_plan.h BurstsAt): each one's damage round, then the frame's looks (LooksFrame).
// The round is the caller's charge whose blast radius is the burst's (the spark SGO's kSparkRadius, the blast SGO's
// kRingBlast: its own blast is the explosion seen), dropped from kBurstDrop m over the ground under the point; a look of a
// burst's only where that round is: a burst whose round could not be made while the caller is there shows nothing more
// (counted, said at the show's end), so nothing seen is without its damage. A show whose caller is gone fires no rounds and
// plays its looks out (Fire, CheckCaller).
constexpr float kBurstDrop=3.0f;      // m: the charges fly 3 m a frame (EMC_BLAST_SPEED): on the ground the next frame
void BurstsFrame(Show& s,int frame) noexcept {
    Burst bursts[kMaxBurstsAFrame];
    bool shown[kMaxBurstsAFrame]{};
    float ground[kMaxBurstsAFrame]{};
    const int n=BurstsAt(s.seed,frame,bursts,kMaxBurstsAFrame);
    for(int k=0;k<n;++k) {
        const Burst& b=bursts[k];
        const float x=s.at[0]+b.at[0],z=s.at[2]+b.at[1];
        const float to[3]={x,GroundAt(s,x,z),z};
        const float above[3]={x,to[1]+kBurstDrop,z};
        const EmcRound round=b.kind==BurstKind::blast ? EmcRound::ultBlast : EmcRound::ultSpark;
        ++s.bursts;
        ground[k]=to[1];
        shown[k]=!s.live || Fire(s,round,above,to,s.damage*b.share).obj;
        if(!shown[k])++s.burstsLost;
    }
    LooksFrame(s,frame,bursts,n,shown,ground);
}

void AfterFrame(Show& s,int f) noexcept {
    if(f==0)DropRounds(s);   // its fires and smoke: BurstsFrame's looks
}

// ---- the rune column (ultimate_runes.h), gpufx shapes ----
// Drawn once a tick for the frame the show is on (a catch-up's frames between not drawn: the picture is the frame's), each
// shape alive that one frame (Envelope life 0: gpufx draws it once at its age 0), so every value is the frame's own (a
// layer's height, size, turn and brightness change every frame). The crater is the exception: spawned once with its own
// life, it stays after the show (gpufx's mission reset clears it).
namespace sh=gpufx::shapes;
constexpr sh::Envelope kOneFrame{0.0f,0.0f,0.0f};
const float kWhite[3]={1.0f,1.0f,1.0f};
void Mix(const float* a,const float* b,float t,float* out) noexcept { for(int i=0;i<3;++i)out[i]=a[i]+(b[i]-a[i])*t; }
float ColumnBase(const Show& s) noexcept { return s.plane[kGroundCircles-1]; }   // the core ground circle's plane
// A flat rune disc this frame. False: not made (gpufx off).
bool Rune(float x,float y,float z,float radius,float angle,const float* color,float intensity,float line,std::uint32_t seed,
          float soft) noexcept {
    if(!(intensity>0.0f) || !(radius>0.0f))return true;
    sh::RuneDisc d{};
    d.center[0]=x;d.center[1]=y;d.center[2]=z;
    d.radius=radius;d.lineWidth=line;
    std::memcpy(d.color,color,sizeof(d.color));Mix(color,kWhite,0.6f,d.core);
    d.intensity=intensity;d.rotation=angle;d.spin=0.0f;d.revealTime=0.0f;d.seed=seed;d.soft=soft;d.env=kOneFrame;
    return sh::Spawn(d)!=0;
}
bool BeamShape(const float* from,const float* to,float radius,float coreWidth,const float* color,float intensity,float flicker,
               float farFade,std::uint32_t seed) noexcept {
    if(!(intensity>0.0f) || !(radius>0.0f))return true;
    sh::Beam b{};
    std::memcpy(b.from,from,sizeof(b.from));std::memcpy(b.to,to,sizeof(b.to));
    b.radius=radius;b.coreWidth=coreWidth;std::memcpy(b.color,color,sizeof(b.color));
    b.intensity=intensity;b.flicker=flicker;b.flickerHz=18.0f;b.farFade=farFade;b.seed=seed;b.soft=2.0f;b.env=kOneFrame;
    return sh::Spawn(b)!=0;
}
const float kAxisColor[3]={1.0f,0.62f,0.22f},kSlamColor[3]={1.0f,0.45f,0.15f},kPillarColor[3]={1.0f,0.5f,0.2f};
const float kHazeColor[3]={0.9f,0.2f,0.3f},kFlashColor[3]={1.0f,0.55f,0.25f},kWaveColor[3]={1.0f,0.35f,0.1f};
const float kSealColor[3]={1.0f,0.3f,0.06f},kCrackColor[3]={1.0f,0.35f,0.08f},kCrackCore[3]={1.0f,0.85f,0.5f};
// The crater (once a show, on the impact or a seek past it): the wide scorched crack field and its hot core.
void Crater(Show& s,int frame) noexcept {
    if(s.craterMade || frame<kStormEnd)return;
    s.craterMade=true;
    const float life=CraterLifeAt(frame),since=static_cast<float>(frame-kStormEnd)/kFps;
    if(!(life>0.0f))return;
    sh::GroundCrack c{};
    std::memcpy(c.center,s.at,sizeof(c.center));
    c.radius=kCraterRadius;c.thickness=12.0f;c.cells=10.0f;c.crackWidth=0.06f;
    std::memcpy(c.color,kCrackColor,sizeof(c.color));std::memcpy(c.core,kCrackCore,sizeof(c.core));
    c.intensity=4.0f;c.glowLife=kCraterHeat>since+0.5f ? kCraterHeat-since : 0.5f;c.scorch=0.85f;
    c.seed=static_cast<std::uint32_t>(s.seed>>8)|1u;
    c.env=sh::Envelope{life,0.05f,kCraterFadeOut};
    const bool wide=sh::Spawn(c)!=0;
    c.radius=kCraterCoreRadius;c.thickness=8.0f;c.cells=4.0f;c.intensity=6.0f;
    c.glowLife=kCraterCoreHeat>since+0.5f ? kCraterCoreHeat-since : 0.5f;c.seed^=0x5A5Au;
    const bool core=sh::Spawn(c)!=0;
    Log("ULTIMATE show %08X:%u: the crater at (%.0f,%.0f,%.0f), %.0f s left%s",s.key.origin,s.key.serial,s.at[0],s.at[1],s.at[2],
        life,wide && core ? "" : ": not made (gpufx off)");
}
void RunesFrame(Show& s,int frame) noexcept {
    if(frame<0 || frame>=kAfterEnd)return;
    bool made=true;
    const float base=ColumnBase(s);
    const float x=s.at[0],z=s.at[2];
    // the layers, each a disc and its inner disc turning the other way
    for(int i=0;i<kLayers;++i) {
        const LayerPose p=LayerAt(i,frame);
        if(!p.shown)continue;
        const float k=LayerIntensity(i)*p.glow,y=base+p.lift;
        const float* const col=kLayerColor[i];
        float inner[3];Mix(col,kLayerColor[(i+3)%kLayers],0.5f,inner);
        const float soft=p.lift<10.0f ? 2.0f : 1.0f;
        made=Rune(x,y,z,p.radius,p.angle,col,k,LayerLine(i),LayerSeed(s.seed,i),soft) && made;
        made=Rune(x,y+0.2f,z,p.radius*kInnerSize,p.inner,inner,0.8f*k,LayerLine(i)*1.3f,LayerSeed(s.seed,i+kLayers),soft) && made;
    }
    // the axis through the gathering column, the slam's beam behind the falling one
    const AxisBeam a=AxisAt(frame);
    if(a.shown) {
        const float from[3]={x,base+a.from,z},to[3]={x,base+a.to,z};
        const bool slam=frame>=kSlamAt;
        made=BeamShape(from,to,a.radius,slam ? 0.4f : 0.3f,slam ? kSlamColor : kAxisColor,6.0f*a.glow,0.12f,slam ? 0.0f : 0.15f,
                       static_cast<std::uint32_t>(s.seed)|1u) && made;
    }
    // the pillar for the cannon (the main beam's size) and its haze
    const float pillar=PillarAt(frame);
    if(pillar>0.0f) {
        float top[3];BeamTop(s,frame,top);
        made=BeamShape(top,s.at,pillar,0.35f,kPillarColor,7.0f,0.1f,0.0f,static_cast<std::uint32_t>(s.seed>>16)|1u) && made;
        made=BeamShape(top,s.at,pillar*kPillarHaze,0.0f,kHazeColor,1.5f,0.05f,0.0f,static_cast<std::uint32_t>(s.seed>>24)|1u) && made;
    }
    // the impact's flash
    const ImpactPose im=ImpactAt(frame);
    if(im.shown && im.radius>0.0f) {
        sh::GlowSphere g{};
        std::memcpy(g.center,s.at,sizeof(g.center));g.center[1]+=0.3f*im.radius;
        g.radius=im.radius;std::memcpy(g.color,kFlashColor,sizeof(g.color));
        g.intensity=im.glow;g.hardness=0.5f;g.soft=4.0f;g.env=kOneFrame;
        made=sh::Spawn(g)!=0 && made;
    }
    // a rune ring on every shock wave's front
    for(int w=0;w<kWaveCount;++w) {
        const float k=WaveRuneGlow(w,frame);
        if(!(k>0.0f))continue;
        const WavePose p=WaveAt(w,frame);
        const float y=(kWaves[w].sky ? s.at[1] : s.plane[0])+kWaves[w].lift;
        made=Rune(x,y,z,p.radius,p.angle,kWaveColor,k,0.004f,LayerSeed(s.seed,100+w),3.0f) && made;
    }
    // the seal burnt into the ground, and the crater
    const float seal=SealGlow(frame);
    if(seal>0.0f)
        made=Rune(x,s.at[1]+0.3f,z,kSealRadius,0.05f*static_cast<float>(frame-kStormEnd)/kFps,kSealColor,seal,0.006f,
                  LayerSeed(s.seed,200),3.0f) && made;
    Crater(s,frame);
    if(!made && !s.runesSaid) {
        s.runesSaid=true;
        Log("ULTIMATE show %08X:%u: the rune column is not drawn (gpufx is off: GpuFx in the ini); its circles, rounds and "
            "sky play on",s.key.origin,s.key.serial);
    }
}

// Every round the show fires preloaded this mission: a show is the bursts' rounds as much as its beams (a show begun
// with the beam's alone drew its storm and its rings with no damage under them).
constexpr EmcRound kShowRounds[]={EmcRound::ultSight,EmcRound::ultBolt,EmcRound::ultSpark,EmcRound::ultBeam,EmcRound::ultCore,
                                  EmcRound::ultBlast,EmcRound::ultGather};
bool ShowRoundsReady() noexcept {
    for(const EmcRound r:kShowRounds)if(!EmcRoundReady(r))return false;
    return true;
}

// ---- online (ultimate_net_protocol.h) ----
// The show's message, its caller the reference taken when it began (Show::callerRef), or false (the caller had none: no
// player of this mission's, nobody else would find it).
bool Message(const Show& s,ultimate_net::Kind kind,ultimate_net::Msg& m) noexcept {
    m=ultimate_net::Msg{};
    m.kind=kind;m.origin=s.key.origin;m.serial=s.key.serial;
    m.frame=s.done<0 ? 0 : s.done>kAfterEnd ? kAfterEnd : s.done;
    m.seed=s.seed;m.damage=s.damage;
    std::memcpy(m.at,s.at,12);std::memcpy(m.plane,s.plane,sizeof(m.plane));
    if(!netref::IsPlayer(s.callerRef))return false;
    std::memcpy(m.caller,s.callerRef,32);
    return true;
}
// This machine's show `s` to every peer that has the channel (or to `peer` alone).
void Send(Show& s,ultimate_net::Kind kind,std::uint32_t peer=0) noexcept {
    if(s.remote || !plugin_net::Ready())return;
    ultimate_net::Msg m;
    unsigned char bytes[ultimate_net::kWire];
    if(!Message(s,kind,m) || !ultimate_net::Encode(m,bytes,sizeof(bytes)))return;
    if(kind==ultimate_net::Kind::keep) {
        // A state message, one stream per show slot of this machine's (ultimate_net_protocol.h KeepState).
        const auto key=plugin_net::StateKey(plugin_net::StateStream::ultimateKeep,static_cast<std::uint32_t>(&s-shows));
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
}
// Show `s` (slot `i`) over: its rounds and discs deleted, the sky let go of (the last brings it back), its end said.
void Finish(int i,const char* why) noexcept {
    Show& s=shows[i];
    if(!s.on)return;
    if(!s.remote)Send(s,ultimate_net::Kind::end);
    DropRounds(s);
    DiscsDrop(s);
    if(s.skyHeld) {
        s.skyHeld=false;
        if(sky.refs.Release(GameFrame(),static_cast<std::uint64_t>(kSkyBackSec*kFps)))SkyBack(kSkyBackSec);
    }
    Log("ULTIMATE %s show %08X:%u over (%s): %d bursts, %d not shown for want of their round",s.remote ? "a peer's" : "this machine's",
        s.key.origin,s.key.serial,why,s.bursts,s.burstsLost);
    table.Release(i);
    Clear(s);
}

// The caller still there (its weak reference's object alive)? Gone: no more rounds (C: before 2026-10-20 the show kept
// firing rounds by a pointer to the freed object).
void CheckCaller(Show& s) noexcept {
    bool live=false;
    __try { live=objref::Exists(s.caller); } __except(EXCEPTION_EXECUTE_HANDLER){live=false;}
    if(live || !s.live)return;
    s.live=false;s.by=nullptr;
    DropRounds(s);
    Log("ULTIMATE show %08X:%u: its caller is gone (left, or deleted): no more rounds, its effects play out",s.key.origin,s.key.serial);
}

// The frame's events and its lasting state.
void Play(Show& s,int f) noexcept {
    s.done=f;
    SkyFrame(s,f);
    if(f<kAfterEnd) {
        CirclesFrame(s,f);
        WavesFrame(s,f);
        BurstsFrame(s,f);
    }
    switch(PhaseAt(f)) {
        case Phase::charge: ChargeFrame(s,f); break;
        case Phase::storm: StormFrame(s,f-kChargeEnd); break;
        case Phase::cannon: CannonFrame(s,f-kStormEnd); break;
        case Phase::after: AfterFrame(s,f-kCannonEnd); break;
        case Phase::over: break;
    }
}
// Seek to `frame` (E): the rounds that do not last there dropped, the frames before it never played (their bolts, blasts,
// flashes and sounds dropped); its lasting state (the circles, the waves, the aim and gather beams, the main beam, the
// sky) is made by playing the frame itself (Play: SkyFrame, the discs made when missing, CannonFrame's beam on the sought
// frame).
void Seek(Show& s,int frame) noexcept {
    if(PhaseAt(frame)!=Phase::charge)for(auto& a:s.aims)Drop(a);
    if(frame<kGatherAt || frame>=kStormEnd)for(auto& g:s.gather)Drop(g);
    if(!LastingAt(frame).beam){Drop(s.beam);Drop(s.core);}
    s.sought=frame;
    s.start=GameFrame()-static_cast<ULONGLONG>(frame);
    Play(s,frame);
}

void Tick(int i) noexcept {
    Show& s=shows[i];
    CheckCaller(s);
    const int before=s.done;
    if(s.seekTo>=0) {
        const int to=s.seekTo;
        s.seekTo=-1;
        if(to>s.done)Seek(s,to);
    }
    const int frame=static_cast<int>(GameFrame()-s.start);
    const TickPlan p=PlanTick(s.done,frame);
    if(p.seek && p.from<kAfterEnd)Seek(s,p.from);
    else for(int f=p.from;f<=p.to && f<kAfterEnd;++f)Play(s,f);
    // The column drawn for the frame the show is on now, once a tick a frame was played (paused: none, and gpufx keeps the
    // last frame's shapes; one-frame shapes spawned then would pile up unstepped).
    if(s.done>before)RunesFrame(s,s.done);
    if(frame>=kAfterEnd || s.done>=kAfterEnd-1){s.done=kAfterEnd;Finish(i,"its time");return;}
    // The plugin's voices go quiet without a beat (paused: no tick, no beat): the recordings play on with the show.
    if(s.heard && audio::Running())audio::Beat(GameEffectVolume());
}

// A show into slot `i`: the caller held weakly, the numbers as given.
Show& Begin(int i,bool remote,const Key& k,const unsigned char* caller,const float* at,const float* plane,float damage,
            std::uint64_t seed,int frame) noexcept {
    Show& s=shows[i];
    Clear(s);
    s.on=true;s.remote=remote;s.key=k;
    s.caller=ObjRef::Of(caller);
    s.live=objref::Exists(s.caller);
    s.by=s.live ? caller : nullptr;
    std::memcpy(s.at,at,12);
    std::memcpy(s.plane,plane,sizeof(s.plane));
    s.damage=std::isfinite(damage) && damage>0.0f ? damage : 0.0f;
    s.seed=seed;
    s.start=GameFrame()-static_cast<ULONGLONG>(frame);
    // Its warning on the ground (support_warning.h), on every machine: the cleared area until the main beam's last ring.
    if(frame<kCannonEnd)WarnUltimate(s.at,static_cast<ULONGLONG>(kCannonEnd-frame)*1000/kFps);
    (void)audio::ClipsReady();   // the recordings read on their thread from the first call: ready by the first sound
    return s;
}
}  // namespace

bool UltimateStart(const unsigned char* caller,const float* at,float damage,std::uint64_t seed) noexcept {
    if(!caller || !at || !std::isfinite(at[0]+at[1]+at[2]) || !ShowRoundsReady()) {
        Log("ULTIMATE not started: %s",!ShowRoundsReady() ? "its rounds were not preloaded this mission "
            "(python tools/make_ultimate.py, or the installer)" : "no caller / target");
        return false;
    }
    if(!origin)origin=plugin_net::NewOrigin();
    const Key k{origin,serial+1};
    const int i=table.Claim(k,false,0);
    if(i<0) {
        Log("ULTIMATE not started: %d shows play already (the most at once)",kMaxShows);
        return false;
    }
    ++serial;
    float centre[3]={at[0],GroundAt(at[0],at[1],at[2]),at[2]};
    float plane[kGroundCircles];
    for(int c=0;c<kGroundCircles;++c)plane[c]=CirclePlane(centre,c);
    Show& s=Begin(i,false,k,caller,centre,plane,damage,seed,0);
    s.done=-1;
    // Its caller's reference for the peers, taken now (a fallen caller's too: its slot), kept for the show's every message.
    __try {
        if(!EncodeNetRef(caller,s.callerRef) || !netref::IsPlayer(s.callerRef,&s.callerSlot)) {
            std::memset(s.callerRef,0,32);s.callerSlot=-1;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){std::memset(s.callerRef,0,32);s.callerSlot=-1;}
    const float* const by=reinterpret_cast<const float*>(caller+0x90);   // its position (the matrix's last row)
    Log("ULTIMATE show %08X:%u at (%.0f,%.0f,%.0f), %.0f m from the caller, damage %.0f seed %016llX (%d playing): charge %d, "
        "storm %d, cannon %d, after %d frames",k.origin,k.serial,s.at[0],s.at[1],s.at[2],std::hypot(by[0]-s.at[0],by[2]-s.at[2]),
        s.damage,static_cast<unsigned long long>(seed),table.Count(),kChargeEnd,kStormEnd-kChargeEnd,kCannonEnd-kStormEnd,
        kAfterEnd-kCannonEnd);
    if(plugin_net::Ready())Send(s,ultimate_net::Kind::start);
    return true;
}

void UltimateTick() noexcept {
    for(int i=0;i<kMaxShows;++i)if(shows[i].on)Tick(i);
}

// A mission's start (jet_spawn.cpp, with the shells): the circles' objects preloaded when their files are installed.
void PreloadUltimate(void* mgr) noexcept {
    int ready=0;
    for(int i=0;i<kModelCount;++i) {
        circleReady[i]=mgr && preload::Want(preload::Item::ultimate) && jet::ModFileThere(kCircleFiles[i].file);
        if(circleReady[i]){reinterpret_cast<void(*)(void*,const wchar_t*,std::int32_t,std::int32_t)>(image+kPreloadFn)(mgr,kCircleFiles[i].sgo,2,-1);++ready;}
    }
    Log("ULTIMATE preload: %d of %d magic circle models",ready,kModelCount);
}

// A new mission: every show forgotten, nothing touched (their objects and the sky were the last mission's scene's); this
// machine's shows from now on of a new run.
void ResetUltimate() noexcept {
    int n=0;
    for(Show& s:shows) {
        if(!s.on)continue;
        ++n;
        if(!s.remote)Send(s,ultimate_net::Kind::end);
        Clear(s);
    }
    if(n)Log("ULTIMATE a new mission: %d show(s) forgotten",n);
    table.Reset();
    sky.refs.Reset();
    for(bool& o:sky.ours)o=false;
    origin=plugin_net::NewOrigin();serial=0;
}

// ---- the channel (plugin_net.h: ULTS) ----
namespace {
int netLogs=0;
void UpdateUltimateNetwork(const CommandNetworkContext&,std::uint64_t) noexcept {
    if(!plugin_net::Ready())return;
    const ULONGLONG now=GetTickCount64();
    for(Show& s:shows)
        if(s.on && !s.remote && s.done>=0 && now-s.keptAt>=ultimate_net::kKeepMs)Send(s,ultimate_net::Kind::keep);
}
// A peer joined (the room's handshake done): every show of this machine's that plays, at once (it picks them up where they are).
void UltimateNetworkJoined(std::uint32_t peer) noexcept {
    for(Show& s:shows)if(s.on && !s.remote && s.done>=0)Send(s,ultimate_net::Kind::keep,peer);
}
// The room changed (the peer indexes mean other machines now): another machine's shows play on, by their keys (a keep of
// one after the change is the same show: never a second); one whose caller left loses its caller (CheckCaller).
void ResetUltimateNetwork() noexcept {
    for(int i=0;i<kMaxShows;++i)if(shows[i].on && shows[i].remote)table.SetPeer(i,0);
}

bool ReceiveUltimateNetwork(std::uint32_t peer,const char* puid,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    ultimate_net::Msg m;
    if(!ultimate_net::Decode(bytes,size,m)) {
        if(netLogs++<16)Log("ULTIMATE NET peer %u: a message that does not read (%zu bytes): dropped",peer,size);
        return true;
    }
    // The caller must be the sender's own player (a peer never starts a show for another machine's): found here, fallen too
    // (a show plays on after its caller fell), by its PUID; not here (left, deleted), by its slot's member (SenderOwns).
    NetResolved who{};
    bool sender=false;
    __try { sender=ResolveNetRef(m.caller,NetLife::present,&who) && SenderOwns(who,puid); } __except(EXCEPTION_EXECUTE_HANDLER){sender=false;}
    if(!sender) {
        if(netLogs++<16)Log("ULTIMATE NET peer %u: show %08X:%u names a caller that is not its sender's player: dropped",peer,m.origin,m.serial);
        return true;
    }
    const Key k{m.origin,m.serial};
    // Found: its rounds fired by it (their damage zeroed here: jet_bay.cpp ShellMake); not here: the looks alone.
    const unsigned char* const caller=who.found ? static_cast<const unsigned char*>(who.obj.obj) : nullptr;
    switch(table.Receive(k,m.kind==ultimate_net::Kind::end)) {
    case Act::none:
        // An end of a show not played here: ended all the same (a keep, a state message, sent before it may come after).
        if(m.kind==ultimate_net::Kind::end)table.Ended(k);
        break;
    case Act::begin: {
        if(!ShowRoundsReady()) {
            if(netLogs++<16)Log("ULTIMATE NET peer %u's show %08X:%u: this machine's rounds are not preloaded: not played here",
                                peer,m.origin,m.serial);
            break;
        }
        const int i=table.Claim(k,true,peer);
        if(i<0){Log("ULTIMATE NET peer %u's show %08X:%u: %d shows play already: not played here",peer,m.origin,m.serial,kMaxShows);break;}
        const int from=StartFrame(m.frame);
        Show& s=Begin(i,true,k,caller,m.at,m.plane,m.damage,m.seed,from);
        s.done=-1;   // its first tick plays frame 0 on, or seeks when the caller is past kMostCatchUp already
        std::memcpy(s.callerRef,m.caller,32);s.callerSlot=who.slot;
        if(!caller)Log("ULTIMATE NET peer %u's show %08X:%u: its caller is not here: its looks alone",peer,k.origin,k.serial);
        Log("ULTIMATE NET peer %u's show %08X:%u (%s at frame %d) at (%.0f,%.0f,%.0f), seed %016llX: played here from frame %d",
            peer,k.origin,k.serial,m.kind==ultimate_net::Kind::start ? "started" : "heard",m.frame,m.at[0],m.at[1],m.at[2],
            static_cast<unsigned long long>(m.seed),from);
        break;
    }
    case Act::follow: {
        const int i=table.Find(k);
        Show& s=shows[i];
        if(!s.remote || s.callerSlot!=who.slot)break;   // not this caller's show (a key of this machine's own, another caller's)
        table.SetPeer(i,peer);
        if(Behind(s.done,m.frame)) {
            s.seekTo=StartFrame(m.frame);
            if(netLogs++<64)Log("ULTIMATE NET show %08X:%u is at frame %d here, its caller at %d: catching up",k.origin,k.serial,s.done,m.frame);
        }
        break;
    }
    case Act::stop: {
        Show& s=shows[table.Find(k)];
        if(!s.remote || s.callerSlot!=who.slot)break;
        const int to=EndSeek(s.done,m.frame);
        if(to>s.done)s.seekTo=to;
        Log("ULTIMATE NET peer %u ended show %08X:%u at its frame %d%s",peer,k.origin,k.serial,m.frame,to>=0 ? ": winding it down" : "");
        break;
    }
    }
    return true;
}
}  // namespace

plugin_net::Channel UltimateNetChannel() noexcept {
    plugin_net::Channel c;
    c.name="ultimate";c.magic=ultimate_net::kMagic;c.version=ultimate_net::kVersion;
    c.minSize=c.maxSize=ultimate_net::kWire;c.takesState=&ultimate_net::KeepState;
    c.receive=&ReceiveUltimateNetwork;c.update=&UpdateUltimateNetwork;c.reset=&ResetUltimateNetwork;c.joined=&UltimateNetworkJoined;
    return c;
}
}  // namespace crew
