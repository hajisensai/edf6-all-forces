// Ammunition types, armour penetration, finite piercing, over-penetration, HEAT jet/splash split, spalling, fuze modes
// and NPC ammo selection (2026-12-17 ammo redesign: phases 1-3). Pure: no Windows, no game memory;
// tests/ammo_logic_test.cpp drives it offline, src/ammo_ballistics.cpp applies it in the game.
#pragma once
#include "blast_effects_logic.h"
#include "blast_fragments_logic.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace crew::ammo {

enum class Warhead : std::uint8_t {
    stock,          // uncatalogued direct-fire round (left untouched by kinetic armour)
    apfsds,         // 120 mm fin-stabilised discarding sabot: highest pen, range decay, finite pierce, overpen on soft
    apds,           // 25/30 mm autocannon sub-calibre sabot
    ap,             // 20/35 mm full-calibre / API / heavy kinetic
    mg,             // 7.62 mm rifle / coax / gatling ball
    canister,       // M1028 tungsten-ball cloud: lethal up close vs soft, stopped by medium/hard, strong range decay
    railgun,        // Epsilon / turret railgun: extreme pen and finite pierce
    heat,           // HEAT-MP: range-independent shaped-charge jet on primary target + small heFrag splash (no 2x cap)
    tandemHeat,     // LAHAT / 9M120 / AGM-114 / AGM-65: heavy range-independent jet + precursor bypasses 1 soft blocker
    he,             // conventional high explosive (Mott natural frag + absolute overpressure)
    heFrag,         // scored / pre-fragmented HE-FRAG (uniform designed pieces)
    proximity,      // AHEAD / proximity-fuzed tungsten pellet cone (forward)
    thermobaric,    // fuel-air / thermobaric: long impulse, wide fireball, minimal fragments
    incendiary,     // incendiary: leaves a surface-dependent burn zone (blastfx::BurnSeconds)
    kineticMissile, // PAC-3 hit-to-kill interceptor: extreme single-target pen, minimal blast
};

// Switchable fuze / burst mode for a weapon (AmmoFuzeKey).
//  - On M830A1 HEAT-MP (Blacker 505): impact = GND (shaped charge), airburst = AIR (proximity HE-FRAG).
//  - On explosive weapons (PR #584 #pr584-723c4e5c): impact = PD (HE), heFrag = FRAG, airburst = VT,
//    delay = DLY (heavy shells / bombs: virtual optimal burial for max crater + building demolition, weak air blast).
enum class Fuze : std::uint8_t { impact=0, heFrag=1, airburst=2, delay=3 };

struct Profile {
    Warhead warhead=Warhead::stock;
    double penMm=0.0;               // mm RHA at muzzle (0 = does not run direct kinetic pen)
    double penDecayPerKm=0.0;       // fraction of penMm lost per 1000 m (0 for chemical / shaped-charge jets)
    double dmgDecayPerKm=0.0;       // fraction of direct damage lost per 1000 m (canister balls, light MG)
    double minStepMm=0.0;           // minimum RHA budget spent per pierced body (caps soft-swarm piercing)
    int maxPierces=1;               // max targets penetrated including the first (1 = stops on first)
    double pierceDamageDecay=1.0;   // multiplier per target after the first (e.g. 0.75)
    double overpenFactor=1.0;       // multiplier vs soft/human when an ultra-high-energy penetrator cleanly overpens
    double weakMultiplier=1.0;      // multiplier when piercing an exposed weak part
    double noPenFloor=0.15;         // chip-damage floor when stopped / ricocheted (user: 「保底伤害 + 硬直」)
    bool ricochet=false;            // kinetic glancing ricochet on hard / vehicle / vehicleHeavy
    double ricochetCos=0.342;       // cos(70 deg): grazing impacts below this ricochet on heavy hulls
    double heatJetShare=0.0;        // primary-target jet share of stock damage (bypasses blast 1.4x multiplier)
    double heatSplashShare=0.0;     // splash-target share of stock damage (small heFrag ring)
    double spallShare=0.0;          // share of dealt penetrating damage projected into rear spall cone
    double spallRadius=0.0;         // m
    double spallCos=0.766;          // cos(40 deg) half-angle
    double proxRadius=0.0;          // m: proximity trigger distance in airburst mode
    double proxArmDist=15.0;        // m: minimum flight distance before proximity trigger arms
    double delayBurialRatio=0.7;    // optimal scaled burial depth lambda_d = d / W^(1/3)
    double delaySeconds=0.05;       // s: brief post-impact detonation delay
    double delayBuildingScale=1.6;  // effective yield multiplier against building parts in delay mode
    blastfrag::AmmoKind fragKind=blastfrag::AmmoKind::he;
    blastfrag::Casing casing=blastfrag::Casing::none;
    blastfx::Charge charge=blastfx::Charge::tnt;
    bool hasFuzeGndAir=false;       // M830A1 HEAT-MP (Blacker 505): GND <-> AIR
    bool hasFuzeAmmo=false;         // explosive rounds: PD <-> FRAG <-> VT
    bool hasFuzeDelay=false;        // heavy HE / bombs: adds DLY
    bool isTandem=false;            // precursor bypasses 1 soft blocker
    bool isKinetic=false;           // runs ResolveKineticStrike on direct hit
    bool isShapedCharge=false;      // runs primary/splash split in blast_wave
};

