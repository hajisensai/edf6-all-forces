// Offline unit tests for src/ammo_logic.h and src/ammo_net.h (2026-12-17 ammo redesign).
#include "ammo_logic.h"
#include "ammo_net.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>

namespace {
int checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",what);std::exit(1);}
}
bool Within(double v,double want,double rel) { return std::fabs(v-want)<=std::fabs(want)*rel+1e-9; }
bool SameW(const wchar_t* a,const wchar_t* b) { return a && b && std::wcscmp(a,b)==0; }

using namespace crew::ammo;
using crew::blastfrag::AmmoKind;
using crew::blastfrag::Armour;
using crew::blastfrag::Casing;
using crew::blastfx::Charge;

Profile Of(const wchar_t* name,WeaponTraits t={}) { return ProfileOfWeapon(name,std::wcslen(name),t); }

void TestProfiles() {
    Check(Of(L"EDF6VC_AP_20.SGO").warhead==Warhead::apfsds,"EDF6VC_AP -> apfsds");
    Check(Of(L"EDF6VC_HEAT_10.SGO").warhead==Warhead::heat,"EDF6VC_HEAT -> heat");
    Check(Of(L"EDF6VC_CANISTER_8.SGO").warhead==Warhead::canister,"EDF6VC_CANISTER -> canister");
    Check(Of(L"EDF6VC_HE_20.SGO",{8.0f}).warhead==Warhead::he,"EDF6VC_HE -> he");
    Check(Of(L"EDF6VC_GLM_4.SGO").warhead==Warhead::tandemHeat,"EDF6VC_GLM -> tandemHeat");
    Check(Of(L"EDF6VC_BMPT_ATGMF_4.SGO",{15.0f}).warhead==Warhead::thermobaric,"BMPT ATGMF -> thermobaric");
    Check(Of(L"EDF6VC_BMPT_ATGM_4.SGO",{6.0f}).warhead==Warhead::tandemHeat,"BMPT ATGM -> tandemHeat");
    Check(Of(L"EDF6VC_BMPT_AP_200.SGO").warhead==Warhead::apds,"BMPT AP -> apds");
    Check(Of(L"EDF6VC_BMPT_L_200.SGO",{2.0f}).warhead==Warhead::heFrag,"BMPT L -> heFrag");
    Check(Of(L"EDF6VC_AGM_L_4.SGO").warhead==Warhead::tandemHeat,"AGM_L -> tandemHeat");
    Check(Of(L"EDF6VC_AGM_4.SGO").warhead==Warhead::tandemHeat,"AGM -> tandemHeat");
    Check(Of(L"EDF6VC_PATRIOT_SAM_4.SGO").warhead==Warhead::kineticMissile,"PATRIOT_SAM -> kineticMissile");
    Check(Of(L"EDF6VC_AC_AP_100.SGO").warhead==Warhead::apds,"AC_AP -> apds");
    Check(Of(L"EDF6VC_AC_HE_100.SGO",{2.0f}).warhead==Warhead::heFrag,"AC_HE -> heFrag");
    Check(Of(L"EDF6VC_FLAK_AP_500.SGO").warhead==Warhead::ap,"FLAK_AP -> ap");
    Check(Of(L"EDF6VC_FLAK_HE_500.SGO",{4.0f}).warhead==Warhead::proximity,"FLAK_HE -> proximity");
    Check(Of(L"EDF6VC_TOS1_24.SGO",{18.0f}).charge==Charge::thermobaric,"TOS1 -> thermobaric");
    Check(Of(L"EDF6VC_ANDRYUSHA_8.SGO",{8.0f}).charge==Charge::incendiary,"ANDRYUSHA -> incendiary");
    Check(Of(L"EDF6VC_MK82_4.SGO",{14.0f}).casing==Casing::bomb,"MK82 -> bomb");
    Check(Of(L"EDF6VC_PZH2000_MG_500.SGO").warhead==Warhead::mg,"PZH2000_MG not shadowed by PZH2000_");
    Check(Of(L"EDF6VC_PZH2000_20.SGO",{18.0f}).warhead==Warhead::he,"PZH2000 -> he");
    Check(Of(L"EDF6VC_RAILGUN_10.SGO").warhead==Warhead::railgun,"RAILGUN -> railgun");
    Check(Of(L"EDF6VC_MG505_2000.SGO").warhead==Warhead::mg,"MG505 -> mg");

    // Stock vehicle cannons
    WeaponTraits smooth{};smooth.piercing=true;
    Check(Of(L"V_505TANK_CANNON01S.SGO",smooth).warhead==Warhead::apfsds,"505 smoothbore -> apfsds");
    Check(Of(L"V_505TANK_CANNON01.SGO",{8.0f}).warhead==Warhead::he,"505 howitzer -> he");
    WeaponTraits v601{};v601.blastRadius=12.0f;v601.isEnergy=true;v601.isEffectShell=true;
    Check(Of(L"V601_TANK_CANNON01.SGO",v601).warhead==Warhead::he,"601 EfsBullet cannon -> he");
    Check(Of(L"V_403TANK_CANNON01.SGO").warhead==Warhead::railgun,"403 -> railgun");
    Check(Of(L"V603_FLAK_GLGUN01_DLC_L.SGO",{4.0f}).warhead==Warhead::heFrag,"603 flak glgun -> heFrag");
    Check(Of(L"V603_FLAK_GUN01_L.SGO",{8.0f}).warhead==Warhead::proximity,"603 flak gun HE -> proximity");
    Check(DefaultFuze(Of(L"V603_FLAK_GUN01_L.SGO",{8.0f}))==Fuze::airburst,"603 flak gun default fuze -> VT airburst");
    Check(DefaultFuze(Of(L"V603_FLAK_GLGUN01_DLC_L.SGO",{4.0f}))==Fuze::impact,"603 flak glgun default fuze -> impact");
    Check(Of(L"V603_FLAK_GUNH01_DLC_L.SGO",smooth).warhead==Warhead::ap,"603 flak gun -> ap");

    // Generic fallback
    WeaponTraits laser{};laser.isEnergy=true;laser.blastRadius=5.0f;
    Check(Of(L"SOME_LASER.SGO",laser).warhead==Warhead::stock,"pure energy weapon stays stock");
    WeaponTraits efs{};efs.isEnergy=true;efs.isEffectShell=true;efs.blastRadius=10.0f;
    Check(Of(L"SOME_EFFECT_SHELL.SGO",efs).warhead==Warhead::he,"effect shell with blast -> he");
    WeaponTraits grenade{};grenade.isGrenade=true;grenade.blastRadius=5.0f;
    const Profile gp=Of(L"SOME_GRENADE.SGO",grenade);
    Check(gp.warhead==Warhead::he && gp.casing==Casing::grenade && gp.hasFuzeAmmo && !gp.hasFuzeDelay,"grenade fallback");
    WeaponTraits bomb{};bomb.isBomb=true;bomb.blastRadius=12.0f;
    Check(Of(L"SOME_BOMB.SGO",bomb).hasFuzeDelay,"bomb fallback supports delay");
    WeaponTraits rifle{};rifle.speedMps=600.0f;
    Check(Of(L"UNKNOWN_RIFLE.SGO",rifle).warhead==Warhead::stock,"generic rifle stays stock");
}

