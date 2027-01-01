// The camera's kick from the player's own vehicle's guns, by calibre (the user, 2026-12-25: 「人家有抖动」「具体效果大小根据口径定，
// 不要固定大小」; docs/plans/feature-gun-punch.md). A big gun: one hard jolt (the nose up, the camera back) that springs back and is
// still again in 0.35-0.5 s. An autocannon: a fine continuous rattle that builds with its fire, is bounded however many
// rounds it fires, and is gone soon after it stops. The two blend by calibre (BigShare), no size by kind.
//
//   mm      jolt: peak nose-up / back      rattle: most angle / shift (full fire)
//   20      0      / 0                      0.13 deg / 0.7 cm
//   32 BMPT 0      / 0                      0.19 deg / 1.1 cm
//   38 GDF  0      / 0                      0.21 deg / 1.3 cm
//   57      0.11   deg / 1.0 cm             0.19 deg / 1.2 cm
//   90      0.57   deg / 5.2 cm             0
//   115     0.78   deg / 7.2 cm             0
//   155     1.15   deg / 10.6 cm            0
// (x GunShake; / magnification^1.5 through a sight; a friend's gun: FriendGain. tests/gun_shake_test.cpp checks the table.)
//
// Where it goes in (gun_shake.cpp): only the matrix the picture is projected from. System::Update records the picture
// first (0x1198FA4), then runs the steps. The shake is written into the player camera's world matrix (+0x220) at the
// recording's projection (0x118DFF0 reads it) and taken out as the recording returns, before any step. The aim never
// sees it: the camera step, turret camera and shots all run in the steps. The marker renderer and the follower gauge
// use a local display projection for world positions only. CameraRay, lock-on and reticles keep the original matrix.
//
// The vehicle's own shake from FireRecoil (+0x670, 0x62EA10) is not doubled: that value goes seat +0x2F0 -> soldier
// +0x320 -> camera +0x260 -> the pad's motor (0x104550 -> 0x1182A00) and never into the camera's matrix (its native shake
// is +0x270, blasts only). It is the pad's rumble; the picture had no firing shake at all.
// Pure: no EDF.dll.
#pragma once
#include <algorithm>
#include <cmath>

