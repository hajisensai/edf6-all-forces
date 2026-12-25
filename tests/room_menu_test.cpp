// The room / HQ support loadout menu's pure logic (src/room_menu.h) offline: every grammar example of
// docs/plans/feature-2026-10-09-loadout-editor.md survives serialise(parse(s)) (the canonical ones byte for byte), the menu
// loads the ini's values (a refused one shown stock and left alone), goes round as it says (shut it reads only its toggle,
// one press one step, wrap both ways, in and out of the levels), keeps every limit (a squad's seats, a tank's 4 and a
// jet's 5 pylons, the stores each body may carry), resets to stock, discards on cancel / toggle, and a save writes only
// what changed, each value read back by the real parsers (also after thousands of random key presses). The snapshot
// shows leaders, colours, stores, the cursor and a scroll window. Exit code 1 when one fails.
// cmake --build build --target room_menu_test && build\room_menu_test.exe
#include "../src/room_menu.h"
#include <cstdio>
#include <cwchar>

namespace {
using namespace crew;
using namespace crew::roommenu;
int failures=0,checks=0;
void Expect(bool ok,const char* what) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}

// A fake ini: key = value pairs.
struct Ini { const wchar_t* key[32]; const wchar_t* value[32]; int count=0; };
void Set(Ini& ini,const wchar_t* key,const wchar_t* value) {
    for(int i=0;i<ini.count;++i)if(!std::wcscmp(ini.key[i],key)){ini.value[i]=value;return;}
    ini.key[ini.count]=key;ini.value[ini.count]=value;++ini.count;
}
std::size_t Read(void* context,const wchar_t* key,wchar_t* out,std::size_t capacity) noexcept {
    const auto* ini=static_cast<const Ini*>(context);
    out[0]=0;
    for(int i=0;i<ini->count;++i)
        if(!std::wcscmp(ini->key[i],key)){wcsncpy_s(out,capacity,ini->value[i],_TRUNCATE);return std::wcslen(out);}
    return 0;
}

Keys K() { return Keys{}; }
Act Tap(Menu& m,bool Keys::*key) { Keys k=K();k.*key=true;return Step(m,k); }
Act TapN(Menu& m,bool Keys::*key,int n) { Act a=Act::none;for(int i=0;i<n;++i)a=Tap(m,key);return a; }
int UnitIndex(const Menu& m,const wchar_t* key,bool squad) {
    for(int i=0;i<m.unitCount;++i)if(!std::wcscmp(m.unit[i].key,key) && IsSquad(m.unit[i])==squad)return i;
    return -1;
}
// Opens a fresh menu on `ini` and moves to unit `key`, into its rows.
void OpenAt(Menu& m,Ini& ini,const wchar_t* key,bool squad) {
    m=Menu{};
    Expect(Tap(m,&Keys::toggle)==Act::opened && m.open,"toggle opens");
    Load(m,kDefaultUnits,kDefaultUnitCount,Read,&ini);
    TapN(m,&Keys::down,UnitIndex(m,key,squad));
    Expect(m.unitAt==UnitIndex(m,key,squad),"down reaches the unit");
    Tap(m,&Keys::confirm);
    Expect(m.level==Level::rows,"confirm goes into the unit");
}
const SaveLine* Line(const SaveSet& s,const wchar_t* key) {
    for(int i=0;i<s.count;++i)if(!std::wcscmp(s.line[i].key,key))return &s.line[i];
    return nullptr;
}
bool SaysValue(const SaveSet& s,const wchar_t* key,const wchar_t* value) {
    const SaveLine* l=Line(s,key);
    return l && !std::wcscmp(l->value,value);
}

void PresetRoundTrip(const wchar_t* text,int seats,const wchar_t* canonical) {
    SupportPreset p,back;wchar_t why[160],out[kValueMost];
    Expect(ParseSupportPreset(text,seats,&p,why,160),"the example preset parses");
    SerialisePreset(p,out,kValueMost);
    Expect(ParseSupportPreset(out,seats,&back,why,160) && SamePreset(p,back),"serialise(parse(preset)) parses the same");
    Expect(!std::wcscmp(out,canonical),"the preset's canonical spelling");
}
void VehicleRoundTrip(const wchar_t* text,VehicleBody body,const wchar_t* canonical) {
    VehicleLoadout l,back;wchar_t why[200],out[kValueMost];
    Expect(ParseVehicleLoadout(text,body,&l,why,200),"the example loadout parses");
    SerialiseVehicle(l,out,kValueMost);
    Expect(ParseVehicleLoadout(out,body,&back,why,200) && SameVehicle(l,back),"serialise(parse(loadout)) parses the same");
    Expect(!std::wcscmp(out,canonical),"the loadout's canonical spelling");
}

void GrammarExamples() {
    // docs/plans/feature-2026-10-09-loadout-editor.md §2 and src/support_loadout.h's header.
    PresetRoundTrip(L"lance@1E3A8A*2,cannon,rifle@X:FFFFFF",12,L"lance@1E3A8A*2,cannon,rifle@X:FFFFFF");
    PresetRoundTrip(L"rifle@1E3A8A*2,rocket,sniper",12,L"rifle@1E3A8A*2,rocket,sniper");
    PresetRoundTrip(L"lance@1E3A8A*4,cannon*4,rifle@X:FFFFFF*4",12,L"lance@1E3A8A*4,cannon*4,rifle@X:FFFFFF*4");
    PresetRoundTrip(L"rifle@1E3A8A*2, rocket ，sniper@x:ffffff",4,L"rifle@1E3A8A*2,rocket,sniper@X:FFFFFF");
    PresetRoundTrip(L"rifle,rifle,rifle@X:X",12,L"rifle*3");
    PresetRoundTrip(L"",12,L"");
    // A backpack weapon (npc_pack_table.h): the table's spelling, after the colours.
    PresetRoundTrip(L"rifle+ahandgrenade01*2,lance@1E3A8A+pweapon216",12,L"rifle+aHandGrenade01*2,lance@1E3A8A+pWeapon216");
    PresetRoundTrip(L"rifle@X:X+aHandGrenade01,rifle+aHandGrenade01",12,L"rifle+aHandGrenade01*2");
    PresetRoundTrip(L"thunderbow@FFFFFF:FFFFFF+pHandGrenade01*12",12,L"thunderbow@FFFFFF:FFFFFF+pHandGrenade01*12");
    // A Fencer's two hands (#R:L, 2026-11-21): kept through the menu's spelling, after the colours; a run only of equal hands.
    PresetRoundTrip(L"pilebanker# 715 : 773 ,pilebanker#715:773,cannon@1E3A8A#803:690",12,L"pilebanker#715:773*2,cannon@1E3A8A#803:690");
    PresetRoundTrip(L"pilebanker#715:773,pilebanker",12,L"pilebanker#715:773,pilebanker");
    {SupportPreset p,q;wchar_t why[160];
     Expect(ParseSupportPreset(L"pilebanker#715:773",12,&p,why,160) && ParseSupportPreset(L"pilebanker",12,&q,why,160) && !SamePreset(p,q),
            "different hands: a different preset (the menu saves the change)");}
    VehicleRoundTrip(L"AP,AP:30",VehicleBody::tank,L"AP,AP:30");
    VehicleRoundTrip(L"HE,AP:25",VehicleBody::tank,L"HE,AP:25");
    VehicleRoundTrip(L"HE,AP:25,GLM:4",VehicleBody::tank,L"HE,AP:25,GLM:4");
    VehicleRoundTrip(L"AP,AP:20,GLM:4",VehicleBody::tank,L"AP,AP:20,GLM:4");
    VehicleRoundTrip(L"he",VehicleBody::tank,L"HE");
    VehicleRoundTrip(L"MK82:6,MK82:6",VehicleBody::fighter,L"MK82:6,MK82:6");
    VehicleRoundTrip(L"AGM:6,AAM_S:2",VehicleBody::strike,L"AGM:6,AAM_S:2");
    VehicleRoundTrip(L"AAM_M:4,AAM_S:2",VehicleBody::interceptor,L"AAM_M:4,AAM_S:2");
    VehicleRoundTrip(L"GUNS",VehicleBody::multirole,L"GUNS");
    VehicleRoundTrip(L"",VehicleBody::fighter,L"");
}

// Every kind, colour mix, store and round count the menu can make reads back as itself.
void ExhaustiveRoundTrip() {
    const std::int32_t colours[]={kStockColour,0x000000,0xFFFFFF,0x1E3A8A};
    int bad=0;
    for(int k=0;k<kSupportWeaponCount;++k)
        for(std::int32_t p:colours)for(std::int32_t s:colours) {
            if(!SupportKindInstalled(static_cast<SupportWeapon>(k)))continue;   // not offered (NewClassSoldiers: installed)
            if(!SupportKindHasLooks(static_cast<SupportWeapon>(k)) && (p!=kStockColour || s!=kStockColour))continue;   // no colours to write
            SupportPreset a{};a.count=2;a.kind[0]=a.kind[1]=static_cast<SupportWeapon>(k);a.look[1].primary=p;a.look[1].secondary=s;
            wchar_t out[kValueMost],why[8];SupportPreset back;
            SerialisePreset(a,out,kValueMost);
            bad+=!(ParseSupportPreset(out,12,&back,why,8) && SamePreset(a,back));
        }
    for(const auto& body:kVehicleBodies)
        for(const auto& store:kLoadStores)for(int r=0;r<16;++r) {
            if(!(body.tank ? store.tank : store.jet))continue;
            if(IsPartsBody(body.body))continue;   // no pylons: its slots go round in MechRows / GroundRows
            VehicleLoadout a{};a.body=body.body;a.apGun=body.tank && r%2;a.count=body.most;
            for(int i=0;i<a.count;++i){a.store[i]=store.code;a.rounds[i]=static_cast<std::uint8_t>(r);}
            wchar_t out[kValueMost],why[8];VehicleLoadout back;
            SerialiseVehicle(a,out,kValueMost);
            // Over the jet's weight (WithinPayload) the menu cannot make it, and the parser refuses it.
            if(!WithinPayload(a)){bad+=ParseVehicleLoadout(out,body.body,&back,why,8) ? 1 : 0;continue;}
            bad+=!(ParseVehicleLoadout(out,body.body,&back,why,8) && SameVehicle(a,back));
        }
    Expect(bad==0,"every kind / colour / store / round count the menu can make reads back as itself");
    SupportPreset full{};full.count=12;
    for(int i=0;i<12;++i){full.kind[i]=SupportWeapon::wingThunderBow;full.look[i].primary=i;full.look[i].secondary=0xABCDEF;}
    wchar_t out[kValueMost];
    Expect(SerialisePreset(full,out,kValueMost)>0,"twelve distinct longest soldiers fit the value");
}

