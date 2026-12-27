// Jet engine sound (ini JetSound / JetSoundVolume, docs/re/sound-re.md §5, docs/plans/feature-wt-sound.md 「引擎」): every plugin jet
// (the NPC jets, drones and gunships and the rotor-flown carriers, jet.cpp; the player's jet, playerjet.cpp; the other
// players' online) carries War Thunder's EJ200 (sound_engine.h): its layers (idle and full power behind and ahead, the
// afterburner, the turbine's whine near, the far roar) cross-faded and pitched by the spooling rpm, faded over the
// distance and the cone (where the camera is round its nose), placed among the speakers (surround.h), shifted by the
// Doppler effect and heard late by the speed of sound (what is heard left the jet when the sound's travel time equals
// its age: engine::Retarded). The jet the local player sits in plays the player's event, every other one the AI's.
// The game has no jet engine sound and no Doppler (it pans and fades each of its sounds itself from the camera, with
// no velocity anywhere), so the plugin plays the engine through its own voices (jetaudio.cpp) and mixes it here, as
// the game would: from the camera (the sound system's listener 0, SoundSystem +0x58: its position and its matrix's
// inverse), at the game's master and effect volume (GameStatus +0x2E8 / +0x2F0) times JetSoundVolume.
// Doppler ratio (c - v_listener.u) / (c - v_source.u), u the unit line from the jet to the camera, c kSoundSpeed.
// The same listener places the ground vehicles' sounds (SoundAt, vehsound.cpp).
// Besides the engines, War Thunder's air (jet_air.h): another jet's passby whoosh as it goes by close (ducking the
// other engines a moment), the own jet's wind and its airframe under g; each with its ini switch (JetSoundPassby,
// JetSoundPassbyDuck, JetSoundWind, JetSoundOverload), read every frame.
// The stock 506's rotor loop the jets were built on is silenced in their SGOs (tools/make_jets.py); the lock-on beeps
// of NPC seats are silenced here (LockSound).
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "objref.h"
#include "origin_shift.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "plugin_body.h"
#include "jet.h"
#include "sound.h"
#include "npcai.h"
#include "support_call.h"
#include "transport.h"
#include "jetaudio.h"
#include "jetsound_state.h"
#include "jet_internal.h"
#include "wing_engine.h"
#include "stores.h"
#include "layout.h"
#include "memory.h"
#include "sound_place.h"
#include "atmosphere.h"
#include "sound_engine.h"
#include <new>
#include "surround.h"
#include "jet_mix.h"
#include "jet_hearing.h"
#include "edf/step_objects.h"
#include "jet_air.h"
#include "wind_runtime.h"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace crew {
namespace {
constexpr std::size_t kSoundSystem=0x20B2948,kGameStatus=0x20B2890;
constexpr unsigned kPlayPreset=0x7B4510;
constexpr std::size_t kPresetBank=0x20;   // SePreset: its cue (the bank: null plays nothing, 0x7B4510)
// The listeners (0x7AF3E0 rebuilds them every frame from the cameras): a vector at SoundSystem +0x58 (count +0x68)
// of 0x50-byte entries: the camera's position, then the four rows of its world matrix's inverse (a point's camera
// coordinates p.x R1 + p.y R2 + p.z R3 + R4; +x is the camera's left, +z ahead: the game's pan atan2(-x, z), 0x7ACD20).
constexpr std::size_t kListeners=0x58,kListenerCount=0x68,kListenerFloats=soundplace::kListenerFloats;
constexpr std::size_t kMasterVolume=0x2E8,kEffectVolume=0x2F0;
constexpr float kJetSize=15.0f;   // m: a fighter's length, how wide it is heard near (surround.h SpreadAt)
constexpr float kFarAt=2500.0f;                  // the air's dulling at its fullest this far
constexpr float kJetTop=245.0f;                  // m/s: the fastest attack speed (jet.cpp kKinds' interceptor), a
                                                 // jet of no record's (another machine's) top: its speed_relative
constexpr float kListenerJump=60.0f;             // a camera moving this far in a frame cut: no velocity from it
constexpr ULONGLONG kStaleMs=200;                // a jet not seen this long (game ms) is gone: heard out, faded (Mix)
// The jets heard at once: every one there is (an entry made for each as it comes, below), up to the voice pool
// (audio::kLoopPool: each one heard takes a voice at least). 32 before 2026-11-27 (the user: 「全发声不行吗，为什么非得
// 32 个」): a table of the plugin's own, no limit of the machine's (docs/plans/feature-wt-sound.md 「声道的上限」).
constexpr int kMostJets=audio::kLoopPool;

struct Sound {
    ObjRef ref;
    int voice[engine::kMostEventLayers]{};   // each layer's loop (jetaudio.h OpenWtLoop) + 1, 0: none
    const engine::Event* event=nullptr;      // the event its voices are of (the player's or the AI's)
    engine::Spool spool{};
    engine::Inputs heard{};                  // the parameters last heard (its one-shots cross from them)
    bool hasHeard=false;
    unsigned turn=0;                         // the one-shots' variants in turn
    float last[3]{},vel[3]{},speed=0.0f;
    ULONGLONG lastFrame=0,seen=0,logAt=0;
    bool supersonic=false,insideCone=false,velocityKnown=false;
    ULONGLONG lastBoom=0;
    bool jetPass=false;
    // The mix (Mix, jet_mix.h): what it is heard at, and whether at all.
    float level=0.0f;                        // JetSoundVolume times its engine's gain (jetsound::For), set by Step
    bool own=false;                          // the local player's (the player's event)
    bool gone=false,dead=false;              // no longer stepped (deleted, stale, its engine off; a wreck): its trail
                                             // played on until its last sample is heard (caught), then faded out
    bool caught=false;
    bool mixed=false,ranked=false;           // through Mix once; among the loudest heard (jetmix::Rank)
    float presence=0.0f;                     // jetmix::Step: 0 unheard .. 1 at its level
    float loud=0.0f;                         // its layers' sum as heard now, before its presence (the ranking's)
    float distance=0.0f;                     // m from the camera, as heard (Mix): the farthest not heard gives way
    float g=1.0f;                            // its load factor (jetair::LoadFactor), smoothed
    float seed[2]{};                         // its pitch randomizers' picks (engine::kSeed, kSeed2), drawn as it comes
    bool armed=true;                         // a passby may start (jetair::Fires; again once its closest is behind)
};
using jetmix::Hearing;
// One jet's entry: its sound, what it is heard as and its past (the trail is the largest part).
struct Entry { Sound s; Hearing h; engine::Trail trail; };
// One entry a jet, made on the heap as the jets come (none for a mission with no jet; not in the image: 1.5 MB of
// .data committed for every player otherwise, tests/plugin_image_size_guard.py) and never freed: a jet gone leaves
// its entry to the next one, a pointer to one stays good.
Entry* rows[kMostJets]{};
int rowCount=0;
bool noHeap=false;
bool sigOk=false,broken=false,started=false;
float listener[kListenerFloats]{},listenerVel[3]{};
bool hasListener=false;
// The streaming world moved the local origin: the jets' last places and trails, the listener and its inverse matrix's last row.
OriginShiftHook originShift([](const float* off) noexcept {
    for(int i=0;i<rowCount;++i){AddOffset(rows[i]->s.last,off);engine::MoveOrigin(rows[i]->trail,off);}
    if(!hasListener)return;
    AddOffset(listener,off);
    float* const r=listener+4;
    for(int c=0;c<3;++c)r[12+c]-=off[0]*r[c]+off[1]*r[4+c]+off[2]*r[8+c];
});
ULONGLONG listenerFrame=0;
unsigned rng=0x9E3779B9u;

// A passby playing (jetair): the jet it is of followed while its entry is that jet's, its tracks' voices.
struct Passby {
    bool on=false;
    int row=-1;
    ObjRef ref;
    float age=0.0f,kmh=0.0f;
    SoundPlace p{};
    int voice[jetair::kTracks]{};            // jetaudio.h OpenWtOnce + 1, 0: none (yet, or ended)
    int variant[jetair::kTracks]{};
    bool started[jetair::kTracks]{};
    float ends[jetair::kTracks]{};           // its age (s) as each track's recording ends
};
Passby passbys[jetair::kMostPassbys];
unsigned passbyTurn=0;
int airVoice[wind::kEars][3]{};              // wind low/high and airframe loops + 1 per local cockpit
constexpr int kAirClip[3]={wt::k_jet_wind_low,wt::k_jet_wind_high,wt::k_jet_overload};

struct Sig { unsigned rva; unsigned char bytes[12]; std::size_t size; };
const Sig kSigs[]={
    {0x7AF4BC,{0x49,0x8B,0x46,0x68},4},   // the listeners' count: mov rax,[r14+68h]
    {0x7AF4E6,{0x49,0x03,0x4E,0x58},4},   // ...and their array: add rcx,[r14+58h]
    {0x705950,{0x48,0x8B,0x0D,0xF1,0xCF,0x9A,0x01},7},   // the frame's update on the SoundSystem: mov rcx,[EDF+0x20B2948]
};
const unsigned char kPlayPresetSig[]={0x48,0x83,0xEC,0x48,0x48,0x8B,0x41,0x20,0x48,0x85,0xC0,0x75};   // returns with no bank
// The lock-on tick's two plays: lea rcx,[rbx+0CC0h] / lea rcx,[rbx+0D40h] (the presets' places in a weapon).
const unsigned char kLockSearchSig[]={0x48,0x8D,0x8B,0xC0,0x0C,0x00,0x00};
const unsigned char kLockDoneSig[]={0x48,0x8D,0x8B,0x40,0x0D,0x00,0x00};

// Whether the game thread is inside a call on the jets' voices (jetaudio.cpp): a fault there may be the voices'
// own (a voice gone bad, the engine under them), and then nothing of theirs may be called again (Recover).
bool inAudio=false;
int VoicesFree() noexcept { inAudio=true;const int n=audio::LoopsFree();inAudio=false;return n; }
int OpenVoice(int group) noexcept {
    inAudio=true;
    const int l=group<0 ? audio::OpenLoop(-group-1) : audio::OpenWtLoop(group);
    inAudio=false;return l;
}
void SetVoice(int loop,const audio::Heard& h) noexcept { inAudio=true;audio::SetLoop(loop,h);inAudio=false; }
void CloseVoice(int loop) noexcept { inAudio=true;audio::CloseLoop(loop);inAudio=false; }
void ShotVoice(int group,int variant,const audio::Heard& h) noexcept { inAudio=true;audio::PlayWt(group,variant,h);inAudio=false; }
bool There(int group) noexcept { inAudio=true;const bool t=audio::WtThere(group);inAudio=false;return t; }
int OpenOnce(int group,int variant) noexcept { inAudio=true;const int l=audio::OpenWtOnce(group,variant);inAudio=false;return l; }
float Seconds(int group,int variant) noexcept { inAudio=true;const float t=audio::WtSeconds(group,variant);inAudio=false;return t; }
void CloseVoices(Sound& s) noexcept {
    for(int& l:s.voice){if(l)CloseVoice(l-1);l=0;}
}
void ClosePassby(Passby& b) noexcept {
    for(int& l:b.voice){if(l)CloseVoice(l-1);l=0;}
    b=Passby{};
}
void CloseAir() noexcept {
    for(Passby& b:passbys)ClosePassby(b);
    for(auto& bank:airVoice)for(int& l:bank){if(l)CloseVoice(l-1);l=0;}
}
// A -0.5..0.5 pick (xorshift: the pitch randomizers', ours).
float Pick() noexcept {
    rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;
    return static_cast<float>(rng>>8)/16777216.0f-0.5f;
}
void BeatVoices(float volume) noexcept { inAudio=true;audio::Beat(volume);inAudio=false; }

// The filter of every guarded call here: it runs before the stack unwinds, still inside the faulting call, so it
// only logs and decides; the voices are stopped by the handler (Recover).
int Fault(const EXCEPTION_POINTERS* e) noexcept {
    const auto r=e->ExceptionRecord;
    Log("SOUND fault on a jet's engine sound (%08lX at EDF+%llX, %s): jet sounds off until the game restarts",r->ExceptionCode,
        static_cast<unsigned long long>(static_cast<const unsigned char*>(r->ExceptionAddress)-image),
        inAudio ? "in the voices: they are let go of, unstopped" : "in the game's memory");
    broken=true;
    return EXCEPTION_EXECUTE_HANDLER;
}

// The handler's half (the stack unwound): every jet's sound forgotten. Other audio consumers keep beating the shared
// engine, so the watchdog never silences these loops: a fault in the game's memory leaves the voices sound and they
// are closed here. A fault inside a voice call leaves no voice trustworthy (a bad pointer in the slots, or the engine
// itself): calling DestroyVoice on one could fault again, outside any guard, so they are let go of untouched (their
// slots stay taken in jetaudio; with `broken` no jet opens one again).
void Recover() noexcept {
    const bool voicesOk=!inAudio;
    inAudio=false;
    for(int i=0;i<rowCount;++i){Sound& s=rows[i]->s;if(voicesOk)CloseVoices(s);s=Sound{};}
    if(voicesOk)CloseAir();
    else{for(Passby& b:passbys)b=Passby{};for(auto& bank:airVoice)for(int& l:bank)l=0;}
}

void Silence(Sound& s) noexcept {
    CloseVoices(s);
    s=Sound{};
}

// A new entry on the heap (out of line: Step's guarded caller carries no allocation), or nullptr (logged once).
__declspec(noinline) Entry* NewEntry() noexcept {
    Entry* const e=new(std::nothrow) Entry{};
    if(!e && !noHeap){noHeap=true;Log("SOUND jet engine sound: no heap for jet %d's entry: it and any after it stay silent",rowCount+1);}
    return e;
}

// The jet's entry (`pos`: where it is now; its index in rows, -1 none): a free one, else a new one; with kMostJets
// made (as many as the voices), that of the farthest not heard (ranked out, faded to nothing: taking it is silent) if
// `pos` is nearer by the ranking's margin (no two jets out of the ranking taking each other's entry frame by frame,
// each one's trail started over every time).
int EntryFor(const unsigned char* v,const float* pos) noexcept {
    int at=-1;
    for(int i=0;i<rowCount;++i)if(!rows[i]->s.ref){at=i;break;}
    if(at<0 && rowCount<kMostJets)if(Entry* const e=NewEntry()){rows[rowCount]=e;at=rowCount++;}
    if(at<0 && hasListener) {
        float d2=0.0f;
        for(int i=0;i<3;++i)d2+=(pos[i]-listener[i])*(pos[i]-listener[i]);
        const float d=std::sqrt(d2)*jetmix::kKeepMargin;
        for(int i=0;i<rowCount;++i) {
            const Sound& o=rows[i]->s;
            if(o.mixed && !o.ranked && !(o.presence>0.0f) && o.distance>d && (at<0 || o.distance>rows[at]->s.distance))at=i;
        }
    }
    if(at<0)return -1;
    Sound& s=rows[at]->s;
    Silence(s);
    s.ref=ObjRef::Of(v);
    s.seed[0]=Pick();s.seed[1]=Pick();
    rows[at]->trail.count=0;
    return at;
}

float Clamp01(float x) noexcept { return x<0.0f ? 0.0f : x>1.0f ? 1.0f : x; }
float Dot(const float* a,const float* b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }

// The game's volume for its effects: master times effects (each 0..1).
float GameVolume() noexcept {
    const unsigned char* const gs=At<const unsigned char*>(image,kGameStatus);
    if(!gs || !Readable(gs+kMasterVolume,12))return 1.0f;
    const float m=At<float>(gs,kMasterVolume),e=At<float>(gs,kEffectVolume);
    return std::isfinite(m) && std::isfinite(e) ? Clamp01(m)*Clamp01(e) : 1.0f;
}

// Where a sound at `pos` moving `vel` (m/s; nullptr: still) is heard from the camera (sound_place.h); false with no
// listener.
bool Place(const float* pos,const float* vel,SoundPlace* out) noexcept {
    if(!hasListener)return false;
    *out=soundplace::Place(listener,listenerVel,pos,vel);
    return true;
}

// Whether the local player sits in `v` (any seat): its own jet, heard as the player's event.
bool Own(unsigned char* v) noexcept {
    const unsigned n=SeatCount(v);
    for(unsigned i=0;i<n && i<8;++i)if(SeatRider(SeatAt(v,i))==Rider::player)return true;
    return false;
}

// `s`'s layers heard as `h` (n of them) from `p` at `gain`: a voice opened for each loud enough, closed once quiet (a
// gain of 0 closes them all).
// Each layer through its own WT low-pass where it has one (JetSoundWtLowpass), else the air's dulling.
void Voices(Sound& s,const engine::Heard* h,int n,const SoundPlace& p,float gain,float doppler) noexcept {
    const float spread=surround::SpreadAt(p.distance,kJetSize,0.0f),air=audio::AirCutoff(p.distance/kFarAt);
    const bool wtLp=Cfg().jetSoundWtLowpass;
    for(int k=0;k<engine::kMostEventLayers;++k) {
        int& l=s.voice[k];
        const float g=k<n ? gain*h[k].gain : 0.0f;
        if(l && !(g>=engine::kCloseGain)){CloseVoice(l-1);l=0;continue;}
        if(!l && g>engine::kOpenGain)l=OpenVoice(h[k].clip)+1;   // none free (or not there): again next frame
        const float cutoff=wtLp && h[k].cutoff>0.0f ? h[k].cutoff : air;
        if(l)SetVoice(l-1,audio::Heard{g,p.side,p.front,spread,h[k].ratio*doppler,cutoff,false});
    }
}

// A passby of the jet in row `row` heard as `h` (jetair): a free one, else the furthest playing if farther (WT's
// stealing; ours: a nearer one kept, the new one not played).
void StartPassby(int row,const Hearing& h) noexcept {
    int at=-1;
    for(int i=0;i<jetair::kMostPassbys;++i)if(!passbys[i].on){at=i;break;}
    if(at<0)
        for(int i=0;i<jetair::kMostPassbys;++i)
            if(passbys[i].p.distance>h.p.distance && (at<0 || passbys[i].p.distance>passbys[at].p.distance))at=i;
    if(at<0)return;
    Passby& b=passbys[at];
    ClosePassby(b);
    b.on=true;b.row=row;b.ref=rows[row]->s.ref;b.p=h.p;
    b.kmh=std::sqrt(Dot(h.rel,h.rel))*3.6f;
    const unsigned t=passbyTurn++;
    constexpr int kClip[jetair::kTracks]={wt::k_jet_passby_close,wt::k_jet_passby_med,wt::k_jet_passby_far,
                                          wt::k_jet_passby_fast};
    for(int k=0;k<jetair::kTracks;++k) {
        b.variant[k]=static_cast<int>(t%static_cast<unsigned>(wt::kVariants[kClip[k]]));
        b.ends[k]=(k==jetair::kClose ? jetair::kCloseAt : 0.0f)+Seconds(kClip[k],b.variant[k]);
    }
    if(b.kmh<jetair::kFastFrom)b.started[jetair::kFast]=true;   // the speed sheet's: not below it
    if(Cfg().debug)Log("SOUND jet passby at %.0f m, %.0f km/h (slot %d)",h.p.distance,b.kmh,at);
}

bool SameRef(const ObjRef& a,const ObjRef& b) noexcept { return a.obj && a.obj==b.obj && a.ctrl==b.ctrl; }

// Every passby's frame (`dt` s): following its jet, its tracks opened as their time comes and closed as they end.
void PassbyVoices(float dt) noexcept {
    constexpr int kClip[jetair::kTracks]={wt::k_jet_passby_close,wt::k_jet_passby_med,wt::k_jet_passby_far,
                                          wt::k_jet_passby_fast};
    const float volume=Cfg().jetSoundVolume;
    for(Passby& b:passbys) {
        if(!b.on)continue;
        if(!Cfg().jetSoundPassby){ClosePassby(b);continue;}   // switched off
        b.age+=dt;
        if(b.row>=0 && b.row<rowCount && SameRef(rows[b.row]->s.ref,b.ref) && rows[b.row]->h.r)b.p=rows[b.row]->h.p;
        const jetair::Gains gains=jetair::PassbyAt(b.p.distance,b.kmh,b.variant[jetair::kFast]);
        const float spread=surround::SpreadAt(b.p.distance,jetair::kPassbySize,jetair::kPassbyLeast);
        const float cutoff=audio::AirCutoff(b.p.distance/kFarAt);
        bool playing=false;
        for(int k=0;k<jetair::kTracks;++k) {
            int& l=b.voice[k];
            if(!b.started[k] && b.age>=(k==jetair::kClose ? jetair::kCloseAt : 0.0f)) {
                b.started[k]=true;
                l=OpenOnce(kClip[k],b.variant[k])+1;   // none free: that track not heard
            }
            if(l && b.age>=b.ends[k]){CloseVoice(l-1);l=0;}
            if(l)SetVoice(l-1,audio::Heard{volume*gains.g[k],b.p.side,b.p.front,spread,1.0f,cutoff,false});
            playing=playing || l || !b.started[k];
        }
        if(!playing)b=Passby{};
    }
}
// The other jets' engines' gain under the passbys playing (their snapshot; JetSoundPassbyDuck).
float PassbyDuck() noexcept {
    if(!Cfg().jetSoundPassbyDuck || !Cfg().jetSoundPassby)return 1.0f;
    float most=0.0f;
    for(const Passby& b:passbys)if(b.on){const float i=jetair::DuckAt(b.age);most=i>most ? i : most;}
    return jetair::DuckGain(most);
}

// The own jet's wind and airframe (jetair), at the camera (all round), from `s` (nullptr: none flown now).
void AirVoices(unsigned bank,const Sound* s,const engine::Sample* x,const wind::Cue* field,float mix) noexcept {
    float g[3]{};
    if(s && x) {
        const float k=Cfg().jetSoundVolume*Cfg().jetSoundAirVolume*jetmix::Gain(s->presence);
        if(Cfg().jetSoundWind) {
            // A viewport may become available one frame after the aircraft.
            // Keep altitude and ambient wind on that transition as well.
            const float top=x->in.v[engine::kSpeedShare]>.01f ?
                (std::max)(50.f,x->in.v[engine::kSpeed]*100.f/x->in.v[engine::kSpeedShare]) : 3.6f*kJetTop;
            const float eas=field ? field->Equivalent() :
                (wind::Vector(x->vel)-gpufx::FlightWind(x->pos)).Speed()*atmo::AtWorld(x->pos[1]).root;
            const float kmh=3.6f*eas,share=std::clamp(kmh*100.f/top,0.f,100.f);
            const jetair::Wind w=jetair::WindAt(share,kmh);
            if(field && Cfg().gpuFxProbe) {
                static ULONGLONG reported[wind::kEars]{};
                const auto now=GameMs();
                if(now-reported[bank]>=1000) {
                    reported[bank]=now;
                    Log("WIND jet loops EAS=%.1f km/h share=%.1f q=%.1f exposure=%.2f side=%.2f listener=%u",
                        kmh,share,field->q,field->exposure,field->side,bank);
                }
            }
            const float airGain=k*(field ? field->exposure : 1.f);
            g[0]=airGain*w.low;g[1]=airGain*w.high;
        }
        if(Cfg().jetSoundOverload)g[2]=k*jetair::OverloadAt(x->in.v[engine::kG]);
    }
    for(int i=0;i<3;++i) {
        int& l=airVoice[bank][i];
        if(l && !(g[i]>=engine::kCloseGain)){CloseVoice(l-1);l=0;continue;}
        if(!l && g[i]>engine::kOpenGain)l=OpenVoice(kAirClip[i])+1;
        // Two listeners share the speakers. Keep each pilot's start/stop
        // threshold independent of the other pilot entering a cockpit.
        if(l && field && i<2)
            SetVoice(l-1,audio::Heard{mix*g[i],field->side,field->front,.42f,1.f,22000.f-19000.f*field->muffle,false});
        else if(l)SetVoice(l-1,audio::Heard{mix*g[i],0.0f,1.0f,1.0f,1.0f,22000.0f,false});
    }
}

// `v`'s live NPC flight (jet.cpp): one stepped lately, a stationary carrier's hover too. A retained entry alone
// (Adopt/hand-back, or an old command) is not evidence of an engine running.
const jet::Jet* LiveNpc(const unsigned char* v,ULONGLONG ms) noexcept {
    const jet::Jet* const j=jet::FindJet(v);
    return j && !j->reap && j->lastStep && ms-j->lastStep<=kStaleMs ? j : nullptr;
}

// A jet no longer heard from here (its engine off, a wreck): its trail plays on (Mix) until caught up, then fades.
void Stop(Sound& s,bool dead) noexcept {
    if(!s.gone && Cfg().debug)Log("SOUND jet %s: %s, heard on for its sound's way here, then faded",s.own ? "own" : "ai",
                                  dead ? "wrecked" : "engine off");
    s.gone=true;s.dead=s.dead || dead;
}

jetmix::Params MixParams() noexcept {
    jetmix::Params m{};
    m.fadeIn=m.fadeOut=Cfg().jetSoundFade;
    m.reach=Cfg().jetSoundFar;
    const int most=Cfg().jetSoundMostHeard;
    m.most=most<1 ? 0 : most>kMostJets ? kMostJets : most;   // 0: every jet
    return m;
}

constexpr engine::Event ArsenalEngine(int clip,float minDistance,float maxDistance,float gainDb) noexcept {
    engine::Event e{};
    e.groups=1;e.g[0].n=1;
    e.g[0].layer[0]={-clip-1,engine::kRpm,{0.0f,0.0f,3500.0f,4000.0f},0.0f,0.0f,{2000.0f,0.66f},800.0f};
    e.db=gainDb;e.minD=minDistance;e.maxD=maxDistance;e.doppler=0.8f;
    return e;
}
constexpr auto kArsenalProps=ArsenalEngine(audio::kClipArsenalProps,90.0f,1800.0f,-1.5f);
constexpr auto kM101Fan=ArsenalEngine(audio::kClipM101Fan,22.0f,650.0f,-6.0f);

// Keep the jet's recorded turbine and distance layers. Add one airframe-specific
// core at the same propagation delay, rather than pitching the entire engine.
constexpr engine::Event Turbine(bool own,int clip,float trim,float pitch) noexcept {
    auto event=own ? engine::kJetPlayer : engine::kJetAi;
    event.db-=2.5f;
    for(int i=0;i<event.groups;++i)for(int k=0;k<event.g[i].n;++k)
        event.g[i].layer[k].st+=pitch;
    auto& g=event.g[0];
    g.layer[g.n++]={-clip-1,engine::kRpm,{0.0f,0.0f,3500.0f,4000.0f},trim,0.0f,{2250.0f,.58f},800.0f};
    return event;
}
constexpr engine::Event kFighters[4][2]={
    {Turbine(false,audio::kClipAttackFan,-6,1.8f),Turbine(true,audio::kClipAttackFan,-4,1.8f)},
    {Turbine(false,audio::kClipFighterCore,-7,.4f),Turbine(true,audio::kClipFighterCore,-5,.4f)},
    {Turbine(false,audio::kClipInterceptorCore,-5,-2.3f),Turbine(true,audio::kClipInterceptorCore,-4,-2.3f)},
    {Turbine(false,audio::kClipStrikeCore,-6,-1.1f),Turbine(true,audio::kClipStrikeCore,-5,-1.1f)}
};
constexpr auto kTransport=ArsenalEngine(audio::kClipTransportProp,65,1800,-3);
constexpr auto kLift=ArsenalEngine(audio::kClipCarrierLift,80,1700,-3);
constexpr auto kDragon=ArsenalEngine(audio::kClipDragonWings,54,650,-2);
constexpr auto kFeet=ArsenalEngine(audio::kClipCentipedeFeet,20,245,-6);
constexpr auto kVeil=ArsenalEngine(audio::kClipVeil,43,440,-4);
constexpr auto kFrenzy=ArsenalEngine(audio::kClipFrenzy,86,960,-1);
constexpr auto kHawk=ArsenalEngine(audio::kClipHawkWings,65,790,-2);
constexpr auto kRoyal=ArsenalEngine(audio::kClipEmperorWings,90,1100,-1);
const engine::Event& VoiceFor(float mark,bool own) noexcept {
    using B=jet::Body;
    const auto is=[mark](B b){return mark==jet::Row(b).mark;};
    if(is(B::dragonfly))return kDragon;
    if(is(B::centipede))return kFeet;
    if(is(B::butterfly))return kVeil;
    if(is(B::hawkmoth))return kHawk;
    if(is(B::emperor))return kRoyal;
    if(is(B::arsenalCarrier))return kArsenalProps;
    if(is(B::m101Drone) || is(B::drone) || is(B::blast) || is(B::doll))return kM101Fan;
    if(is(B::c130Gunship) || is(B::transportPlane))return kTransport;
    if(is(B::supCarrier) || is(B::supBlastCarrier) || is(B::supDollCarrier) ||
       is(B::carrier) || is(B::blastCarrier) || is(B::dollCarrier))return kLift;
    if(is(B::supStrike) || is(B::strike) || mark==7202.0f)return kFighters[0][own];
    if(is(B::supFighter) || is(B::fighter) || mark==7201.0f)return kFighters[1][own];
    if(is(B::supInterceptor) || is(B::interceptor))return kFighters[2][own];
    if(is(B::supMultirole) || is(B::multirole))return kFighters[3][own];
    return own ? engine::kJetPlayer : engine::kJetAi;
}

// The jet's frame: its engine, its velocity and its sample pushed on its trail. What is heard of it is Mix's.
// The listener crosses a moving Mach cone after the jet passes. In the
// player's own aircraft give a quieter pressure cue at the transonic crossing.
void SonicPass(Sound& s,const float* pos,bool wing,float dt,ULONGLONG ms,bool baseline=false) noexcept {
    if(!wing || !hasListener || dt>.25f || !std::isfinite(s.speed) || s.speed>650.0f) {
        s.supersonic=s.insideCone=false;
        return;
    }
    const float altitude=atmo::Altitude(pos[1]);
    const float sound=atmo::Sound(altitude);
    const auto travel=wind::Vector(s.vel)-gpufx::FlightWind(pos);
    const float speed=travel.Speed();
    if(!(altitude<atmo::kAirTop && sound>0 && std::isfinite(speed)) || speed<sound-8.0f) {
        s.supersonic=s.insideCone=false;
        return;
    }
    if(speed<sound)return;
    const float delta[3]={pos[0]-listener[0],pos[1]-listener[1],pos[2]-listener[2]};
    const float along=wind::Vector(delta).Dot(travel)/speed;
    const float lateral2=std::fmax(0.0f,Dot(delta,delta)-along*along);
    const float mach=speed/sound;
    const bool inside=along>0.0f && along*along>=lateral2*(mach*mach-1.0f);
    const bool crossing=s.own ? !s.supersonic : (inside && !s.insideCone);
    s.supersonic=true;
    s.insideCone=inside;
    if(baseline || !crossing || (s.lastBoom && ms-s.lastBoom<3500))return;
    SoundPlace p{};
    constexpr float still[3]{};
    if(s.own)p.front=1.0f; // a second local cockpit may be kilometres from listener zero
    else if(!Place(pos,still,&p) || p.distance>=1800.0f)return;
    const float gain=Cfg().jetSoundVolume*(s.own ? .52f : 1.0f-p.distance/1800.0f);
    const audio::Heard h{gain,s.own ? 0.0f : p.side,p.front,.6f,1.0f,
                         audio::AirCutoff(p.distance/1800.0f),false};
    inAudio=true;
    audio::PlayOnce(audio::kClipSonicBoom,h);
    inAudio=false;
    s.lastBoom=ms;
    if(Cfg().debug)Log("SOUND sonic boom mach=%.2f own=%d distance=%.1f",mach,s.own,p.distance);
}

void Step(unsigned char* v) noexcept {
    const ULONGLONG ms=GameMs(),frame=GameFrame();
    jetsound::State state{};
    const bool flown=jetsound::PlayerState(v,&state);
    bool burner=false,record=flown;
    float top=kJetTop;
    if(flown)burner=!state.rotor && state.throttle>0.95f;   // the player's: the throttle's last notch
    else if(const jet::Jet* const j=LiveNpc(v,ms)) {
        const jet::Kind& kind=jet::KindOf(j->role);
        record=true;
        state.commanded=true;state.parked=false;
        state.rotor=kind.flight==jet::FlightModel::rotor;
        state.speed=std::sqrt(Dot(j->m.vel,j->m.vel));
        state.throttle=j->m.power;   // its engine: a rotor's (Hover), a wing's lever (JetSteer, wing_engine.h)
        top=kind.attack>1.0f ? kind.attack : kJetTop;
        // Ours: lit where the thrust its flight commands is saturated (wing_engine.h), the player's lever's last notch.
        burner=!state.rotor && jet::wing::Burner(j->m.power);
    }
    state.occupied=SeatCount(v)>0 && SeatRider(SeatAt(v,0))!=Rider::none;
    int at=-1;
    for(int i=0;i<rowCount;++i)if(rows[i]->s.ref.Is(v)){at=i;break;}
    Sound* const known=at>=0 ? &rows[at]->s : nullptr;
    jetsound::Lever heard{};
    if(!record && jetsound::HeardLever(v,&heard)) {
        // A registered jet another machine runs (online: no flight of ours): the lever that machine flies it at
        // (jet_lever_net.cpp; the same lever as ours, so the same afterburner), its speed what this machine sees of it.
        // None heard: no guess from its speed; an occupied one idles (jetsound::For).
        state.commanded=true;state.parked=heard.parked;state.rotor=heard.rotor;
        state.speed=known ? known->speed : 0.0f;
        state.throttle=heard.lever;
        burner=!heard.rotor && jet::wing::Burner(heard.lever);
    }
    const jetsound::Engine engine=v[kDead] ? jetsound::Engine{} : jetsound::For(state);
    if(engine.gain<=0.0f) {
        // Off or wrecked: heard out and faded (Mix), then its entry free (parked exhibits must not keep one).
        if(known)Stop(*known,v[kDead]!=0);
        return;
    }
    if(at<0)at=EntryFor(v,reinterpret_cast<const float*>(v+kPosition));
    if(at<0)return;
    Sound* const s=&rows[at]->s;
    const float* pos=reinterpret_cast<const float*>(v+kPosition);
    const bool baseline=!s->velocityKnown;
    float dt=10.0f;   // a jet first heard: its engine already where its power is
    if(s->lastFrame && frame>s->lastFrame) {
        // The game moves a body 1/60 s of its velocity a frame: the frames between, not the clock, give its speed.
        const float k=60.0f/static_cast<float>(frame-s->lastFrame);
        dt=1.0f/k;
        const auto raw=(wind::Vector(pos)-wind::Vector(s->last))*k;
        if(!wind::Continuous(raw) || dt>.25f) {
            // A placement/respawn is neither a Mach crossing nor a g-load.
            std::memset(s->vel,0,sizeof s->vel);s->speed=0;s->g=1;s->velocityKnown=false;
            dt=10.0f;
        } else if(baseline) {
            // The first displacement measures velocity, not acceleration.
            s->vel[0]=raw.x;s->vel[1]=raw.y;s->vel[2]=raw.z;
            s->speed=raw.Speed();s->velocityKnown=true;
        } else {
            float accel[3];
            for(int i=0;i<3;++i) {
                const float was=s->vel[i];
                s->vel[i]+=((pos[i]-s->last[i])*k-s->vel[i])*0.3f;
                accel[i]=(s->vel[i]-was)*k;
            }
            s->speed=std::sqrt(Dot(s->vel,s->vel));
            s->g+=(jetair::LoadFactor(accel)-s->g)*0.2f;
        }
    } else if(s->lastFrame==frame)return;   // heard this frame already
    std::memcpy(s->last,pos,12);s->lastFrame=frame;
    s->seen=ms;
    if(s->gone && Cfg().debug)Log("SOUND jet v=%p heard from again",v);
    s->gone=s->dead=s->caught=false;
    s->own=flown && Own(v);
    const auto& voice=VoiceFor(BodyMark(v),s->own);
    const auto* prism=&voice==&kVeil ? jet::FindJet(v) : nullptr;
    const engine::Event& e=prism && prism->primer.provoked ? kFrenzy : voice;
    const bool creature=&e==&kVeil || &e==&kFrenzy || &e==&kDragon || &e==&kFeet || &e==&kHawk || &e==&kRoyal;
    s->jetPass=!creature && &e!=&kArsenalProps && &e!=&kM101Fan && &e!=&kTransport && &e!=&kLift;
    SonicPass(*s,pos,s->jetPass && state.commanded && !state.rotor && !state.parked,dt,ms,baseline);
    if(s->event!=&e) {
        CloseVoices(*s);s->event=&e;s->hasHeard=false;s->armed=true;
        if(Cfg().debug)Log("SOUND airframe %.0f clip=%d turbine=%d",BodyMark(v),e.g[0].layer[0].clip,s->jetPass);
    }
    // JetSoundVolume here, not on the master voice: the cockpit's warnings share that at their own WarnVolume.
    s->level=Cfg().jetSoundVolume*engine.gain;
    engine::Step(s->spool,engine.power,burner && s->jetPass,dt);
    engine::Sample x{};
    std::memcpy(x.pos,pos,12);std::memcpy(x.vel,s->vel,12);std::memcpy(x.nose,v+kMatrix+32,12);
    const float kmh=s->speed*3.6f;
    x.in.v[engine::kRpm]=s->own ? s->spool.rpm : engine::AiRpm(s->spool.rpm);
    if(creature) {
        const auto* insect=jet::FindJet(v);
        const float curl=insect ? insect->primer.curl : 0.0f;
        const float ratio=&e==&kDragon ? 1.0f+.5f*curl :
                          &e==&kFeet ? .55f+.45f*Clamp01(s->speed/12.0f) : 1.0f-.11f*curl;
        x.in.v[engine::kRpm]=800.0f+(ratio-.66f)*(1200.0f/.34f);
        if(&e==&kFeet)s->level*=Clamp01(s->speed/4.0f);
    }
    x.in.v[engine::kLoad]=s->spool.load;x.in.v[engine::kWep]=s->spool.wep;
    x.in.v[engine::kSpeed]=kmh;x.in.v[engine::kTurn]=0.0f;
    x.in.v[engine::kSpeedShare]=100.0f*s->speed/top;
    x.in.v[engine::kG]=s->g;x.in.v[engine::kSeed]=s->seed[0];x.in.v[engine::kSeed2]=s->seed[1];
    x.ms=ms;
    engine::Push(rows[at]->trail,x);
}

ULONGLONG mixFrame=0;
// Mix's scratch, a row each (in .bss: 14 KB).
float mixLoud[kMostJets];
bool mixWas[kMostJets],mixIn[kMostJets];
int mixNeed[kMostJets],mixOrder[kMostJets];

// Once a frame, every jet heard together (jet_mix.h): each one's layers from its trail; every one heard (or the
// loudest JetSoundMostHeard), as long as the voice pool has voices for them (the loudest first when it has not); each
// one's presence faded toward being heard or not, its voices set; a gone one freed once heard out and faded.
void Mix() noexcept {
    const ULONGLONG ms=GameMs(),frame=GameFrame();
    if(frame==mixFrame)return;
    float dt=mixFrame && frame>mixFrame ? static_cast<float>(frame-mixFrame)/60.0f : 0.0f;
    if(dt>0.25f)dt=0.25f;   // a hitch (a load): no fade skipped through in one step
    mixFrame=frame;
    const jetmix::Params m=MixParams();
    float* const loud=mixLoud;
    bool* const was=mixWas;
    bool* const in=mixIn;
    int* const need=mixNeed;
    int budget=VoicesFree();   // old voices are added below in row order
    jetmix::Source sources[kMostJets];
    int active=0;
    for(int i=0;i<rowCount;++i) {
        auto& e=*rows[i];
        if(e.s.ref && e.s.event)sources[active++]={&e.trail,e.s.event,&e.h,e.s.level};
        else {e.h.r=nullptr;e.h.n=0;}
    }
    jetmix::Batch batch{sources,active,listener,listenerVel,ms,m.reach,4};
    static bool workerFault=false;
    // Short batches stay local. The pool claims two chunks at a time.
    const bool parallel=active>=32 && !workerFault && Cfg().objectUpdateMT && stepobj::Period();
    if(jetmix::Prepare(batch,parallel)) {
        workerFault=true;
        Log("SOUND jet worker fault: repeated on game thread, mixing serially for this run");
    }
    // Commit in row order. Only this thread may log or change voices.
    for(int i=0;i<rowCount;++i) {
        Sound& s=rows[i]->s;
        const Hearing& h=rows[i]->h;
        loud[i]=0.0f;was[i]=false;need[i]=0;
        for(int l:s.voice)budget+=l ? 1 : 0;
        if(!s.ref || !s.event)continue;
        if(!s.gone && ms-s.seen>kStaleMs) {   // deleted, or gone with the mission: heard out, not cut
            s.gone=true;
            if(Cfg().debug)Log("SOUND jet %s: not seen for %llu ms, heard on for its sound's way here, then faded",
                               s.own ? "own" : "ai",static_cast<unsigned long long>(ms-s.seen));
        }
        const engine::Trail& trail=rows[i]->trail;
        if(!h.r){Silence(s);continue;}
        const bool caught=s.gone && h.r==&trail.s[trail.head];
        if(caught && !s.caught && Cfg().debug)
            Log("SOUND jet %s: its last sound heard (%.0f m), fading out",s.own ? "own" : "ai",h.p.distance);
        s.caught=caught;
        loud[i]=h.loud;was[i]=s.ranked;need[i]=h.need;
    }
    jetmix::Rank(loud,was,need,rowCount,m.most,budget,engine::kOpenGain,mixOrder,in);
    const float duck=PassbyDuck();
    const Sound* own[wind::kEars]{};
    const engine::Sample* ownNow[wind::kEars]{};
    const wind::Cue* fields[wind::kEars]{};
    for(int i=0;i<rowCount;++i) {
        Sound& s=rows[i]->s;
        const Hearing& h=rows[i]->h;
        if(!s.ref || !s.event || !h.r)continue;
        if(in[i]!=s.ranked && s.mixed && Cfg().debug)
            Log("SOUND jet %s at %.0f m %s (level %.4f)",s.own ? "own" : "ai",h.p.distance,
                in[i] ? "ranked in" : "ranked out, fading",loud[i]);
        s.loud=loud[i];s.distance=h.p.distance;s.ranked=in[i];s.mixed=true;
        s.presence=jetmix::Step(s.presence,in[i] && !s.caught,m.fadeIn,s.dead ? jetmix::kDeadFade : m.fadeOut,dt);
        if(s.caught && !(s.presence>0.0f)){Silence(s);continue;}   // heard out: its entry free
        const float gain=s.level*h.farGain*jetmix::Gain(s.presence)*(s.own ? 1.0f : duck);
        Voices(s,h.h,h.n,h.p,gain,h.doppler);
        if(s.own && !s.gone) {
            const auto* sample=&rows[i]->trail.s[rows[i]->trail.head];
            bool found=false;
            for(unsigned j=0;j<wind::kEars;++j) {
                const auto& pilot=wind::flight[j];
                if(pilot.Matches(s.ref.obj,s.ref.ctrl)) {
                    own[j]=&s;ownNow[j]=sample;fields[j]=&pilot.cue;found=true;
                }
            }
            // Before the first sensor sample, or with only overload
            // enabled, keep the airframe. Never steal another pilot's cue.
            if(!found)for(unsigned j=0;j<wind::kEars;++j)
                if(!own[j] && !wind::flight[j].craft){own[j]=&s;ownNow[j]=sample;break;}
        }
        if(s.jetPass && !s.own && !s.gone && s.presence>0.0f && Cfg().jetSoundPassby) {
            float r[3];
            for(int k=0;k<3;++k)r[k]=h.r->pos[k]-listener[k];
            const jetair::Approach a=jetair::Closest(r,h.rel);
            if(s.armed && jetair::Fires(a,std::sqrt(Dot(h.rel,h.rel)))){s.armed=false;StartPassby(i,h);}
            else if(!s.armed && jetair::Rearms(a))s.armed=true;
        }
        const engine::Event& e=*s.event;
        if(s.hasHeard && !s.gone && gain>0.0f) {
            const unsigned bits=engine::Crossed(e,s.heard,h.in);
            for(int k=0;k<e.shots;++k) {
                if(!(bits&(1u<<k)) || !There(e.s[k].clip))continue;
                const float g=gain*engine::ShotGain(e,k,h.in,h.p.distance);
                ShotVoice(e.s[k].clip,static_cast<int>(s.turn++%static_cast<unsigned>(wt::kVariants[e.s[k].clip])),
                          audio::Heard{g,h.p.side,h.p.front,surround::SpreadAt(h.p.distance,kJetSize,0.0f),h.doppler,
                                       audio::AirCutoff(h.p.distance/kFarAt),false});
                if(Cfg().debug)Log("SOUND jet %s one-shot %d at %.0f m, gain %.3f",s.own ? "own" : "ai",e.s[k].clip,
                                   h.p.distance,g);
            }
        }
        s.heard=h.in;s.hasHeard=true;
        if((Cfg().verbose || (s.own && Cfg().debug)) && ms-s.logAt>=2000) {
            s.logAt=ms;
            char g[256];int at=0,open=0;
            for(int k=0;k<h.n && at<200;++k) {
                open+=s.voice[k] ? 1 : 0;
                at+=std::snprintf(g+at,sizeof(g)-at,"%s%.3f",k ? "," : "",gain*h.h[k].gain);
            }
            Log("SOUND jet %s rpm %.0f load %.2f wep %.2f %.0f km/h, %.0f m cone %.0f late %.2f s doppler %.2f far %.3f "
                "presence %.2f%s%s; layers [%s] %d voice(s) of its %d, %d loop(s) open",s.own ? "own" : "ai",
                h.r->in.v[engine::kRpm],h.r->in.v[engine::kLoad],h.r->in.v[engine::kWep],h.r->in.v[engine::kSpeed],
                h.p.distance,h.cone,static_cast<double>(ms-h.r->ms)/1000.0,h.doppler,h.farGain,s.presence,
                s.ranked ? "" : " ranked out",s.gone ? " gone" : "",g,open,h.n,audio::LoopsOpen());
        }
    }
    PassbyVoices(dt);
    const float mix=own[0] && own[1] ? (own[0]==own[1] ? .5f : .70710678f) : 1.f;
    for(unsigned j=0;j<wind::kEars;++j)AirVoices(j,own[j],ownNow[j],fields[j],mix);
}

// Once a frame: the camera's place, matrix and velocity, and the beat (at the game's volume).
void Tick() noexcept {
    const ULONGLONG frame=GameFrame();
    const unsigned char* const ss=At<const unsigned char*>(image,kSoundSystem);
    const float* cam=nullptr;
    if(ss && Readable(ss,kListenerCount+8) && At<std::uint64_t>(ss,kListenerCount)>0) {
        const auto list=At<const float*>(ss,kListeners);
        if(Readable(list,kListenerFloats*4) && std::isfinite(list[0]+list[1]+list[2]))cam=list;
    }
    if(cam) {
        if(hasListener && frame>listenerFrame) {
            const float k=60.0f/static_cast<float>(frame-listenerFrame);
            const float d[3]={cam[0]-listener[0],cam[1]-listener[1],cam[2]-listener[2]};
            const bool cut=Dot(d,d)>kListenerJump*kListenerJump;
            for(int i=0;i<3;++i)listenerVel[i]=cut ? 0.0f : listenerVel[i]+(d[i]*k-listenerVel[i])*0.3f;
        }
        std::memcpy(listener,cam,sizeof(listener));listenerFrame=frame;hasListener=true;
    } else hasListener=false;
    BeatVoices(GameVolume());
}

}  // namespace