constexpr bool StartsWithI(const wchar_t* s,std::size_t n,const wchar_t* prefix) noexcept {
    if(!s || !prefix)return false;
    std::size_t i=0;
    while(prefix[i]) {
        if(i>=n)return false;
        wchar_t a=s[i],b=prefix[i];
        if(a>=L'a' && a<=L'z')a=static_cast<wchar_t>(a-L'a'+L'A');
        if(b>=L'a' && b<=L'z')b=static_cast<wchar_t>(b-L'a'+L'A');
        if(a!=b)return false;
        ++i;
    }
    return true;
}
constexpr bool ContainsI(const wchar_t* s,std::size_t n,const wchar_t* needle) noexcept {
    if(!s || !needle || !needle[0])return false;
    std::size_t m=0;
    while(needle[m])++m;
    if(m>n)return false;
    for(std::size_t i=0;i+m<=n;++i)if(StartsWithI(s+i,n-i,needle))return true;
    return false;
}

inline Profile MakeApfsds() noexcept {
    Profile p;
    p.warhead=Warhead::apfsds;p.isKinetic=true;
    p.penMm=550.0;p.penDecayPerKm=0.28;p.dmgDecayPerKm=0.05;
    p.minStepMm=95.0;p.maxPierces=5;p.pierceDamageDecay=0.75;
    p.overpenFactor=0.65;p.weakMultiplier=1.6;p.noPenFloor=0.15;
    p.ricochet=true;p.ricochetCos=0.342;
    p.spallShare=0.20;p.spallRadius=4.5;p.spallCos=0.766;
    return p;
}
inline Profile MakeApds(double penMm) noexcept {
    Profile p;
    p.warhead=Warhead::apds;p.isKinetic=true;
    p.penMm=penMm;p.penDecayPerKm=0.38;p.dmgDecayPerKm=0.10;
    p.minStepMm=25.0;p.maxPierces=3;p.pierceDamageDecay=0.75;
    p.overpenFactor=0.85;p.weakMultiplier=1.3;p.noPenFloor=0.15;
    p.ricochet=true;p.ricochetCos=0.342;
    p.spallShare=0.12;p.spallRadius=2.5;p.spallCos=0.80;
    return p;
}
inline Profile MakeAp(double penMm,int maxPierces) noexcept {
    Profile p;
    p.warhead=Warhead::ap;p.isKinetic=true;
    p.penMm=penMm;p.penDecayPerKm=0.45;p.dmgDecayPerKm=0.12;
    p.minStepMm=18.0;p.maxPierces=maxPierces;p.pierceDamageDecay=0.72;
    p.overpenFactor=0.90;p.weakMultiplier=1.25;p.noPenFloor=0.15;
    p.ricochet=true;p.ricochetCos=0.38;
    p.spallShare=penMm>=60.0 ? 0.12 : 0.0;p.spallRadius=2.5;
    return p;
}
inline Profile MakeMg() noexcept {
    Profile p;
    p.warhead=Warhead::mg;p.isKinetic=true;
    p.penMm=10.0;p.penDecayPerKm=0.55;p.dmgDecayPerKm=0.20;
    p.minStepMm=10.0;p.maxPierces=1;p.pierceDamageDecay=1.0;
    p.overpenFactor=1.0;p.weakMultiplier=1.15;p.noPenFloor=0.12;
    p.ricochet=true;p.ricochetCos=0.42;
    return p;
}
inline Profile MakeCanister() noexcept {
    Profile p;
    p.warhead=Warhead::canister;p.isKinetic=true;
    p.penMm=10.0;p.penDecayPerKm=1.2;p.dmgDecayPerKm=1.5;   // strong drop-off past ~150 m (dead by ~500 m)
    p.minStepMm=6.0;p.maxPierces=2;p.pierceDamageDecay=0.6;
    p.overpenFactor=1.0;p.weakMultiplier=1.0;p.noPenFloor=0.12;
    p.ricochet=false;
    return p;
}
inline Profile MakeRailgun() noexcept {
    Profile p;
    p.warhead=Warhead::railgun;p.isKinetic=true;
    p.penMm=1000.0;p.penDecayPerKm=0.10;p.dmgDecayPerKm=0.0;
    p.minStepMm=100.0;p.maxPierces=8;p.pierceDamageDecay=0.82;
    p.overpenFactor=0.75;p.weakMultiplier=1.6;p.noPenFloor=0.20;
    p.ricochet=true;p.ricochetCos=0.20;   // hypervelocity rod resists glancing bounces
    p.spallShare=0.22;p.spallRadius=5.5;p.spallCos=0.766;
    return p;
}
inline Profile MakeHeat(bool tandem,double penMm) noexcept {
    Profile p;
    p.warhead=tandem ? Warhead::tandemHeat : Warhead::heat;
    p.isShapedCharge=true;p.isTandem=tandem;
    p.penMm=penMm;p.penDecayPerKm=0.0;   // chemical energy jet: range-independent penetration
    p.heatJetShare=tandem ? 0.85 : 0.80;
    p.heatSplashShare=tandem ? 0.25 : 0.25;
    p.weakMultiplier=1.25;p.noPenFloor=0.15;
    p.spallShare=0.18;p.spallRadius=3.5;p.spallCos=0.80;
    p.fragKind=blastfrag::AmmoKind::heFrag;
    p.casing=tandem ? blastfrag::Casing::rocket : blastfrag::Casing::shell;
    p.charge=blastfx::Charge::tnt;
    p.hasFuzeGndAir=!tandem;
    p.proxRadius=6.0;p.proxArmDist=15.0;
    return p;
}
inline Profile MakeExplosive(Warhead wh,blastfrag::Casing casing,blastfrag::AmmoKind fragKind,blastfx::Charge charge,
                             float blastRadius,bool allowAmmoFuze,bool allowDelay) noexcept {
    Profile p;
    p.warhead=wh;p.casing=casing;p.fragKind=fragKind;p.charge=charge;
    p.noPenFloor=0.12;
    p.hasFuzeAmmo=allowAmmoFuze && blastRadius>=0.5f;
    p.hasFuzeDelay=allowDelay && blastRadius>=7.0f;
    p.proxRadius=blastRadius>=6.0f ? 6.0 : (blastRadius>=2.5f ? 4.0 : 2.5);
    p.proxArmDist=blastRadius>=6.0f ? 15.0 : 8.0;
    return p;
}
inline Profile MakeKineticMissile() noexcept {
    Profile p;
    p.warhead=Warhead::kineticMissile;p.isShapedCharge=true;   // single-target primary hit, no 1.4x blast boost
    p.penMm=900.0;p.penDecayPerKm=0.0;
    p.heatJetShare=1.0;p.heatSplashShare=0.15;
    p.weakMultiplier=1.5;p.noPenFloor=0.15;
    p.spallShare=0.15;p.spallRadius=4.0;p.spallCos=0.80;
    p.casing=blastfrag::Casing::rocket;p.fragKind=blastfrag::AmmoKind::heFrag;
    p.charge=blastfx::Charge::conventional;
    return p;
}