void PressAndShut() {
    Keys held{},down{};down.down=true;
    Expect(Presses(held,down).down && !Presses(held,down).down,"a key held is one press");
    down.down=false;Presses(held,down);down.down=true;
    Expect(Presses(held,down).down,"released and pressed again: a press");
    Menu m;
    Keys all{false,true,true,true,true,true,true,true,true,true};
    Expect(Step(m,all)==Act::none && !m.open,"shut, every key but the toggle is the room's");
}

void LoadsTheIni() {
    Ini ini;
    Set(ini,L"SupportPreset_SQUAD",L"lance@1E3A8A*2,cannon,rifle@X:FFFFFF");
    Set(ini,L"SupportPreset_TRANSPORT_CREWED",L"rifle*5");   // past its 4 seats: refused
    Set(ini,L"SupportVehicle_TANK_CREWED",L"HE,AP:25");
    Set(ini,L"SupportVehicle_FIGHTER",L"MK82:6,MK82:6");
    Set(ini,L"SupportVehicle_STRIKE",L"AP:4");   // a tank round on a jet: refused
    Menu m;Load(m,kDefaultUnits,kDefaultUnitCount,Read,&ini);
    Expect(m.unitCount==22+3,"8 squads, 6 vehicles (2 tanks, the 4 DN jets: one call each since 2026-11-29), 6 seated entries' crews, the player's 3 parts requests, the default and the mission crews");
    const Unit& squad=m.unit[UnitIndex(m,L"SQUAD",true)];
    Expect(squad.squad.count==4 && squad.squad.kind[0]==SupportWeapon::wingLance && !squad.refused,"the squad's preset loaded");
    const Unit& apc=m.unit[UnitIndex(m,L"TRANSPORT_CREWED",true)];
    Expect(apc.refused && apc.squad.count==0 && apc.seats==4,"a refused preset shown stock, its seats kept");
    const Unit& tank=m.unit[UnitIndex(m,L"TANK_CREWED",false)];
    Expect(tank.vehicle.On() && tank.vehicle.count==1 && !tank.vehicle.apGun,"the tank's pylons loaded");
    Expect(m.unit[UnitIndex(m,L"STRIKE",false)].refused,"a jet with a tank round refused");
    Expect(UnitIndex(m,L"TANK_CREWED",true)<0,"a tank has no squad (no seats)");
    SaveSet s;
    Expect(!Dirty(m) && CollectSave(m,&s) && s.count==0,"nothing changed: nothing to write (the refused values left alone)");
}

void Navigation() {
    Ini ini;Menu m;
    Tap(m,&Keys::toggle);Load(m,kDefaultUnits,kDefaultUnitCount,Read,&ini);
    Expect(Tap(m,&Keys::up)==Act::moved && m.unitAt==m.unitCount,"up from the top wraps to the save row");
    Expect(Tap(m,&Keys::down)==Act::moved && m.unitAt==0,"down from the save row wraps to the top");
    Expect(Tap(m,&Keys::left)==Act::none && m.open,"left on the unit list does nothing");
    Expect(Tap(m,&Keys::right)==Act::moved && m.level==Level::rows,"right goes in like confirm");
    Expect(Tap(m,&Keys::left)==Act::moved && m.level==Level::units,"left comes back out");
    // A stock squad: one "own load" row; confirm adds a stock rifle; confirm opens its fields.
    Tap(m,&Keys::confirm);
    Expect(RowCount(m.unit[0])==1 && Tap(m,&Keys::confirm)==Act::changed && m.unit[0].squad.count==1,"confirm on the own load adds a soldier");
    Expect(m.unit[0].squad.kind[0]==SupportWeapon::rifle && !m.unit[0].squad.look[0].On(),"a stock rifle");
    Expect(Tap(m,&Keys::confirm)==Act::moved && m.level==Level::fields && m.fieldAt==0,"confirm opens the fields");
    Tap(m,&Keys::right);
    Expect(m.unit[0].squad.kind[0]==SupportWeapon::flame,"right: the next kind");
    TapN(m,&Keys::left,2);
    Expect(m.unit[0].squad.kind[0]==SupportWeapon::xmInfantry,"left past the first kind wraps to the last");
    Tap(m,&Keys::down);
    Expect(m.fieldAt==0 && FieldCount(m.unit[0],0)==1,"the X-Morph infantry has the kind field alone: no colour, no backpack");
    Tap(m,&Keys::left);
    Expect(m.unit[0].squad.kind[0]==SupportWeapon::fencerShotgun,"left from the last kind: the Fencer shotgun");
    Tap(m,&Keys::down);
    Expect(m.fieldAt==1,"down: the primary colour");
    Tap(m,&Keys::right);
    Expect(m.unit[0].squad.look[0].primary==kDefaultPalette.rgb[0],"right from stock: the palette's first");
    TapN(m,&Keys::left,2);
    Expect(m.unit[0].squad.look[0].primary==kDefaultPalette.rgb[kDefaultPalette.count-1],"left past stock wraps to the palette's last");
    Tap(m,&Keys::up);Tap(m,&Keys::up);
    Expect(m.fieldAt==2,"up from the kind wraps to the secondary");
    Tap(m,&Keys::left);
    Expect(m.unit[0].squad.look[0].secondary==kDefaultPalette.rgb[kDefaultPalette.count-1],"left: the secondary from stock");
    Tap(m,&Keys::cancel);
    Expect(m.level==Level::rows,"cancel closes the fields, edits kept");
    Tap(m,&Keys::cancel);
    TapN(m,&Keys::up,1);
    Expect(m.unitAt==m.unitCount,"to the save row");
    Expect(Tap(m,&Keys::confirm)==Act::save && m.open,"save asks the caller to write");
    SaveSet s;
    Expect(CollectSave(m,&s) && s.count==1 && SaysValue(s,L"SupportPreset_SQUAD",L"fshotgun@516343:516343"),"the one changed key, its value (the HQ palette's last, both fields)");
    MarkSaved(m);
    Expect(!m.open && !Dirty(m),"saved: shut and clean");
    // Open again (the caller reloads on Act::opened): save with nothing changed just closes.
    Tap(m,&Keys::toggle);Load(m,kDefaultUnits,kDefaultUnitCount,Read,&ini);
    Tap(m,&Keys::up);
    Expect(Tap(m,&Keys::confirm)==Act::closed && !m.open,"save with nothing changed closes");
}

// The 4th field of a Ranger's or a Wing Diver's row: its backpack weapon (none -> its class's in table order -> none); a
// kind of another class clears it; a Fencer's row keeps its three fields.
void Backpacks() {
    Ini ini;Menu m;
    Tap(m,&Keys::toggle);Load(m,kDefaultUnits,kDefaultUnitCount,Read,&ini);
    Tap(m,&Keys::confirm);Tap(m,&Keys::confirm);   // into SQUAD, a stock rifle added
    Expect(FieldCount(m.unit[0],0)==4,"a rifle's row: kind, colour 1, colour 2, backpack");
    Tap(m,&Keys::confirm);Tap(m,&Keys::up);
    Expect(m.fieldAt==kPackField,"up from the kind wraps to the backpack");
    Tap(m,&Keys::right);
    Expect(m.unit[0].squad.look[0].pack==1,"right from none: the MG11");
    TapN(m,&Keys::left,2);
    Expect(m.unit[0].squad.look[0].pack==45,"left past none: the Ranger's last (A72 Binary Round)");
    View v=Snapshot(m);
    Expect(v.rows.count==1 && v.rows.row[0].pack==45 && v.rows.row[0].editing && v.rows.row[0].field==kPackField,"the snapshot's pack");
    Tap(m,&Keys::down);
    Expect(m.fieldAt==0,"down from the backpack wraps to the kind");
    TapN(m,&Keys::right,5);
    Expect(m.unit[0].squad.kind[0]==SupportWeapon::wingLance && m.unit[0].squad.look[0].pack==0,"a Wing Diver: the Ranger's pack cleared");
    TapN(m,&Keys::left,1);TapN(m,&Keys::up,1);Tap(m,&Keys::right);
    Expect(m.unit[0].squad.kind[0]==SupportWeapon::sniper && m.unit[0].squad.look[0].pack==1,"back to a Ranger: a pack again");
    TapN(m,&Keys::down,1);TapN(m,&Keys::right,5);
    Expect(m.unit[0].squad.kind[0]==SupportWeapon::wingThunderBow && m.unit[0].squad.look[0].pack==0,"a Wing Diver: cleared");
    Tap(m,&Keys::up);Tap(m,&Keys::right);
    Expect(m.unit[0].squad.look[0].pack==46,"a Wing Diver's first: Blink Ball α");
    Tap(m,&Keys::down);Tap(m,&Keys::left);
    Expect(m.unit[0].squad.kind[0]==SupportWeapon::wingIzuna && m.unit[0].squad.look[0].pack==46,"another Wing Diver kind keeps hers");
    Tap(m,&Keys::right);Tap(m,&Keys::right);
    Expect(m.unit[0].squad.kind[0]==SupportWeapon::fencerCannon && m.unit[0].squad.look[0].pack==0 && FieldCount(m.unit[0],0)==3,
           "a Fencer: no backpack, three fields");
    Tap(m,&Keys::up);
    Expect(m.fieldAt==2,"a Fencer's up from the kind wraps to colour 2");
    Tap(m,&Keys::down);TapN(m,&Keys::left,3);Tap(m,&Keys::up);Tap(m,&Keys::right);
    Expect(m.unit[0].squad.kind[0]==SupportWeapon::wingMonster && m.unit[0].squad.look[0].pack==46,"a Wing Diver again, her first");
    Tap(m,&Keys::cancel);Tap(m,&Keys::cancel);Tap(m,&Keys::up);
    Expect(Tap(m,&Keys::confirm)==Act::save,"save");
    SaveSet s;
    Expect(CollectSave(m,&s) && SaysValue(s,L"SupportPreset_SQUAD",L"monster+pHandGrenade01"),"the pack written as the plugin reads it");
}

