// V9 VZ-9 Avrocar's 360-degree gun ring (zw_ringgun.cpp; docs/re/newclass/vehicler-v4v9-plan.md): the pure part, the rim
// geometry, the fire clock and the ZWRG wire (tests/zw_v4v9_test.cpp).
//
// The V9 is a 506 hull: its two gatlings (holders 0 / 1, VZ9_RING_L / _R) are nose guns the stock slot 57 fires straight
// ahead (+0x2020). The ring is the plugin's: while a player drives it, the stock pair is held (its cooldown +0xE0C kept at
// kHoldCooldown on every machine, as the 1K17's heat holds its beam) and the driver's machine fires the rounds itself, from
// two points on the hull's rim either side of where the camera looks (any azimuth, any heading: the hull need not turn),
// toward the point the camera's ray meets. The rounds are the gatlings' own: their damage (+0x89C x +0x788), their burst
// (+0x8B0), their magazine (+0xBE8 of each holder's weapon, one round a muzzle a shot), at their SGO's interval / speed /
// life. The missile (holder 2, the heli's second fire) stays the stock one. An NPC driver keeps the stock nose guns.
//
// Online (plugin_net channel "zw ring gun", magic 'ZWRG'): the driver's machine deals the damage (online_authority.h
// ShotCounts, Shooter::localPlayer) and tells every peer each shot; there it is fired again with damage 0.
//   shot (driver -> every peer): magic, version, player @8 (its player reference), muzzle A @40, muzzle B @52, target @64
//                                (f32 x 3 each), burst @76 (f32, m): kWire bytes.
#pragma once
#include "wire.h"
#include "net_object_ref.h"
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace crew::zwring {
inline constexpr float kRimRadius=3.5f;    // m from the hull's centre, in its own horizontal plane
inline constexpr float kRimHeight=0.8f;    // m over its centre
inline constexpr float kSpread=0.21f;      // rad either side of the aim (12 degrees)
inline constexpr float kRange=600.0f;      // m: the aim point when the camera's ray meets nothing
inline constexpr float kTrigger=0.8f;      // seat +0x2E4 at or over this: the primary trigger held (payload.h)
inline constexpr int kInterval=3;          // frames a shot (VZ9_RING FireInterval)
inline constexpr float kSpeed=6.0f;        // m a frame (AmmoSpeed)
inline constexpr int kLife=60;             // frames (AmmoAlive)
inline constexpr float kSize=0.6f;
inline constexpr float kHoldCooldown=2.0f; // the stock pair's cooldown held while a player drives
inline constexpr float kMostBurst=20.0f;

inline float Dot(const float* a,const float* b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
inline bool Unit(const float* a,float* out) noexcept {
    const float l=std::sqrt(Dot(a,a));
    if(!std::isfinite(l) || !(l>1e-5f))return false;
    for(int i=0;i<3;++i)out[i]=a[i]/l;
    return true;
}

// The two muzzles: the hull's centre `pos`, its rows `right` / `up` / `fwd` (vehicle +0x60), toward `target`. The aim's
// azimuth in the hull's plane; straight over / under the hull (no azimuth): ahead.
inline void Muzzles(const float* pos,const float* right,const float* up,const float* fwd,const float* target,float out[2][3]) noexcept {
    const float to[3]{target[0]-pos[0],target[1]-pos[1],target[2]-pos[2]};
    const float x=Dot(to,right),z=Dot(to,fwd);
    const float a=x*x+z*z>1e-6f ? std::atan2(z,x) : 1.5707963f;
    for(int k=0;k<2;++k) {
        const float b=a+(k ? kSpread : -kSpread);
        const float c=std::cos(b)*kRimRadius,s=std::sin(b)*kRimRadius;
        for(int i=0;i<3;++i)out[k][i]=pos[i]+right[i]*c+fwd[i]*s+up[i]*kRimHeight;
    }
}

// The fire clock: true on the frame a shot leaves. The first frame the trigger is held fires, then every kInterval frames.
struct Clock { int wait=0; };
constexpr bool Fire(Clock& c,bool held) noexcept {
    if(c.wait>0)--c.wait;
    if(!held || c.wait>0)return false;
    c.wait=kInterval;
    return true;
}

// The fire sound: the gatlings' own FireSe (V_506HELI_GATLING01_L / _R: weapon_VHC_heli302_gatling of TIKYUUX_SE.ACB,
// volume 0.6, pitch 1.0 / 0.8, distances 1 / 40), an endless cue: the stock weapon starts it once and keeps it while it
// fires (FireInterval + 4 frames after each shot), then fades it out (docs/re/sound-re.md). The ring's held stock pair never
// fires, so each machine plays it itself a gun at its hull: on the driver's machine on each of its shots, on a peer on each
// ZWRG shot received (a longer hold over the wire's jitter).
inline constexpr const wchar_t* kFireCue=L"weapon_VHC_heli302_gatling";
inline constexpr float kFireVolume=0.6f,kFirePitch[2]={1.0f,0.8f},kFireInner=1.0f,kFireReference=40.0f;
inline constexpr int kVoiceKeep=kInterval+4;   // frames after a shot here
inline constexpr int kVoiceKeepRemote=12;      // frames after a shot received
inline constexpr int kVoiceFade=8;             // frames of the fade out
struct Voice { int left=0; };
// A shot: keep it `keep` frames on; true when it was off (its cue to start).
constexpr bool VoiceShot(Voice& v,int keep) noexcept {
    const bool start=v.left<=0;
    if(v.left<keep)v.left=keep;
    return start;
}
// A frame: true on the frame it runs out (its cue to fade out).
constexpr bool VoiceTick(Voice& v) noexcept {
    if(v.left<=0)return false;
    return --v.left==0;
}

// ---- the wire ----
constexpr std::uint32_t kMagic=0x4752575Au;   // "ZWRG"
constexpr std::uint32_t kVersion=1;
constexpr std::size_t kWire=80;
struct Shot {
    unsigned char player[32]{};
    float a[3]{},b[3]{},to[3]{};
    float burst=0.0f;
};
namespace detail {
constexpr std::size_t kPlayer=8,kA=40,kB=52,kTo=64,kBurst=76;
static_assert(kBurst+4==kWire,"the layout");
inline bool Near(const float* p,const float* q,float most) noexcept {
    const float d[3]{p[0]-q[0],p[1]-q[1],p[2]-q[2]};
    const float l=Dot(d,d);
    return std::isfinite(l) && l<=most*most;
}
inline bool Valid(const Shot& s) noexcept {
    if(!netref::IsPlayer(s.player))return false;
    for(int i=0;i<3;++i)if(!std::isfinite(s.a[i]) || !std::isfinite(s.b[i]) || !std::isfinite(s.to[i]))return false;
    if(!Near(s.a,s.b,2.0f*kRimRadius+0.1f))return false;           // two points of one rim
    if(!Near(s.a,s.to,2.0f*kRange) || Near(s.a,s.to,0.5f))return false;
    return std::isfinite(s.burst) && s.burst>=0.0f && s.burst<=kMostBurst;
}
}  // namespace detail
inline bool Owned(const void* bytes,std::size_t size) noexcept { return wire::HeadWord(bytes,size,0)==kMagic; }
inline bool Encode(const Shot& s,void* bytes,std::size_t size) noexcept {
    if(!bytes || size!=kWire || !detail::Valid(s))return false;
    wire::Writer w(bytes,size);
    w.U32(kMagic).U32(kVersion);
    w.Seek(detail::kPlayer).Ref(s.player,false,true);
    w.Seek(detail::kA).V3(s.a).V3(s.b).V3(s.to).F(s.burst);
    return w.Ok();
}
// False: not ZWRG, another version, the wrong size, a field out of its bounds.
inline bool Decode(const void* bytes,std::size_t size,Shot& out) noexcept {
    if(!Owned(bytes,size) || size!=kWire)return false;
    wire::Reader r(bytes,size);
    Shot s{};
    r.Skip(4);
    if(r.U32()!=kVersion)return false;
    r.Seek(detail::kPlayer);r.Ref(s.player,false,true);
    r.Seek(detail::kA);r.V3(s.a);r.V3(s.b);r.V3(s.to);
    s.burst=r.F(kMostBurst);
    if(!r.Ok() || !detail::Valid(s))return false;
    out=s;
    return true;
}
}  // namespace crew::zwring
