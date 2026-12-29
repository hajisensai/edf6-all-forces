// Each twin barrel's own recoil on its own shot (the BMPT's 2A42 pair: the user, 2026-10-21: 「bmpt应该是双炮管轮流开火的，
// 而且开火动画没了」; docs/feedback/feedback-2026-10-21-bmpt-fire.md). The V603's native firing motion is one 'Fire' state on the
// 'main' CAS player for any holder's shot (slot 48 0x621700 -> 0x116BFC0): fire_loop, a 12-frame jitter of both
// cannon_slide bones together on one shared translation channel (at most 4.4 cm). It cannot show which barrel fired,
// so with the barrels in turn (twin_cadence.h) each barrel's slide is also driven back by its own shot here: a kick of
// kTravel along the barrel at the frame it fires, run out again over kReturnFrames. The bone is the one the barrel's
// muzzle hangs on (the weapon's first muzzle's bone record: its holder's vehicle_weapon_setting bone), not a name or a
// position: another model's barrels recoil the same way. Applied at the 603's last pose step before its world build
// (vulcan_rotor.cpp Build, 0x621654), on top of whatever the CAS left in the local this frame, never on its own last
// write (Base): a frame the CAS does not rewrite the local does not add the kick twice. Pure: barrel_recoil.cpp reads
// the weapons and the bone records.
//
// The sample guns (gun_punch.h) go by calibre instead (GunBarrelRecoil; 0: the above alone, as it was): how far
// (Run::travel), how fast back (attack) and how slowly out (back), always in battery again before that barrel's own next
// round (its FireInterval), so a round always leaves the muzzle where the gun at rest has it. Two barrels that fire
// together (the GDF-005) run back together: each goes by its own shots.
//
//   mm (round)         back      at its furthest   in battery again (frames, FireInterval)
//   32 BMPT            12.9 cm   1                 7  (12)
//   38 GDF-005         14.8 cm   1                 6  (6: held inside it)
//   90 Blacker APFSDS  32 cm     2                 31 (100)
//   115 Blacker shell  40 cm     3                 46 (120)
//
// Which bone moves. The one the muzzle hangs on is the barrel on the BMPT (cannon_slide_l / _r) and the Blacker
// (cannon_slide, a leaf under the pitching `cannon`). The GDF-005's holders hang on cannon_slide_l, which carries the
// whole lifting mass (both barrels, the feed, the cradle): its barrels are leaves of their own (kBarrelBones,
// pylib/emplacement_model.py), each round moving the one its muzzle is nearest, and the muzzles stay still. A sample gun
// whose muzzle hangs on a turret, a pitching bone or a bone another barrel shares, without those leaves, is left alone
// (logged once).
//
// The Blacker (Vehicle505_Tank, slot 45 0x61AD70) builds its worlds at its own call 0x61AE58, after its CAS wrote the
// locals; the hook there is this file's. Its CAS 'fire' runs cannon_slide back 17 cm at once and out over 80 frames (the
// 603's jitters its slides by up to 4.4 cm). Not added to: the barrel stands at the further of the two (Extra).
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