// The new classes' support soldiers (support_call.h zwVehicler / zwRuneBlade, their bodies from make_zw_classes): offered
// once installed, last in the kind field, the kind field alone; a preset of them round-trips, a colour or a pack on them
// is refused; uninstalled, they are stepped over and a preset naming one is refused.
void NewClassSoldiers() {
    SetSupportKindInstalled(SupportWeapon::zwVehicler,true);SetSupportKindInstalled(SupportWeapon::zwRuneBlade,true);
    {Ini ini;Menu m;
     Tap(m,&Keys::toggle);Load(m,kDefaultUnits,kDefaultUnitCount,Read,&ini);
     Tap(m,&Keys::confirm);Tap(m,&Keys::confirm);Tap(m,&Keys::confirm);   // into SQUAD, a stock rifle added, its fields
     Tap(m,&Keys::left);
     Expect(m.unit[0].squad.kind[0]==SupportWeapon::zwRuneBlade,"installed: left past the first kind wraps to the Rune Blade");
     Tap(m,&Keys::left);
     Expect(m.unit[0].squad.kind[0]==SupportWeapon::zwVehicler && FieldCount(m.unit[0],0)==1 && !CarriesPack(SupportWeapon::zwVehicler),
            "then the Vehicler: the kind field alone, no backpack");}
    SupportPreset p;wchar_t why[160];
    Expect(ParseSupportPreset(L"zwvehicler*2,zwruneblade*2",12,&p,why,160) && p.count==4 && p.kind[0]==SupportWeapon::zwVehicler &&
           p.kind[3]==SupportWeapon::zwRuneBlade,"a preset of the new classes parses");
    PresetRoundTrip(L"zwvehicler,zwvehicler,zwruneblade",12,L"zwvehicler*2,zwruneblade");
    Expect(!ParseSupportPreset(L"zwvehicler@1E3A8A",12,&p,why,160) && !ParseSupportPreset(L"zwruneblade+aHandGrenade01",12,&p,why,160) &&
           std::wcsstr(why,L"该兵种没有涂装与背包"),"no colour, no backpack on them");
    SetSupportKindInstalled(SupportWeapon::zwVehicler,false);SetSupportKindInstalled(SupportWeapon::zwRuneBlade,false);
    Expect(!ParseSupportPreset(L"zwvehicler",12,&p,why,160) && std::wcsstr(why,L"该兵种未安装"),"uninstalled: a preset naming one refused");
    {Ini ini;Menu m;
     Tap(m,&Keys::toggle);Load(m,kDefaultUnits,kDefaultUnitCount,Read,&ini);
     Tap(m,&Keys::confirm);Tap(m,&Keys::confirm);Tap(m,&Keys::confirm);
     Tap(m,&Keys::left);
     Expect(m.unit[0].squad.kind[0]==SupportWeapon::xmInfantry,"uninstalled: stepped over");}
}

// The X-Morph infantry has the kind field alone: switching to it clears the colours and the pack, and the value written
// never carries a colour or a backpack (the plugin's parser refuses both on it).
void XmInfantryHasNoLooks() {
    Ini ini;Menu m;
    Tap(m,&Keys::toggle);Load(m,kDefaultUnits,kDefaultUnitCount,Read,&ini);
    Tap(m,&Keys::confirm);Tap(m,&Keys::confirm);Tap(m,&Keys::confirm);   // into SQUAD, a stock rifle added, its fields
    Tap(m,&Keys::down);Tap(m,&Keys::right);
    Expect(m.unit[0].squad.look[0].primary==kDefaultPalette.rgb[0],"a colour put on the rifle");
    Tap(m,&Keys::up);Tap(m,&Keys::up);   // the kind field, then (wrapped) the backpack field
    Expect(m.fieldAt==kPackField,"up from the kind wraps to the backpack");
    Tap(m,&Keys::right);Tap(m,&Keys::down);
    Expect(m.unit[0].squad.look[0].pack==1 && m.fieldAt==0,"a backpack put on the rifle, back on the kind");
    Tap(m,&Keys::left);
    Expect(m.unit[0].squad.kind[0]==SupportWeapon::xmInfantry && !m.unit[0].squad.look[0].On(),
           "to the X-Morph infantry: its colours and backpack cleared");
    Expect(FieldCount(m.unit[0],0)==1 && !CarriesPack(SupportWeapon::xmInfantry),"one field, no backpack");
    Tap(m,&Keys::cancel);Tap(m,&Keys::cancel);Tap(m,&Keys::up);
    SaveSet s;
    Expect(Tap(m,&Keys::confirm)==Act::save && CollectSave(m,&s) && SaysValue(s,L"SupportPreset_SQUAD",L"xminfantry"),
           "written as the bare kind");
    SupportPreset p;wchar_t why[160];
    Expect(ParseSupportPreset(L"xminfantry*4",12,&p,why,160) && p.count==4 && p.kind[3]==SupportWeapon::xmInfantry && !p.look[0].On(),
           "the preset parses");
    Expect(!ParseSupportPreset(L"xminfantry@1E3A8A",12,&p,why,160) && !ParseSupportPreset(L"xminfantry+aHandGrenade01",12,&p,why,160),
           "no colour, no backpack on it");
}

void SquadLimits() {
    Ini ini;Menu m;
    OpenAt(m,ini,L"TRANSPORT_CREWED",true);
    for(int i=0;i<4;++i)Expect(Tap(m,&Keys::add)==Act::changed,"add up to the seats");
    Expect(Tap(m,&Keys::add)==Act::refused && m.unit[m.unitAt].squad.count==4,"no fifth soldier on four seats");
    OpenAt(m,ini,L"SQUAD",true);
    TapN(m,&Keys::add,12);
    Expect(Tap(m,&Keys::add)==Act::refused && m.unit[m.unitAt].squad.count==kSupportLoadoutMost,"twelve at most");
    View v=Snapshot(m);
    Expect(v.rows.total==12,"twelve soldier rows");
    // Remove from the middle, then all of them: back to the own load (the empty value).
    Tap(m,&Keys::up);   // row 10
    Expect(Tap(m,&Keys::remove)==Act::changed && m.unit[m.unitAt].squad.count==11 && m.rowAt==10,"remove at the cursor");
    TapN(m,&Keys::remove,11);
    Expect(m.unit[m.unitAt].squad.count==0 && Tap(m,&Keys::remove)==Act::refused,"none left to remove");
    Expect(Snapshot(m).rows.row[0].text==RowText::ownLoad,"none: the entry's own load");
    // Add copies the soldier at the cursor and lands after it.
    Tap(m,&Keys::confirm);Tap(m,&Keys::confirm);Tap(m,&Keys::right);Tap(m,&Keys::cancel);   // a flame soldier
    Tap(m,&Keys::add);
    const SupportPreset& p=m.unit[m.unitAt].squad;
    Expect(p.count==2 && p.kind[1]==SupportWeapon::flame && m.rowAt==1,"add copies the soldier at the cursor");
}

void VehicleLimits() {
    Ini ini;Menu m;
    Set(ini,L"SupportVehicle_TANK_CREWED",L"HE");
    Set(ini,L"SupportVehicle_FIGHTER",L"GUNS");
    OpenAt(m,ini,L"TANK_CREWED",false);
    Expect(Snapshot(m).rows.row[0].text==RowText::gunHE,"HE: the gun row alone");
    for(int i=0;i<4;++i)Expect(Tap(m,&Keys::add)==Act::changed,"a tank takes 4 pylons");
    Expect(Tap(m,&Keys::add)==Act::refused,"not a fifth");
    // Each pylon's store goes round AP / HE / GLM only.
    TapN(m,&Keys::up,4);Tap(m,&Keys::down);   // pylon 1
    Tap(m,&Keys::confirm);
    std::uint8_t seen[16]{};
    for(int i=0;i<6;++i){Tap(m,&Keys::right);seen[m.unit[m.unitAt].vehicle.store[0]]=1;}
    Expect(seen[8] && seen[9] && seen[10] && !seen[1] && !seen[6],"a tank's stores: AP HE GLM, no jet store");
    Tap(m,&Keys::down);
    TapN(m,&Keys::right,16);
    Expect(kRoundCounts[m.unit[m.unitAt].vehicle.rounds[0]]==20,"rounds go round all sixteen counts");
    Tap(m,&Keys::left);
    Expect(kRoundCounts[m.unit[m.unitAt].vehicle.rounds[0]]==19,"left: the count before");
    Tap(m,&Keys::cancel);
    // The gun row: HE <-> AP.
    Tap(m,&Keys::up);Tap(m,&Keys::confirm);Tap(m,&Keys::right);
    Expect(m.unit[m.unitAt].vehicle.apGun,"the gun field toggles to AP");
    Tap(m,&Keys::cancel);
    Expect(Tap(m,&Keys::remove)==Act::refused,"the gun row cannot be removed");
    // A jet: 5 pylons, only air stores, none = GUNS.
    OpenAt(m,ini,L"FIGHTER",false);
    Expect(m.unit[m.unitAt].vehicle.On() && m.unit[m.unitAt].vehicle.count==0,"GUNS: the guns alone");
    for(int i=0;i<5;++i)Expect(Tap(m,&Keys::add)==Act::changed,"a jet takes 5 pylons");
    Expect(Tap(m,&Keys::add)==Act::refused,"not a sixth");
    Tap(m,&Keys::confirm);
    std::uint8_t jet[16]{};
    for(int i=0;i<8;++i){Tap(m,&Keys::right);jet[m.unit[m.unitAt].vehicle.store[4]]=1;}
    int stores=0;for(int c=1;c<=7;++c)stores+=jet[c];
    Expect(stores==7 && !jet[8] && !jet[9] && !jet[10],"a jet's stores: the seven air stores, no tank round");
    Tap(m,&Keys::cancel);
    TapN(m,&Keys::remove,5);
    Expect(m.unit[m.unitAt].vehicle.count==0 && Snapshot(m).rows.row[0].text==RowText::guns,"all removed: the guns alone");
    SaveSet s;
    Expect(CollectSave(m,&s) && !Line(s,L"SupportVehicle_FIGHTER"),"guns alone again, as loaded: nothing to write");
}