struct WeaponTraits {
    float blastRadius=0.0f;
    bool piercing=false;
    float speedMps=0.0f;
    float fireCount=1.0f;
    bool isRocket=false,isMissile=false,isGrenade=false,isBomb=false,isEnergy=false,isEffectShell=false,isFlameAcid=false;
    bool isSolidRail=false,isSolidExp=false;
};

// Resolves a weapon's SGO file name (and fallback numeric traits) to its ballistic profile.
inline Profile ProfileOfWeapon(const wchar_t* file,std::size_t len,const WeaponTraits& t) noexcept {
    if(file && len>0) {
        // --- Plugin stores (EDF6VC_*) ---
        if(StartsWithI(file,len,L"EDF6VC_AP_"))return MakeApfsds();
        if(StartsWithI(file,len,L"EDF6VC_HEAT_"))return MakeHeat(false,420.0);
        if(StartsWithI(file,len,L"EDF6VC_CANISTER_"))return MakeCanister();
        if(StartsWithI(file,len,L"EDF6VC_HE_"))
            return MakeExplosive(Warhead::he,blastfrag::Casing::shell,blastfrag::AmmoKind::he,blastfx::Charge::tnt,t.blastRadius,true,true);
        if(StartsWithI(file,len,L"EDF6VC_GLM_"))return MakeHeat(true,650.0);
        if(StartsWithI(file,len,L"EDF6VC_BMPT_ATGMF_"))
            return MakeExplosive(Warhead::thermobaric,blastfrag::Casing::none,blastfrag::AmmoKind::he,blastfx::Charge::thermobaric,t.blastRadius,false,false);
        if(StartsWithI(file,len,L"EDF6VC_BMPT_ATGM_"))return MakeHeat(true,800.0);
        if(StartsWithI(file,len,L"EDF6VC_AGM_L_"))return MakeHeat(true,750.0);
        if(StartsWithI(file,len,L"EDF6VC_AGM_"))return MakeHeat(true,900.0);
        if(StartsWithI(file,len,L"EDF6VC_PATRIOT_SAM_"))return MakeKineticMissile();
        if(StartsWithI(file,len,L"EDF6VC_AC_AP_"))return MakeApds(60.0);
        if(StartsWithI(file,len,L"EDF6VC_AC_HE_"))
            return MakeExplosive(Warhead::heFrag,blastfrag::Casing::smallCalibre,blastfrag::AmmoKind::heFrag,blastfx::Charge::tnt,t.blastRadius,true,false);
        if(StartsWithI(file,len,L"EDF6VC_BMPT_AP_"))return MakeApds(75.0);
        if(StartsWithI(file,len,L"EDF6VC_BMPT_") || StartsWithI(file,len,L"EDF6VC_TUNGUSKA_L") || StartsWithI(file,len,L"EDF6VC_TUNGUSKA_R"))
            return MakeExplosive(Warhead::heFrag,blastfrag::Casing::smallCalibre,blastfrag::AmmoKind::heFrag,blastfx::Charge::tnt,t.blastRadius,true,false);
        if(StartsWithI(file,len,L"EDF6VC_FLAK_AP"))return MakeAp(80.0,3);
        if(StartsWithI(file,len,L"EDF6VC_FLAK_HE") || StartsWithI(file,len,L"EDF6VC_GDF005_"))
            return MakeExplosive(Warhead::proximity,blastfrag::Casing::smallCalibre,blastfrag::AmmoKind::proximity,blastfx::Charge::tnt,t.blastRadius,true,false);
        if(StartsWithI(file,len,L"EDF6VC_VULCAN_AP") || StartsWithI(file,len,L"EDF6VC_QVULCAN_AP"))return MakeAp(35.0,2);
        if(StartsWithI(file,len,L"EDF6VC_VULCAN_HE") || StartsWithI(file,len,L"EDF6VC_QUADVULCAN_") || StartsWithI(file,len,L"EDF6VC_CIWS_"))
            return MakeExplosive(Warhead::heFrag,blastfrag::Casing::smallCalibre,blastfrag::AmmoKind::heFrag,blastfx::Charge::tnt,t.blastRadius,true,false);
        if(StartsWithI(file,len,L"EDF6VC_FLAK88_"))
            return MakeExplosive(Warhead::proximity,blastfrag::Casing::shell,blastfrag::AmmoKind::proximity,blastfx::Charge::tnt,t.blastRadius,true,true);
        if(StartsWithI(file,len,L"EDF6VC_TOS1_") || ContainsI(file,len,L"THERMO"))
            return MakeExplosive(Warhead::thermobaric,blastfrag::Casing::none,blastfrag::AmmoKind::he,blastfx::Charge::thermobaric,t.blastRadius,false,false);
        if(ContainsI(file,len,L"ANDRYUSHA") || ContainsI(file,len,L"INCENDIARY") || ContainsI(file,len,L"NAPALM"))
            return MakeExplosive(Warhead::incendiary,blastfrag::Casing::grenade,blastfrag::AmmoKind::he,blastfx::Charge::incendiary,t.blastRadius,false,false);
        if(StartsWithI(file,len,L"EDF6VC_MK82_"))
            return MakeExplosive(Warhead::he,blastfrag::Casing::bomb,blastfrag::AmmoKind::he,blastfx::Charge::tnt,t.blastRadius,true,true);
        if(StartsWithI(file,len,L"EDF6VC_PZH2000_MG"))return MakeMg();
        if(StartsWithI(file,len,L"EDF6VC_PZH2000_") || StartsWithI(file,len,L"EDF6VC_STURMTIGER_") ||
           StartsWithI(file,len,L"EDF6VC_HOWITZER_") || StartsWithI(file,len,L"EDF6VC_APOCALYPSE_"))
            return MakeExplosive(Warhead::he,blastfrag::Casing::shell,blastfrag::AmmoKind::he,blastfx::Charge::tnt,t.blastRadius,true,true);
        if(StartsWithI(file,len,L"EDF6VC_RAILGUN_"))return MakeRailgun();
        if(StartsWithI(file,len,L"EDF6VC_AAM_") || StartsWithI(file,len,L"EDF6VC_ESSM_") ||
           StartsWithI(file,len,L"EDF6VC_TUNGUSKA_SAM_") || StartsWithI(file,len,L"EDF6VC_APOC_SAM_") ||
           StartsWithI(file,len,L"EDF6VC_PATRIOT_"))
            return MakeExplosive(Warhead::heFrag,blastfrag::Casing::rocket,blastfrag::AmmoKind::heFrag,blastfx::Charge::tnt,t.blastRadius,true,false);
        if(StartsWithI(file,len,L"EDF6VC_RKT_"))
            return MakeExplosive(Warhead::heFrag,blastfrag::Casing::rocket,blastfrag::AmmoKind::heFrag,blastfx::Charge::tnt,t.blastRadius,true,false);
        if(StartsWithI(file,len,L"EDF6VC_MG"))return MakeMg();

        // --- Stock vehicle cannons ---
        if(StartsWithI(file,len,L"V_505TANK_CANNON") || StartsWithI(file,len,L"V_505_TANK_")) {
            if(t.blastRadius<=0.0f && (ContainsI(file,len,L"S.SGO") || t.piercing))return MakeApfsds();
            if(t.blastRadius>0.0f)
                return MakeExplosive(Warhead::he,blastfrag::Casing::shell,blastfrag::AmmoKind::he,blastfx::Charge::tnt,t.blastRadius,true,true);
        }
        if(StartsWithI(file,len,L"V601_TANK_CANNON") || StartsWithI(file,len,L"V_601TANK_CANNON")) {
            if(t.blastRadius>0.0f)
                return MakeExplosive(Warhead::he,blastfrag::Casing::shell,blastfrag::AmmoKind::he,blastfx::Charge::tnt,t.blastRadius,true,true);
        }
        if(StartsWithI(file,len,L"V_403TANK_CANNON"))return MakeRailgun();
        if(StartsWithI(file,len,L"V_401STRIKER_CANNON")) {
            if(t.blastRadius<=0.0f && t.piercing)return MakeApds(60.0);
            if(t.blastRadius>0.0f)
                return MakeExplosive(Warhead::heFrag,blastfrag::Casing::smallCalibre,blastfrag::AmmoKind::heFrag,blastfx::Charge::tnt,t.blastRadius,true,false);
        }
        if(StartsWithI(file,len,L"V603_FLAK_GLGUN"))
            return MakeExplosive(Warhead::heFrag,blastfrag::Casing::smallCalibre,blastfrag::AmmoKind::heFrag,blastfx::Charge::tnt,t.blastRadius,true,false);
        if(StartsWithI(file,len,L"V603_FLAK_GUN")) {
            if(t.blastRadius<=0.0f)return MakeAp(t.piercing ? 80.0 : 40.0,t.piercing ? 3 : 1);
            return MakeExplosive(Warhead::proximity,blastfrag::Casing::smallCalibre,blastfrag::AmmoKind::proximity,blastfx::Charge::tnt,t.blastRadius,true,false);
        }
        if(ContainsI(file,len,L"MACHINEGUN") || ContainsI(file,len,L"GATLING") || ContainsI(file,len,L"BIKE_GUN")) {
            if(t.blastRadius<=0.0f)return MakeMg();
        }
        if(ContainsI(file,len,L"NAPALM") || ContainsI(file,len,L"INCEND")) {
            if(t.blastRadius>=0.5f)
                return MakeExplosive(Warhead::incendiary,blastfrag::Casing::grenade,blastfrag::AmmoKind::he,blastfx::Charge::incendiary,t.blastRadius,false,false);
        }
    }
    // --- Generic stock fallback ---
    if(t.isFlameAcid) {
        if(t.blastRadius>=0.5f)
            return MakeExplosive(Warhead::incendiary,blastfrag::Casing::none,blastfrag::AmmoKind::he,blastfx::Charge::incendiary,t.blastRadius,false,false);
        return Profile{};
    }
    if(t.isEnergy && !t.isEffectShell)return Profile{};
    if(t.blastRadius>=0.5f) {
        blastfrag::Casing c=blastfrag::Casing::none;
        if(t.isBomb)c=blastfrag::Casing::bomb;
        else if(t.isMissile || t.isRocket)c=blastfrag::Casing::rocket;
        else if(t.isGrenade)c=blastfrag::Casing::grenade;
        else if(t.isSolidExp || t.isSolidRail || t.isEffectShell || t.speedMps>0.0f)
            c=t.blastRadius<3.0f ? blastfrag::Casing::smallCalibre : blastfrag::Casing::shell;
        return MakeExplosive(Warhead::he,c,blastfrag::AmmoKind::he,blastfx::Charge::tnt,t.blastRadius,c!=blastfrag::Casing::none,t.isBomb || (c==blastfrag::Casing::shell && t.blastRadius>=7.0f));
    }
    if(t.isSolidRail && t.piercing && t.speedMps>=900.0f)return MakeApfsds();
    if(t.fireCount>=6.0f && t.blastRadius<=0.0f)return MakeCanister();
    return Profile{};
}

