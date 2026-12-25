#pragma once
// The doll drone's dolls (src/jet_carrier.cpp DollMake; docs/re/decoy-blast-re.md 2, 3): which doll a drone carries and,
// for the plugin's own dolls, when their voice speaks. Pure: tests/doll_logic_test.cpp checks it offline.
//
// Five dolls in turn: the three hololive Recruiter's decoys (stock SGOs in Root.cpk, their voices their SGOs' own), the
// Nailong and Tomori's penguin (2026-12-01, new, not in place of any: the installer's EDF6VC_DOLL_*.SGO, Decoy objects
// derived from Ayame's with their stock voice taken out; the penguin in four looks, one picked per doll). Every machine
// makes its own copy of a support drone's doll (docs/feedback/feedback-2026-10-19-submarine-support.md), so the pick is a function
// of the drone's registered ID alone (IdVariant): the same doll, the same look everywhere.
//
// The plugin's dolls speak through the plugin's voices (doll_voice.cpp): their recordings, read with the vehicles' clips
// from <dll name>_doll\<group>_<i>.wav (i from 1; 16-bit PCM, 48 kHz, mono; CREW_DOLL_VOICES says each group's count).
// A doll's first line kFirstMinMs..kFirstMaxMs after it is made, each next one kGapMinMs..kGapMaxMs after the last ended,
// never the same line twice running (a group of one excepted), until the doll goes: then its voice stops at once (Stop).
// Its timing is each machine's own (no network: nothing about it needs to agree).
#include <cstddef>
#include <cstdint>

// X(group, recordings): the plugin's dolls' voice groups, <dll name>_doll\<group>_<1..n>.wav.
#define CREW_DOLL_VOICES(X) X(nailong,2) X(tomori,1)