// The weight a jet may carry (support_loadout.h WithinPayload): the menu never makes a loadout its parser refuses.
void VehicleWeight() {
    Ini ini;
    Menu m;
    Set(ini,L"SupportVehicle_INTERCEPTOR",L"GUNS");
    OpenAt(m,ini,L"INTERCEPTOR",false);   // 10880 kg
    Unit& u=m.unit[m.unitAt];
    Expect(Tap(m,&Keys::add)==Act::changed && u.vehicle.store[0]==1 && kRoundCounts[u.vehicle.rounds[0]]==2,"a new pylon: 2 AIM-9X");
    // Pylon 1's rounds stepped right as far as they go: AIM-9X x40 and rails (4800 kg) fits; then AIM-54 keeps what fits of them.
    Tap(m,&Keys::confirm);Tap(m,&Keys::down);   // its rounds field
    TapN(m,&Keys::right,40);
    Expect(WithinPayload(u.vehicle) && LoadoutMassKg(u.vehicle)<=PayloadBudgetKg(VehicleBody::interceptor),"rounds only within the weight");
    Tap(m,&Keys::up);   // the store field
    for(int i=0;i<20;++i) {
        Tap(m,&Keys::right);
        Expect(WithinPayload(u.vehicle),"every store stepped to keeps the weight (its rounds cut to fit)");
    }
    Tap(m,&Keys::cancel);
    // Fill it up with AIM-54 x15 (8.1 t with rails) pylons by hand: a second does not fit 15, adding offers what still fits.
    u.vehicle.count=1;u.vehicle.store[0]=3;u.vehicle.rounds[0]=static_cast<std::uint8_t>(RoundCode(15));
    Expect(Tap(m,&Keys::add)==Act::changed && WithinPayload(u.vehicle) && u.vehicle.count==2,"a pylon added within the weight");
    u.vehicle.count=1;u.vehicle.rounds[0]=static_cast<std::uint8_t>(RoundCode(19));   // 10260 kg: 620 kg left
    for(int i=0;i<4;++i)Tap(m,&Keys::add);
    Expect(WithinPayload(u.vehicle),"as many pylons as fit, each within the weight");
    u.vehicle.count=1;u.vehicle.store[0]=7;u.vehicle.rounds[0]=static_cast<std::uint8_t>(RoundCode(40));   // RKT x40 in 3 pods: 1400 kg
    VehicleLoadout full=u.vehicle;full.body=VehicleBody::fighter;
    Unit fighter=u;fighter.body=VehicleBody::fighter;fighter.vehicle=full;
    fighter.vehicle.count=5;for(int i=0;i<5;++i){fighter.vehicle.store[i]=7;fighter.vehicle.rounds[i]=static_cast<std::uint8_t>(RoundCode(40));}
    Expect(WithinPayload(fighter.vehicle) && !CanAddPylon(fighter),"five full pylons: nothing more (no sixth anyway)");
    // Their racks counted (「算挂架，和载具统一」): 20 x 280 + 6 x 120 + 5 x 280 = 7720 of 7720 kg: two pylons free, but
    // not one round of anything (the lightest: a Hydra 70 32 kg in its 40 kg pod) fits.
    fighter.vehicle.count=3;
    fighter.vehicle.store[0]=6;fighter.vehicle.rounds[0]=static_cast<std::uint8_t>(RoundCode(20));
    fighter.vehicle.store[1]=1;fighter.vehicle.rounds[1]=static_cast<std::uint8_t>(RoundCode(6));
    fighter.vehicle.store[2]=6;fighter.vehicle.rounds[2]=static_cast<std::uint8_t>(RoundCode(5));
    Expect(WithinPayload(fighter.vehicle) && LoadoutMassKg(fighter.vehicle)==7720 && !CanAddPylon(fighter),
           "free pylons but no weight left: no pylon offered");
    fighter.vehicle.count=2;
    Expect(CanAddPylon(fighter),"weight left: a pylon offered");
    SaveSet s;
    Expect(CollectSave(m,&s),"what the menu made saves: every value reads back (CollectSave checks with the parser)");
}

void ResetAndCancel() {
    Ini ini;
    Set(ini,L"SupportPreset_SQUAD",L"lance@1E3A8A*2,cannon");
    Set(ini,L"SupportVehicle_TANK_CREWED",L"HE,AP:25");
    Menu m;
    OpenAt(m,ini,L"TANK_CREWED",false);
    Expect(Tap(m,&Keys::reset)==Act::changed && AtDefault(m.unit[m.unitAt]),"reset: the default tank");
    Tap(m,&Keys::cancel);
    Tap(m,&Keys::up);   // back to the list, onto another unit
    Tap(m,&Keys::reset);
    SaveSet s;
    Expect(CollectSave(m,&s) && s.count==1 && SaysValue(s,L"SupportVehicle_TANK_CREWED",L""),"reset writes the empty value");
    // Reset from the unit list, on the squad.
    m.unitAt=UnitIndex(m,L"SQUAD",true);
    Tap(m,&Keys::reset);
    Expect(CollectSave(m,&s) && s.count==2 && SaysValue(s,L"SupportPreset_SQUAD",L""),"the squad reset too");
    Expect(Tap(m,&Keys::cancel)==Act::closed && !m.open && !Dirty(m),"cancel discards and closes");
    Expect(m.unit[UnitIndex(m,L"SQUAD",true)].squad.count==3,"the loaded preset is back");
    // The toggle discards the same way.
    OpenAt(m,ini,L"SQUAD",true);
    Tap(m,&Keys::add);
    Expect(Dirty(m) && Tap(m,&Keys::toggle)==Act::closed && !Dirty(m),"toggle closes discarding");
    // A refused value changed by the player is rewritten, valid.
    Set(ini,L"SupportPreset_TRUCK_CREWED",L"bogus");
    OpenAt(m,ini,L"TRUCK_CREWED",true);
    Tap(m,&Keys::add);
    Expect(CollectSave(m,&s) && SaysValue(s,L"SupportPreset_TRUCK_CREWED",L"rifle"),"a refused value replaced once edited");
    MarkSaved(m);
    Expect(!m.unit[UnitIndex(m,L"TRUCK_CREWED",true)].refused,"saved: no longer refused");
}