// ---- Fuze modes ----
constexpr Fuze DefaultFuze(const Profile& p) noexcept {
    return p.warhead==Warhead::proximity ? Fuze::airburst : Fuze::impact;
}
constexpr bool SupportsFuze(const Profile& p,bool allowGndAir) noexcept {
    return (allowGndAir && p.hasFuzeGndAir) || p.hasFuzeAmmo;
}
constexpr bool FuzeAllowed(const Profile& p,Fuze f,bool allowGndAir) noexcept {
    if(f==Fuze::impact)return true;
    if(allowGndAir && p.hasFuzeGndAir)return f==Fuze::airburst;
    if(!p.hasFuzeAmmo)return false;
    return f==Fuze::heFrag || f==Fuze::airburst || (f==Fuze::delay && p.hasFuzeDelay);
}
constexpr Fuze NextFuze(const Profile& p,Fuze cur,bool allowGndAir) noexcept {
    if(allowGndAir && p.hasFuzeGndAir)return cur==Fuze::airburst ? Fuze::impact : Fuze::airburst;
    if(!p.hasFuzeAmmo)return Fuze::impact;
    switch(cur) {
    case Fuze::impact:return Fuze::heFrag;
    case Fuze::heFrag:return Fuze::airburst;
    case Fuze::airburst:return p.hasFuzeDelay ? Fuze::delay : Fuze::impact;
    case Fuze::delay:return Fuze::impact;
    }
    return Fuze::impact;
}
constexpr blastfrag::AmmoKind FragKindFor(const Profile& p,Fuze f) noexcept {
    if(p.hasFuzeGndAir)return blastfrag::AmmoKind::heFrag;
    if(f==Fuze::heFrag)return blastfrag::AmmoKind::heFrag;
    if(f==Fuze::airburst)return blastfrag::AmmoKind::proximity;
    return p.fragKind;
}
constexpr const wchar_t* FuzeTag(const Profile& p,Fuze f,bool allowGndAir) noexcept {
    if(allowGndAir && p.hasFuzeGndAir)return f==Fuze::airburst ? L"AIR" : L"GND";
    switch(f) {
    case Fuze::impact:return L"PD";
    case Fuze::heFrag:return L"FRAG";
    case Fuze::airburst:return L"VT";
    case Fuze::delay:return L"DLY";
    }
    return L"";
}