float GameEffectVolume() noexcept {
    __try { return GameVolume(); }
    __except(EXCEPTION_EXECUTE_HANDLER){return 1.0f;}
}

bool SoundAt(const float* pos,const float* vel,SoundPlace* out) noexcept { return sigOk && !broken && Place(pos,vel,out); }
bool SoundListening() noexcept { return sigOk && !broken && hasListener; }
void PrismCry(const float* pos) noexcept {
    if(!Cfg().enabled || !Cfg().jetSound || !SoundListening())return;
    constexpr float still[3]{};
    SoundPlace p{};
    if(!Place(pos,still,&p) || p.distance>650.f)return;
    inAudio=true;
    audio::PlayOnce(audio::kClipRupture,{Cfg().jetSoundVolume/(1.f+p.distance/115.f),
                    p.side,p.front,.32f,1.f,audio::AirCutoff(p.distance/650.f),false});
    inAudio=false;
}
void InsectCue(const float* pos,bool snap) noexcept {
    if(!Cfg().enabled || !Cfg().jetSound || !SoundListening())return;
    constexpr float still[3]{};
    SoundPlace p{};
    if(!Place(pos,still,&p) || p.distance>410.0f)return;
    const float gain=Cfg().jetSoundVolume*(snap ? .78f : .45f)/(1.0f+p.distance/75.0f);
    inAudio=true;
    audio::PlayOnce(snap ? audio::kClipMandible : audio::kClipScaleShed,
                    {gain,p.side,p.front,.24f,1.0f,audio::AirCutoff(p.distance/420.0f),false});
    inAudio=false;
}
void jet::ArsenalDockSound(const float* pos,bool capture) noexcept {
    if(!Cfg().enabled || !Cfg().jetSound || !SoundListening())return;
    __try {
        constexpr float still[3]{};
        // The carrier normally circles 600 m around the player, at 300 m altitude.
        constexpr float fullDistance=50.0f,maxDistance=1400.0f;
        SoundPlace p{};
        if(!Place(pos,still,&p) || p.distance>=maxDistance)return;
        const float reach=1.0f-jetsound::Unit((p.distance-fullDistance)/(maxDistance-fullDistance));
        const float gain=Cfg().jetSoundVolume*0.86f*reach*reach;
        const audio::Heard h{gain,p.side,p.front,0.12f,1.0f,audio::AirCutoff(p.distance/maxDistance),false};
        inAudio=true;
        audio::PlayOnce(capture ? audio::kClipArsenalCapture : audio::kClipArsenalRelease,h);
        inAudio=false;
        if(Cfg().debug)Log("SOUND Arsenal Bird %s at %.0f m (gain %.3f)",capture ? "capture" : "release",p.distance,gain);
    } __except(Fault(GetExceptionInformation())){crew::Recover();}
}
bool ListenerState(float* pos,float* vel) noexcept {
    std::memcpy(pos,listener,sizeof(listener));std::memcpy(vel,listenerVel,sizeof(listenerVel));
    return sigOk && !broken && hasListener;
}
bool ListenerAt(float* pos) noexcept {
    if(!SoundListening())return false;
    std::memcpy(pos,listener,3*sizeof(float));
    return true;
}