int CrewIndex(const Menu& m,const wchar_t* key) {
    for(int i=0;i<m.unitCount;++i)if(!std::wcscmp(m.unit[i].key,key) && IsCrewUnit(m.unit[i]))return i;
    return -1;
}
// Stage 5: every crew's colours (SupportCrewColour_<KEY>, SupportCrewColour, SupportCrewColour_MISSION).
void CrewColours() {
    // The grammar: the shortest value reads back as itself; bad ones refused.
    const wchar_t* good[][2]={{L"1E3A8A",L"1E3A8A"},{L"1e3a8a:ffffff",L"1E3A8A:FFFFFF"},{L"X",L"X"},{L"x:X",L"X"},
                              {L"X:FFFFFF",L"X:FFFFFF"},{L" 101010 ",L"101010"},{L"",L""}};
    for(const auto& g:good) {
        CrewColour c,back;wchar_t why[160],out[kValueMost];
        Expect(ParseCrewColour(g[0],&c,why,160),"a crew colour parses");
        SerialiseCrew(c,out,kValueMost);
        Expect(!std::wcscmp(out,g[1]) && ParseCrewColour(out,&back,why,160) && back==c,"a crew colour's canonical spelling reads back");
    }
    const wchar_t* bads[]={L"12345",L"GGGGGG",L"1E3A8A:",L"1E3A8A,FFFFFF",L"rifle@1E3A8A",L"1E3A8A:FFFFFF:000000"};
    for(const wchar_t* bad:bads) {
        CrewColour c;wchar_t why[160];
        Expect(!ParseCrewColour(bad,&c,why,160) && !c.set && why[0],"a bad crew colour refused and named");
    }
    Ini ini;
    Set(ini,L"SupportCrewColour",L"1E3A8A");
    Set(ini,L"SupportCrewColour_FIGHTER",L"X:FFFFFF");
    Set(ini,L"SupportCrewColour_STRIKE",L"bogus");
    Set(ini,L"SupportVehicle_FIGHTER",L"MK82:6");
    Set(ini,L"SupportVehicle_TANK_CREWED",L"HE");
    Set(ini,L"SupportVehicle_STRIKE",L"GUNS");
    Menu m;Tap(m,&Keys::toggle);Load(m,kDefaultUnits,kDefaultUnitCount,Read,&ini);
    const Unit& all=m.unit[CrewIndex(m,L"")];
    Expect(all.crew.set && all.crew.look.primary==0x1E3A8A && RowCount(all)==1 && FieldCount(all,0)==2,"the default crew colour: one row, two fields");
    const Unit& fighter=m.unit[UnitIndex(m,L"FIGHTER",false)];
    Expect(fighter.hasCrew && fighter.crew.set && fighter.crew.look.secondary==0xFFFFFF && RowCount(fighter)==3 && CrewRow(fighter)==2,
           "a jet: its guns, its pylon, its crew last");
    Expect(m.unit[UnitIndex(m,L"STRIKE",false)].crewRefused && !m.unit[UnitIndex(m,L"STRIKE",false)].refused,"a bad crew value: refused alone");
    Expect(CrewIndex(m,L"SQUAD")<0 && CrewIndex(m,L"SQUAD_HELI")>=0 && CrewIndex(m,kCrewMissionKey)>=0 && CrewIndex(m,L"TANK_CREWED")<0,
           "crews: the seated transports' and the mission's own units, a vehicle's a row of it, none for an infantry squad");
    SaveSet s;
    Expect(!Dirty(m) && CollectSave(m,&s) && s.count==0,"nothing changed: nothing written (the refused crew value left alone)");
    // The tank's crew row: default -> X -> the palette, the secondary, then back to the default.
    m.unitAt=UnitIndex(m,L"TANK_CREWED",false);Tap(m,&Keys::confirm);
    Expect(m.level==Level::rows && RowCount(m.unit[m.unitAt])==2,"a tank with its gun alone: that row and its crew row");
    Tap(m,&Keys::down);
    Expect(Tap(m,&Keys::confirm)==Act::moved && m.level==Level::fields && m.unit[m.unitAt].vehicle.count==0,
           "confirm on the crew row opens its fields, the tank stays as it is");
    Tap(m,&Keys::right);
    Expect(m.unit[m.unitAt].crew.set && m.unit[m.unitAt].crew.look.primary==kStockColour,"right from the default: X (stock, whatever the default)");
    Tap(m,&Keys::right);
    Expect(m.unit[m.unitAt].crew.look.primary==kDefaultPalette.rgb[0],"then the palette");
    Tap(m,&Keys::down);Tap(m,&Keys::left);
    Expect(m.unit[m.unitAt].crew.look.secondary==kDefaultPalette.rgb[kDefaultPalette.count-1],"the secondary");
    Expect(CollectSave(m,&s) && s.count==1 && SaysValue(s,L"SupportCrewColour_TANK_CREWED",L"800000:516343"),"its crew written, the hull not (the HQ palette's first and last)");
    Tap(m,&Keys::up);TapN(m,&Keys::left,2);
    Expect(!m.unit[m.unitAt].crew.set,"left past X: back to the default (its secondary with it)");
    Expect(CollectSave(m,&s) && s.count==0 && !Dirty(m),"back as loaded: nothing to write");
    Tap(m,&Keys::cancel);
    Expect(Tap(m,&Keys::add)==Act::changed && CollectSave(m,&s) && s.count==1 && SaysValue(s,L"SupportVehicle_TANK_CREWED",L"HE,AP:20"),
           "add on the crew row still adds a pylon");
    Expect(m.rowAt==1 && CrewRow(m.unit[m.unitAt])==2,"the crew row moves after it");
    Tap(m,&Keys::down);
    Expect(Tap(m,&Keys::remove)==Act::refused,"the crew row is not a pylon");
    // Both written on one save: the hull's and its crew's.
    Tap(m,&Keys::confirm);Tap(m,&Keys::right);Tap(m,&Keys::cancel);
    Expect(CollectSave(m,&s) && s.count==2 && SaysValue(s,L"SupportVehicle_TANK_CREWED",L"HE,AP:20") &&
           SaysValue(s,L"SupportCrewColour_TANK_CREWED",L"X"),"a vehicle's pylons and its crew: two lines");
    // A crew unit: add / remove refused; the default's key has no suffix; the refused one rewritten once changed.
    Tap(m,&Keys::cancel);
    m.unitAt=CrewIndex(m,L"");Tap(m,&Keys::confirm);
    Expect(Tap(m,&Keys::add)==Act::refused && Tap(m,&Keys::remove)==Act::refused,"a crew unit has nothing to add or remove");
    Tap(m,&Keys::confirm);Tap(m,&Keys::right);Tap(m,&Keys::cancel);Tap(m,&Keys::cancel);
    // 1E3A8A was written by hand (not an HQ colour): it counts as X's place, so right gives the palette's first.
    Expect(CollectSave(m,&s) && SaysValue(s,L"SupportCrewColour",L"800000"),"the default's key: SupportCrewColour (right from a hand-written 1E3A8A: the palette's first)");
    m.unitAt=UnitIndex(m,L"STRIKE",false);Tap(m,&Keys::confirm);Tap(m,&Keys::down);Tap(m,&Keys::confirm);Tap(m,&Keys::right);
    Tap(m,&Keys::cancel);Tap(m,&Keys::cancel);
    Expect(CollectSave(m,&s) && SaysValue(s,L"SupportCrewColour_STRIKE",L"X") && !Line(s,L"SupportVehicle_STRIKE"),
           "a refused crew value replaced once edited, its hull untouched");
    const View v=Snapshot(m);
    Expect(v.units.total==m.unitCount+1,"snapshot counts every unit");
    MarkSaved(m);
    Expect(!m.unit[UnitIndex(m,L"STRIKE",false)].crewRefused && !Dirty(m),"saved: the crew no longer refused, nothing dirty");
    // Reset puts the crew back to the default too; cancel restores what was loaded.
    Tap(m,&Keys::toggle);m.unitAt=UnitIndex(m,L"FIGHTER",false);
    Tap(m,&Keys::reset);
    Expect(!m.unit[m.unitAt].crew.set && AtDefault(m.unit[m.unitAt]),"reset: the default jet, its crew the default's");
    Tap(m,&Keys::cancel);
    Expect(m.unit[UnitIndex(m,L"FIGHTER",false)].crew.set,"cancel: the loaded crew colour is back");
    // The snapshot of a crew row and of a crew unit.
    Tap(m,&Keys::toggle);m.unitAt=UnitIndex(m,L"FIGHTER",false);Tap(m,&Keys::confirm);
    const View f=Snapshot(m);
    Expect(f.rows.total==3 && f.rows.row[2].text==RowText::crew && !f.rows.row[2].inherit && f.rows.row[2].primary==0 &&
           f.rows.row[2].secondary==0xFFFFFFFFu,"the jet's crew row: stock primary, white secondary");
    Expect(detail::UnitRow(m,CrewIndex(m,kCrewMissionKey)).text==RowText::crewUnit,"crew units are named as such");
    Discard(m);
}

// Thousands of random presses: every save the menu collects reads back through the real parsers.
void RandomPresses() {
    Ini ini;
    Set(ini,L"SupportPreset_PLATOON",L"lance@1E3A8A*4,cannon*4,rifle@X:FFFFFF*4");
    Set(ini,L"SupportVehicle_STRIKE",L"AGM:6,AAM_S:2");
    Set(ini,L"SupportCrewColour",L"1E3A8A:FFFFFF");
    Set(ini,L"SupportCrewColour_STRIKE",L"X");
    Menu m;m.pageRows=5;
    Tap(m,&Keys::toggle);Load(m,kDefaultUnits,kDefaultUnitCount,Read,&ini);
    std::uint32_t seed=12345;
    int bad=0,saves=0;
    bool Keys::* keys[]={&Keys::up,&Keys::down,&Keys::left,&Keys::right,&Keys::confirm,&Keys::cancel,&Keys::add,
                          &Keys::remove,&Keys::reset};
    for(int i=0;i<20000;++i) {
        seed=seed*1664525u+1013904223u;
        const int pick=static_cast<int>((seed>>16)%9);
        if(pick==5 && (seed>>8)%4)continue;   // fewer cancels: deeper edits
        const Act a=Tap(m,keys[pick]);
        if(!m.open){Tap(m,&Keys::toggle);continue;}
        SaveSet s;
        if(!CollectSave(m,&s)){++bad;continue;}
        saves+=a==Act::save;
        const View v=Snapshot(m);
        bad+=v.units.count>m.pageRows || v.rows.count>m.pageRows;
        if(a==Act::save)MarkSaved(m);
    }
    Expect(bad==0,"every value collected after random presses reads back, the window never overflows");
    Expect(saves>0,"the random walk saved at least once");
}

void SnapshotAndScroll() {
    Expect(ScrollFirst(0,5,19,4)==2,"a cursor below the window scrolls it down just enough");
    Expect(ScrollFirst(2,0,19,4)==0,"a cursor above scrolls it up");
    Expect(ScrollFirst(10,5,6,8)==0,"fewer rows than the window: from the top");
    Ini ini;
    Set(ini,L"SupportPreset_SQUAD",L"lance@1E3A8A*2,cannon,rifle@X:FFFFFF*9");
    Set(ini,L"SupportVehicle_TANK_CREWED",L"HE,AP:25,GLM:4");
    Menu m;m.pageRows=4;
    Tap(m,&Keys::toggle);Load(m,kDefaultUnits,kDefaultUnitCount,Read,&ini);
    TapN(m,&Keys::down,5);
    View v=Snapshot(m);
    Expect(v.units.first==2 && v.units.count==4 && v.units.total==23+3 && v.units.row[3].cursor,"the unit window follows the cursor");
    Tap(m,&Keys::up);Tap(m,&Keys::up);Tap(m,&Keys::up);
    Expect(Snapshot(m).units.first==2,"moving inside the window leaves it");
    Tap(m,&Keys::up);
    Expect(Snapshot(m).units.first==1,"past its top it scrolls one");
    TapN(m,&Keys::up,2);
    v=Snapshot(m);
    Expect(m.unitAt==m.unitCount && v.units.first==19+3 && v.units.row[3].text==RowText::save && v.units.row[3].cursor,
           "wrapped to the save row: the last page");
    // The squad: leaders every four, colours as RGBA, stock as 0.
    m.unitAt=UnitIndex(m,L"SQUAD",true);
    Tap(m,&Keys::confirm);
    TapN(m,&Keys::down,9);
    v=Snapshot(m);
    Expect(v.rows.total==12 && v.rows.first==6 && v.rows.row[3].cursor && v.rows.row[2].leader && !v.rows.row[1].leader,
           "the soldier window, the leader of the third four");
    m.rowAt=0;m.rowFirst=0;Tap(m,&Keys::confirm);
    v=Snapshot(m);
    const ViewRow& lead=v.rows.row[0];
    Expect(lead.text==RowText::soldier && lead.leader && lead.kind==static_cast<int>(SupportWeapon::wingLance) && lead.soldierClass==1,
           "the first soldier: a Wing Diver leader");
    Expect(lead.primary==0x1E3A8AFFu && lead.secondary==0 && lead.editing && lead.field==0 && lead.label,"its colours, label, fields open");
    Expect(v.rows.row[3].secondary==0xFFFFFFFFu && v.rows.row[3].primary==0 && v.rows.row[2].soldierClass==2,"a stock primary, a white secondary, a Fencer");
    Expect(v.units.row[0].text==RowText::squadUnit || v.units.first>0,"unit rows name their kind");
    // The tank: the gun row then its pylons.
    Tap(m,&Keys::cancel);Tap(m,&Keys::cancel);
    m.unitAt=UnitIndex(m,L"TANK_CREWED",false);
    Tap(m,&Keys::confirm);
    v=Snapshot(m);
    Expect(v.rows.total==4 && v.rows.row[0].text==RowText::gunHE && v.rows.row[1].text==RowText::pylon && v.rows.row[1].store==8 &&
           v.rows.row[1].rounds==25 && v.rows.row[2].store==10 && v.rows.row[2].rounds==4 && v.rows.row[3].text==RowText::crew &&
           v.rows.row[3].inherit,"the tank's rows: gun, AP 25, GLM 4, its crew (the default's colours)");
    Tap(m,&Keys::reset);
    v=Snapshot(m);
    Expect(v.dirty && v.units.row[UnitIndex(m,L"TANK_CREWED",false)-v.units.first].changed,"a changed unit is marked, the menu dirty");
    // A replaced palette (the HQ's) is what the colour fields cycle.
    Palette hq{};hq.count=2;hq.rgb[0]=0x123456;hq.rgb[1]=0x654321;
    Expect(CycleColour(hq,kStockColour,1)==0x123456 && CycleColour(hq,0x654321,1)==kStockColour && CycleColour(hq,0xABCDEF,-1)==0x654321,
           "a replaced palette; a hand-written colour counts as stock's place");
    // The default palette is the game's HQ colour-select chips (src/hq_palette.inc; tests/hq_palette_audit.py checks it
    // against Root.cpk): stock first, then the table in order, every colour once, each one a value the parsers take.
    Expect(kDefaultPalette.count==kHqColourCount && kHqColourCount==40,"40 HQ colours (8 shared pairs + 3 classes x 4 pairs)");
    bool same=true,once=true,inRange=true;
    for(int i=0;i<kDefaultPalette.count;++i) {
        same=same && kDefaultPalette.rgb[i]==kHqColours[i];
        inRange=inRange && kDefaultPalette.rgb[i]>=0 && kDefaultPalette.rgb[i]<=0xFFFFFF;
        for(int j=0;j<i;++j)once=once && kDefaultPalette.rgb[j]!=kDefaultPalette.rgb[i];
    }
    Expect(same && once && inRange,"the palette is the table, each colour once, 24-bit");
    Expect(kDefaultPalette.rgb[0]==0x800000 && kDefaultPalette.rgb[15]==0x333333 && kDefaultPalette.rgb[39]==0x516343,
           "the order: the shared pairs (#4 red .. #11 grey), then the classes' own (Fencer #3 last)");
    Expect(CycleColour(kDefaultPalette,kStockColour,1)==kDefaultPalette.rgb[0] && CycleColour(kDefaultPalette,kDefaultPalette.rgb[39],1)==kStockColour &&
           CycleColour(kDefaultPalette,kStockColour,-1)==kDefaultPalette.rgb[39],"stock first in the cycle, wrapping both ways");
    std::int32_t c=kStockColour;int steps=0;
    do{c=CycleColour(kDefaultPalette,c,1);++steps;}while(c!=kStockColour && steps<100);
    Expect(steps==kDefaultPalette.count+1,"a full cycle visits stock and all 40");
    wchar_t text[32];SupportPreset back;wchar_t why[8];
    bool parses=true;
    for(int i=0;i<kDefaultPalette.count;++i) {
        SupportPreset p{};p.count=1;p.look[0]=SupportLook{kDefaultPalette.rgb[i],kDefaultPalette.rgb[(i+1)%kDefaultPalette.count]};
        parses=parses && SerialisePreset(p,text,32) && ParseSupportPreset(text,12,&back,why,8) && SamePreset(back,p);
    }
    Expect(parses,"every HQ colour round-trips through the ini");
}
}