// ---- Penetration & ballistics ----
enum class Outcome : std::uint8_t { passthrough, penetrated, overpen, weak, noPen, ricochet };
struct StrikeResult {
    Outcome outcome=Outcome::passthrough;
    double damageScale=1.0;
    bool stopRound=false;
    double penLeft=0.0;
    bool spawnSpall=false;
};

inline double EffectivePen(const Profile& p,double distanceM) noexcept {
    if(!(p.penMm>0.0))return 0.0;
    const double d=(std::max)(0.0,distanceM)*0.001;
    const double keep=(std::max)(0.20,1.0-p.penDecayPerKm*d);
    return p.penMm*keep;
}
inline double RangeDamageScale(const Profile& p,double distanceM) noexcept {
    if(!(p.dmgDecayPerKm>0.0))return 1.0;
    const double d=(std::max)(0.0,distanceM)*0.001;
    return (std::max)(0.20,1.0-p.dmgDecayPerKm*d);
}

// Secondary rounds use native collision. All speeds are game units per tick.
struct Deflection {
    float normal[3]{},dir[3]{};
    float speed=0.0f;
};
inline bool ReflectStrike(const float* velocity,const float* face,Deflection& out) noexcept {
    const auto length=[](const float* v){return std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);};
    const float speed=length(velocity),n=length(face);
    if(!(speed>1e-3f && n>1e-3f && std::isfinite(speed) && std::isfinite(n)))return false;
    float dot=0;
    for(int i=0;i<3;++i)dot+=(velocity[i]/speed)*(face[i]/n);
    for(int i=0;i<3;++i) {
        out.normal[i]=(dot>0 ? -face[i] : face[i])/n;
        out.dir[i]=velocity[i]/speed-2.0f*dot*(face[i]/n);
    }
    out.speed=speed;
    return true;
}