namespace crew {
void BarrelRecoilPose(unsigned char* vehicle) noexcept;   // vulcan_rotor.cpp Build, before the native world build
void ResetBarrelRecoil() noexcept;
bool InstallBarrelRecoil() noexcept;   // the Blacker's class (505) at its own world build
namespace recoil {
// A 30 mm autocannon's barrel run back: the 2A42's recoil travel is a few centimetres; drawn at 3rd-person distance
// that is hardly seen, so the kick is a visible 12 cm, out again in 5 frames (well inside the pair's 6-frame spacing at
// FireInterval 12: one barrel is back in battery as the other fires).
constexpr float kTravel=0.12f;
constexpr int kReturnFrames=5;
// How far back the barrel is `since` frames after its shot (0 the shot's own frame): the full travel, then out again.
constexpr float Offset(std::uint64_t since) noexcept {
    return since>=static_cast<std::uint64_t>(kReturnFrames) ? 0.0f :
        kTravel*(1.0f-static_cast<float>(since)/static_cast<float>(kReturnFrames));
}
// A sample gun's run by calibre (mm) and its own FireInterval (frames).
struct Run { float travel=0.0f,attack=1.0f,back=1.0f; };   // m, frames, frames
constexpr const wchar_t* kBarrelBones[2]={L"edf6vc_barrel_l",L"edf6vc_barrel_r"};   // 16 characters at most (BoneRecord506)
constexpr std::uint64_t kNativeFire=80;   // frames the longest native 'fire' moves a slide (the 505's clip)
inline Run RunOf(float mm,std::int32_t interval) noexcept {
    Run r;
    if(!(mm>0.0f) || !std::isfinite(mm))return r;
    r.travel=0.12f*std::pow(mm/30.0f,0.9f);
    if(r.travel>0.6f)r.travel=0.6f;
    r.attack=mm/50.0f;
    r.back=5.0f*std::pow(mm/30.0f,1.6f);
    // Out again by the last pose before the next round. An interval too short to be seen in: shorter, down to nothing.
    const float room=static_cast<float>(interval>0 ? interval : 0)-r.attack;
    if(r.back>room)r.back=room;
    if(r.back<3.0f){r.travel*=r.back>0.0f ? r.back/3.0f : 0.0f;if(r.back<0.1f)r.back=0.1f;}
    return r;
}
// How far back `since` frames after the shot (0: the pose of the shot's own frame, one frame into it).
inline float Offset(const Run& r,std::uint64_t since) noexcept {
    if(since>100000)return 0.0f;
    const float t=static_cast<float>(since)+1.0f;
    if(t<r.attack)return r.travel*t/r.attack;
    const float u=(t-r.attack)/r.back;
    return u>=1.0f ? 0.0f : r.travel*(1.0f-u*u*(3.0f-2.0f*u));
}
// What is left to move a barrel whose own animation has already put it `native` m behind its rest, for it to stand
// `want` m behind it: nothing when the animation has it further back.
constexpr float Extra(float want,float native) noexcept { return want>0.0f && want>native ? want-native : 0.0f; }
// How far the local `now` stands behind `rest` along its own forward row.
inline float Behind(const float* rest,const float* now) noexcept {
    const float n=std::sqrt(now[8]*now[8]+now[9]*now[9]+now[10]*now[10]);
    if(!(n>0.5f && n<2.0f))return 0.0f;
    float d=0.0f;
    for(int c=0;c<3;++c)d+=(rest[12+c]-now[12+c])*now[8+c]/n;
    return std::isfinite(d) ? d : 0.0f;
}
// A barrel's shot this frame from its own counters (a frame old: `prior`): rounds down by its own shots (this machine
// fired it), or the shots received from its operator's machine up past those played (a copy: 0x690420 stores them,
// the same test as vulcanrotor::Observe). A reload (rounds up), a new weapon (no prior) and old counters are no shot.
struct Counters { const void* weapon=nullptr;std::int32_t rounds=0,received=0,played=0; };
constexpr bool Shot(const Counters& prior,const Counters& now) noexcept {
    return now.weapon && prior.weapon==now.weapon &&
        ((now.rounds>=0 && now.rounds<prior.rounds) || (now.received>prior.received && now.received>now.played));
}
// The local (rows right, up, forward, position) moved `back` along its own forward row. False: not a frame to move.
inline bool Back(const float* base,float back,float* out) noexcept {
    std::memcpy(out,base,64);
    const float* f=base+8;
    const float n=std::sqrt(f[0]*f[0]+f[1]*f[1]+f[2]*f[2]);
    if(!std::isfinite(n) || n<0.5f || n>2.0f || !std::isfinite(back))return false;
    for(int c=0;c<3;++c)out[12+c]=base[12+c]-back*f[c]/n;
    for(int i=0;i<16;++i)if(!std::isfinite(out[i]))return false;
    return true;
}
// What the CAS left in a bone's local this frame: `current`, unless it is still exactly what this file wrote last
// (no animation rewrote it since), then the base it was written from.
struct Bone { const void* record=nullptr;float written[16]{},base[16]{},rest[16]{};bool known=false,rested=false; };
inline const float* Base(const Bone& bone,const float* current) noexcept {
    return bone.known && std::memcmp(current,bone.written,64)==0 ? bone.base : current;
}
}  // namespace recoil
}  // namespace crew