// Without the X-Morph model pack (support_call.h SupportKindInstalled false, the plugin's state when its bodies are not in
// Mods/OBJECT): the kind field steps over it both ways, and an ini preset naming it is refused (the unit's own load).
void XmInfantryNotInstalled() {
    SetSupportKindInstalled(SupportWeapon::xmInfantry,false);
    Ini ini;Menu m;
    Set(ini,L"SupportPreset_SQUAD",L"xminfantry*4");
    Tap(m,&Keys::toggle);Load(m,kDefaultUnits,kDefaultUnitCount,Read,&ini);
    Expect(m.unit[0].refused && m.unit[0].squad.count==0,"a preset of an uninstalled kind: refused, the unit's own load");
    Tap(m,&Keys::confirm);Tap(m,&Keys::confirm);Tap(m,&Keys::confirm);   // into SQUAD, a stock rifle added, its fields
    Expect(m.unit[0].squad.count==1 && m.unit[0].squad.kind[0]==SupportWeapon::rifle && m.fieldAt==0,"a stock rifle added, its kind field");
    Tap(m,&Keys::left);
    Expect(m.unit[0].squad.kind[0]==SupportWeapon::fencerShotgun,"left past the first kind skips the X-Morph infantry: the Fencer shotgun");
    Tap(m,&Keys::right);
    Expect(m.unit[0].squad.kind[0]==SupportWeapon::rifle,"right from the last installed kind: the rifle again");
}

