// The support units' arrival and departure as they are seen (docs/notes/support-deployment.md "入场 / 离场"): the pure part,
// no game memory (tests/support_arrival_test.cpp flies it offline). The user, 2026-12-12: 「现在场外入场的飞机和载具之类的，
// 是不是凭空出现的，看看能不能加个动画」, the realistic route chosen: 「地表地面载具的话降落伞不错吧 乘员改用 NpcSeatCrewNow
// 直接坐进车里出场是肯定的」; 「战机和直升机从云层里穿出来……这个云层不一定有，不用强求」.
//  - A ground vehicle on a map with open sky is paradropped (DropStep): made high over a level, sky-clear landing point near
//    the target (DropSite / DropCandidates), it falls under a drogue, its main canopies open at kMainOpen, a retro
//    rocket fires the last metres (RetroLevel) and it touches down at kTouchSpeed; its AI then drives the rest.
//  - The drill transport (underground) bores out of the ground at its entry (EmergeOffset) and back into it to leave.
//  - Aircraft come in from, and are deleted, beyond what the observer's camera draws (GoneDistance), or in a cloud.
#pragma once
#include "net_object_ref.h"
#include "plugin_net_logic.h"
#include "wire.h"
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace crew::arrival {
constexpr float kGravity=9.8f;

// ---- The paradrop ----
// m over the landing point the hull is made at (kDropHeight), at most kDropHighest when a cloud layer is looked for above it.
// ~23 s from kDropHeight to the ground (tests): no longer than the old drive in from a 100..500 m ring at ~10 m/s.
constexpr float kDropHeight=450.0f,kDropHighest=800.0f;
// m/s: the drogue's sink (the fall before the mains), the mains' (the user's brief: ~8 m/s), the touchdown's at most.
constexpr float kDrogueSink=40.0f,kMainSink=8.0f,kTouchSpeed=1.5f;
// m over the ground the mains open at; m/s^2 they slow the hull at most (~1.2 g, a heavy drop's opening shock).
constexpr float kMainOpen=150.0f,kMainDecel=12.0f;
// m over the ground the retro rocket fires at: it takes kMainSink down to kTouchSpeed over this (~10 m/s^2, ~1 g).
constexpr float kRetroHeight=3.0f;
// m over the ground (its origin's clearance less kGroundSettle) counted as down; m/s horizontal drift a hull keeps at most.
constexpr float kLanded=0.35f,kDriftMost=1.5f;
// ms a drop may take at most before it is let go to the game's own physics (logged): a hull stuck on a roof, a lost ray.
constexpr std::uint64_t kDropMostMs=60000;
static_assert(kMainSink*kMainSink-kTouchSpeed*kTouchSpeed<=2.0f*(kRetroHeight-kLanded)*12.5f,"the retro's deceleration within ~1.3 g");

enum class DropPhase : std::uint8_t { drogue, main, retro, landed };
struct DropState { DropPhase phase=DropPhase::drogue; float vy=0.0f; };   // vy: m/s, up positive (falling: negative)

// The vertical speed the hull should have after `dt` s at `agl` m over the ground (its lowest point's clearance), from `s`:
// the drogue's free fall toward -kDrogueSink (gravity), the mains' deceleration toward -kMainSink below kMainOpen (at most
// kMainDecel), the retro's below kRetroHeight: the speed that, held at constant deceleration, reaches kTouchSpeed at the
// ground (v = sqrt(touch^2 + 2 a h), a from kMainSink at kRetroHeight). Landed at kLanded: 0.
inline float DropStep(DropState& s,float agl,float dt) noexcept {
    if(!(dt>0.0f))dt=0.0f;
    if(!std::isfinite(agl))agl=kDropHeight;   // no ground seen under it: the drogue's fall goes on
    if(s.phase==DropPhase::landed || agl<=kLanded){s.phase=DropPhase::landed;s.vy=0.0f;return 0.0f;}
    if(s.phase==DropPhase::drogue && agl<=kMainOpen)s.phase=DropPhase::main;
    if(s.phase==DropPhase::main && agl<=kRetroHeight)s.phase=DropPhase::retro;
    float v=s.vy;
    if(s.phase==DropPhase::drogue) {
        v-=kGravity*dt;
        if(v< -kDrogueSink)v=-kDrogueSink;
    } else if(s.phase==DropPhase::main) {
        if(v< -kMainSink){v+=kMainDecel*dt;if(v> -kMainSink)v=-kMainSink;}
        else {v-=kGravity*dt;if(v< -kMainSink)v=-kMainSink;}
    } else {
        constexpr float a=(kMainSink*kMainSink-kTouchSpeed*kTouchSpeed)/(2.0f*(kRetroHeight-kLanded));
        const float h=agl>kLanded ? agl-kLanded : 0.0f;
        const float want=-std::sqrt(kTouchSpeed*kTouchSpeed+2.0f*a*h);
        v=v<want ? want : v;   // never pushed up: only slowed
    }
    s.vy=v;
    return v;
}
// How strongly the retro burns (booster.cpp NozzleFlames level): 1 as it fires, toward 0 as the hull slows to kTouchSpeed.
inline float RetroLevel(const DropState& s) noexcept {
    if(s.phase!=DropPhase::retro)return 0.0f;
    const float f=(-s.vy-kTouchSpeed)/(kMainSink-kTouchSpeed);
    return f<0.0f ? 0.0f : f>1.0f ? 1.0f : 0.2f+0.8f*f;
}
// Whether the main canopies are out (drawn open over the hull): from kMainOpen down to the touchdown.
inline bool MainsOut(const DropState& s) noexcept { return s.phase==DropPhase::main || s.phase==DropPhase::retro; }
// A hull's horizontal speed under the canopies: what it has, held to kDriftMost (the wind's drift is not the plugin's).
inline void HoldDrift(float& vx,float& vz) noexcept {
    const float h=std::sqrt(vx*vx+vz*vz);
    if(h>kDriftMost && h>0.0f){vx*=kDriftMost/h;vz*=kDriftMost/h;}
}
// rad/s to turn a tilted hull upright again: its up (unit) to the world's, its spin about the vertical kept to its yaw `yaw`
// (0: hold its heading). Out: the angular velocity (world).
inline void Upright(const float* up,float yaw,float* spin) noexcept {
    constexpr float kGain=2.5f,kMost=1.5f;   // 1/s, rad/s
    // up x (0,1,0) = (-up.z, 0, up.x): the axis turning `up` toward vertical, |.| = sin(tilt)
    float x=-up[2]*kGain,z=up[0]*kGain;
    const float l=std::sqrt(x*x+z*z);
    if(l>kMost){x*=kMost/l;z*=kMost/l;}
    spin[0]=x;spin[1]=yaw;spin[2]=z;
}
// The canopies a hull of this half width / half length (m) hangs from: 1, 2 or 3 heavy canopies (EDF6VC_CHUTE_HEAVY.SGO,
// 15 m across): the light truck one, the Blacker two, the Grape three.
inline int ChuteCount(float halfWidth,float halfLength) noexcept {
    const float area=4.0f*halfWidth*halfLength;
    return area<15.0f ? 1 : area<45.0f ? 2 : 3;
}
// Canopy `i` of `n` over the hull: its tilt out (rad) and the way it leans (the hull's frame: x right, z ahead), apart enough
// that 15 m canopies do not meet (kHeavyChuteRadius 7.5 at kHeavyRim 14 m up: about 30 deg between neighbours).
inline void ChuteLean(int i,int n,float* tilt,float* x,float* z) noexcept {
    if(n<=1){*tilt=0.0f;*x=0.0f;*z=1.0f;return;}
    constexpr float kPi=3.14159265f;
    const float a=n==2 ? (i==0 ? 0.0f : kPi) : kPi*0.5f+2.0f*kPi*static_cast<float>(i)/static_cast<float>(n);
    *tilt=n==2 ? 0.30f : 0.36f;
    *x=std::cos(a)*(n==2 ? 0.0f : 1.0f);*z=n==2 ? std::cos(a) : std::sin(a);
    const float l=std::sqrt(*x**x+*z**z);
    if(l>1e-4f){*x/=l;*z/=l;}
}
// After the touchdown a cut canopy settles over kCutMs: s 0..1 of it, its drop (m, as it collapses onto the ground) and tilt (rad).
constexpr std::uint64_t kCutMs=6000;
inline void CutCanopy(float s,float rim,float* down,float* tilt) noexcept {
    s=s<0.0f ? 0.0f : s>1.0f ? 1.0f : s;
    *down=rim*s*s;          // falls ever faster as it empties
    *tilt=1.4f*s;           // lies over, downwind
}

// ---- The landing point ----
// m from the target the drop points are looked at on (the nearest first), bearings round each.
constexpr float kDropRings[]={40.0f,70.0f,110.0f,160.0f};
constexpr int kDropRingCount=static_cast<int>(sizeof(kDropRings)/sizeof(kDropRings[0]));
constexpr int kDropBearings=8,kDropMost=kDropRingCount*kDropBearings;
// m a landing point keeps from the player (not dropped onto them); the most slope over the hull (rise / run); m the
// points round it whose sky must be clear stand out by (beside the hull's corners, the canopies' spread).
constexpr float kDropPlayerClear=25.0f,kDropSlope=0.21f,kDropSkyAside=8.0f;   // 0.21 = 12 deg
struct DropPoints { float at[kDropMost][2]{}; int count=0; };
// The candidate landing points round `target` (x, z), the nearest ring first, each ring's bearings starting from the one
// toward `from` (the caller: it lands between them and the target), skipping any within kDropPlayerClear of `viewer` (the player).
inline DropPoints DropCandidates(const float* target,const float* from,const float* viewer) noexcept {
    DropPoints out;
    constexpr float kPi=3.14159265f;
    float a0=0.0f;
    if(from) {
        const float dx=from[0]-target[0],dz=from[2]-target[2];
        if(dx*dx+dz*dz>1.0f)a0=std::atan2(dz,dx);
    }
    for(int r=0;r<kDropRingCount;++r)
        for(int b=0;b<kDropBearings;++b) {
            // 0, +1, -1, +2, -2 ... steps round from a0
            const int k=(b+1)/2*((b&1) ? 1 : -1);
            const float a=a0+2.0f*kPi*static_cast<float>(k)/kDropBearings+static_cast<float>(r&1)*kPi/kDropBearings;
            const float x=target[0]+std::cos(a)*kDropRings[r],z=target[2]+std::sin(a)*kDropRings[r];
            if(viewer) {
                const float px=x-viewer[0],pz=z-viewer[2];
                if(px*px+pz*pz<kDropPlayerClear*kDropPlayerClear)continue;
            }
            out.at[out.count][0]=x;out.at[out.count][1]=z;++out.count;
        }
    return out;
}
// What the map says about one landing point (support_dispatch.cpp probes it): the ground under the hull's four corners
// (front left, front right, back left, back right; NaN: none) and whether the sky is clear over the centre and kDropSkyAside
// round it (five rays up: no roof, bridge, tree or cave roof over where the hull and its canopies come down).
struct DropSite { float corner[4]; bool sky[5]; };
enum class SiteVerdict : std::uint8_t { ok, roofed, uneven, noGround };
inline SiteVerdict JudgeSite(const DropSite& s,float halfWidth,float halfLength) noexcept {
    for(bool b:s.sky)if(!b)return SiteVerdict::roofed;
    float lo=1e30f,hi=-1e30f;
    for(float c:s.corner) {
        if(!std::isfinite(c))return SiteVerdict::noGround;
        lo=c<lo ? c : lo;hi=c>hi ? c : hi;
    }
    // The steepest the four corners allow: the rise over the shorter side.
    const float run=2.0f*(halfWidth<halfLength ? halfWidth : halfLength);
    return hi-lo>kDropSlope*(run>1.0f ? run : 1.0f) ? SiteVerdict::uneven : SiteVerdict::ok;
}
inline const char* SiteText(SiteVerdict v) noexcept {
    return v==SiteVerdict::ok ? "ok" : v==SiteVerdict::roofed ? "sky not clear over it" : v==SiteVerdict::uneven ? "too steep" :
           "no ground under a corner";
}
// A plan's hull made this far over its crew's ground (support_dispatch.cpp: the crew stand on the landing point) is a
// paradrop: the plan says it, every peer reads it alike (no ray of its own, no field more on the wire).
constexpr float kDropMarkLeast=100.0f;
inline bool IsDropPlan(float hullY,float crewY) noexcept { return std::isfinite(hullY) && std::isfinite(crewY) && hullY-crewY>=kDropMarkLeast; }
// The hull's height over the landing point: kDropHeight, raised into the lowest cloud found over it (`cloudAt(y)` true
// for a height in a cloud), up to kDropHighest; none: kDropHeight.
template<class Cloud>
float DropAltitude(float ground,Cloud cloudAt) noexcept {
    for(float h=kDropHeight;h<=kDropHighest;h+=50.0f)if(cloudAt(ground+h))return h;
    return kDropHeight;
}

// ---- The drill transport boring out / in ----
// It comes up along its nose kEmergeTilt nose up from kEmergeDepth m under the ground over kEmergeMs, its drill turning;
// leaving it goes down the same way, nose down, over kSinkMs, and is deleted under the ground.
constexpr float kEmergeTilt=0.45f;              // rad (26 deg)
constexpr float kEmergeDepth=7.5f;              // m its origin starts under its place (its 5.8 m height under, and more)
constexpr std::uint64_t kEmergeMs=2600,kSinkMs=3000;
struct Offset { float up,ahead,pitch; };   // m along the world's up, m along its heading, rad nose up
// Its draw's offset `t` ms after it began to emerge: from (-depth, -depth/tan(tilt), tilt) to 0 (eased out: it slows as
// it levels out on the ground).
inline Offset EmergeOffset(std::uint64_t t) noexcept {
    float s=static_cast<float>(t)/static_cast<float>(kEmergeMs);
    s=s<0.0f ? 0.0f : s>1.0f ? 1.0f : s;
    const float left=(1.0f-s)*(1.0f-s);   // ease out
    const float along=kEmergeDepth/std::sin(kEmergeTilt)*left;
    return Offset{-along*std::sin(kEmergeTilt),-along*std::cos(kEmergeTilt),kEmergeTilt*left};
}
// Its draw's offset `t` ms after it began to sink: from 0 down along its nose (pitched down) to the full depth (eased in).
inline Offset SinkOffset(std::uint64_t t) noexcept {
    float s=static_cast<float>(t)/static_cast<float>(kSinkMs);
    s=s<0.0f ? 0.0f : s>1.0f ? 1.0f : s;
    const float gone=s*s;
    const float along=kEmergeDepth/std::sin(kEmergeTilt)*gone;
    return Offset{-along*std::sin(kEmergeTilt),along*std::cos(kEmergeTilt),-kEmergeTilt*gone};
}
// The world move (row-vector 4x4, as the game's bone matrices: p' = p x M) that puts a model drawn at hull matrix `h` (rows
// right, up, ahead, origin) where `o` says: about the hull's tail-bottom (its origin less `back` m along its heading), pitched
// `o.pitch` about its right, moved `o.up` m up the world and `o.ahead` m along its heading. M = H^-1 x O x H with H the hull
// frame (its rows normalised), O the pitch and the move in that frame.
inline void OffsetMatrix(const float* h,const Offset& o,float back,float* out) noexcept {
    float r[3]={h[0],h[1],h[2]},u[3]={h[4],h[5],h[6]},f[3]={h[8],h[9],h[10]};
    const auto norm=[](float* v){const float l=std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);if(l>1e-6f){v[0]/=l;v[1]/=l;v[2]/=l;}};
    norm(r);norm(u);norm(f);
    // The pivot (world): the origin `back` m behind along f.
    const float p[3]={h[12]-f[0]*back,h[13]-f[1]*back,h[14]-f[2]*back};
    // The rotation in world terms: about r by pitch (nose up: f toward u). R = H3^-1 x Rx x H3 (rows r, u, f).
    const float c=std::cos(o.pitch),s=std::sin(o.pitch);
    // In the hull frame (row vectors q' = q x Rf): nose up, f -> f c + u s and u -> u c - f s, so
    // q' = (qx, qy c + qz s, -qy s + qz c). World R = H3^T x Rf x H3: world axis i has frame coords (r_i, u_i, f_i).
    float R[3][3];
    for(int i=0;i<3;++i)for(int j=0;j<3;++j) {
        const float ri=r[i],ui=u[i],fi=f[i];
        const float a=ri,b=ui*c+fi*s,d=-ui*s+fi*c;
        R[i][j]=a*r[j]+b*u[j]+d*f[j];
    }
    // p' = (p - pivot) R + pivot + move; move = up along the world's y, ahead along f's level part
    float fl[3]={f[0],0.0f,f[2]};norm(fl);
    const float move[3]={fl[0]*o.ahead,o.up,fl[2]*o.ahead};
    for(int i=0;i<3;++i){for(int j=0;j<3;++j)out[i*4+j]=R[i][j];out[i*4+3]=0.0f;}
    for(int j=0;j<3;++j) {
        float t=p[j]+move[j];
        for(int i=0;i<3;++i)t-=p[i]*R[i][j];
        out[12+j]=t;
    }
    out[15]=1.0f;
}