inline double ClampCos(double cosAngle) noexcept {
    if(!std::isfinite(cosAngle))return 1.0;
    return std::clamp(std::fabs(cosAngle),0.342,1.0);   // clamp at ~70 deg to avoid extreme capsule artefacts
}

inline StrikeResult ResolveKineticStrike(const Profile& p,double penLeft,blastfrag::Armour armour,double cosAngle,
                                         int priorHits,double distanceM) noexcept {
    StrikeResult r;
    r.penLeft=penLeft;
    if(!p.isKinetic || armour==blastfrag::Armour::none)return r;
    const auto row=blastfrag::ArmourOf(armour);
    const bool soft=blastfrag::IsSoftArmour(armour);
    const bool weak=armour==blastfrag::Armour::exposed;
    const bool canRico=p.ricochet && !weak && blastfrag::CanRicochetArmour(armour);
    const double rangeScale=RangeDamageScale(p,distanceM);
    const double rawCos=std::isfinite(cosAngle) ? std::fabs(cosAngle) : 1.0;
    // Glancing ricochet on heavy hulls only (insects use simplified capsules and never ricochet).
    if(canRico && rawCos<p.ricochetCos) {
        r.outcome=Outcome::ricochet;
        r.damageScale=p.noPenFloor*rangeScale;
        r.stopRound=true;
        r.penLeft=0.0;
        return r;
    }
    const double effRha=soft ? row.rhaMm : (row.rhaMm/ClampCos(rawCos));
    if(penLeft<effRha) {
        r.outcome=Outcome::noPen;
        r.damageScale=p.noPenFloor*rangeScale;
        r.stopRound=true;
        r.penLeft=0.0;
        return r;
    }
    const double spent=(std::max)(p.minStepMm,effRha);
    r.penLeft=(std::max)(0.0,penLeft-spent);
    double dmg=rangeScale*std::pow(p.pierceDamageDecay,static_cast<double>((std::max)(0,priorHits)));
    if(weak) {
        r.outcome=Outcome::weak;
        dmg*=p.weakMultiplier;
    } else if(soft && p.overpenFactor<1.0) {
        r.outcome=Outcome::overpen;
        dmg*=p.overpenFactor;
    } else {
        r.outcome=Outcome::penetrated;
        r.spawnSpall=p.spallShare>0.0 && (blastfrag::CanRicochetArmour(armour) || armour==blastfrag::Armour::hardLight || armour==blastfrag::Armour::kaiju);
    }
    r.damageScale=dmg;
    r.stopRound=(priorHits+1>=p.maxPierces) || (r.penLeft<1.0);
    return r;
}

