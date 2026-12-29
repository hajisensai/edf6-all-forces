// Pump-action shotgun single-shell reload logic (pure C++, no game memory, tested offline in tests/pump_reload_test.cpp).
// Tube-fed pump shotguns (excluding box-magazine and break-action shotguns) reload one shell at a time:
//  - Magazine count decreases on fire and rises by +1 each time the single-shell reload bar completes.
//  - Per-shell reload time is much faster than stock full-tube reload (realistic ~0.20..0.60 s/shell, preserving star scaling).
//  - Reload can be interrupted at any point by firing (when ammo > 0), switching weapon, boarding a vehicle, offhand
//    action, rolling, or death — without clearing weapon fire cooldown (+0xE0C) so fire-rate cannot be bypassed.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace crew::pump_reload {

inline constexpr const wchar_t* kPumpShotgunFiles[]={
    // EDF6 stock + DLC (all 23 ReloadType==3 cat=1 shotguns: Slaughter, Slugger Shot, Breacher/Buster Shot, Fracture)
    L"AWEAPON046.SGO",
    L"AWEAPON048.SGO",
    L"AWEAPON049.SGO",
    L"AWEAPON051.SGO",
    L"AWEAPON052.SGO",
    L"AWEAPON053.SGO",
    L"AWEAPON054.SGO",
    L"AWEAPON056.SGO",
    L"AWEAPON058.SGO",
    L"AWEAPON059.SGO",
    L"AWEAPON060.SGO",
    L"AWEAPON061.SGO",
    L"AWEAPON064.SGO",
    L"AWEAPON066.SGO",
    L"AWEAPON069.SGO",
    L"AWEAPON070.SGO",
    L"AWEAPON071.SGO",
    L"AWEAPON073.SGO",
    L"AWEAPON075.SGO",
    L"AWEAPON076.SGO",
    // EDF4.1 ported pump shotguns (Buffalo G1/G2/G3/G3-Burst/G4/G9/GSS/Wide; excludes Sparrow magazine & Wideshot break-action)
    L"EDF6VC_E41_WEAPON029.SGO",
    L"EDF6VC_E41_WEAPON030.SGO",
    L"EDF6VC_E41_WEAPON036.SGO",
    L"EDF6VC_E41_WEAPON037.SGO",
    L"EDF6VC_E41_WEAPON042.SGO",
    L"EDF6VC_E41_WEAPON044.SGO",
    L"EDF6VC_E41_WEAPON047.SGO",
    L"EDF6VC_E41_WEAPON051.SGO",
    // EDF5 ported pump shotgun (Slugger Shot 1)
    L"EDF6VC_E5_AWEAPON057.SGO",
    // EDF6 DLC
    L"MPACK_A_WEAPON003.SGO",
    L"MPACK_A_WEAPON005.SGO",
    L"MPACK_B_WEAPON005.SGO",
};
inline constexpr std::size_t kPumpShotgunCount=sizeof(kPumpShotgunFiles)/sizeof(kPumpShotgunFiles[0]);

constexpr wchar_t AsciiUpper(wchar_t c) noexcept {
    return (c>=L'a' && c<=L'z') ? static_cast<wchar_t>(c-L'a'+L'A') : c;
}

constexpr int CompareNoCase(const wchar_t* a,std::size_t aLen,const wchar_t* b) noexcept {
    std::size_t i=0;
    for(;i<aLen && b[i]!=0;++i) {
        const wchar_t ca=AsciiUpper(a[i]),cb=AsciiUpper(b[i]);
        if(ca!=cb)return ca<cb ? -1 : 1;
    }
    if(i<aLen)return 1;
    return b[i]==0 ? 0 : -1;
}

constexpr bool CatalogSorted() noexcept {
    for(std::size_t i=1;i<kPumpShotgunCount;++i) {
        std::size_t len=0;
        while(kPumpShotgunFiles[i-1][len])++len;
        if(CompareNoCase(kPumpShotgunFiles[i-1],len,kPumpShotgunFiles[i])>=0)return false;
    }
    return true;
}
static_assert(CatalogSorted(),"kPumpShotgunFiles must be strictly ascending");