// The mech (OWN_MECH, mech_loadout.h): a stock row until customised (from Nix A as it comes), then seven rows of one field
// each, every left / right a value the parser takes (a slot skips empty when it holds the only weapon, a new request
// clears what its level does not allow), add / remove refused, reset back to stock, a save that reads back.
template<class Row,std::size_t N> int TokenOf(const Row (&table)[N],const wchar_t* token) {
    return MechIndexOf(table,token,token+std::wcslen(token));
}
bool MechSaves(const Unit& u) {
    wchar_t out[kValueMost],why[64];VehicleLoadout back;
    if(!SerialiseVehicle(u.vehicle,out,kValueMost))return false;
    return ParseVehicleLoadout(out,VehicleBody::mech,&back,why,64) && SameVehicle(back,u.vehicle);
}
// Row `row`'s field opened (the menu's own keys reach it from the rows level).
void MechField(Menu& m,int row) {
    m.level=Level::rows;m.rowAt=row;
    Tap(m,&Keys::confirm);
}
void MechRows() {
    Ini ini;Menu m;
    OpenAt(m,ini,L"OWN_MECH",false);
    Unit& u=m.unit[m.unitAt];
    Expect(IsMech(u) && IsPlayerVehicleUnit(u) && !u.hasCrew && !u.refused,"OWN_MECH: the player's mech, no crew row");
    const int start=TokenOf(kMechRequests,L"EWEAPON356");
    Expect(AtDefault(u) && !Dirty(m) && u.vehicle.On() && u.vehicle.body==VehicleBody::mech && u.vehicle.count==1 &&
           u.vehicle.mech==MechStock(start),"unset: the default, Nix A as it comes");
    Expect(RowCount(u)==kMechFields && FieldCount(u,0)==1 && FieldCount(u,6)==1 && FieldCount(u,7)==0,"seven rows of one field");
    SaveSet s;
    Expect(CollectSave(m,&s) && s.count==0,"the default: nothing to write");
    View v=Snapshot(m);
    bool rows=v.rows.total==kMechFields;
    for(int r=0;r<kMechFields && r<v.rows.count;++r)
        rows=rows && v.rows.row[r].text==RowText::mechPart && v.rows.row[r].index==r && v.rows.row[r].part==MechRowValue(u.vehicle.mech,r) &&
             v.rows.row[r].choice>=1 && v.rows.row[r].choice<=v.rows.row[r].choices;
    Expect(rows && v.rows.row[2].part==TokenOf(kMechWeapons,L"MACHINEGUN") && v.rows.row[4].part==-1,"the snapshot: each row its value and place");
    for(int r=0;r<kMechFields;++r) {
        m.level=Level::rows;m.rowAt=r;
        Expect(Tap(m,&Keys::add)==Act::refused && Tap(m,&Keys::remove)==Act::refused && RowCount(u)==kMechFields,"add / remove refused on every row");
    }
    // The request: right goes through all 27 (wrapping), every one a valid loadout.
    MechField(m,kMechRowRequest);
    Expect(m.level==Level::fields && m.fieldAt==0,"a row's one field opens");
    bool seen[64]{};bool valid=true;
    for(int i=0;i<kMechRequestCount;++i){Tap(m,&Keys::right);seen[u.vehicle.mech.request]=true;valid=valid && MechValid(u.vehicle.mech) && MechSaves(u);}
    int requests=0;for(bool b:seen)requests+=b;
    Expect(requests==kMechRequestCount && valid && u.vehicle.mech.request==start,"the request goes round all 27 and back");
    Tap(m,&Keys::left);Tap(m,&Keys::left);
    Expect(u.vehicle.mech.request==kMechRequestCount-1,"left from the second wraps to the last");
    // A new request clears what its level does not allow: Eiren Assault (4.5) -> right wraps to the metal coat (0.1).
    u.vehicle.mech=MechStock(TokenOf(kMechRequests,L"MPACK_B_WEAPON109"));
    u.vehicle.mech.core=TokenOf(kMechCores,L"MPACK_A_WEAPON076");
    Tap(m,&Keys::right);
    Expect(u.vehicle.mech.request==0 && u.vehicle.mech.core==-1 && u.vehicle.mech==MechStock(0),
           "to a low request: the late weapons and core cleared, nothing left -> its stock weapons");
    MechLoadout x=MechStock(TokenOf(kMechRequests,L"MPACK_B_WEAPON109"));
    x.frame=TokenOf(kMechFrames,L"OLDROBOT");
    Expect(SetMechRow(x,kMechRowRequest,TokenOf(kMechRequests,L"EWEAPON357")) && x.frame==TokenOf(kMechFrames,L"OLDROBOT") &&
           x.weapon[0]==-1 && x.weapon[1]==-1 && x.weapon[2]==TokenOf(kMechWeapons,L"EXPLOSION") && x.weapon[3]==-1 && MechValid(x),
           "the Grenadier (0.2): the hyper lasers and Powerdyne GC cleared, the Explosion (0.2) and the frame kept");
    Expect(!SetMechRow(x,kMechRowWeapon,TokenOf(kMechWeapons,L"HYPERLASER")) && !SetMechRow(x,kMechRowWeapon+2,-1) &&
           !SetMechRow(x,kMechRowWeapon+3,TokenOf(kMechWeapons,L"PBEAM")) && !SetMechRow(x,kMechRowCore,TokenOf(kMechCores,L"EWEAPON361")),
           "a value its row does not offer is refused (above the level, emptying the only weapon, the wrong side, a late core)");
    // Every weapon slot of the top request goes round exactly its values: empty, then what that side may hold.
    u.vehicle.mech=MechStock(TokenOf(kMechRequests,L"MPACK_B_WEAPON109"));
    for(int slot=0;slot<kMechSlots;++slot) {
        const int row=kMechRowWeapon+slot;
        MechField(m,row);
        int values[kMechValuesMost];
        const int n=MechRowValues(u.vehicle.mech,row,values);
        bool got[kMechWeaponCount+1]{};bool ok=true;
        for(int i=0;i<n;++i) {
            Tap(m,&Keys::right);
            got[u.vehicle.mech.weapon[slot]+1]=true;
            ok=ok && MechValid(u.vehicle.mech) && MechSaves(u);
        }
        int count=0;for(bool b:got)count+=b;
        bool fits=true;
        for(int w=0;w<kMechWeaponCount;++w)fits=fits && got[w+1]==MechWeaponAllowed(w,slot,u.vehicle.mech.request);
        Expect(ok && count==n && got[0] && fits,"a slot goes round empty and every weapon that side allows, each valid");
    }
    Expect(TokenOf(kMechWeapons,L"PBEAM")>=0 && !MechWeaponFits(TokenOf(kMechWeapons,L"PBEAM"),3),"the particle beam: right shoulder only");
    // The only weapon: its slot never goes empty, the others may.
    u.vehicle.mech=MechStock(start);
    u.vehicle.mech.weapon[1]=-1;
    MechField(m,kMechRowWeapon);
    bool never=true;
    for(int i=0;i<10;++i){Tap(m,&Keys::right);never=never && u.vehicle.mech.weapon[0]>=0 && MechValid(u.vehicle.mech);}
    for(int i=0;i<10;++i){Tap(m,&Keys::left);never=never && u.vehicle.mech.weapon[0]>=0 && MechValid(u.vehicle.mech);}
    Expect(never,"the only weapon's slot skips empty both ways");
    MechField(m,kMechRowWeapon+1);
    int values[kMechValuesMost];
    Expect(MechRowValues(u.vehicle.mech,kMechRowWeapon+1,values)>0 && values[0]==-1,"another slot may stay empty");
    // The frame: the request's own and the eight; the core: the request's own and what its level allows.
    MechField(m,kMechRowFrame);
    bool frames[kMechFrameCount+1]{};
    for(int i=0;i<=kMechFrameCount;++i){Tap(m,&Keys::right);frames[u.vehicle.mech.frame+1]=true;}
    int fc=0;for(bool b:frames)fc+=b;
    Expect(fc==kMechFrameCount+1 && u.vehicle.mech.frame==-1,"the frame goes round the request's own and all eight");
    MechField(m,kMechRowCore);
    Expect(MechRowValues(u.vehicle.mech,kMechRowCore,values)==2 && values[0]==-1 && kMechCores[values[1]].level<=10,
           "Nix A's level (0.1) allows its own core and one at 0.1");
    Tap(m,&Keys::right);
    const int lowCore=u.vehicle.mech.core;
    Tap(m,&Keys::right);
    Expect(lowCore>=0 && u.vehicle.mech.core==-1,"the core goes round");
    // Random edits over every row: never an invalid loadout, always a value that reads back.
    std::uint32_t seed=777;
    int bad=0;
    for(int i=0;i<5000;++i) {
        seed=seed*1664525u+1013904223u;
        MechField(m,static_cast<int>((seed>>16)%kMechFields));
        Tap(m,(seed>>8)&1 ? &Keys::right : &Keys::left);
        bad+=!(MechValid(u.vehicle.mech) && MechSaves(u) && RowCount(u)==kMechFields);
    }
    Expect(bad==0,"5000 random edits: every loadout valid and read back");
    Expect(CollectSave(m,&s) && s.count==1,"the edited mech saves");
    // Reset: stock, the empty value.
    m.level=Level::rows;
    Expect(Tap(m,&Keys::reset)==Act::changed && AtDefault(u),"reset: the default mech");
    Expect(CollectSave(m,&s) && s.count==0,"reset to what the ini held (nothing): nothing to write");
    // From the ini: a loadout loads (and is not rewritten); one the parser refuses is shown stock.
    Set(ini,L"SupportVehicle_OWN_MECH",L"EWEAPON378,NIX_RED,EMLASER,EMLASER,PBEAM,MIRAGE,-");
    OpenAt(m,ini,L"OWN_MECH",false);
    const Unit& loaded=m.unit[m.unitAt];
    Expect(loaded.vehicle.On() && !loaded.refused && RowCount(loaded)==kMechFields && loaded.vehicle.mech.frame==TokenOf(kMechFrames,L"NIX_RED") &&
           !Dirty(m),"an ini mech loads, seven rows, not dirty");
    Tap(m,&Keys::reset);
    Expect(CollectSave(m,&s) && SaysValue(s,L"SupportVehicle_OWN_MECH",L""),"reset writes the empty value");
    Set(ini,L"SupportVehicle_OWN_MECH",L"EWEAPON356,-,HYPERLASER,-,-,-,-");
    OpenAt(m,ini,L"OWN_MECH",false);
    Expect(m.unit[m.unitAt].refused && AtDefault(m.unit[m.unitAt]),"a weapon above its request's level: refused, shown as the default");
    Tap(m,&Keys::reset);
    Expect(CollectSave(m,&s) && SaysValue(s,L"SupportVehicle_OWN_MECH",L""),"reset over a refused value: written empty");
    // Round trips: every request's stock loadout and each with every frame serialise to what the parser reads back.
    int trips=0;
    for(int r=0;r<kMechRequestCount;++r)for(int f=-1;f<kMechFrameCount;++f) {
        VehicleLoadout a{};a.body=VehicleBody::mech;a.count=1;a.mech=MechStock(r);a.mech.frame=f;
        wchar_t out[kValueMost],why[64];VehicleLoadout back;
        trips+=SerialiseVehicle(a,out,kValueMost)>0 && ParseVehicleLoadout(out,VehicleBody::mech,&back,why,64) && SameVehicle(a,back);
    }
    Expect(trips==kMechRequestCount*(kMechFrameCount+1),"every request with every frame round-trips");
}