namespace crew::doll {
#define CREW_DOLL_VOICE_ENUM(name,n) kVoice_##name,
enum VoiceGroup : int { CREW_DOLL_VOICES(CREW_DOLL_VOICE_ENUM) kVoiceGroups };
#undef CREW_DOLL_VOICE_ENUM
#define CREW_DOLL_VOICE_NAME(name,n) L"" #name,
inline constexpr const wchar_t* kVoiceName[kVoiceGroups]={CREW_DOLL_VOICES(CREW_DOLL_VOICE_NAME)};
#undef CREW_DOLL_VOICE_NAME
#define CREW_DOLL_VOICE_COUNT(name,n) n,
inline constexpr int kVoiceClips[kVoiceGroups]={CREW_DOLL_VOICES(CREW_DOLL_VOICE_COUNT)};
#undef CREW_DOLL_VOICE_COUNT
constexpr int kMostVoiceClips=2;

constexpr int kMostLooks=4;
struct Kind { const wchar_t* sgo[kMostLooks]; int looks; int voice; };   // voice: a VoiceGroup, -1 its SGO's own
inline constexpr Kind kKinds[]={
    {{L"app:/object/e_throw_decoyscreen_ayame.sgo"},1,-1},
    {{L"app:/object/e_throw_decoyscreen_mio.sgo"},1,-1},
    {{L"app:/object/e_throw_decoyscreen_fubuki.sgo"},1,-1},
    {{L"app:/object/edf6vc_doll_nailong.sgo"},1,kVoice_nailong},
    {{L"app:/object/edf6vc_doll_tomori_kowalski.sgo",L"app:/object/edf6vc_doll_tomori_private.sgo",
      L"app:/object/edf6vc_doll_tomori_rico.sgo",L"app:/object/edf6vc_doll_tomori_skipper.sgo"},4,kVoice_tomori},
};
constexpr int kKindCount=static_cast<int>(sizeof(kKinds)/sizeof(kKinds[0]));

// A registered drone's variant: FNV-1a over its ID (every machine reads the same ID).
constexpr std::uint32_t IdVariant(const unsigned char* id,std::size_t n) noexcept {
    std::uint32_t h=2166136261u;
    for(std::size_t i=0;i<n;++i)h=(h^id[i])*16777619u;
    return h;
}
// Variant `v`'s doll: its kind the five in turn (v mod 5), its look the next digit (v / 5 mod looks): a counter's
// variants go round every look of every kind, an ID's are spread over both.
struct Pick { int kind,look; };
constexpr Pick PickOf(std::uint32_t v) noexcept {
    const int kind=static_cast<int>(v%static_cast<std::uint32_t>(kKindCount));
    const int looks=kKinds[kind].looks>0 ? kKinds[kind].looks : 1;
    return Pick{kind,static_cast<int>((v/static_cast<std::uint32_t>(kKindCount))%static_cast<std::uint32_t>(looks))};
}
constexpr const wchar_t* SgoOf(Pick p) noexcept { return kKinds[p.kind].sgo[p.look]; }

// --- The voice's timing -----------------------------------------------------------------------------------------------
constexpr std::uint64_t kFirstMinMs=500,kFirstMaxMs=2000,kGapMinMs=4000,kGapMaxMs=10000;
// A doll's voice: its group (-1 none: a hololive doll, or no doll), the voice playing (doll_voice.cpp's, -1 none), the
// last line it spoke (-1 none yet), and `at` (ms): the next line's start while quiet, the line's end while it plays.
struct Talk { int group=-1,voice=-1,last=-1; bool playing=false; std::uint64_t at=0; };
constexpr std::uint64_t Between(std::uint64_t lo,std::uint64_t hi,float r) noexcept {
    const float u=!(r>0.0f) ? 0.0f : r>1.0f ? 1.0f : r;   // NaN: 0
    return lo+static_cast<std::uint64_t>(u*static_cast<float>(hi-lo));
}
// A doll made at `now` speaking group `group` (-1: silent).
inline void Begin(Talk& t,int group,std::uint64_t now,float r) noexcept {
    t=Talk{};
    if(group<0 || group>=kVoiceGroups)return;
    t.group=group;t.at=now+Between(kFirstMinMs,kFirstMaxMs,r);
}
// What its voice does at `now`: start a line (Line), close the one that ended (Ended), or nothing.
enum class Do { nothing, start, close };
constexpr Do Step(const Talk& t,std::uint64_t now) noexcept {
    if(t.group<0 || now<t.at)return Do::nothing;
    return t.playing ? Do::close : Do::start;
}
// The line to start: one of `clips` picked by `r` (0..1), never the last one again unless it is the only one.
constexpr int Line(const Talk& t,int clips,float r) noexcept {
    if(clips<=1)return 0;
    const bool skip=t.last>=0 && t.last<clips;
    const int n=skip ? clips-1 : clips;
    const float u=!(r>0.0f) ? 0.0f : r;
    int k=static_cast<int>(u*static_cast<float>(n));
    if(k>=n)k=n-1;
    return skip && k>=t.last ? k+1 : k;
}
// Line `clip` started at `now` on `voice`, `seconds` long. A line that could not start (no voice free, the recordings
// not read yet) is not recorded: the next frame picks again.
inline void Started(Talk& t,int voice,int clip,std::uint64_t now,float seconds) noexcept {
    t.voice=voice;t.last=clip;t.playing=true;
    t.at=now+static_cast<std::uint64_t>((seconds>0.0f ? seconds : 0.0f)*1000.0f);
}
// Its line ended at `now` (its voice closed by the caller): quiet for kGapMinMs..kGapMaxMs.
inline void Ended(Talk& t,std::uint64_t now,float r) noexcept {
    t.voice=-1;t.playing=false;t.at=now+Between(kGapMinMs,kGapMaxMs,r);
}
// The doll gone: the voice to close now (-1 none), the talk silent from here on.
inline int Stop(Talk& t) noexcept {
    const int v=t.voice;
    t=Talk{};
    return v;
}
// A 0..1 pick (xorshift32; `s` never 0).
inline float Rand01(std::uint32_t& s) noexcept {
    if(!s)s=0x9E3779B9u;
    s^=s<<13;s^=s>>17;s^=s<<5;
    return static_cast<float>(s>>8)/16777216.0f;
}
}  // namespace crew::doll