inline StrikeResult ResolveHeatJet(const Profile& p,blastfrag::Armour armour,double cosAngle) noexcept {
    StrikeResult r;
    if(!p.isShapedCharge)return r;
    if(armour==blastfrag::Armour::none) {
        r.outcome=Outcome::penetrated;
        r.damageScale=p.heatJetShare;
        return r;
    }
    const auto row=blastfrag::ArmourOf(armour);
    const bool soft=blastfrag::IsSoftArmour(armour);
    const bool weak=armour==blastfrag::Armour::exposed;
    const double effRha=soft ? row.rhaMm : (row.rhaMm/ClampCos(cosAngle));
    if(p.penMm<effRha) {
        r.outcome=Outcome::noPen;
        r.damageScale=p.heatJetShare*p.noPenFloor;
        r.stopRound=true;
        return r;
    }
    r.outcome=weak ? Outcome::weak : Outcome::penetrated;
    r.damageScale=p.heatJetShare*(weak ? p.weakMultiplier : 1.0);
    r.spawnSpall=!soft && p.spallShare>0.0;
    r.stopRound=true;
    return r;
}

// ---- Spall cone check ----
inline double SpallFactor(double dx,double dy,double dz,double dirX,double dirY,double dirZ,
                          double radius,double cosHalf) noexcept {
    if(!(radius>0.0))return 0.0;
    const double d2=dx*dx+dy*dy+dz*dz;
    if(!(d2>1e-6) || d2>radius*radius)return 0.0;
    const double d=std::sqrt(d2);
    const double dot=(dx*dirX+dy*dirY+dz*dirZ)/d;
    if(dot<cosHalf)return 0.0;
    return 1.0-d/radius;
}