void TestFuzes() {
    const Profile heat=Of(L"EDF6VC_HEAT_10.SGO",{3.5f});
    Check(SupportsFuze(heat,true),"M830A1 supports GND/AIR on 505");
    Check(!SupportsFuze(heat,false),"M830A1 does not expose GND/AIR off 505");
    Check(NextFuze(heat,Fuze::impact,true)==Fuze::airburst,"GND -> AIR");
    Check(NextFuze(heat,Fuze::airburst,true)==Fuze::impact,"AIR -> GND");
    Check(SameW(FuzeTag(heat,Fuze::impact,true),L"GND") && SameW(FuzeTag(heat,Fuze::airburst,true),L"AIR"),"GND/AIR tags");

    const Profile heavy=Of(L"EDF6VC_HE_20.SGO",{10.0f});
    Check(SupportsFuze(heavy,false),"heavy HE supports fuze");
    Check(NextFuze(heavy,Fuze::impact,false)==Fuze::heFrag,"PD -> FRAG");
    Check(NextFuze(heavy,Fuze::heFrag,false)==Fuze::airburst,"FRAG -> VT");
    Check(NextFuze(heavy,Fuze::airburst,false)==Fuze::delay,"VT -> DLY");
    Check(NextFuze(heavy,Fuze::delay,false)==Fuze::impact,"DLY -> PD");
    Check(SameW(FuzeTag(heavy,Fuze::impact,false),L"PD") && SameW(FuzeTag(heavy,Fuze::heFrag,false),L"FRAG") &&
          SameW(FuzeTag(heavy,Fuze::airburst,false),L"VT") && SameW(FuzeTag(heavy,Fuze::delay,false),L"DLY"),"PD/FRAG/VT/DLY tags");
    Check(FragKindFor(heavy,Fuze::heFrag)==AmmoKind::heFrag && FragKindFor(heavy,Fuze::airburst)==AmmoKind::proximity,"FragKindFor");

    const Profile light=Of(L"EDF6VC_AC_HE_100.SGO",{2.0f});
    Check(NextFuze(light,Fuze::airburst,false)==Fuze::impact,"light HE skips DLY");
    Check(FuzeAllowed(heat,Fuze::airburst,true) && !FuzeAllowed(heat,Fuze::heFrag,true) && !FuzeAllowed(heat,Fuze::airburst,false),"M830A1 FuzeAllowed");
    Check(!FuzeAllowed(light,Fuze::delay,false) && FuzeAllowed(heavy,Fuze::delay,false),"delay FuzeAllowed");
    Check(!SupportsFuze(Of(L"EDF6VC_AP_20.SGO"),true),"AP has no fuze");
    Check(!SupportsFuze(Of(L"EDF6VC_TOS1_24.SGO",{18.0f}),false),"thermobaric has no fuze");
}