// ---- Aircraft out of sight ----
// m past the observer's draw distance a departing aircraft is deleted at (its silhouette gone with the camera's far clip);
// m it is deleted at whatever the draw distance (far enough for a jet to be a few pixels: the unlimited view draws the
// whole world, so it would never be out of sight in the Havok square); m at least, a cloud hiding it or not.
constexpr float kGoneMargin=300.0f,kGoneFarthest=6000.0f,kGoneLeast=2500.0f,kCloudGoneLeast=800.0f;
// m from the observer a departing aircraft is deleted at: past the draw distance (`draw`) by kGoneMargin, at most
// kGoneFarthest, at most `room` (how far from the observer it can fly away inside the physical square), at least kGoneLeast
// where the square has room for it.
inline float GoneDistance(float draw,float room) noexcept {
    float d=std::isfinite(draw) && draw>0.0f ? draw+kGoneMargin : kGoneFarthest;
    if(d>kGoneFarthest)d=kGoneFarthest;
    if(std::isfinite(room) && room>0.0f && d>room)d=room;
    if(d<kGoneLeast && !(std::isfinite(room) && room<kGoneLeast))d=kGoneLeast;
    return d;
}
// Whether a departing aircraft `gone` m from the observer may be deleted now: past GoneDistance, or in a cloud past
// kCloudGoneLeast, or past its time (`late`: logged by the caller).
inline bool GoneNow(float gone,float draw,float room,bool inCloud,bool late) noexcept {
    return late || gone>=GoneDistance(draw,room) || (inCloud && gone>=kCloudGoneLeast);
}
// m from (x, z) along unit (ux, uz) to the side of the square |x|,|z| <= half (0: outside it already).
inline float SquareRoom(float half,float x,float z,float ux,float uz) noexcept {
    float t=1e30f;
    if(ux>1e-6f)t=std::fmin(t,(half-x)/ux);else if(ux< -1e-6f)t=std::fmin(t,(-half-x)/ux);
    if(uz>1e-6f)t=std::fmin(t,(half-z)/uz);else if(uz< -1e-6f)t=std::fmin(t,(-half-z)/uz);
    return t>0.0f && t<1e29f ? t : 0.0f;
}
// The air entry's distance from the target along its bearing (support_entry.h AirRoute): out past the observer's draw
// distance where the square holds such a place and the journey allows it, else as far as both allow. `least` / `most`
// the physical bounds on that bearing (least: off the map; most: inside the square), `journey` the most the aircraft may fly
// in (its speed times kEntryMostSec), `beyond` the distance from the target at which the observer no longer sees it (the
// observer's draw distance plus the distance target - observer at most: the far side).
constexpr float kEntryMostSec=35.0f;
inline float EntryAlong(float least,float most,float journey,float beyond) noexcept {
    float cap=most<journey ? most : journey;
    if(cap<least)cap=least;
    float t=beyond>least ? beyond : least;
    return t>cap ? cap : t;
}
}  // namespace crew::arrival