namespace crew {
bool InstallGunShake() noexcept;
void ResetGunShake() noexcept;
// Game thread, after each round of any weapon (heli.cpp's hook on the shot entry 0x696FD0: local and replayed rounds).
void GunShakeShot(const unsigned char* weapon) noexcept;
// Render thread, at the follower gauge. False leaves the caller's projection untouched.
bool GunShakeWorldView(const void* camera,const float* aim,float* display) noexcept;

namespace gunshake {
constexpr float kDeg=3.14159265358979f/180.0f,kTau=6.28318530717959f;
constexpr float kBigFrom=45.0f,kBigTo=75.0f;   // mm: all rattle below, all jolt above
inline float BigShare(float mm) noexcept {
    const float u=std::clamp((mm-kBigFrom)/(kBigTo-kBigFrom),0.0f,1.0f);
    return u*u*(3.0f-2.0f*u);
}
// The jolt's peak: nose-up angle (rad) and shift back (m) of a gun of `mm` (its share included).
inline float JoltAngle(float mm) noexcept { return mm>0.0f ? BigShare(mm)*0.65f*kDeg*std::pow(mm/100.0f,1.3f) : 0.0f; }
constexpr float kJoltBack=0.06f/(0.65f*kDeg);   // m a rad: the shift goes with the angle
// The rattle's most: angle (rad); its shift goes with it.
inline float RattleAngle(float mm) noexcept { return mm>0.0f ? (1.0f-BigShare(mm))*0.2f*kDeg*std::pow(mm/35.0f,0.8f) : 0.0f; }
constexpr float kRattleShift=0.012f/(0.2f*kDeg);

constexpr float kDamping=0.5f;
constexpr float kRattleRise=0.45f,kRattleFall=0.12f;   // a shot's part of what is left to full; s, the decay
constexpr float kJoltMost=1.25f;   // several guns at once: no more than this many times one's jolt
constexpr float kLongest=0.5f;     // s without a frame: a load, not a shake to carry on
inline float Omega(float mm) noexcept { return 22.0f*std::pow(100.0f/std::clamp(mm,20.0f,400.0f),0.25f); }
// The first peak of a spring struck at speed 1: x = 1/w exp(-z acos z / sqrt(1-z^2)).
inline float PeakOfUnitStrike(float omega) noexcept {
    return std::exp(-kDamping*std::acos(kDamping)/std::sqrt(1.0f-kDamping*kDamping))/omega;
}

struct State {
    double at=0.0;            // s: the time it stands at
    bool live=false;
    float x=0.0f,v=0.0f,omega=22.0f;   // the jolt (rad nose up)
    float energy=0.0f,size=0.0f;       // the rattle: 0..1 and its most (rad)
    float phase=0.0f;                  // s, for the rattle's waves
};
// To time `now`, exact for any step (a frame between steps too). Back in time: stands still.
inline void Advance(State& s,double now) noexcept {
    if(!s.live){s.at=now;return;}
    const double dt=now-s.at;
    if(!(dt>0.0))return;
    s.at=now;
    if(dt>kLongest){s=State{};s.at=now;return;}
    const float t=static_cast<float>(dt),wd=s.omega*std::sqrt(1.0f-kDamping*kDamping);
    const float e=std::exp(-kDamping*s.omega*t),c=std::cos(wd*t),n=std::sin(wd*t);
    const float a=kDamping*s.omega,b=(s.v+a*s.x)/wd,x=s.x;
    s.x=e*(x*c+b*n);
    s.v=e*(s.v*c-(a*b+wd*x)*n);
    s.energy*=std::exp(-t/kRattleFall);
    s.phase=std::fmod(s.phase+t,1000.0f);
    if(std::fabs(s.x)<1e-6f && std::fabs(s.v)<1e-4f && s.energy<1e-3f){const double at=s.at;s=State{};s.at=at;}
}
// A round of `mm` at `now`, `gain` of its full strength.
inline void Hit(State& s,float mm,float gain,double now) noexcept {
    if(!(mm>0.0f) || !(gain>0.0f) || !std::isfinite(mm) || !std::isfinite(gain))return;
    Advance(s,now);
    s.live=true;
    if(const float jolt=JoltAngle(mm)*gain;jolt>0.0f) {
        s.omega=Omega(mm);
        const float strike=jolt/PeakOfUnitStrike(s.omega);
        s.v=(std::max)(s.v,(std::min)(s.v+strike,strike*kJoltMost));
    }
    if(const float most=RattleAngle(mm)*gain;most>0.0f) {
        // A bigger gun's rattle takes over at once, a smaller one's as the bigger one's dies.
        s.size=(std::max)(most,s.size*s.energy);
        s.energy+=(1.0f-s.energy)*kRattleRise;
    }
}
// What the camera is moved by, in its own axes (rad, m).
struct Offset { float pitch=0.0f,yaw=0.0f,roll=0.0f,x=0.0f,y=0.0f,back=0.0f; };
inline Offset Now(const State& s) noexcept {
    Offset o;
    if(!s.live)return o;
    const auto wave=[&](float hz,float lag) noexcept { return std::sin(kTau*std::fmod(hz*s.phase,1.0f)+lag); };
    const float a=s.size*s.energy;
    // Frequencies that never line up: a rattle, not a sway. Each axis stays within its part of `a`.
    o.pitch=s.x+a*(0.6f*wave(17.0f,0.0f)+0.4f*wave(23.3f,1.1f));
    o.yaw=a*0.6f*(0.5f*wave(19.1f,2.0f)+0.5f*wave(26.7f,0.4f));
    o.roll=a*0.5f*wave(13.7f,0.7f);
    o.x=a*kRattleShift*0.5f*wave(21.3f,1.9f);
    o.y=a*kRattleShift*0.5f*wave(15.9f,0.2f);
    o.back=s.x*kJoltBack+a*kRattleShift*0.5f*wave(18.1f,2.6f);
    return o;
}
// A friend's gun `metres` away: only a big gun's, a little, less with distance, none past its reach (1 m a mm).
inline float FriendGain(float mm,float metres) noexcept {
    if(!(mm>0.0f) || !(metres>=0.0f) || metres>=mm)return 0.0f;
    const float u=1.0f-metres/mm;
    return 0.3f*BigShare(mm)*u*u;
}
// Through a sight the same angle moves the picture as many times more as it magnifies: less by more than that. `field`:
// the camera's vertical field (+0x24), whose own is pi/4.
inline float SightGain(float field) noexcept {
    if(!(field>0.0f) || !std::isfinite(field))return 0.0f;
    return std::pow((std::min)(1.0f,field/(kTau/8.0f)),1.5f);
}
// The camera's world matrix `m` (rows right, up, forward, position; row vectors) moved by `o`, `gain` of it.
inline bool Apply(const float* m,const Offset& o,float gain,float* out) noexcept {
    const float cp=std::cos(o.pitch*gain),sp=std::sin(o.pitch*gain),cy=std::cos(o.yaw*gain),sy=std::sin(o.yaw*gain);
    const float cr=std::cos(o.roll*gain),sr=std::sin(o.roll*gain);
    const float f[3]={sy*cp,sp,cy*cp},r[3]={cy,0.0f,-sy};
    const float u[3]={f[1]*r[2]-f[2]*r[1],f[2]*r[0]-f[0]*r[2],f[0]*r[1]-f[1]*r[0]};
    float turn[3][3];
    for(int i=0;i<3;++i){turn[0][i]=r[i]*cr+u[i]*sr;turn[1][i]=u[i]*cr-r[i]*sr;turn[2][i]=f[i];}
    const float shift[3]={o.x*gain,o.y*gain,-o.back*gain};
    for(int row=0;row<3;++row) {
        for(int c=0;c<3;++c)out[row*4+c]=turn[row][0]*m[c]+turn[row][1]*m[4+c]+turn[row][2]*m[8+c];
        out[row*4+3]=m[row*4+3];
    }
    for(int c=0;c<3;++c)out[12+c]=m[12+c]+shift[0]*m[c]+shift[1]*m[4+c]+shift[2]*m[8+c];
    out[15]=m[15];
    for(int i=0;i<16;++i)if(!std::isfinite(out[i]))return false;
    return true;
}
}  // namespace gunshake
}  // namespace crew