namespace {
// --- The lock-on beeps ---
// Every weapon loads two presets at init (0x68A920: 0x68E90B 'ロックオンサーチ' into +0xCC0, 0x68E928 'ロックオン完了'
// into +0xD40; weapon_Common_lockonSearch / _lockonLocked, heard at full out to 10 km) and its lock-on tick plays them
// (0x6963A0: 0x69656F / 0x6965D9) unless the weapon's holder (+0x120) runs an AI (+0x1A & 8): a soldier NPC's
// weapon is quiet, but a vehicle has no such flag, so an NPC-driven vehicle's homing missiles beeped in the player's
// ears like their own. The plugin gives every weapon of a seat no local player sits in a preset with no cue (bank
// null at +0x20: 0x7B4510 plays nothing) and a local player's seat its cue back. The cue is the same for every
// weapon (one SEPRESET entry each): the first one seen is kept to give back.
constexpr std::size_t kLockPresets[2]={0xCC0,0xD40};
struct Cue { void* bank; std::uint64_t index; };
Cue lockCue[2]{};
bool lockOk=false;

void LockQuiet(unsigned char* v) noexcept {
    const unsigned count=SeatCount(v);
    for(unsigned s=0;s<count && s<8;++s) {
        const auto seat=SeatAt(v,s);
        const bool quiet=SeatRider(seat)!=Rider::player;
        const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
        const auto n=At<std::uint64_t>(seat,kSeatWeaponCount);
        if(!n || n>8 || !Readable(holders,n*8))continue;
        for(std::uint64_t i=0;i<n;++i) {
            if(!Readable(holders[i],kHolderWeapon+8))continue;
            unsigned char* const w=At<unsigned char*>(holders[i],kHolderWeapon);
            if(!Readable(w,kLockPresets[1]+kPresetBank+sizeof(Cue)))continue;
            const bool own=quiet || IsStoreWeapon(w);   // a store's lock: the cockpit's own tone (audio::LockTone)
            for(int k=0;k<2;++k) {
                Cue& c=*reinterpret_cast<Cue*>(w+kLockPresets[k]+kPresetBank);
                if(c.bank && !lockCue[k].bank)lockCue[k]=c;   // the shared cue, kept to give back
                if(own)c=Cue{};
                else if(!c.bank && lockCue[k].bank)c=lockCue[k];
            }
        }
    }
}
}  // namespace