// ARRV (plugin_net.h channel "arrival", version 1): the host to every guest, kSinkWire bytes: magic, version, kind (1: a
// hull boring down), the hull's reference (net_object_resolve.h: its NetId). A guest draws that hull boring down (its own
// row; the hull is deleted by the host's native delete after it). The paradrop and the boring out need no message: every
// machine starts them from the deployment's plan (support_dispatch.cpp BoardGround). support_arrival.cpp sends and reads it;
// tests/netbus_test.cpp runs it on a room.
namespace crew::arrival_net {
constexpr std::uint32_t kMagic=0x56525241u;   // "ARRV"
constexpr std::uint32_t kVersion=1;
constexpr std::uint8_t kSinkKind=1;
constexpr std::size_t kSinkWire=4+4+1+32;
// False: no NetId named.
// The host's sinking hulls (support_arrival.cpp SendSink), by hull, kept while one bores down (kSinkMs): a peer whose
// session is new is told them again (ArrivalJoined); one whose hull is gone already drops it (its delete came).
using Told=plugin_net::Retained<16,kSinkWire>;
inline bool EncodeSink(const unsigned char* ref,void* bytes,std::size_t size) noexcept {
    if(!ref || !netref::IsNative(ref) || size!=kSinkWire)return false;
    wire::Writer w(bytes,size);
    w.U32(kMagic).U32(kVersion).U8(kSinkKind).Ref(ref,false);
    return w.Ok();
}
enum class Heard : std::uint8_t { notHost,unreadable,sink };
// A message of this channel on a guest: from its host and naming a hull (sink: `ref` set), else dropped.
inline Heard DecodeSink(std::uint32_t peer,bool hosting,std::uint32_t hostPeer,const void* bytes,std::size_t size,
                        unsigned char (&ref)[32]) noexcept {
    if(hosting || peer==0 || peer!=hostPeer)return Heard::notHost;
    wire::Reader r(bytes,size);
    r.Skip(4);
    const std::uint32_t version=r.U32();
    const std::uint8_t kind=r.U8();
    r.Ref(ref,false);
    if(!r.Ok() || size!=kSinkWire || version!=kVersion || kind!=kSinkKind || !netref::IsNative(ref))return Heard::unreadable;
    return Heard::sink;
}
}  // namespace crew::arrival_net