void TestBallistics() {
    const Profile ap=MakeApfsds();
    Check(Within(EffectivePen(ap,0.0),550.0,1e-6),"APFSDS muzzle pen");
    Check(EffectivePen(ap,1000.0)<EffectivePen(ap,0.0) && EffectivePen(ap,1000.0)>350.0,"APFSDS pen decays with range");
    Check(Within(EffectivePen(ap,10000.0),550.0*0.20,1e-6),"pen floor 20%");

    // Clean pen on heavy vehicle -> full dmg + spall
    const StrikeResult h1=ResolveKineticStrike(ap,550.0,Armour::vehicleHeavy,1.0,0,0.0);
    Check(h1.outcome==Outcome::penetrated && Within(h1.damageScale,1.0,1e-6) && h1.spawnSpall,"APFSDS pens MBT + spalls");
    Check(Within(h1.penLeft,200.0,1e-6) && !h1.stopRound,"residual pen after MBT");
    // Second MBT stops the rod at chip floor
    const StrikeResult h2=ResolveKineticStrike(ap,h1.penLeft,Armour::vehicleHeavy,1.0,1,0.0);
    Check(h2.outcome==Outcome::noPen && Within(h2.damageScale,0.15,1e-6) && h2.stopRound,"second MBT stops APFSDS at floor");

    Deflection d{};
    const float incoming[]={12,-3,0},up[]={0,2,0},down[]={0,-1,0},zero[]={0,0,0};
    Check(ReflectStrike(incoming,up,d) && Within(d.dir[0]*d.speed,12,1e-5) &&
          Within(d.dir[1]*d.speed,3,1e-5),"reflection preserves tangent and reverses inward speed");
    Check(ReflectStrike(incoming,down,d) && d.normal[1]>0 && d.dir[1]>0,"reversed face points outward");
    Check(!ReflectStrike(zero,up,d) && !ReflectStrike(incoming,zero,d),"reject degenerate secondary");
    // Glancing ricochet on heavy hull only
    const StrikeResult rico=ResolveKineticStrike(ap,550.0,Armour::vehicleHeavy,0.2,0,0.0);
    Check(rico.outcome==Outcome::ricochet && Within(rico.damageScale,0.15,1e-6) && rico.stopRound,"glancing MBT ricochet");
    const StrikeResult softRico=ResolveKineticStrike(ap,550.0,Armour::soft,0.2,0,0.0);
    Check(softRico.outcome==Outcome::overpen && Within(softRico.damageScale,0.65,1e-6),"soft never ricochets, overpens at 0.65x");

    // Weak spot multiplier
    const StrikeResult wk=ResolveKineticStrike(ap,550.0,Armour::exposed,1.0,0,0.0);
    Check(wk.outcome==Outcome::weak && Within(wk.damageScale,1.6,1e-6),"weak spot 1.6x");

    // Finite piercing with minStepMm and maxPierces
    double pen=550.0;
    int pierced=0;
    double prevDmg=2.0;
    for(int i=0;i<10;++i) {
        const StrikeResult s=ResolveKineticStrike(ap,pen,Armour::soft,1.0,i,0.0);
        ++pierced;
        Check(s.damageScale<prevDmg,"pierce damage decays per body");
        prevDmg=s.damageScale;
        pen=s.penLeft;
        if(s.stopRound)break;
    }
    Check(pierced==ap.maxPierces,"APFSDS stops at maxPierces");

    // Canister rapid range drop-off & blocked by medium
    const Profile can=MakeCanister();
    Check(RangeDamageScale(can,300.0)<0.6,"canister drops fast with range");
    const StrikeResult canMed=ResolveKineticStrike(can,10.0,Armour::medium,1.0,0,10.0);
    Check(canMed.outcome==Outcome::noPen && canMed.stopRound,"canister stopped by medium armour");

    // HEAT jet: range-independent, weak spot, angled no-pen floor
    const Profile heat=MakeHeat(false,420.0);
    Check(Within(EffectivePen(heat,2000.0),420.0,1e-6),"HEAT pen is range-independent");
    const StrikeResult hj=ResolveHeatJet(heat,Armour::vehicleHeavy,1.0);
    Check(hj.outcome==Outcome::penetrated && Within(hj.damageScale,0.80,1e-6) && hj.spawnSpall,"HEAT jet pens MBT flat");
    const StrikeResult hjAng=ResolveHeatJet(heat,Armour::vehicleHeavy,0.5);   // 350/0.5 = 700 > 420
    Check(hjAng.outcome==Outcome::noPen && Within(hjAng.damageScale,0.80*0.15,1e-6),"HEAT jet angled floor");
    const StrikeResult hjWk=ResolveHeatJet(heat,Armour::exposed,1.0);
    Check(hjWk.outcome==Outcome::weak && Within(hjWk.damageScale,0.80*1.25,1e-6),"HEAT jet weak spot");

    // Spall cone
    Check(SpallFactor(2.0,0.0,0.0,1.0,0.0,0.0,4.0,0.766)>0.4,"in front of cone");
    Check(SpallFactor(2.0,5.0,0.0,1.0,0.0,0.0,10.0,0.766)==0.0,"outside cone angle");
    Check(SpallFactor(5.0,0.0,0.0,1.0,0.0,0.0,4.0,0.766)==0.0,"beyond spall radius");
    Check(SpallFactor(-1.0,0.0,0.0,1.0,0.0,0.0,4.0,0.766)==0.0,"behind cone");
}