inline bool IsPumpShotgunFile(const wchar_t* name,std::size_t length) noexcept {
    if(!name || length==0)return false;
    std::size_t lo=0,hi=kPumpShotgunCount;
    while(lo<hi) {
        const std::size_t mid=lo+(hi-lo)/2;
        const int cmp=CompareNoCase(name,length,kPumpShotgunFiles[mid]);
        if(cmp==0)return true;
        if(cmp<0)hi=mid;
        else lo=mid+1;
    }
    return false;
}

// The stock update runs for every NPC gun too. A new shell-reload
// transaction can only start on a local player's pump. After a tracked
// update, reread the file even if the owner or weapon changed so StepPost
// can close the old transaction without crediting a shell to a new owner.
template<class PlayerOwner,class PumpFile>
inline bool NeedPumpFields(bool afterUpdate,PlayerOwner isPlayer,PumpFile isPump,bool& target) noexcept {
    if(!afterUpdate && !isPlayer())return false;
    target=isPump();
    return target || afterUpdate;
}

// Per-shell reload frames (at 60 fps): realistic quick shell insertion (~0.20..0.60 s/shell), scaled from the weapon's
// star-adjusted full reloadTime / cap so high-star upgrades and high-capacity tubes (e.g. Slaughter EZ 210/15=14f) stay fast.
constexpr int kMinShellFrames=12;   // 0.20 s
constexpr int kMaxShellFrames=36;   // 0.60 s
constexpr int PerShellFrames(int reloadTime,int cap) noexcept {
    if(reloadTime<=0 || cap<=0)return 0;
    const int per=(reloadTime+cap/2)/cap;
    return per<kMinShellFrames ? kMinShellFrames : (per>kMaxShellFrames ? kMaxShellFrames : per);
}

struct State {
    bool active=false;
    bool startedEmpty=false;
    bool animRequested=false;
    int rem=0;
    int perShell=0;
    int lastAmmo=-1;
    int lastFired=-1;
};

struct PreInput {
    bool enabled=false;
    bool isTarget=false;
    bool localPlayer=false;
    bool equipped=false;
    bool allowReload=false;
    bool offhandBusy=false;
    bool dead=false;
    bool rolling=false;
    bool trigger=false;
    int ammo=0;
    int cap=0;
    int reloadTime=0;
};

struct PreAction {
    bool suppressStock=false;   // temporarily set w+0xE6E = 1 so stock 0x6934F0 never full-reloads
    bool cancelNow=false;       // clear w+0xBD4 / w+0xEC4 and restore w+0xE68 = reloadTime (never touch w+0xE0C!)
};

inline bool CanContinue(const PreInput& in) noexcept {
    return in.enabled && in.isTarget && in.localPlayer && in.equipped && in.allowReload &&
           !in.offhandBusy && !in.dead && !in.rolling && in.cap>0 && in.reloadTime>=0;
}

inline bool StartManual(State& s,const PreInput& in) noexcept {
    if(!CanContinue(in))return false;
    if(in.ammo<=0 || in.ammo>=in.cap)return false;
    const int per=PerShellFrames(in.reloadTime,in.cap);
    if(per<=0)return false;
    if(s.active)return true;   // already reloading: eat the stock manual reload without clearing ammo
    s.active=true;
    s.startedEmpty=false;
    s.animRequested=true;
    s.perShell=per;
    s.rem=per;
    s.lastAmmo=in.ammo;
    return true;
}

inline PreAction StepPre(State& s,const PreInput& in) noexcept {
    PreAction act{};
    const bool valid=in.enabled && in.isTarget && in.localPlayer && in.cap>0 && in.reloadTime>=0;
    if(!valid) {
        if(s.active){s.active=false;s.animRequested=false;act.cancelNow=true;}
        return act;
    }
    if(s.active) {
        const bool fireInterrupt=in.trigger && in.ammo>0;
        if(fireInterrupt || !CanContinue(in) || in.ammo>=in.cap) {
            s.active=false;
            s.animRequested=false;
            act.cancelNow=true;
        }
    }
    // Suppress stock 0x6934F0 full reload whenever alive and empty or in shell-by-shell reload.
    if(!in.dead && (in.ammo==0 || s.active))act.suppressStock=true;
    return act;
}