// The ground vehicle (OWN_GROUND) and the Depth Crawler (OWN_CRAWLER, ground_loadout.h): the mech's seven rows (request, hull,
// four slots, engine), every left / right a value the parser takes, the two families never mixed, a new hull clearing the
// weapons it does not take, a save that reads back.
bool GroundSaves(const Unit& u) {
    wchar_t out[kValueMost],why[64];VehicleLoadout back;
    if(!SerialiseVehicle(u.vehicle,out,kValueMost))return false;
    return ParseVehicleLoadout(out,u.body,&back,why,64) && SameVehicle(back,u.vehicle);
}
bool OneFamily(const GroundLoadout& g,GroundFamily f) {
    bool ok=GroundFamilyOfRequest(g.request)==f && (g.hull<0 || kGroundHulls[g.hull].family==f) &&
            (g.engine<0 || kGroundEngines[g.engine].family==f);
    for(int i=0;i<kGroundSlots;++i)ok=ok && (g.weapon[i]<0 || kGroundWeapons[g.weapon[i]].family==f);
    return ok;
}
void GroundRows(VehicleBody body,const wchar_t* key,const wchar_t* start) {
    const GroundFamily family=GroundFamilyOfBody(body);
    Ini ini;Menu m;
    OpenAt(m,ini,key,false);
    Unit& u=m.unit[m.unitAt];
    Expect(IsGround(u) && IsParts(u) && !IsMech(u) && IsPlayerVehicleUnit(u) && !u.hasCrew && !u.refused,"the player's ground body, no crew row");
    const int startRequest=TokenOf(kGroundRequests,start);
    Expect(startRequest>=0 && GroundFamilyOfRequest(startRequest)==family && AtDefault(u) && !Dirty(m) && u.vehicle.On() &&
           u.vehicle.body==body && u.vehicle.count==1 && u.vehicle.ground==GroundStock(startRequest) && GroundValid(u.vehicle.ground,family),
           "unset: the default, the start request as it comes");
    Expect(RowCount(u)==kPartsFields && FieldCount(u,0)==1 && FieldCount(u,6)==1 && FieldCount(u,7)==0,"seven rows of one field");
    View v=Snapshot(m);
    bool rows=v.rows.total==kPartsFields;
    for(int r=0;r<kPartsFields && r<v.rows.count;++r)
        rows=rows && v.rows.row[r].text==RowText::mechPart && v.rows.row[r].index==r && v.rows.row[r].part==PartsRowValue(u.vehicle,r) &&
             v.rows.row[r].choice>=1 && v.rows.row[r].choice<=v.rows.row[r].choices;
    Expect(rows,"the snapshot: each row its value and place");
    for(int r=0;r<kPartsFields;++r) {
        m.level=Level::rows;m.rowAt=r;
        Expect(Tap(m,&Keys::add)==Act::refused && Tap(m,&Keys::remove)==Act::refused && RowCount(u)==kPartsFields,"add / remove refused on every row");
    }
    // Every row's offered values are valid, of the family, and settable; the request row offers exactly its family.
    int values[kPartsValuesMost];
    int bad=0,requests=0,sawEmptyOnly=0;
    for(int rq=0;rq<kGroundRequestCount;++rq) {
        if(GroundFamilyOfRequest(rq)!=family)continue;
        VehicleLoadout l=u.vehicle;l.ground=GroundStock(rq);
        for(int r=1;r<kPartsFields;++r) {
            const int n=PartsRowValues(l,r,values);
            if(r>=kPartsRowSlot && r<kPartsRowEnd && n==1 && values[0]==-1)++sawEmptyOnly;
            bad+=n<=0 || values[0]!=-1;
            for(int i=0;i<n;++i) {
                VehicleLoadout t=l;
                bad+=!(SetPartsRow(t,r,values[i]) && GroundValid(t.ground,family) && OneFamily(t.ground,family));
            }
        }
        // a value the row does not offer is refused
        VehicleLoadout t=l;
        bad+=SetPartsRow(t,kPartsRowHull,kGroundHullCount) || t.ground!=l.ground;
    }
    Expect(bad==0,"every offered value of every row of every request is valid, of the family, and settable");
    Expect(sawEmptyOnly>0 || family==GroundFamily::vehicle,"a slot its hull has no mount for offers only as-it-comes");
    const int nr=PartsRowValues(u.vehicle,kPartsRowRequest,values);
    for(int i=0;i<nr;++i){++requests;bad+=GroundFamilyOfRequest(values[i])!=family;}
    int expected=0;for(int i=0;i<kGroundRequestCount;++i)expected+=GroundFamilyOfRequest(i)==family;
    Expect(nr==expected && requests==nr && bad==0 && nr>0,"the request row offers the body's own family only");
    // The request goes round all of its family and back, every one valid and reading back.
    m.level=Level::rows;m.rowAt=kPartsRowRequest;Tap(m,&Keys::confirm);
    bool valid=true;
    const int startAt=u.vehicle.ground.request;
    for(int i=0;i<nr;++i){Tap(m,&Keys::right);valid=valid && GroundValid(u.vehicle.ground,family) && GroundSaves(u);}
    Expect(valid && u.vehicle.ground.request==startAt,"the request goes round its family and back");
    // A hull change clears the weapons the new hull does not take: the highest request, a weapon on one hull, another hull.
    int top=-1;
    for(int i=0;i<kGroundRequestCount;++i)if(GroundFamilyOfRequest(i)==family && (top<0 || kGroundRequests[i].cents>kGroundRequests[top].cents))top=i;
    bool cleared=false,anyChange=false;
    for(int h1=0;h1<kGroundHullCount && !cleared;++h1) {
        if(!GroundHullAllowed(h1,top))continue;
        for(int h2=0;h2<kGroundHullCount && !cleared;++h2) {
            if(h2==h1 || !GroundHullAllowed(h2,top))continue;
            for(int slot=0;slot<kGroundSlots && !cleared;++slot)for(int w=0;w<kGroundWeaponCount;++w) {
                if(!GroundWeaponAllowed(w,slot,h1,top) || GroundWeaponAllowed(w,slot,h2,top))continue;
                VehicleLoadout l=u.vehicle;l.ground=GroundStock(top);
                if(!SetPartsRow(l,kPartsRowHull,h1) || !SetPartsRow(l,kPartsRowSlot+slot,w))continue;
                if(!SetPartsRow(l,kPartsRowHull,h2))continue;
                anyChange=true;
                cleared=l.ground.weapon[slot]==-1 && l.ground.hull==h2 && GroundValid(l.ground,family);
                break;
            }
        }
    }
    // the crawler's hulls all take the same weapons: nothing to clear there, only the ground vehicle's hulls differ
    Expect(family==GroundFamily::vehicle ? anyChange && cleared : !anyChange || cleared,"a new hull clears a weapon it does not take");
    // Random edits over every row: never an invalid loadout, always a value that reads back.
    std::uint32_t seed=4242;
    int broken=0;
    for(int i=0;i<5000;++i) {
        seed=seed*1664525u+1013904223u;
        m.level=Level::rows;m.rowAt=static_cast<int>((seed>>16)%kPartsFields);
        Tap(m,&Keys::confirm);
        Tap(m,(seed>>8)&1 ? &Keys::right : &Keys::left);
        broken+=!(GroundValid(u.vehicle.ground,family) && OneFamily(u.vehicle.ground,family) && GroundSaves(u) && RowCount(u)==kPartsFields);
    }
    Expect(broken==0,"5000 random edits: every loadout valid, one family, read back");
    SaveSet s;
    wchar_t name[64];
    std::swprintf(name,64,L"SupportVehicle_%ls",key);
    Expect(CollectSave(m,&s) && s.count==1,"the edited body saves");
    m.level=Level::rows;
    Expect(Tap(m,&Keys::reset)==Act::changed && AtDefault(u),"reset: the default");
    Expect(CollectSave(m,&s) && s.count==0,"reset to what the ini held (nothing): nothing to write");
    // From the ini: a loadout loads (and is not rewritten); a refused one is shown stock.
    VehicleLoadout made=DefaultVehicleLoadout(body);
    made.ground=GroundStock(top);
    wchar_t text[kValueMost];
    Expect(SerialiseVehicle(made,text,kValueMost)>0,"a loadout serialises");
    Set(ini,name,text);
    OpenAt(m,ini,key,false);
    const Unit& loaded=m.unit[m.unitAt];
    Expect(loaded.vehicle.On() && !loaded.refused && RowCount(loaded)==kPartsFields && loaded.vehicle.ground==made.ground && !Dirty(m),
           "an ini loadout loads, seven rows, not dirty");
    Tap(m,&Keys::reset);
    Expect(CollectSave(m,&s) && SaysValue(s,name,L""),"reset writes the empty value");
    // The other family's request is refused by the parser.
    int other=-1;
    for(int i=0;i<kGroundRequestCount && other<0;++i)if(GroundFamilyOfRequest(i)!=family)other=i;
    VehicleLoadout wrong=DefaultVehicleLoadout(body);wrong.ground=GroundStock(other);
    wchar_t why[64];VehicleLoadout back;
    Expect(SerialiseVehicle(wrong,text,kValueMost)==0 || !ParseVehicleLoadout(text,body,&back,why,64),"the other family's request does not parse");
    // Round trips: every request of the family as it comes, with each of its hulls allowed.
    int trips=0,wanted=0;
    for(int rq=0;rq<kGroundRequestCount;++rq) {
        if(GroundFamilyOfRequest(rq)!=family)continue;
        for(int h=-1;h<kGroundHullCount;++h) {
            if(h>=0 && !GroundHullAllowed(h,rq))continue;
            VehicleLoadout a=DefaultVehicleLoadout(body);a.ground=GroundWithHull(GroundStock(rq),h);
            ++wanted;
            trips+=SerialiseVehicle(a,text,kValueMost)>0 && ParseVehicleLoadout(text,body,&back,why,64) && SameVehicle(a,back);
        }
    }
    Expect(wanted>0 && trips==wanted,"every request with every hull round-trips");
}

// Every body has a default its parser accepts and that saves as nothing; the list of parts offers the whole family, a part
// above the request's level moving the build to the lowest request the player has that takes it.
void Defaults() {
    for(const VehicleDefault& d:kVehicleDefaults) {
        const VehicleBody body=d.body;
        const VehicleLoadout l=DefaultVehicleLoadout(body);
        wchar_t out[kValueMost],why[64]{};VehicleLoadout back;
        Expect(l.On() && l.body==body && SerialiseVehicle(l,out,kValueMost)>0 && ParseVehicleLoadout(out,body,&back,why,64) && SameVehicle(l,back),
               "a default reads back");
    }
    const auto on=[](VehicleBody b){return DefaultVehicleLoadout(b).On();};
    Expect(on(VehicleBody::tank) && on(VehicleBody::strike) && on(VehicleBody::fighter) && on(VehicleBody::interceptor) &&
           on(VehicleBody::multirole) && on(VehicleBody::mech) && on(VehicleBody::ground) && on(VehicleBody::crawler),"every body has one");
    // a jet's value emptied by the player is not the unset one
    Ini ini;Menu m;SaveSet s;
    Set(ini,L"SupportVehicle_STRIKE",L"GUNS");
    OpenAt(m,ini,L"STRIKE",false);
    Expect(!AtDefault(m.unit[m.unitAt]) && m.unit[m.unitAt].vehicle.count==0 && !Dirty(m),"GUNS: the player's empty pylons stay empty");
    Set(ini,L"SupportVehicle_STRIKE",L"");
    OpenAt(m,ini,L"STRIKE",false);
    Unit& u=m.unit[m.unitAt];
    Expect(AtDefault(u) && u.vehicle.count>0,"an old save's empty value: the default pylons");
    while(u.vehicle.count>0){m.level=Level::rows;m.rowAt=RowCount(u)-1;for(int i=0;i<RowCount(u);++i){m.rowAt=i;if(Tap(m,&Keys::remove)!=Act::refused)break;}}
    Expect(CollectSave(m,&s) && SaysValue(s,L"SupportVehicle_STRIKE",L"GUNS"),"all pylons taken off: GUNS, not the unset value");
    // the crawler of 2026-12-22 「没有装备可以换」
    VehicleLoadout c=DefaultVehicleLoadout(VehicleBody::crawler);
    int within[kPartsValuesMost],all[kPartsValuesMost];
    const int n0=PartsRowValues(c,kPartsRowSlot,within),n1=PartsRowFitting(c,kPartsRowSlot,all);
    Expect(n0<=2 && n1>=6,"the first request's level takes one weapon, the family fits more");
    Expect(!PartsRowThere(c,kPartsRowSlot+3) && PartsRowThere(c,kPartsRowSlot),"no fourth mount: no row for it");
    const auto has=[](int){return true;};
    for(int i=1;i<n1;++i) {
        VehicleLoadout t=c;
        const int level=PartLevel(c.body,kPartsRowSlot,all[i]);
        const int request=level<=RequestLevel(c.body,PartsRequest(c)) ? PartsRequest(c) : RequestFor(c.body,level,has);
        Expect(request>=0 && SetPart(t,kPartsRowSlot,all[i],request) && GroundWeaponIn(t.ground,0)==all[i] &&
               GroundWeaponIn(t.ground,1)==GroundWeaponIn(c.ground,1) && GroundHullOf(t.ground)==GroundHullOf(c.ground),
               "every weapon of the family can be put on, the rest of the build kept");
    }
    Expect(RequestFor(c.body,1,[](int){return false;})==-1,"no request owned: none");
}

int main() {
    i18n::Use(i18n::kSource);   // the asserted texts are the source language (docs/notes/i18n.md)
    XmInfantryNotInstalled();
    SetSupportKindInstalled(SupportWeapon::xmInfantry,true);   // the rest: the model pack installed
    GrammarExamples();
    ExhaustiveRoundTrip();
    PressAndShut();
    LoadsTheIni();
    Navigation();
    Backpacks();
    XmInfantryHasNoLooks();
    NewClassSoldiers();
    SquadLimits();
    VehicleLimits();
    VehicleWeight();
    ResetAndCancel();
    CrewColours();
    RandomPresses();
    SnapshotAndScroll();
    MechRows();
    Defaults();
    GroundRows(VehicleBody::ground,L"OWN_GROUND",L"EWEAPON418");
    GroundRows(VehicleBody::crawler,L"OWN_CRAWLER",L"GROUNDROBO01");
    std::printf("%d checks, %d failed\n",checks,failures);
    return failures ? 1 : 0;
}
