// The custom ground vehicles' rules (src/ground_loadout.h, src/support_loadout.h ParseGroundLoadout / the variant) and
// their physics (src/ground_drive_logic.h). Pure: no game. `ground_loadout_test --table` prints every hull with its own
// engine's top speed (docs/plans/feature-2026-12-01-ground-custom.md's table).
#include "../src/ground_drive_logic.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
using namespace crew;
VehicleLoadout Load(const wchar_t* text,VehicleBody body,bool* ok=nullptr) {
    VehicleLoadout l;wchar_t why[200];
    const bool parsed=ParseVehicleLoadout(text,body,&l,why,200);
    if(ok)*ok=parsed;
    return l;
}
int Index(const wchar_t* token) {
    const std::size_t n=std::wcslen(token);
    int i=GroundIndexOf(kGroundRequests,token,token+n);
    if(i>=0)return i;
    i=GroundIndexOf(kGroundHulls,token,token+n);
    if(i>=0)return i;
    i=GroundIndexOf(kGroundEngines,token,token+n);
    if(i>=0)return i;
    return GroundIndexOf(kGroundWeapons,token,token+n);
}
float Kmh(float ms) { return ms*3.6f; }
}

int main(int argc,char** argv) {
    if(argc>1 && !std::strcmp(argv[1],"--table")) {
        for(int h=0;h<kGroundHullCount;++h) {
            const grounddrive::Machine m=grounddrive::MachineOf(h,kGroundHulls[h].engine);
            const float top=m.legged ? grounddrive::LegTop(m) : grounddrive::TrackTop(m);
            std::printf("%ls\t%ls\t%.1f t\t%.0f kW\t%.1f kW/t\ttop %.1f km/h\ta0 %.2f m/s2\n",kGroundHulls[h].token,
                        kGroundEngines[kGroundHulls[h].engine].token,m.massKg*0.001f,m.powerW*0.001f,m.powerW/m.massKg,Kmh(top),
                        m.legged ? grounddrive::LegAccel(m,0.0f) : grounddrive::TrackAccel(m,0.0f,0.0f));
        }
        return 0;
    }
    // --- The tables ---
    for(int r=0;r<kGroundRequestCount;++r) {
        const GroundRequest& q=kGroundRequests[r];
        Check(q.hull>=0 && q.hull<kGroundHullCount && !kGroundHulls[q.hull].plugin,"every request makes a stock hull");
        Check(GroundRequestOf(q.vehicle,q.level)==r,"(vehicle, level) names one request");
        Check(GroundValid(GroundStock(r),GroundFamilyOfRequest(r)),"a request as it comes is valid");
        for(int s=0;s<kGroundSlots;++s)
            Check(q.weapon[s]<0 || GroundWeaponFits(q.weapon[s],s,q.hull),"a request's own weapon fits its hull's slot");
    }
    for(int h=0;h<kGroundHullCount;++h) {
        const GroundHull& x=kGroundHulls[h];
        Check(x.engine>=0 && kGroundEngines[x.engine].family==x.family,"a hull's engine is of its family");
        Check(x.massKg>0 && x.areaM2>0 && (x.family==GroundFamily::crawler ? x.topMs==0 : x.topMs>0),"a hull's real numbers");
        Check(GroundHullOfFile(x.file)==h,"a hull's file is it");
        for(int s=0;s<kGroundSlots;++s)Check(x.stock[s]<0 || GroundWeaponFits(x.stock[s],s,h),"a hull's own weapon fits");
        if(x.plugin)for(int s=0;s<kGroundSlots;++s)Check(!x.accepts[s],"a plugin hull's weapons are its own");
    }
    // --- The files: a hull's, its stores copy (tools/make_stock_stores.py), any case, any path ---
    const int blacker=Index(L"BLACKER"),titan=Index(L"TITAN"),crawler=Index(L"CRAWLER");
    Check(GroundHullOfFile(L"app:/object/v505_tank.sgo")==blacker,"a path in lower case");
    Check(GroundHullOfFile(L"V505_TANK_MISSION.SGO")==blacker,"a mission copy");
    Check(GroundHullOfFile(L"app:/object/edf6vc_v505_tank_stores.sgo")==blacker,"the stores copy");
    Check(GroundHullOfFile(L"EDF6VC_VEHICLE404_BIGTANK_STORES.SGO")==titan,"the Titan's stores copy");
    Check(GroundHullOfFile(L"EDF6VC_V505_TANK_STORESX.SGO")<0 && GroundHullOfFile(L"V506_HELI.SGO")<0,"nothing else");
    Check(GroundHullOfFile(L"VEHICLE502_GROUNDROBOGOLD.SGO")==crawler,"the gold crawler");
    const int e418=Index(L"EWEAPON418");
    Check(GroundRequestOf(L"app:/object/edf6vc_v505_tank_stores.sgo",kGroundRequests[e418].level)==e418,"a stores request");
    Check(GroundRequestOf(L"app:/object/v505_tank.sgo",0.5f)<0,"another level: no request");
    Check(IsGroundRequestFile(L"app:/object/v505_tank.sgo",GroundFamily::vehicle),"a tank request");
    Check(!IsGroundRequestFile(L"app:/object/v505_tank.sgo",GroundFamily::crawler),"not a crawler's");
    Check(IsGroundRequestFile(L"app:/object/vehicle502_groundrobo.sgo",GroundFamily::crawler),"a crawler request");
    Check(!IsGroundRequestFile(L"app:/object/edf6vc_vulcan.sgo",GroundFamily::vehicle),"a plugin call is no stock request");
    // --- Parse / format / variant ---
    bool ok=false;
    VehicleLoadout l=Load(L"EWEAPON418,-,-,-,-,-,-",VehicleBody::ground,&ok);
    Check(ok && l.body==VehicleBody::ground && l.count==1 && l.ground.request==e418 && l.ground.hull<0,"as it comes");
    Check(GroundHullOf(l.ground)==blacker && GroundEngineOf(l.ground)==kGroundHulls[blacker].engine,"its own hull and engine");
    Check(GroundWeaponIn(l.ground,0)==kGroundRequests[e418].weapon[0],"slot 1 as it comes: the request's gun");
    Load(L"GROUNDROBO01,-,-,-,-,-,-",VehicleBody::ground,&ok);
    Check(!ok,"a crawler request under OWN_GROUND: refused");
    Load(L"EWEAPON418,CRAWLER,-,-,-,-,-",VehicleBody::ground,&ok);
    Check(!ok,"a crawler hull on a tank: refused");
    Load(L"EWEAPON418,TITAN,-,-,-,-,-",VehicleBody::ground,&ok);
    Check(!ok,"a hull above the request's level: refused");
    Load(L"EWEAPON418,-,-,MG,-,-,-",VehicleBody::ground,&ok);
    Check(!ok,"a slot the Blacker lacks: refused");
    Load(L"EWEAPON418,-,COMPACT_CANNON,-,-,-,-",VehicleBody::ground,&ok);
    Check(!ok,"a crawler's arm on a tank: refused");
    Load(L"EWEAPON418,-,-,-,-,-,QSB45",VehicleBody::ground,&ok);
    Check(!ok,"a crawler's engine on a tank: refused");
    Load(L"EWEAPON418,-,-,-,-,-",VehicleBody::ground,&ok);
    Check(!ok,"six fields: refused");
    // The top request takes every hull, weapon and engine of its family.
    int top=-1;
    for(int r=0;r<kGroundRequestCount;++r)
        if(GroundFamilyOfRequest(r)==GroundFamily::vehicle && (top<0 || kGroundRequests[r].cents>kGroundRequests[top].cents))top=r;
    wchar_t text[160];
    std::swprintf(text,160,L"%ls,TITAN,RAILGUN,MG,SUB_SMOOTHBORE,SIDE_MISSILE,MB873",kGroundRequests[top].token);
    l=Load(text,VehicleBody::ground,&ok);
    Check(ok && l.ground.hull==titan && l.ground.engine==Index(L"MB873"),"a Titan with a rail gun and the Leopard's engine");
    wchar_t back[160];
    Check(FormatGroundLoadout(l.ground,GroundFamily::vehicle,back,160) && !std::wcscmp(back,text),"format reads back");
    const std::uint64_t v=LoadoutVariant(l);
    Check(v && (v&kVariantVehicle) && (v&kVariantGround) && !(v&kVariantMech),"the ground variant's flags");
    VehicleLoadout again;
    Check(LoadoutOfVariant(v,VehicleBody::ground,&again) && again.ground==l.ground,"the variant round-trips");
    Check(!LoadoutOfVariant(v,VehicleBody::crawler,&again),"a tank's variant is no crawler's");
    Check(!LoadoutOfVariant(v,VehicleBody::mech,&again) && !LoadoutOfVariant(v,VehicleBody::tank,&again),"nor a mech's, a pylon tank's");
    wchar_t file[96];
    Check(VehicleVariantFile(l,file,96) && !std::wcsncmp(file,L"EDF6VC_LO_GROUND_",17),"its file");
    int hull=-1,engine=-1;
    Check(grounddrive::IdentityOfFile(file,std::wcslen(file),&hull,&engine) && hull==titan && engine==Index(L"MB873"),"the file is its machine");
    wchar_t path[128];
    VehicleVariantFile(l,path,128,true);
    Check(grounddrive::IdentityOfFile(path,std::wcslen(path),&hull,&engine) && hull==titan,"its CreateObject path too");
    // GroundWithRequest / GroundWithHull drop what no longer fits.
    GroundLoadout down=GroundWithRequest(l.ground,e418);
    Check(down.hull<0 && down.engine<0 && GroundValid(down,GroundFamily::vehicle),"down to the Blacker E1: as it comes");
    GroundLoadout single=GroundWithHull(l.ground,Index(L"VARIUS"));
    Check(single.weapon[0]==Index(L"RAILGUN") && single.weapon[1]<0 && single.weapon[3]<0,"the Varius keeps the gun, drops the rest");
    // The crawler.
    l=Load(L"GROUNDROBO01,-,-,COMPACT_CANNON,FK200,-,-",VehicleBody::crawler,&ok);
    Check(ok && l.body==VehicleBody::crawler,"a crawler");
    Load(L"GROUNDROBO01,-,-,-,-,COMPACT_CANNON,-",VehicleBody::crawler,&ok);
    Check(!ok,"the crawler's fourth slot takes nothing");
    Load(L"GROUNDROBO01,-,-,-,FK210,-,-",VehicleBody::crawler,&ok);
    Check(!ok,"a gatling above the request's level");
    Check(LoadoutOfVariant(LoadoutVariant(l),VehicleBody::crawler,&again) && again.ground==l.ground,"the crawler's variant");
    // --- Physics: real numbers give real speeds ---
    for(int h=0;h<kGroundHullCount;++h) {
        const grounddrive::Machine m=grounddrive::MachineOf(h,kGroundHulls[h].engine);
        Check(grounddrive::Usable(m),"every hull with its own engine drives");
        const float t=m.legged ? grounddrive::LegTop(m) : grounddrive::TrackTop(m);
        Check(t>2.0f && t<=40.0f,"a top between 7 and 144 km/h");
        if(!m.legged) {
            Check(t<=m.topMs+1e-3f,"never past the documented top");
            Check(std::fabs(grounddrive::TrackAccel(m,t,0.0f))<0.05f || t>=m.topMs-1e-3f,"the top is where the pull runs out");
            Check(grounddrive::TrackAccel(m,0.0f,0.0f)>0.5f && grounddrive::TrackAccel(m,0.0f,0.0f)<kTrackMu*kGroundG,"a standing start");
            Check(grounddrive::TrackAccel(m,5.0f,0.2f)<grounddrive::TrackAccel(m,5.0f,0.0f),"uphill is slower");
        }
    }
    {
        const grounddrive::Machine maus=grounddrive::MachineOf(titan,kGroundHulls[titan].engine);
        Check(Kmh(grounddrive::TrackTop(maus))<21.0f,"the 188 t Titan on the Maus's engine: about 20 km/h");
        const grounddrive::Machine more=grounddrive::MachineOf(titan,Index(L"MB873"));
        Check(grounddrive::TrackTop(more)>grounddrive::TrackTop(maus),"more power: faster");
        Check(grounddrive::TrackAccel(more,3.0f,0.0f)>grounddrive::TrackAccel(maus,3.0f,0.0f),"more power: quicker");
        const grounddrive::Machine type10=grounddrive::MachineOf(blacker,kGroundHulls[blacker].engine);
        Check(grounddrive::TrackAccel(type10,10.0f,0.0f)>grounddrive::TrackAccel(maus,10.0f,0.0f),"lighter: quicker");
        // The native lerp gains a(v) a tick.
        const float k=grounddrive::TrackLerp(type10,4.0f,grounddrive::TrackTop(type10),0.0f);
        Check(std::fabs(4.0f+k*(grounddrive::TrackTop(type10)-4.0f)-(4.0f+grounddrive::TrackAccel(type10,4.0f,0.0f)*grounddrive::kTick))<1e-3f,
              "k gains a(v) one tick");
        Check(grounddrive::TrackLerp(type10,4.0f,4.0f,0.0f)==0.0f,"at the target: nothing to gain");
        Check(grounddrive::TrackLerp(type10,4.0f,-3.0f,0.0f)>0.0f,"reversing from forward: it brakes");
        Check(grounddrive::TrackLerp(type10,2.0f,10.0f,0.95f)==0.0f,"a wall: no gain");
    }
    {
        const grounddrive::Machine c=grounddrive::MachineOf(crawler,kGroundHulls[crawler].engine);
        const float t=grounddrive::LegTop(c);
        Check(t>4.0f && t<10.0f,"the first crawler walks some 20-35 km/h");
        grounddrive::Machine big=c;big.powerW=kGroundEngines[Index(L"QSX15")].powerW;
        Check(grounddrive::LegTop(big)<=std::sqrt(kLegFroude*kGroundG*kLegLengthM)+1e-4f,"never past its legs' Froude limit");
        Check(grounddrive::LegSetting(c,0.0f)>0.0f && grounddrive::LegSetting(c,t)<=t+1e-4f,"the setting climbs to the top");
    }
    std::printf("ground_loadout_test: %d checks passed\n",checks);
    return 0;
}
