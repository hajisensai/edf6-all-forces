// The ground vehicles' real speed (docs/plans/feature-2026-12-01-ground-custom.md §3; the player, 2026-12-01: "把速度改成和飞机
// 一样的实际速度，要根据实际马力，重量，阻力等计算"): what a hull with an engine does, from the real vehicle's mass, frontal
// area and documented top speed and the engine's rated power (pylib/ground_parts.py, src/ground_parts.inc, every number
// with its source there). Pure: no game. src/ground_drive.cpp writes it into the native drive each frame.
//
// Tracked (every vehicle hull): the sprocket's tractive force is the engine's power through the drive line, never more
// than the tracks' grip,
//     F(v) = min(mu m g, eta P / max(|v|, kLowSpeed))
// against rolling resistance and air drag, and gravity along the slope (sin(pitch): the nose's up component),
//     a(v) = (F(v) - Crr m g cos(pitch) - 1/2 rho Cd A v^2) / (gamma m) - g sin(pitch)
// (Wong, Theory of Ground Vehicles, ch. 3 / 5: gamma the rotating masses' mass factor). The top is where a(v) = 0 on the
// flat, never past the governor: the real vehicle's documented top with its own engine (that powerpack's), with another
// engine the tracked running gear's (kTrackGearTopMs) or the documented one, whichever is higher.
// Walking (the Depth Crawler): a legged machine's power goes into its specific resistance (the cost of transport,
// P = COT m g v), so v_top = P / (COT m g), and no leg walks faster than its Froude limit, sqrt(Fr g L) (Alexander &
// Jayes 1983); it accelerates as a(v) = min(mu g, P / (m max(v, kLowSpeed))) - COT g.
#pragma once
#include "support_loadout.h"
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <initializer_list>
#include <iterator>