void TestNpcScore() {
    const Profile ap=MakeApfsds();
    const Profile heat=MakeHeat(false,420.0);
    const Profile he=Of(L"EDF6VC_HE_20.SGO",{10.0f});
    const Profile can=MakeCanister();
    const Profile prox=Of(L"EDF6VC_FLAK_HE_500.SGO",{4.0f});

    Check(NpcAmmoScore(ap,Armour::vehicleHeavy,300.0f,false,1,false,0.0f,0)>
          NpcAmmoScore(he,Armour::vehicleHeavy,300.0f,false,1,false,10.0f,0),"AP > HE vs MBT");
    Check(NpcAmmoScore(ap,Armour::vehicleHeavy,300.0f,false,1,false,0.0f,0)>
          NpcAmmoScore(heat,Armour::vehicleHeavy,300.0f,false,1,false,3.5f,0),"AP > HEAT vs MBT close");
    Check(NpcAmmoScore(heat,Armour::vehicleHeavy,1100.0f,false,1,false,3.5f,0)>
          NpcAmmoScore(ap,Armour::vehicleHeavy,1100.0f,false,1,false,0.0f,0),"HEAT > AP vs MBT at 1100 m");
    Check(NpcAmmoScore(can,Armour::soft,120.0f,false,5,false,0.0f,0)>
          NpcAmmoScore(ap,Armour::soft,120.0f,false,5,false,0.0f,0),"Canister > AP vs soft crowd");
    Check(NpcAmmoScore(he,Armour::soft,500.0f,false,5,false,10.0f,0)>
          NpcAmmoScore(ap,Armour::soft,500.0f,false,5,false,0.0f,0),"HE > AP vs distant soft crowd");
    Check(NpcAmmoScore(prox,Armour::hardLight,250.0f,true,1,false,4.0f,0)>
          NpcAmmoScore(he,Armour::hardLight,250.0f,true,1,false,10.0f,0),"Proximity > HE vs airborne");
}