// ---- NPC ammo scoring ----
// `prefer`: 0 neutral, +1 prefers ground, -1 prefers air (matches edf::Prefer).
inline float NpcAmmoScore(const Profile& p,blastfrag::Armour target,float distanceM,bool airborne,int crowdCount,
                          bool homing,float blastRadius,int prefer) noexcept {
    float s=homing ? (distanceM>150.0f ? 4.2f : 2.0f) : 2.5f;
    const bool soft=blastfrag::IsSoftArmour(target) || target==blastfrag::Armour::none;
    const bool heavy=target==blastfrag::Armour::hard || target==blastfrag::Armour::vehicle ||
                     target==blastfrag::Armour::vehicleHeavy || target==blastfrag::Armour::kaiju;
    const bool veryHeavy=target==blastfrag::Armour::vehicleHeavy || target==blastfrag::Armour::hard;
    const double rha=blastfrag::ArmourOf(target).rhaMm;
    const bool crowded=crowdCount>=3;

    if(airborne) {
        if(p.warhead==Warhead::proximity)s+=2.2f;
        else if(p.warhead==Warhead::kineticMissile)s+=veryHeavy ? 2.4f : 1.2f;
        else if(homing && prefer<0)s+=2.0f;
        else if(p.warhead==Warhead::heFrag)s+=1.0f;
        else if(p.warhead==Warhead::canister && distanceM<300.0f)s+=1.6f;
        else s+=0.5f;
    } else if(heavy) {
        if(p.warhead==Warhead::apfsds || p.warhead==Warhead::railgun) {
            const double pen=EffectivePen(p,distanceM);
            s+=(pen>=rha) ? (distanceM>900.0f && veryHeavy ? 1.8f : 2.8f) : 0.2f;
        } else if(p.warhead==Warhead::tandemHeat) {
            s+=(p.penMm>=rha) ? (distanceM>180.0f ? 2.4f : 1.5f) : 0.3f;
        } else if(p.warhead==Warhead::heat) {
            s+=(p.penMm>=rha) ? (distanceM>900.0f ? 2.6f : 2.1f) : 0.3f;
        } else if(p.warhead==Warhead::apds || p.warhead==Warhead::ap) {
            s+=(EffectivePen(p,distanceM)>=rha) ? 2.2f : 0.4f;
        } else if(p.warhead==Warhead::thermobaric && blastRadius>=12.0f) {
            s+=1.6f;
        } else if(blastRadius>=20.0f) {
            s+=1.9f;   // 155/380 mm overpressure artillery
        } else if(blastRadius>0.0f) {
            s+=0.3f;   // small/medium HE struggles against heavy hulls
        } else if(p.warhead==Warhead::canister || p.warhead==Warhead::mg) {
            s-=0.8f;
        }
    } else if(soft) {
        if(p.warhead==Warhead::canister && distanceM<=350.0f)s+=crowded ? 2.8f : 2.0f;
        else if(p.warhead==Warhead::thermobaric || p.warhead==Warhead::incendiary)s+=crowded ? 2.5f : 1.2f;
        else if(p.warhead==Warhead::he || p.warhead==Warhead::heFrag)s+=crowded ? 2.4f : 1.5f;
        else if(p.warhead==Warhead::heat)s+=1.1f;
        else if(p.warhead==Warhead::apfsds || p.warhead==Warhead::railgun)s+=0.4f;
        else if(blastRadius>0.0f)s+=1.3f;
    } else {   // medium / exposed / hardLight
        if(target==blastfrag::Armour::exposed && (p.warhead==Warhead::apfsds || p.warhead==Warhead::railgun))s+=2.7f;
        else if((p.warhead==Warhead::apds || p.warhead==Warhead::ap) && EffectivePen(p,distanceM)>=rha)s+=2.2f;
        else if(p.warhead==Warhead::heat || p.warhead==Warhead::apfsds)s+=1.8f;
        else if(p.warhead==Warhead::he || p.warhead==Warhead::heFrag)s+=crowded ? 2.1f : 1.2f;
        else if(p.warhead==Warhead::canister)s-=0.3f;
    }

    if((airborne && prefer>0) || (!airborne && prefer<0))s-=2.0f;
    return s;
}

}  // namespace crew::ammo