void LockSound(unsigned char* v) noexcept {
    if(!lockOk || broken)return;
    __try { LockQuiet(v); }
    __except(Fault(GetExceptionInformation())){Recover();}
}

bool InstallJetSound() noexcept {
    __try {
        bool ok=true;
        for(const auto& g:kSigs)ok=ok && Matches(g.rva,g.bytes,g.size);
        sigOk=ok;
        lockOk=Matches(0x69656F,kLockSearchSig,sizeof(kLockSearchSig)) && Matches(0x6965D9,kLockDoneSig,sizeof(kLockDoneSig)) &&
               Matches(kPlayPreset,kPlayPresetSig,sizeof(kPlayPresetSig));
        Log("HOOK jet sound=%d lock-on beeps (NPC seats quiet)=%d",sigOk,lockOk);
        return sigOk;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool jetsound::LocalLever(const unsigned char* v,Lever* out) noexcept {
    if(!v || !out)return false;
    State st{};
    if(PlayerState(v,&st)){*out=Lever{st.throttle,st.rotor,st.parked};return true;}
    const jet::Jet* const j=LiveNpc(v,GameMs());
    if(!j)return false;
    *out=Lever{j->m.power,jet::KindOf(j->role).flight==jet::FlightModel::rotor,false};
    return true;
}

void JetSound(unsigned char* v) noexcept {
    if(!sigOk || broken || !Cfg().jetSound)return;
    const PluginBody body=BodyOf(v);
    if(body!=PluginBody::jet && body!=PluginBody::playerJet)return;
    if(!started){started=true;audio::Start();}   // the first jet: the engine (it logs why when it cannot)
    __try {
        Step(v);
    } __except(Fault(GetExceptionInformation())){Recover();}
}

void JetSoundTick() noexcept {
    static ULONGLONG tickFrame=0;
    if(!sigOk || broken || tickFrame==GameFrame())return;
    tickFrame=GameFrame();
    __try {
        const bool jets=Cfg().enabled && Cfg().jetSound;
        if(!jets){for(int i=0;i<rowCount;++i)if(rows[i]->s.ref)Silence(rows[i]->s);CloseAir();}   // switched off
        // The camera is the ground vehicles' and the explosions' listener too (vehsound.cpp, blastsound.cpp SoundAt):
        // kept while any sounds. The jets need it from their first jet on (started); the others from their switch alone,
        // a mission with no jet in it too.
        const bool others=Cfg().windSound || Cfg().vehicleSound || Cfg().explosionVolume>0.0f || Cfg().flybyVolume>0.0f;
        if((jets && started) || (Cfg().enabled && others))Tick();
        else hasListener=false;   // not kept: never a stale camera's place for a consumer switched on later
        if(jets && started && hasListener)Mix();   // every jet heard together (no camera: their voices held as they are)
    } __except(Fault(GetExceptionInformation())){Recover();}
}

// A new mission (mission.cpp MissionStart): the last mission's sounds stopped and their voices let go of.
void ResetJetSound() noexcept {
    for(int i=0;i<rowCount;++i)Silence(rows[i]->s);
    CloseAir();
    hasListener=false;listenerFrame=0;mixFrame=0;
    listenerVel[0]=listenerVel[1]=listenerVel[2]=0.0f;
}
}  // namespace crew