void TestNet() {
    using namespace crew::ammo_net;
    State s{};
    s.head.sender=42;s.head.sequence=1;
    s.holder=0;s.fuze=static_cast<std::uint8_t>(Fuze::airburst);s.seat=0;
    Check(Valid(s),"valid AMFZ state");
    Foot f{},out{};
    f.origin=7;f.sequence=1;crew::netref::MakePlayer(3,f.player);
    Check(!DecodeFoot(&f,sizeof(f),out),"empty snapshot");
    f.weapon[2]=WeaponKey(L"abc",3);f.mode[2]=2;
    Check(DecodeFoot(&f,sizeof(f),out) && out.mode[2]==2 && !out.weapon[1],"slot holes preserved");
    Check(out.weapon[2]!=WeaponKey(L"abd",3) && !WeaponKey(nullptr,0),"weapon replacement");
    Check(!DecodeFoot(&f,sizeof(f)-1,out),"truncated foot snapshot");
    f.mode[2]=4;Check(!DecodeFoot(&f,sizeof(f),out),"bad mode");
    f.mode[2]=0;f.mode[1]=1;Check(!DecodeFoot(&f,sizeof(f),out),"empty slot with mode");
    f.mode[1]=0;f.player[10]=1;Check(!DecodeFoot(&f,sizeof(f),out),"invalid player identity");
    crew::object_net::BasicGate<2> gate;
    Check(gate.AdmitSequence(7,10) && !gate.AdmitSequence(7,9) && !gate.AdmitSequence(7,10) &&
          gate.AdmitSequence(7,12) && gate.AdmitSequence(8,1),"late join, reorder, duplicate, gap and reconnect");
    State dec{};
    Check(Decode(&s,sizeof(s),dec) && dec.fuze==2 && dec.holder==0,"decode roundtrip");
    State bad=s;bad.head.sender=0;
    Check(!Valid(bad),"rejects zero sender");
    bad=s;bad.head.sequence=0;
    Check(!Valid(bad),"rejects zero sequence");
    bad=s;bad.fuze=9;
    Check(!Valid(bad) && !Decode(&bad,sizeof(bad),dec),"rejects out-of-range fuze");
    bad=s;bad.holder=-1;
    Check(!Valid(bad),"rejects negative holder");
    bad=s;bad.pad[0]=1;
    Check(!Valid(bad),"rejects non-zero pad");
    Check(!Decode(&s,sizeof(s)-1,dec),"rejects short buffer");
    Check(Due(1,false,0,100,100),"due when never sent");
    Check(!Due(1,true,1,500,100),"not due before refresh interval");
    Check(Due(2,true,1,500,100),"due on change");
    Check(Due(1,true,1,1200,100),"due after refresh interval");
}
}  // namespace

int main() {
    TestProfiles();
    TestFuzes();
    TestBallistics();
    TestNpcScore();
    TestNet();
    std::printf("ammo_logic: %d checks passed\n",checks);
    return 0;
}