struct PostInput {
    PreInput pre;
    float cooldown=0.0f;   // w+0xE0C (post-shot delay / pump interval)
    int fired=0;           // w+0xBD0
    int liveRem=-1;        // w+0xE68 (may be reduced externally by aura.cpp ammo trucks)
};

struct PostAction {
    bool writeAmmo=false;
    int newAmmo=0;
    bool playBulletIn=false;
    bool playFinish=false;      // full tube reached: play reload_end (+ pump sound if startedEmpty)
    bool playPump=false;
    bool keepReloading=false;   // write w+0xBD4 = 3, w+0xE68 = rem, request reload anim
    bool restartAnim=false;     // pulse w+0xEC5 = 1 once when reload starts
    bool clearReload=false;     // clear w+0xBD4 = 0, w+0xEC4 = 0, restore w+0xE68 = reloadTime
    int remOut=0;
};

inline PostAction StepPost(State& s,const PostInput& in) noexcept {
    PostAction act{};
    const PreInput& p=in.pre;
    const bool ok=CanContinue(p);
    if(!ok) {
        if(s.active){s.active=false;s.animRequested=false;act.clearReload=true;}
        s.lastAmmo=p.ammo;s.lastFired=in.fired;
        return act;
    }
    // Detect firing during stock 0x69B000 (fallback interrupt).
    if(s.active && ((s.lastFired>=0 && in.fired>s.lastFired) || (s.lastAmmo>=0 && p.ammo<s.lastAmmo))) {
        s.active=false;
        s.animRequested=false;
        act.clearReload=true;
        s.lastAmmo=p.ammo;s.lastFired=in.fired;
        return act;
    }
    // Auto-start shell-by-shell reload after emptying the tube once fire/empty pause (w+0xE0C) finishes.
    if(!s.active && p.ammo==0 && in.cooldown<=1.0e-4f) {
        const int per=PerShellFrames(p.reloadTime,p.cap);
        if(per>0) {
            s.active=true;
            s.startedEmpty=true;
            s.animRequested=false;
            s.perShell=per;
            s.rem=per;
        }
    }
    if(!s.active) {
        s.lastAmmo=p.ammo;s.lastFired=in.fired;
        return act;
    }
    // Sync external reload acceleration (e.g. aura.cpp ammo truck decrementing w+0xE68).
    if(in.liveRem>=0 && in.liveRem<s.rem)s.rem=in.liveRem;
    --s.rem;
    if(s.rem<=0) {
        const int nextAmmo=p.ammo+1<p.cap ? p.ammo+1 : p.cap;
        act.writeAmmo=true;
        act.newAmmo=nextAmmo;
        act.playBulletIn=true;
        if(nextAmmo>=p.cap) {
            s.active=false;
            s.animRequested=false;
            act.playFinish=true;
            act.playPump=s.startedEmpty;
            act.clearReload=true;
            s.lastAmmo=nextAmmo;s.lastFired=in.fired;
            return act;
        }
        const int per=PerShellFrames(p.reloadTime,p.cap);
        s.perShell=per>0 ? per : s.perShell;
        s.rem=s.perShell;
        act.keepReloading=true;
        act.remOut=s.rem;
        s.lastAmmo=nextAmmo;s.lastFired=in.fired;
        return act;
    }
    act.keepReloading=true;
    act.remOut=s.rem;
    if(!s.animRequested){s.animRequested=true;act.restartAnim=true;}
    s.lastAmmo=p.ammo;s.lastFired=in.fired;
    return act;
}

struct HudPatch {
    bool apply=false;
    std::uint8_t empty=0;
    std::uint8_t canReload=1;
    std::uint8_t reloading=1;
    float progress=0.0f;
    int ammo=0;
    int cap=0;
};

inline HudPatch BuildHud(const State& s,int ammo,int cap) noexcept {
    HudPatch h{};
    if(!s.active || s.perShell<=0)return h;
    h.apply=true;
    h.empty=ammo<=0 ? 1u : 0u;
    h.canReload=1u;
    h.reloading=1u;
    const float raw=1.0f-static_cast<float>(s.rem)/static_cast<float>(s.perShell);
    h.progress=std::clamp(raw,0.0f,0.999f);
    h.ammo=ammo;
    h.cap=cap;
    return h;
}

}  // namespace crew::pump_reload