namespace crew::grounddrive {

inline constexpr float kLowSpeed=1.0f;      // m/s: below it the power term is the force at 1 m/s (a finite stall pull)
inline constexpr float kTick=1.0f/60.0f;    // s: the native drive's step (once a frame)

struct Machine {
    float massKg=0,areaM2=0,topMs=0,powerW=0;
    bool legged=false;
};
inline bool Usable(const Machine& m) noexcept {
    return m.massKg>0 && m.powerW>0 && (m.legged || (m.areaM2>0 && m.topMs>0));
}
inline Machine MachineOf(int hull,int engine) noexcept {
    Machine m;
    if(hull<0 || hull>=kGroundHullCount || engine<0 || engine>=kGroundEngineCount)return m;
    const GroundHull& h=kGroundHulls[hull];
    m.massKg=h.massKg;m.areaM2=h.areaM2;m.powerW=kGroundEngines[engine].powerW;
    m.topMs=engine==h.engine || h.topMs<=0 ? h.topMs : std::fmax(h.topMs,kTrackGearTopMs);
    m.legged=h.family==GroundFamily::crawler;
    return m;
}

// --- Tracked ---
inline float TrackForce(const Machine& m,float v) noexcept {
    const float grip=kTrackMu*m.massKg*kGroundG;
    const float power=kTrackEta*m.powerW/std::fmax(std::fabs(v),kLowSpeed);
    return std::fmin(grip,power);
}
// The acceleration along the nose (m/s^2) at speed v (m/s, forward positive), the nose's up component `sinPitch`.
inline float TrackAccel(const Machine& m,float v,float sinPitch) noexcept {
    const float s=std::fmax(-1.0f,std::fmin(1.0f,sinPitch)),c=std::sqrt(1.0f-s*s);
    const float resist=kTrackCrr*m.massKg*kGroundG*c+0.5f*kGroundRho*kTrackCd*m.areaM2*v*v;
    return (TrackForce(m,v)-resist)/(kMassFactor*m.massKg)-kGroundG*s;
}
// The flat-road top (m/s): a(v) = 0 (a(v) falls with v past the grip limit), never past the documented top.
inline float TrackTop(const Machine& m) noexcept {
    if(!Usable(m) || m.legged)return 0.0f;
    if(TrackAccel(m,m.topMs,0.0f)>=0.0f)return m.topMs;
    float lo=0.0f,hi=m.topMs;
    for(int i=0;i<60;++i){const float mid=0.5f*(lo+hi);(TrackAccel(m,mid,0.0f)>0.0f ? lo : hi)=mid;}
    return lo;
}
// The native drive's lerp factor for this frame (the gear row's +0xC: v' = v + c k (target - v) a tick): the one that
// gains a(v) kTick toward `target`; 0 when it cannot gain (a hill too steep: the speed holds, the stock drive's own
// behaviour at k 0). Braking (the target behind the speed: S held while rolling forward): the tracks' grip, mu g.
inline float TrackLerp(const Machine& m,float v,float target,float sinPitch) noexcept {
    const float gap=target-v;
    if(std::fabs(gap)<1e-3f)return 0.0f;
    const bool braking=(target>=0.0f)!=(v>=0.0f) || std::fabs(target)<std::fabs(v);
    float a=braking ? kTrackMu*kGroundG : TrackAccel(m,std::fabs(v),target>=0.0f ? sinPitch : -sinPitch);
    if(!std::isfinite(a) || a<=0.0f)return 0.0f;
    const float k=a*kTick/std::fmax(std::fabs(gap),0.5f);
    return std::fmin(1.0f,k);
}

// --- Walking ---
inline float LegTop(const Machine& m) noexcept {
    if(!Usable(m) || !m.legged)return 0.0f;
    const float power=m.powerW/(kLegCot*m.massKg*kGroundG);
    return std::fmin(power,std::sqrt(kLegFroude*kGroundG*kLegLengthM));
}
inline float LegAccel(const Machine& m,float v) noexcept {
    const float drive=std::fmin(kTrackMu*kGroundG,m.powerW/(m.massKg*std::fmax(std::fabs(v),kLowSpeed)));
    return drive-kLegCot*kGroundG;
}
// The walker's speed setting for this frame (+0x17E8: the native lerps its velocity 0.1 a frame toward the stick times
// it): the setting that gains a(v) kTick, never past the top.
inline constexpr float kLegNativeLerp=0.1f;
inline float LegSetting(const Machine& m,float v) noexcept {
    const float top=LegTop(m);
    const float a=std::fmax(0.0f,LegAccel(m,v));
    return std::fmin(top,std::fabs(v)+a*kTick/kLegNativeLerp);
}

// --- Which machine an object is (its SGO file name, any case, a path or not) ---
// A hull file (or a mission / AI / stores copy): the hull with its own engine. EDF6VC_LO_GROUND_ / _CRAWLER_<16 hex>.SGO
// (support_loadout.h VehicleVariantFile): the loadout's hull and engine. False: none of these.
inline bool IdentityOfFile(const wchar_t* path,std::size_t length,int* hull,int* engine,int* weapon0=nullptr) noexcept {
    if(weapon0)*weapon0=-1;
    if(!path)return false;
    wchar_t name[96];
    std::size_t start=0;
    for(std::size_t i=0;i<length;++i)if(path[i]==L'/' || path[i]==L'\\')start=i+1;
    const std::size_t n=length-start;
    if(n==0 || n>=std::size(name))return false;
    for(std::size_t i=0;i<n;++i)name[i]=ground_detail::Up(path[start+i]);
    name[n]=0;
    const int h=GroundHullOfFile(name);
    if(h>=0){*hull=h;*engine=kGroundHulls[h].engine;return true;}
    for(const VehicleBody body:{VehicleBody::ground,VehicleBody::crawler}) {
        const VehicleBodyRow* row=VehicleBodyOf(body);
        wchar_t prefix[32];
        std::swprintf(prefix,std::size(prefix),L"EDF6VC_LO_%ls_",row->name);
        const std::size_t p=std::wcslen(prefix);
        if(n!=p+16+4 || std::wcsncmp(name,prefix,p) || std::wcscmp(name+p+16,L".SGO"))continue;
        std::uint64_t bits=0;
        for(std::size_t i=0;i<16;++i) {
            const wchar_t c=name[p+i];
            const int d=c>=L'0' && c<=L'9' ? c-L'0' : c>=L'A' && c<=L'F' ? c-L'A'+10 : -1;
            if(d<0)return false;
            bits=bits<<4|static_cast<unsigned>(d);
        }
        VehicleLoadout l;
        if(!LoadoutOfVariant(bits,body,&l))return false;
        *hull=GroundHullOf(l.ground);*engine=GroundEngineOf(l.ground);
        if(weapon0)*weapon0=GroundWeaponIn(l.ground,0);
        return *hull>=0 && *engine>=0;
    }
    return false;
}

}  // namespace crew::grounddrive
