// The room / HQ support loadout menu's pure logic (docs/plans/feature-2026-10-12-room-loadout-menu.md, stage 3): the model of
// every support unit's SupportPreset_<KEY> / SupportVehicle_<KEY> (src/support_loadout.h, the one grammar), the
// navigation state machine driven by abstract edge-triggered keys (the src/debug_spawn.h Menu / Press / Step pattern), the
// values a save writes (each checked by the real parsers first) and a render-agnostic snapshot the drawing layer (stage 4)
// consumes. No game memory, no Windows: tests/room_menu_test.cpp runs it offline.
//
// It edits what tools/support_loadout.py edit() / edit_vehicle() edits (the installer's menu 8), with the same rules:
//   a squad: its soldiers in seat order (a leader every four, i % 4 == 0), each a kind, a primary and a secondary colour
//       (or stock) and, a Ranger's or a Wing Diver's, a backpack weapon (npc_pack_table.h: none, then its class's in table
//       order; docs/re/npc-backpack-re.md); up to the entry's seats (at most kSupportLoadoutMost). No soldiers: the entry's own
//       load (value empty).
//   a tank: its main gun HE / AP, then up to 4 pylons AP / HE / GLM; a jet: up to 5 pylons AAM_S / AAM_M / AAM_L / AGM /
//       AGM_L / MK82 / RKT, none = GUNS; rounds from kRoundCounts. Stock: the value empty (the vehicle as it always came).
// A value the parser refused when it was read is shown stock and left alone unless the player changes that unit (the
// plugin keeps naming it, as before); a value the player did not change is never rewritten.
//
// Keys (Keys, each a press: down now, up last frame): toggle opens / closes (closing discards like cancel); up / down move
// the cursor (wrapping); right / confirm go in, left / cancel come out (cancel on the unit list closes, discarding);
// left / right change the field being edited (wrapping); add / remove a soldier or pylon; reset puts the unit stock.
// Levels: the unit list (its last row is "save"), a unit's rows (soldiers; a vehicle's gun row then its pylons), the
// fields of one row (kind / primary / secondary / backpack; store / rounds; the tank's gun).
// The ground vehicle and the Depth Crawler (OWN_GROUND / OWN_CRAWLER, ground_loadout.h) have the same seven rows: request,
// hull, four slots, engine (PartsRowValues and the helpers beside it).
// The mech (OWN_MECH, docs/plans/feature-2026-11-21-mech-custom.md §2.5): instead of pylons seven rows of one field each, the
// request, the frame, the four weapon slots and the core (mech_loadout.h); left / right step over the values that keep it
// valid (MechRowValues). A stock mech made explicit starts as MechStartRequest as it comes; add / remove are refused.
// Crews (阶段 5): a unit whose spec says it brings a crew gets a crew-colour row (SupportCrewColour_<KEY>, support_loadout.h
// CrewColour): the last row of its vehicle, or a unit of its own (a seated entry's crew, the default for every crew, the
// mission vehicles' support crews). Its fields: the primary (default -> X -> the palette) and the secondary colour.
#pragma once
#include "support_loadout.h"
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <vector>
#include "i18n.h"   // N_ and i18n::Tr (the labels below are msgids; EDF_TR() is a macro)

namespace crew::roommenu {

// --- Colours ---
// The palette a colour field cycles through (stock first, then these): the game's own HQ colour-select chips
// (src/hq_palette.inc, made by tools/hq_palette.py from Root.cpk DEFAULTPACKAGE/CUSTOMCOLOR*.SGO and checked against it by
// tests/hq_palette_audit.py): the 8 pairs every class offers, then the Ranger's, Wing Diver's and Fencer's own 4 pairs,
// each pair's primary then secondary, no colour twice. Menu::palette may replace it; the values are 0xRRGGBB, the ini's
// spelling.
inline constexpr int kPaletteMost=48;
struct Palette { int count=0; std::int32_t rgb[kPaletteMost]{}; };
inline constexpr std::int32_t kHqColours[]={
#include "hq_palette.inc"
};
inline constexpr int kHqColourCount=static_cast<int>(sizeof(kHqColours)/sizeof(kHqColours[0]));
static_assert(kHqColourCount>0 && kHqColourCount<=kPaletteMost,"the HQ palette fits a Palette");
constexpr Palette HqPalette() noexcept {
    Palette p{};
    p.count=kHqColourCount;
    for(int i=0;i<kHqColourCount;++i)p.rgb[i]=kHqColours[i];
    return p;
}
inline constexpr Palette kDefaultPalette=HqPalette();
// A colour as RGBA for the drawing layer (alpha opaque); stock is 0.
constexpr std::uint32_t Rgba(std::int32_t colour) noexcept {
    return colour==kStockColour ? 0u : (static_cast<std::uint32_t>(colour&0xFFFFFF)<<8)|0xFFu;
}
// The next (step +1) or previous (-1) colour of the cycle stock, palette[0..count). A colour not in the palette (written
// by hand in the ini) counts as stock's place.
inline std::int32_t CycleColour(const Palette& p,std::int32_t colour,int step) noexcept {
    const int n=p.count+1;
    int at=0;
    for(int i=0;i<p.count;++i)if(p.rgb[i]==colour)at=i+1;
    at=((at+step)%n+n)%n;
    return at==0 ? kStockColour : p.rgb[at-1];
}

// --- The units ---
// One catalog entry the menu shows: its key (support_dispatch SupportCallKey), label, the seats a preset may fill
// (SupportCallSeats), and whether it brings a crew (support_loadout.h HasCrew; its colours SupportCrewColour_<KEY>). A key
// with seats is a squad; a key in kVehicleKeys a vehicle (one key may give both); a crew without a vehicle a crew unit.
// The key "" is the default every crew without its own key wears (SupportCrewColour); kCrewMissionKey the mission
// vehicles' support crews'.
struct UnitSpec { const wchar_t* key; const wchar_t* label; int seats; bool crew=false; };
// The entries tools/support_loadout.py SEATS / LABELS and kVehicleKeys list (the installer's menu 8), for a caller
// without the live catalog and for the tests.
// The crews (crew true) are tools/support_loadout.py CREW_KEYS, in its order (its menu 8 c1..).
inline constexpr UnitSpec kDefaultUnits[]={
    {L"SQUAD",N_(L"步兵小队"),12},{L"PLATOON",N_(L"步兵大队"),12},{L"TRANSPORT_CREWED",N_(L"装甲运兵车·有人（乘客）"),4,true},
    {L"TRUCK_CREWED",N_(L"民用轻卡·有人（乘客）"),4,true},{L"SQUAD_HELI",N_(L"直升机机降·小队"),12,true},
    {L"PLATOON_HELI",N_(L"直升机机降·大队"),12,true},{L"SQUAD_AIRDROP",N_(L"运输机空降·小队"),12,true},
    {L"PLATOON_AIRDROP",N_(L"运输机空降·大队"),12,true},
    {L"TANK_CREWED",N_(L"坦克·有人"),0,true},{L"TANK_DELIVERY",N_(L"坦克·空车交付"),0,true},{L"STRIKE",N_(L"对地攻击机"),0,true},
    {L"FIGHTER",N_(L"制空战斗机"),0,true},{L"INTERCEPTOR",N_(L"截击机"),0,true},{L"MULTIROLE",N_(L"多用途机"),0,true},
    {L"OWN_MECH",N_(L"我召唤的·机甲"),0,false},
    {L"OWN_GROUND",N_(L"我召唤的·地面载具"),0,false},{L"OWN_CRAWLER",N_(L"我召唤的·深渊爬行战车"),0,false},
    {L"",N_(L"所有支援乘员（默认）"),0,true},{kCrewMissionKey,N_(L"任务载具的支援乘员"),0,true},
};
inline constexpr int kDefaultUnitCount=static_cast<int>(sizeof(kDefaultUnits)/sizeof(kDefaultUnits[0]));

enum class UnitKind : std::uint8_t { squad, vehicle, crew };
struct Unit {
    const wchar_t* key=nullptr;
    const wchar_t* label=nullptr;
    UnitKind kind=UnitKind::squad;
    int seats=0;                              // a squad's most soldiers (min of the entry's seats and 12)
    VehicleBody body=VehicleBody::none;       // a vehicle's
    SupportPreset squad{},squadLoaded{};      // the working copy and what the ini held
    VehicleLoadout vehicle{},vehicleLoaded{};
    bool refused=false;                       // the ini's value was refused by the parser (shown stock)
    bool hasCrew=false;                       // a crew-colour row: a crew unit's only row, a vehicle's last
    CrewColour crew{},crewLoaded{};           // SupportCrewColour_<key>
    bool crewRefused=false;                   // its ini value was refused (shown as the default)
};
constexpr bool IsSquad(const Unit& u) noexcept { return u.kind==UnitKind::squad; }
constexpr bool IsCrewUnit(const Unit& u) noexcept { return u.kind==UnitKind::crew; }
// A vehicle the player summons with a vehicle request (support_loadout.h kPlayerVehicles), not a support unit.
constexpr bool IsPlayerVehicleUnit(const Unit& u) noexcept { return u.kind==UnitKind::vehicle && IsPlayerBody(u.body); }
constexpr bool IsMech(const Unit& u) noexcept { return u.kind==UnitKind::vehicle && u.body==VehicleBody::mech; }
// A vehicle built of parts, seven rows of one field each (no pylons): the mech, the ground vehicle, the Depth Crawler.
constexpr bool IsParts(const Unit& u) noexcept { return u.kind==UnitKind::vehicle && IsPartsBody(u.body); }
constexpr bool IsGround(const Unit& u) noexcept { return u.kind==UnitKind::vehicle && IsGroundBody(u.body); }

// --- The mech's rows (each one field: its value a table index, -1 the request's own frame / core or an empty slot) ---
inline constexpr int kMechRowRequest=0,kMechRowFrame=1,kMechRowWeapon=2,kMechRowCore=2+kMechSlots;
static_assert(kMechRowCore+1==kMechFields,"request, frame, the slots, the core");
// The value row `row` holds now.
constexpr int MechRowValue(const MechLoadout& m,int row) noexcept {
    return row==kMechRowRequest ? m.request : row==kMechRowFrame ? m.frame : row==kMechRowCore ? m.core :
           row>=kMechRowWeapon && row<kMechRowCore ? m.weapon[row-kMechRowWeapon] : -1;
}
// Every value row `row` may take with the rest of `m` as it is, in table order (own / empty first): the request all of
// them, the frame the request's own then the eight, a slot empty (unless it holds the only weapon) then the weapons it
// allows at the request's level, the core the request's own then the cores its level allows. `out` holds at least
// kMechValuesMost. Returns how many.
inline constexpr int kMechValuesMost=1+(kMechRequestCount>kMechWeaponCount ? kMechRequestCount : kMechWeaponCount);
inline int MechRowValues(const MechLoadout& m,int row,int* out) noexcept {
    int n=0;
    if(row==kMechRowRequest){for(int i=0;i<kMechRequestCount;++i)out[n++]=i;return n;}
    if(!m.On())return 0;
    if(row==kMechRowFrame){out[n++]=-1;for(int i=0;i<kMechFrameCount;++i)out[n++]=i;return n;}
    if(row==kMechRowCore){out[n++]=-1;for(int i=0;i<kMechCoreCount;++i)if(MechCoreAllowed(i,m.request))out[n++]=i;return n;}
    if(row<kMechRowWeapon || row>=kMechRowCore)return 0;
    const int slot=row-kMechRowWeapon;
    bool other=false;
    for(int i=0;i<kMechSlots;++i)other=other || (i!=slot && m.weapon[i]>=0);
    if(other)out[n++]=-1;
    for(int w=0;w<kMechWeaponCount;++w)if(MechWeaponAllowed(w,slot,m.request))out[n++]=w;
    return n;
}
// Row `row` of `m` set to `v`; false (m unchanged) when `v` is not one of its values. A new request clears what its
// level does not allow (MechWithRequest).
inline bool SetMechRow(MechLoadout& m,int row,int v) noexcept {
    int values[kMechValuesMost];
    const int n=MechRowValues(m,row,values);
    bool ok=false;
    for(int i=0;i<n;++i)ok=ok || values[i]==v;
    if(!ok)return false;
    if(row==kMechRowRequest)m=m.On() ? MechWithRequest(m,v) : MechStock(v);
    else if(row==kMechRowFrame)m.frame=v;
    else if(row==kMechRowCore)m.core=v;
    else m.weapon[row-kMechRowWeapon]=v;
    return true;
}
// A value's name in language `lang` (hudtext::Lang order: en, zh-CN, zh-TW, ja); nullptr for -1 (the request's own / an
// empty slot: the caller's words).
inline const wchar_t* MechValueLabel(int row,int v,int lang) noexcept {
    const int l=lang>=0 && lang<4 ? lang : 0;
    if(row==kMechRowRequest)return v>=0 && v<kMechRequestCount ? kMechRequests[v].label[l] : nullptr;
    if(row==kMechRowFrame)return v>=0 && v<kMechFrameCount ? kMechFrames[v].label[l] : nullptr;
    if(row==kMechRowCore)return v>=0 && v<kMechCoreCount ? kMechCores[v].label[l] : nullptr;
    return v>=0 && v<kMechWeaponCount ? kMechWeapons[v].label[l] : nullptr;
}

// --- The parts bodies' rows, whichever body: the mech's (above), the ground vehicle's and the crawler's (ground_loadout.h:
// request, hull, four slots, engine; -1 the request's own hull / engine, or a slot as it comes) ---
inline constexpr int kPartsRowRequest=0,kPartsRowHull=1,kPartsRowSlot=2,kPartsRowEnd=2+kGroundSlots,kPartsFields=kPartsRowEnd+1;
static_assert(kPartsFields==kMechFields && kPartsRowEnd==kMechRowCore && kPartsRowSlot==kMechRowWeapon && kGroundSlots==kMechSlots,
              "the parts bodies share the mech's seven rows");
inline constexpr int kGroundValuesMost=1+(kGroundRequestCount>kGroundWeaponCount ? kGroundRequestCount : kGroundWeaponCount);
inline constexpr int kPartsValuesMost=kMechValuesMost>kGroundValuesMost ? kMechValuesMost : kGroundValuesMost;
constexpr int GroundRowValue(const GroundLoadout& g,int row) noexcept {
    return row==kPartsRowRequest ? g.request : row==kPartsRowHull ? g.hull : row==kPartsRowEnd ? g.engine :
           row>=kPartsRowSlot && row<kPartsRowEnd ? g.weapon[row-kPartsRowSlot] : -1;
}
// The value row `row` of `l` holds now.
constexpr int PartsRowValue(const VehicleLoadout& l,int row) noexcept {
    return IsGroundBody(l.body) ? GroundRowValue(l.ground,row) : MechRowValue(l.mech,row);
}
// Every value row `row` may take with the rest of `l` as it is (never one the parser refuses), the request's own / as it
// comes (-1) first where there is one: the request the requests of its family; the hull the allowed ones; a slot every
// weapon its hull's mounts take at the request's level (only -1 when the hull takes none); the engine the allowed ones.
// `out` holds at least kPartsValuesMost. Returns how many.
inline int GroundRowValues(const GroundLoadout& g,GroundFamily family,int row,int* out) noexcept {
    int n=0;
    if(row==kPartsRowRequest){
        for(int i=0;i<kGroundRequestCount;++i)if(GroundFamilyOfRequest(i)==family)out[n++]=i;
        return n;
    }
    if(!g.On())return 0;
    if(row==kPartsRowHull){out[n++]=-1;for(int h=0;h<kGroundHullCount;++h)if(GroundHullAllowed(h,g.request))out[n++]=h;return n;}
    if(row==kPartsRowEnd){out[n++]=-1;for(int e=0;e<kGroundEngineCount;++e)if(GroundEngineAllowed(e,g.request))out[n++]=e;return n;}
    if(row<kPartsRowSlot || row>=kPartsRowEnd)return 0;
    const int slot=row-kPartsRowSlot,h=GroundHullOf(g);
    out[n++]=-1;
    for(int w=0;w<kGroundWeaponCount;++w)if(GroundWeaponAllowed(w,slot,h,g.request))out[n++]=w;
    return n;
}
inline int PartsRowValues(const VehicleLoadout& l,int row,int* out) noexcept {
    return IsGroundBody(l.body) ? GroundRowValues(l.ground,GroundFamilyOfBody(l.body),row,out) : MechRowValues(l.mech,row,out);
}
// Row `row` of `l` set to `v`; false (unchanged) when `v` is not one of its values. A new request / hull clears what it
// does not allow (GroundWithRequest / GroundWithHull).
inline bool SetPartsRow(VehicleLoadout& l,int row,int v) noexcept {
    if(!IsGroundBody(l.body))return SetMechRow(l.mech,row,v);
    int values[kPartsValuesMost];
    const int n=GroundRowValues(l.ground,GroundFamilyOfBody(l.body),row,values);
    bool ok=false;
    for(int i=0;i<n;++i)ok=ok || values[i]==v;
    if(!ok)return false;
    GroundLoadout& g=l.ground;
    if(row==kPartsRowRequest)g=g.On() ? GroundWithRequest(g,v) : GroundStock(v);
    else if(row==kPartsRowHull)g=GroundWithHull(g,v);
    else if(row==kPartsRowEnd)g.engine=v;
    else g.weapon[row-kPartsRowSlot]=v;
    return true;
}
// --- Every part that fits, whatever the request's level (the 整备 page's candidate list) ---
// A part above the request's level is not hidden: picking it moves the build to the lowest request the player has that
// allows it, everything else on it kept. (Before, a Depth Crawler I build offered its own weapon alone: every other
// weapon of the family is above that request's level 0.07.)
constexpr int PartsRequest(const VehicleLoadout& l) noexcept { return IsGroundBody(l.body) ? l.ground.request : l.mech.request; }
constexpr int RequestLevel(VehicleBody body,int request) noexcept {
    return IsGroundBody(body) ? kGroundRequests[request].cents : kMechRequests[request].cents;
}
inline const wchar_t* RequestToken(VehicleBody body,int request) noexcept {
    return IsGroundBody(body) ? kGroundRequests[request].token : kMechRequests[request].token;
}
// The level part `v` of row `row` needs (0: none, and -1's).
constexpr int PartLevel(VehicleBody body,int row,int v) noexcept {
    if(v<0 || row==kPartsRowRequest)return 0;
    if(IsGroundBody(body))
        return row==kPartsRowHull ? kGroundHulls[v].level : row==kPartsRowEnd ? kGroundEngines[v].level : kGroundWeapons[v].level;
    return row==kPartsRowHull ? 0 : row==kPartsRowEnd ? kMechCores[v].level : kMechWeapons[v].level;
}
// PartsRowValues without the level rule.
inline int PartsRowFitting(const VehicleLoadout& l,int row,int* out) noexcept {
    if(row<kPartsRowHull || row>kPartsRowEnd)return PartsRowValues(l,row,out);
    int n=0;
    if(!IsGroundBody(l.body)) {
        const MechLoadout& m=l.mech;
        if(row==kMechRowFrame || !m.On())return MechRowValues(m,row,out);
        if(row==kMechRowCore){out[n++]=-1;for(int i=0;i<kMechCoreCount;++i)out[n++]=i;return n;}
        bool other=false;
        for(int i=0;i<kMechSlots;++i)other=other || (i!=row-kMechRowWeapon && m.weapon[i]>=0);
        if(other)out[n++]=-1;
        for(int w=0;w<kMechWeaponCount;++w)if(MechWeaponFits(w,row-kMechRowWeapon))out[n++]=w;
        return n;
    }
    const GroundLoadout& g=l.ground;
    if(!g.On())return 0;
    const GroundFamily family=GroundFamilyOfBody(l.body);
    out[n++]=-1;
    if(row==kPartsRowHull){for(int h=0;h<kGroundHullCount;++h)if(kGroundHulls[h].family==family)out[n++]=h;return n;}
    if(row==kPartsRowEnd){for(int e=0;e<kGroundEngineCount;++e)if(kGroundEngines[e].family==family)out[n++]=e;return n;}
    for(int w=0;w<kGroundWeaponCount;++w)if(GroundWeaponFits(w,row-kPartsRowSlot,GroundHullOf(g)))out[n++]=w;
    return n;
}
// The lowest request of `body`'s family at `level` or above that `has` (a bool(int request)) says the player has; -1 none.
template<class Has> int RequestFor(VehicleBody body,int level,Has has) noexcept {
    int best=-1;
    const int n=IsGroundBody(body) ? kGroundRequestCount : kMechRequestCount;
    for(int r=0;r<n;++r) {
        if(IsGroundBody(body) && GroundFamilyOfRequest(r)!=GroundFamilyOfBody(body))continue;
        if(RequestLevel(body,r)<level || !has(r))continue;
        if(best<0 || RequestLevel(body,r)<RequestLevel(body,best))best=r;
    }
    return best;
}
// `l` on `request` instead, still the same vehicle: what its old request gave it (hull, weapons, engine; frame, core) named
// outright where the new one's own differs.
inline VehicleLoadout OnRequest(const VehicleLoadout& l,int request) noexcept {
    VehicleLoadout r=l;
    if(IsGroundBody(l.body)) {
        const GroundLoadout& g=l.ground;
        GroundLoadout& o=r.ground;
        const int hull=GroundHullOf(g),engine=GroundEngineOf(g);
        o.request=request;
        o.hull=kGroundRequests[request].hull==hull ? -1 : hull;
        for(int i=0;i<kGroundSlots;++i) {
            const int w=GroundWeaponIn(g,i);
            o.weapon[i]=-1;
            if(GroundWeaponIn(o,i)!=w)o.weapon[i]=w;
        }
        o.engine=-1;
        if(GroundEngineOf(o)!=engine)o.engine=engine;
        return r;
    }
    const int frame=MechFrameOf(l.mech),core=MechCoreOf(l.mech);
    r.mech.request=request;
    r.mech.frame=kMechRequests[request].frame==frame ? -1 : frame;
    r.mech.core=kMechRequests[request].core==core ? -1 : core;
    return r;
}
// Whether `l`'s parts are a loadout its parser accepts.
constexpr bool PartsValid(const VehicleLoadout& l) noexcept {
    return IsGroundBody(l.body) ? GroundValid(l.ground,GroundFamilyOfBody(l.body)) : MechValid(l.mech);
}
// Part `v` put in row `row`, on `request` first when that is another one than now. False (unchanged): not a loadout then.
inline bool SetPart(VehicleLoadout& l,int row,int v,int request) noexcept {
    VehicleLoadout to=request>=0 && request!=PartsRequest(l) ? OnRequest(l,request) : l;
    if(!SetPartsRow(to,row,v) || !PartsValid(to))return false;
    l=to;
    return true;
}
// A row of the vehicle there is something to pick for: a hull without that mount has no such slot (the crawler's fourth).
constexpr bool PartsRowThere(const VehicleLoadout& l,int row) noexcept {
    if(!IsGroundBody(l.body) || row<kPartsRowSlot || row>=kPartsRowEnd)return true;
    const int h=GroundHullOf(l.ground);
    return h>=0 && kGroundHulls[h].accepts[row-kPartsRowSlot]!=0;
}
// A value's name in language `lang`; nullptr for -1 (the caller's words).
inline const wchar_t* PartsValueLabel(VehicleBody body,int row,int v,int lang) noexcept {
    if(!IsGroundBody(body))return MechValueLabel(row,v,lang);
    const int l=lang>=0 && lang<4 ? lang : 0;
    if(row==kPartsRowRequest)return v>=0 && v<kGroundRequestCount ? kGroundRequests[v].label[l] : nullptr;
    if(row==kPartsRowHull)return v>=0 && v<kGroundHullCount ? kGroundHulls[v].label[l] : nullptr;
    if(row==kPartsRowEnd)return v>=0 && v<kGroundEngineCount ? kGroundEngines[v].label[l] : nullptr;
    return v>=0 && v<kGroundWeaponCount ? kGroundWeapons[v].label[l] : nullptr;
}
// The value to name for row `row` of `l`: its own, at -1 what it carries as it comes (a mech's slot at -1 is empty).
constexpr int PartsShownValue(const VehicleLoadout& l,int row) noexcept {
    const int v=PartsRowValue(l,row);
    if(v!=-1)return v;
    if(IsGroundBody(l.body))
        return row==kPartsRowHull ? GroundHullOf(l.ground) : row==kPartsRowEnd ? GroundEngineOf(l.ground) :
               row>=kPartsRowSlot && row<kPartsRowEnd ? GroundWeaponIn(l.ground,row-kPartsRowSlot) : v;
    return row==kMechRowFrame ? MechFrameOf(l.mech) : row==kMechRowCore ? MechCoreOf(l.mech) : v;
}

// Reads one ini value (support_config.h SupportIniRead's shape: empty when absent); returns its length.
using IniRead=std::size_t(*)(void* context,const wchar_t* key,wchar_t* out,std::size_t capacity) noexcept;

// --- The menu ---
enum class Level : std::uint8_t { units, rows, fields };
inline constexpr int kPageMost=16;
struct Menu {
    bool open=false;
    Level level=Level::units;
    int unitCount=0;
    std::vector<Unit> unit;
    int unitAt=0;        // the unit list's cursor (unitCount: the save row)
    int rowAt=0;         // the unit's row (a vehicle: 0 the gun row, 1.. the pylons)
    int fieldAt=0;
    int pageRows=8;      // rows a column shows (1..kPageMost)
    int unitFirst=0,rowFirst=0;   // each column's first row shown
    Palette palette=kDefaultPalette;
};
struct Keys { bool toggle,up,down,left,right,confirm,cancel,add,remove,reset; };
enum class Act : std::uint8_t { none, opened, closed, moved, changed, refused, save };

// A key's press this frame: down now, up last frame (debug_spawn.h Press).
inline bool Press(bool& held,bool down) noexcept {
    const bool press=down && !held;
    held=down;
    return press;
}
// This frame's presses from the keys down now; `held` keeps every key's state.
inline Keys Presses(Keys& held,const Keys& down) noexcept {
    return {Press(held.toggle,down.toggle),Press(held.up,down.up),Press(held.down,down.down),Press(held.left,down.left),
            Press(held.right,down.right),Press(held.confirm,down.confirm),Press(held.cancel,down.cancel),
            Press(held.add,down.add),Press(held.remove,down.remove),Press(held.reset,down.reset)};
}

// --- Serialising (the exact grammar the parsers accept; stock is the empty value) ---
inline constexpr std::size_t kValueMost=768;   // 12 tokens of "thunderbow@RRGGBB:RRGGBB+pHandGrenade01*12," fit
namespace detail {
struct Text {
    wchar_t* out;std::size_t capacity,n=0;bool fits=true;
    void Put(wchar_t c) noexcept {if(n+1<capacity)out[n++]=c;else fits=false;}
    void Puts(const wchar_t* s) noexcept {for(;*s;++s)Put(*s);}
    void Int(int v) noexcept {if(v>=10)Int(v/10);Put(static_cast<wchar_t>(L'0'+v%10));}
    void Colour(std::int32_t v) noexcept {
        if(v==kStockColour){Put(L'X');return;}
        for(int s=20;s>=0;s-=4)Put(L"0123456789ABCDEF"[(v>>s)&0xF]);
    }
    std::size_t End() noexcept {out[n]=0;return fits ? n : 0;}
};
inline bool SameSoldier(const SupportPreset& p,int a,int b) noexcept {
    return p.kind[a]==p.kind[b] && p.look[a]==p.look[b] && p.hands[a]==p.hands[b];
}
inline void SoldierToken(Text& t,const SupportPreset& p,int i,int run) noexcept {
    t.Puts(SupportKindIniName(p.kind[i]));
    const SupportLook& l=p.look[i];
    if(l.Coloured()) {
        t.Put(L'@');t.Colour(l.primary);
        if(l.secondary!=kStockColour){t.Put(L':');t.Colour(l.secondary);}
    }
    // A Fencer's hands (support_loadout.h #R:L): the menu shows no field for them yet, but keeps them as the ini has them.
    if(p.hands[i].On()){t.Put(L'#');t.Int(p.hands[i].right);t.Put(L':');t.Int(p.hands[i].left);}
    if(const PackWeapon* pack=l.pack ? PackOf(l.pack) : nullptr){t.Put(L'+');t.Puts(pack->sgo);}
    if(run>1){t.Put(L'*');t.Int(run);}
}
}  // namespace detail
// A preset as the shortest value (equal neighbours as *n, tools/support_loadout.py format_preset). Returns the length
// (0 for the empty value or when it does not fit; out[0] is 0 then).
inline std::size_t SerialisePreset(const SupportPreset& p,wchar_t* out,std::size_t capacity) noexcept {
    if(!out || !capacity)return 0;
    detail::Text t{out,capacity};
    for(int i=0;i<p.count;) {
        int j=i;
        while(j<p.count && detail::SameSoldier(p,i,j))++j;
        if(i)t.Put(L',');
        detail::SoldierToken(t,p,i,j-i);
        i=j;
    }
    const std::size_t n=t.End();
    if(!n)out[0]=0;
    return n;
}
// A loadout (format_vehicle): a tank's gun then its pylons; a jet's pylons or GUNS; stock the empty value.
inline std::size_t SerialiseVehicle(const VehicleLoadout& l,wchar_t* out,std::size_t capacity) noexcept {
    if(!out || !capacity)return 0;
    if(l.body==VehicleBody::mech)return FormatMechLoadout(l.mech,out,capacity);   // the mech's seven fields
    if(IsGroundBody(l.body))return FormatGroundLoadout(l.ground,GroundFamilyOfBody(l.body),out,capacity);   // so are these
    detail::Text t{out,capacity};
    const VehicleBodyRow* row=VehicleBodyOf(l.body);
    if(row && row->tank)t.Puts(l.apGun ? L"AP" : L"HE");
    for(int i=0;row && i<l.count;++i) {
        const LoadStore* s=LoadStoreOf(l.store[i]);
        if(t.n)t.Put(L',');
        t.Puts(s ? s->name : L"?");t.Put(L':');t.Int(kRoundCounts[l.rounds[i]&0xF]);
    }
    if(row && !row->tank && !l.count)t.Puts(L"GUNS");
    const std::size_t n=t.End();
    if(!n)out[0]=0;
    return n;
}
// A crew's colours (tools/support_loadout.py format_crew): not set the empty value; the primary (X for stock), then
// :secondary when it is not stock.
inline std::size_t SerialiseCrew(const CrewColour& c,wchar_t* out,std::size_t capacity) noexcept {
    if(!out || !capacity)return 0;
    detail::Text t{out,capacity};
    if(c.set) {
        t.Colour(c.look.primary);
        if(c.look.secondary!=kStockColour){t.Put(L':');t.Colour(c.look.secondary);}
    }
    const std::size_t n=t.End();
    if(!n)out[0]=0;
    return n;
}
inline bool SamePreset(const SupportPreset& a,const SupportPreset& b) noexcept {
    if(a.count!=b.count)return false;
    for(int i=0;i<a.count;++i)if(a.kind[i]!=b.kind[i] || !(a.look[i]==b.look[i]) || !(a.hands[i]==b.hands[i]))return false;
    return true;
}
inline bool SameVehicle(const VehicleLoadout& a,const VehicleLoadout& b) noexcept {
    if(a.body!=b.body || a.apGun!=b.apGun || a.count!=b.count || a.mech!=b.mech || a.ground!=b.ground)return false;
    for(int i=0;i<a.count;++i)if(a.store[i]!=b.store[i] || a.rounds[i]!=b.rounds[i])return false;
    return true;
}
// The vehicle carries its body's default (what an unset ini value means).
inline bool AtDefault(const Unit& u) noexcept { return SameVehicle(u.vehicle,DefaultVehicleLoadout(u.body)); }
inline bool CrewChanged(const Unit& u) noexcept { return u.hasCrew && !(u.crew==u.crewLoaded); }
inline bool PartChanged(const Unit& u) noexcept {
    return IsSquad(u) ? !SamePreset(u.squad,u.squadLoaded) : u.kind==UnitKind::vehicle && !SameVehicle(u.vehicle,u.vehicleLoaded);
}
inline bool UnitChanged(const Unit& u) noexcept { return PartChanged(u) || CrewChanged(u); }
inline bool Dirty(const Menu& m) noexcept {
    for(int i=0;i<m.unitCount;++i)if(UnitChanged(m.unit[i]))return true;
    return false;
}

// --- Loading ---
namespace detail {
inline void IniKey(const Unit& u,wchar_t* out,std::size_t capacity) noexcept {
    Text t{out,capacity};
    t.Puts(IsSquad(u) ? L"SupportPreset_" : L"SupportVehicle_");t.Puts(u.key);t.End();
}
// SupportCrewColour_<key>; the default's SupportCrewColour.
inline void CrewKey(const Unit& u,wchar_t* out,std::size_t capacity) noexcept {
    Text t{out,capacity};
    t.Puts(L"SupportCrewColour");
    if(u.key && *u.key){t.Put(L'_');t.Puts(u.key);}
    t.End();
}
inline void LoadUnit(Unit& u,IniRead read,void* context) noexcept {
    wchar_t key[96],value[kValueMost+64]{},why[8];
    if(!IsCrewUnit(u)) {
        IniKey(u,key,96);
        if(read)read(context,key,value,sizeof(value)/sizeof(value[0]));
        u.refused=IsSquad(u) ? !ParseSupportPreset(value,u.seats,&u.squadLoaded,why,8)
                             : !ParseVehicleLoadout(value,u.body,&u.vehicleLoaded,why,8);
        // Unset: the default is what it carries, shown and edited like any other loadout (a refused value: shown so too).
        if(!IsSquad(u) && !u.vehicleLoaded.On())u.vehicleLoaded=DefaultVehicleLoadout(u.body);
        u.squad=u.squadLoaded;u.vehicle=u.vehicleLoaded;
    }
    if(!u.hasCrew)return;
    CrewKey(u,key,96);value[0]=0;
    if(read)read(context,key,value,sizeof(value)/sizeof(value[0]));
    u.crewRefused=!ParseCrewColour(value,&u.crewLoaded,why,8);
    u.crew=u.crewLoaded;
}
inline void AddUnit(Menu& m,const UnitSpec& s,UnitKind kind,VehicleBody body,bool crew) noexcept {
    Unit& u=m.unit.emplace_back();
    u.key=s.key;u.label=s.label;u.kind=kind;u.body=body;u.hasCrew=crew;
    u.seats=s.seats<kSupportLoadoutMost ? s.seats : kSupportLoadoutMost;
}
}  // namespace detail
// The units of `specs` (a squad for each with seats, a vehicle for each in kVehicleKeys, its crew row when the spec
// brings a crew; a crew unit for a crew without a vehicle) with the ini's values; the cursor back at the top. `open` is
// left as it is (call it on Act::opened).
inline void Load(Menu& m,const UnitSpec* specs,int count,IniRead read,void* context) noexcept {
    m.unit.clear();
    for(int i=0;specs && i<count;++i) {
        if(!specs[i].key)continue;
        if(specs[i].seats>0)detail::AddUnit(m,specs[i],UnitKind::squad,VehicleBody::none,false);
        const VehicleBody body=VehicleBodyOfKey(specs[i].key);
        if(body!=VehicleBody::none)detail::AddUnit(m,specs[i],UnitKind::vehicle,body,specs[i].crew);
        else if(specs[i].crew)detail::AddUnit(m,specs[i],UnitKind::crew,VehicleBody::none,true);
    }
    m.unitCount=static_cast<int>(m.unit.size());
    for(Unit& unit:m.unit)detail::LoadUnit(unit,read,context);
    m.level=Level::units;m.unitAt=m.rowAt=m.fieldAt=m.unitFirst=m.rowFirst=0;
}

// --- Rows and fields of a unit ---
// A squad's rows: its soldiers (one "own load" row when none). A vehicle's: the gun row (or one "stock" row), its pylons.
// A crew unit's only row; a vehicle with a crew: its last row. -1: none.
inline int CrewRow(const Unit& u) noexcept {
    if(!u.hasCrew)return -1;
    if(IsCrewUnit(u))return 0;
    if(IsParts(u))return u.vehicle.On() ? kPartsFields : 1;
    return 1+(u.vehicle.On() ? u.vehicle.count : 0);
}
inline int RowCount(const Unit& u) noexcept {
    if(IsSquad(u))return u.squad.count>0 ? u.squad.count : 1;
    if(IsCrewUnit(u))return 1;
    if(IsParts(u))return (u.vehicle.On() ? kPartsFields : 1)+(u.hasCrew ? 1 : 0);
    return 1+(u.vehicle.On() ? u.vehicle.count : 0)+(u.hasCrew ? 1 : 0);
}
inline int MostRows(const Unit& u) noexcept {
    if(IsSquad(u))return u.seats;
    const VehicleBodyRow* row=VehicleBodyOf(u.body);
    return row ? row->most : 0;
}
// Fields of row `r`: a soldier 3 (kind, primary, secondary) and a Ranger's or a Wing Diver's 4th, its backpack weapon (the
// X-Morph infantry: the kind alone, SupportKindHasLooks); a
// tank's gun 1; a pylon 2 (store, rounds); a crew 2 (primary, secondary); a mech's row 1; else 0.
inline constexpr int kPackField=3;
inline bool CarriesPack(SupportWeapon kind) noexcept { return SupportKindHasLooks(kind) && CyclePack(0,SupportSoldierClass(kind),1)!=0; }
inline int FieldCount(const Unit& u,int r) noexcept {
    if(IsSquad(u)) {
        if(u.squad.count<=0)return 0;
        const int i=r>=0 && r<u.squad.count ? r : 0;
        if(!SupportKindHasLooks(u.squad.kind[i]))return 1;   // the kind alone: no colours, no backpack
        return CarriesPack(u.squad.kind[i]) ? 4 : 3;
    }
    if(r==CrewRow(u))return 2;
    if(!u.vehicle.On())return 0;
    if(IsParts(u))return r>=0 && r<kPartsFields ? 1 : 0;
    if(r==0)return VehicleBodyOf(u.body)->tank ? 1 : 0;
    return 2;
}
inline bool IsTank(const Unit& u) noexcept {
    const VehicleBodyRow* row=VehicleBodyOf(u.body);
    return row && row->tank;
}
// The stores this body may carry, kLoadStores order (tank: AP HE GLM; jet: the seven air stores).
inline int AllowedStores(const Unit& u,std::uint8_t* out) noexcept {
    int n=0;
    for(const auto& s:kLoadStores)if(IsTank(u) ? s.tank : s.jet)out[n++]=s.code;
    return n;
}
// --- The weight a jet may carry (support_loadout.h WithinPayload: kPayloadSharePercent of its clean mass): every edit keeps it, so the
// menu never shows a loadout its parser would refuse (2026-10-25, the user: "合理的改，不是完全随心所欲") ---
// Whether pylon `i` (count: a new one after the last) holding `rounds` (a kRoundCounts code) of `store` keeps the
// vehicle within its weight.
inline bool PylonFits(const Unit& u,int i,std::uint8_t store,std::uint8_t rounds) noexcept {
    VehicleLoadout l=u.vehicle;
    if(!l.On()){l=VehicleLoadout{};l.body=u.body;}
    if(i<0 || i>l.count || i>=kPylonsMost || rounds>15)return false;
    l.store[i]=store;l.rounds[i]=rounds;
    if(i==l.count)++l.count;
    return WithinPayload(l);
}
// The most rounds (a kRoundCounts code) pylon `i` may hold of `store` within the weight; -1: not even one.
inline int MostRoundsFitting(const Unit& u,int i,std::uint8_t store) noexcept {
    for(int r=15;r>=0;--r)if(PylonFits(u,i,store,static_cast<std::uint8_t>(r)))return r;
    return -1;
}
// What the vehicle's pylons weigh now and may weigh (kg; budget 0: not weighed).
inline int UnitMassKg(const Unit& u) noexcept { return u.vehicle.On() ? LoadoutMassKg(u.vehicle) : 0; }
inline int UnitBudgetKg(const Unit& u) noexcept { return PayloadBudgetKg(u.body); }
// A new pylon's store and rounds: a tank 20 APFSDS (the stock extra rounds, make_stock_stores), a jet 2 AAM_S, or (that
// over the jet's weight) the first store in kLoadStores order that fits, as many as fit up to 2. False: nothing fits.
inline bool NewPylon(const Unit& u,std::uint8_t* store,std::uint8_t* rounds) noexcept {
    *store=IsTank(u) ? 8 : 1;
    *rounds=static_cast<std::uint8_t>(RoundCode(IsTank(u) ? 20 : 2));
    const int at=u.vehicle.On() ? u.vehicle.count : 0;
    if(PylonFits(u,at,*store,*rounds))return true;
    std::uint8_t allowed[kLoadStoreCount];
    const int n=AllowedStores(u,allowed);
    for(int k=0;k<n;++k) {
        const int most=MostRoundsFitting(u,at,allowed[k]);
        if(most<0)continue;
        *store=allowed[k];
        *rounds=static_cast<std::uint8_t>(most<RoundCode(2) ? most : RoundCode(2));
        return true;
    }
    return false;
}
// Whether one more pylon may go on: a free one, and something that fits the weight.
inline bool CanAddPylon(const Unit& u) noexcept {
    std::uint8_t store=0,rounds=0;
    return (u.vehicle.On() ? u.vehicle.count : 0)<MostRows(u) && NewPylon(u,&store,&rounds);
}

// --- Editing (each keeps the unit a value its parser accepts) ---
namespace detail {
inline int Wrap(int v,int step,int n) noexcept { return n>0 ? ((v+step)%n+n)%n : 0; }
// A vehicle without a loadout made explicit: its default.
inline void Materialise(Unit& u) noexcept { if(!u.vehicle.On())u.vehicle=DefaultVehicleLoadout(u.body); }
inline Act AddSoldier(Menu& m,Unit& u) noexcept {
    SupportPreset& p=u.squad;
    if(p.count>=u.seats)return Act::refused;
    const int at=p.count ? m.rowAt+1 : 0;
    for(int i=p.count;i>at;--i){p.kind[i]=p.kind[i-1];p.look[i]=p.look[i-1];p.hands[i]=p.hands[i-1];}
    p.kind[at]=p.count ? p.kind[m.rowAt] : SupportWeapon::rifle;
    p.look[at]=p.count ? p.look[m.rowAt] : SupportLook{};
    p.hands[at]=p.count ? p.hands[m.rowAt] : FencerHands{};
    ++p.count;m.rowAt=at;
    return Act::changed;
}
inline Act AddPylon(Menu& m,Unit& u) noexcept {
    if(IsCrewUnit(u) || IsParts(u))return Act::refused;   // a parts body has slots, not pylons
    Materialise(u);
    VehicleLoadout& l=u.vehicle;
    if(l.count>=MostRows(u))return Act::refused;
    std::uint8_t store=0,rounds=0;
    if(!NewPylon(u,&store,&rounds))return Act::refused;   // the jet's weight is all taken
    l.store[l.count]=store;l.rounds[l.count]=rounds;
    ++l.count;m.rowAt=l.count;
    return Act::changed;
}
inline Act RemoveSoldier(Menu& m,Unit& u) noexcept {
    SupportPreset& p=u.squad;
    if(p.count<=0)return Act::refused;
    for(int i=m.rowAt;i+1<p.count;++i){p.kind[i]=p.kind[i+1];p.look[i]=p.look[i+1];p.hands[i]=p.hands[i+1];}
    --p.count;p.kind[p.count]=SupportWeapon::rifle;p.look[p.count]=SupportLook{};p.hands[p.count]=FencerHands{};
    if(m.rowAt>=RowCount(u))m.rowAt=RowCount(u)-1;
    return Act::changed;
}
inline Act RemovePylon(Menu& m,Unit& u) noexcept {
    if(IsCrewUnit(u) || IsParts(u))return Act::refused;
    VehicleLoadout& l=u.vehicle;
    if(!l.On() || m.rowAt<1 || m.rowAt>l.count)return Act::refused;
    for(int i=m.rowAt-1;i+1<l.count;++i){l.store[i]=l.store[i+1];l.rounds[i]=l.rounds[i+1];}
    --l.count;l.store[l.count]=l.rounds[l.count]=0;
    if(m.rowAt>l.count)m.rowAt=l.count;
    return Act::changed;
}
// Duplicate pylon at index `idx` (0-based into l.store) if slot & payload weight allow.
inline Act DuplicatePylon(Unit& u,int idx) noexcept {
    if(IsCrewUnit(u) || IsParts(u) || !u.vehicle.On())return Act::refused;
    VehicleLoadout& l=u.vehicle;
    if(idx<0 || idx>=l.count || l.count>=MostRows(u))return Act::refused;
    const std::uint8_t s=l.store[idx], r=l.rounds[idx];
    if(!PylonFits(u,l.count,s,r))return Act::refused;
    for(int i=l.count;i>idx+1;--i){l.store[i]=l.store[i-1];l.rounds[i]=l.rounds[i-1];}
    l.store[idx+1]=s;l.rounds[idx+1]=r;
    ++l.count;
    return Act::changed;
}
// Swap soldier `idx` to seat 0 of its 4-man squad (making it the squad leader).
inline Act PromoteSquadLeader(Unit& u,int idx) noexcept {
    if(!IsSquad(u) || idx<0 || idx>=u.squad.count)return Act::refused;
    const int leader=(idx/4)*4;
    if(leader==idx || leader>=u.squad.count)return Act::refused;
    SupportPreset& p=u.squad;
    const SupportWeapon k=p.kind[leader];p.kind[leader]=p.kind[idx];p.kind[idx]=k;
    const SupportLook l=p.look[leader];p.look[leader]=p.look[idx];p.look[idx]=l;
    const FencerHands h=p.hands[leader];p.hands[leader]=p.hands[idx];p.hands[idx]=h;
    return Act::changed;
}
// Copy soldier `idx`'s primary and secondary colours to every look-capable soldier in its 4-man squad.
inline Act ApplySquadColour(Unit& u,int idx) noexcept {
    if(!IsSquad(u) || idx<0 || idx>=u.squad.count || !SupportKindHasLooks(u.squad.kind[idx]))return Act::refused;
    const int start=(idx/4)*4;
    const int end=start+4<u.squad.count ? start+4 : u.squad.count;
    const std::int32_t pri=u.squad.look[idx].primary, sec=u.squad.look[idx].secondary;
    bool any=false;
    for(int i=start;i<end;++i){
        if(i==idx || !SupportKindHasLooks(u.squad.kind[i]))continue;
        if(u.squad.look[i].primary!=pri || u.squad.look[i].secondary!=sec){
            u.squad.look[i].primary=pri;u.squad.look[i].secondary=sec;any=true;
        }
    }
    return any ? Act::changed : Act::refused;
}
// A new kind keeps the soldier's backpack weapon only when its class may carry it (a Fencer none), its hands (#R:L) only
// when it is still a Fencer.
inline void ChangeSoldier(Menu& m,Unit& u,int step) noexcept {
    const int i=m.rowAt;
    SupportLook& l=u.squad.look[i];
    if(m.fieldAt==0) {
        // The next installed kind (support_call.h SupportKindInstalled): one this install lacks is never offered.
        int k=static_cast<int>(u.squad.kind[i]);
        for(int tries=0;tries<kSupportWeaponCount;++tries) {
            k=Wrap(k,step,kSupportWeaponCount);
            if(SupportKindInstalled(static_cast<SupportWeapon>(k)))break;
        }
        u.squad.kind[i]=static_cast<SupportWeapon>(k);
        if(!SupportKindHasLooks(u.squad.kind[i]))l=SupportLook{};
        else if(!PackFits(l.pack,SupportSoldierClass(u.squad.kind[i])))l.pack=0;
        if(!HandsFit(u.squad.hands[i],u.squad.kind[i]))u.squad.hands[i]=FencerHands{};
        if(m.fieldAt>=FieldCount(u,i))m.fieldAt=0;
    }
    else if(m.fieldAt==1)l.primary=CycleColour(m.palette,l.primary,step);
    else if(m.fieldAt==2)l.secondary=CycleColour(m.palette,l.secondary,step);
    else l.pack=static_cast<std::uint8_t>(CyclePack(l.pack,SupportSoldierClass(u.squad.kind[i]),step));
}
// Rounds and stores step over the values that keep the vehicle within its weight (PylonFits); a store whose current
// rounds would not fit takes as many as do (MostRoundsFitting). Nothing else fits: unchanged.
inline void ChangePylon(Menu& m,Unit& u,int step) noexcept {
    const int i=m.rowAt-1;
    if(m.fieldAt==1) {
        int r=u.vehicle.rounds[i]&0xF;
        for(int tries=0;tries<16;++tries) {
            r=Wrap(r,step,16);
            if(PylonFits(u,i,u.vehicle.store[i],static_cast<std::uint8_t>(r))){u.vehicle.rounds[i]=static_cast<std::uint8_t>(r);return;}
        }
        return;
    }
    std::uint8_t allowed[kLoadStoreCount];
    const int n=AllowedStores(u,allowed);
    int at=0;
    for(int k=0;k<n;++k)if(allowed[k]==u.vehicle.store[i])at=k;
    for(int tries=0;tries<n;++tries) {
        at=Wrap(at,step,n);
        const int most=MostRoundsFitting(u,i,allowed[at]);
        if(most<0)continue;
        u.vehicle.store[i]=allowed[at];
        if(!PylonFits(u,i,allowed[at],u.vehicle.rounds[i]))u.vehicle.rounds[i]=static_cast<std::uint8_t>(most);
        return;
    }
}
// A crew's primary cycles default (not set) -> X -> the palette (a hand-written colour counts as X's place); its
// secondary stock -> the palette (changing it on a crew not set sets it, primary X).
inline void ChangeCrew(Menu& m,CrewColour& c,int step) noexcept {
    if(m.fieldAt==1) {
        if(!c.set){c.set=true;c.look=SupportLook{};}
        c.look.secondary=CycleColour(m.palette,c.look.secondary,step);
        return;
    }
    int at=0;
    if(c.set){at=1;for(int i=0;i<m.palette.count;++i)if(m.palette.rgb[i]==c.look.primary)at=i+2;}
    at=Wrap(at,step,m.palette.count+2);
    if(!at){c=CrewColour{};return;}
    c.set=true;c.look.primary=at==1 ? kStockColour : m.palette.rgb[at-2];
}
// A mech's row steps over its values (MechRowValues: never one the parser refuses); a value it holds that is not among
// them (the menu never makes one) counts as before the first.
inline void ChangeParts(Menu& m,Unit& u,int step) noexcept {
    int values[kPartsValuesMost];
    const int n=PartsRowValues(u.vehicle,m.rowAt,values);
    if(n<=0)return;
    const int now=PartsRowValue(u.vehicle,m.rowAt);
    int at=-1;
    for(int i=0;i<n;++i)if(values[i]==now)at=i;
    at=at<0 ? (step>0 ? 0 : n-1) : Wrap(at,step,n);
    SetPartsRow(u.vehicle,m.rowAt,values[at]);
}
inline Act Change(Menu& m,Unit& u,int step) noexcept {
    if(IsSquad(u))ChangeSoldier(m,u,step);
    else if(m.rowAt==CrewRow(u))ChangeCrew(m,u.crew,step);
    else if(IsParts(u))ChangeParts(m,u,step);
    else if(m.rowAt==0)u.vehicle.apGun=!u.vehicle.apGun;
    else ChangePylon(m,u,step);
    return Act::changed;
}
}  // namespace detail

// --- Scrolling: the first row a column of `rows` shows so that `cursor` is on it, moving as little as it can ---
inline int ScrollFirst(int first,int cursor,int total,int rows) noexcept {
    if(rows<1)rows=1;
    if(cursor<first)first=cursor;
    if(cursor>=first+rows)first=cursor-rows+1;
    const int last=total>rows ? total-rows : 0;
    return first<0 ? 0 : first>last ? last : first;
}
inline int PageRows(const Menu& m) noexcept { return m.pageRows<1 ? 1 : m.pageRows>kPageMost ? kPageMost : m.pageRows; }
inline void Scroll(Menu& m) noexcept {
    m.unitFirst=ScrollFirst(m.unitFirst,m.unitAt,m.unitCount+1,PageRows(m));
    const int rows=m.unitAt<m.unitCount ? RowCount(m.unit[m.unitAt]) : 0;
    m.rowFirst=ScrollFirst(m.rowFirst,m.rowAt,rows,PageRows(m));
}

// --- The state machine ---
// Throws away every edit since the ini was loaded (or last saved) and closes.
inline void Discard(Menu& m) noexcept {
    for(int i=0;i<m.unitCount;++i) {
        m.unit[i].squad=m.unit[i].squadLoaded;m.unit[i].vehicle=m.unit[i].vehicleLoaded;m.unit[i].crew=m.unit[i].crewLoaded;
    }
    m.open=false;m.level=Level::units;
}
inline Act ResetUnit(Menu& m,Unit& u) noexcept {
    u.squad=SupportPreset{};u.crew=CrewColour{};
    if(u.kind==UnitKind::vehicle) {
        u.vehicle=DefaultVehicleLoadout(u.body);
        if(u.refused)u.vehicleLoaded=VehicleLoadout{};   // the value the parser refused is written over
    }
    m.rowAt=m.fieldAt=0;
    if(m.level==Level::fields)m.level=Level::rows;
    return Act::changed;
}
namespace detail {
inline Act StepUnits(Menu& m,const Keys& k) noexcept {
    const int n=m.unitCount+1;   // the save row last
    const bool onSave=m.unitAt>=m.unitCount;
    if(k.cancel){Discard(m);return Act::closed;}
    if(k.down){m.unitAt=Wrap(m.unitAt,1,n);return Act::moved;}
    if(k.up){m.unitAt=Wrap(m.unitAt,-1,n);return Act::moved;}
    if(onSave && k.confirm){if(Dirty(m))return Act::save;Discard(m);return Act::closed;}
    if(onSave)return Act::none;
    if(k.reset)return ResetUnit(m,m.unit[m.unitAt]);
    if(k.confirm || k.right){m.level=Level::rows;m.rowAt=m.rowFirst=0;return Act::moved;}
    return Act::none;
}
// Confirm on a row: a stock squad's "own load" row adds a soldier, a stock vehicle's row makes it explicit; rows with
// fields open them.
inline Act EnterRow(Menu& m,Unit& u) noexcept {
    if(IsSquad(u) && !u.squad.count)return AddSoldier(m,u);
    if(u.kind==UnitKind::vehicle && !u.vehicle.On() && m.rowAt!=CrewRow(u)){Materialise(u);return Act::changed;}
    if(!FieldCount(u,m.rowAt))return Act::none;
    m.level=Level::fields;m.fieldAt=0;
    return Act::moved;
}
inline Act StepRows(Menu& m,const Keys& k) noexcept {
    Unit& u=m.unit[m.unitAt];
    if(k.cancel || k.left){m.level=Level::units;return Act::moved;}
    if(k.reset)return ResetUnit(m,u);
    if(k.add)return IsSquad(u) ? AddSoldier(m,u) : AddPylon(m,u);
    if(k.remove)return IsSquad(u) ? RemoveSoldier(m,u) : RemovePylon(m,u);
    if(k.down){m.rowAt=Wrap(m.rowAt,1,RowCount(u));return Act::moved;}
    if(k.up){m.rowAt=Wrap(m.rowAt,-1,RowCount(u));return Act::moved;}
    if(k.confirm || k.right)return EnterRow(m,u);
    return Act::none;
}
inline Act StepFields(Menu& m,const Keys& k) noexcept {
    Unit& u=m.unit[m.unitAt];
    const int n=FieldCount(u,m.rowAt);
    if(k.cancel || k.confirm || !n){m.level=Level::rows;return Act::moved;}
    if(k.reset)return ResetUnit(m,u);
    if(k.down){m.fieldAt=Wrap(m.fieldAt,1,n);return Act::moved;}
    if(k.up){m.fieldAt=Wrap(m.fieldAt,-1,n);return Act::moved;}
    if(k.right)return Change(m,u,1);
    if(k.left)return Change(m,u,-1);
    return Act::none;
}
inline void Clamp(Menu& m) noexcept {
    if(m.unitAt<0 || m.unitAt>m.unitCount)m.unitAt=0;
    if(m.unitAt==m.unitCount && m.level!=Level::units)m.level=Level::units;
}
}  // namespace detail
// One frame of the menu (`k`: this frame's presses, Presses). Shut, only the toggle does anything (the other keys are
// the room's); open, the toggle closes it discarding (as cancel on the unit list). One action a frame.
inline Act Step(Menu& m,const Keys& k) noexcept {
    if(k.toggle) {
        if(m.open){Discard(m);return Act::closed;}
        m.open=true;m.level=Level::units;
        return Act::opened;
    }
    if(!m.open)return Act::none;
    detail::Clamp(m);
    Act a=m.level==Level::units ? detail::StepUnits(m,k) : m.level==Level::rows ? detail::StepRows(m,k) : detail::StepFields(m,k);
    Scroll(m);
    return a;
}

// --- Saving ---
struct SaveLine { wchar_t key[64]; wchar_t value[kValueMost]; };
struct SaveSet { int count=0; std::vector<SaveLine> line; };
namespace detail {
// The unit's crew colours, checked by the real parser to read back exactly the working copy.
inline bool SaveCrew(const Unit& u,SaveLine* out) noexcept {
    CrewKey(u,out->key,64);
    SerialiseCrew(u.crew,out->value,kValueMost);
    wchar_t why[8];CrewColour back;
    return ParseCrewColour(out->value,&back,why,8) && back==u.crew;
}
// The unit's value, checked by its real parser to read back exactly the working copy.
inline bool SaveUnit(const Unit& u,SaveLine* out) noexcept {
    IniKey(u,out->key,64);
    wchar_t why[8];
    if(IsSquad(u)) {
        SerialisePreset(u.squad,out->value,kValueMost);
        SupportPreset back;
        return ParseSupportPreset(out->value,u.seats,&back,why,8) && SamePreset(back,u.squad);
    }
    out->value[0]=0;   // the default: the key left unset, so it follows the default
    if(AtDefault(u))return true;
    SerialiseVehicle(u.vehicle,out->value,kValueMost);
    VehicleLoadout back;
    return ParseVehicleLoadout(out->value,u.body,&back,why,8) && SameVehicle(back,u.vehicle);
}
}  // namespace detail
// The key = value lines a save writes: only the units the player changed. False (and out empty) when any value would
// not read back as edited: nothing is written then.
inline bool CollectSave(const Menu& m,SaveSet* out) noexcept {
    if(!out)return false;
    out->count=0;
    out->line.clear();
    for(const Unit& u:m.unit) {
        if((PartChanged(u) && !detail::SaveUnit(u,&out->line.emplace_back())) ||
           (CrewChanged(u) && !detail::SaveCrew(u,&out->line.emplace_back()))) {
            out->line.clear();
            return false;
        }
    }
    out->count=static_cast<int>(out->line.size());
    return true;
}
// After the caller wrote the lines: what was edited is now what the ini holds; the menu closes.
inline void MarkSaved(Menu& m) noexcept {
    for(int i=0;i<m.unitCount;++i) {
        Unit& u=m.unit[i];
        if(PartChanged(u))u.refused=false;
        if(CrewChanged(u))u.crewRefused=false;
        u.squadLoaded=u.squad;u.vehicleLoaded=u.vehicle;u.crewLoaded=u.crew;
    }
    m.open=false;m.level=Level::units;
}

// --- The snapshot the drawing layer consumes ---
enum class RowText : std::uint8_t { squadUnit, vehicleUnit, save, ownLoad, soldier, stockVehicle, gunHE, gunAP, guns, pylon,
                                    crewUnit, crew, stockMech, mechPart };
struct ViewRow {
    RowText text=RowText::save;
    const wchar_t* label=nullptr;   // the unit's, the soldier kind's, the store's label; nullptr none
    const wchar_t* key=nullptr;     // the unit's key (a unit row, and every row of the open unit); nullptr the save row
    int index=0;                    // the unit / soldier / pylon number (0-based)
    int kind=-1;                    // SupportWeapon, -1 none
    int soldierClass=-1;            // SupportSoldierClass: 0 Ranger, 1 Wing Diver, 2 Fencer
    bool leader=false;
    std::uint32_t primary=0,secondary=0;   // RGBA, 0 stock
    int pack=0;                     // a soldier's backpack weapon (npc_pack_table.h code), 0 none
    int store=0;                    // kLoadStores code, 0 none
    int rounds=0;                   // the pylon's rounds
    bool cursor=false;              // the column's cursor is on it
    bool editing=false;             // its fields are open; `field` the one being changed
    int field=-1;
    bool changed=false;             // a unit edited since it was loaded
    bool refused=false;             // a unit whose ini value the parser refused (a crew row: its crew value)
    bool inherit=false;             // a crew row wearing the default's colours (SupportCrewColour; the default's own: stock)
    int part=-1;                    // a mech row's value (`index` its row, kMechRow*): a table index, -1 own / empty
    int choice=0,choices=0;         // a mech row: its value's place among MechRowValues (1-based) and how many
};
struct ViewColumn { int count=0,first=0,total=0; ViewRow row[kPageMost]; };
struct View { bool open=false,dirty=false; Level level=Level::units; ViewColumn units,rows; };
namespace detail {
inline ViewRow UnitRow(const Menu& m,int i) noexcept {
    ViewRow r;r.index=i;r.cursor=i==m.unitAt;
    if(i>=m.unitCount){r.text=RowText::save;return r;}
    const Unit& u=m.unit[i];
    r.text=IsSquad(u) ? RowText::squadUnit : IsCrewUnit(u) ? RowText::crewUnit : RowText::vehicleUnit;r.label=i18n::Tr(u.label);r.key=u.key;
    r.changed=UnitChanged(u);r.refused=u.refused || u.crewRefused;
    return r;
}
inline ViewRow SquadRow(const Unit& u,int i) noexcept {
    ViewRow r;r.index=i;
    if(!u.squad.count){r.text=RowText::ownLoad;return r;}
    const SupportWeapon k=u.squad.kind[i];
    r.text=RowText::soldier;r.kind=static_cast<int>(k);r.label=i18n::Tr(kSupportKindNames[r.kind].label);
    r.soldierClass=SupportSoldierClass(k);r.leader=i%4==0;
    r.primary=Rgba(u.squad.look[i].primary);r.secondary=Rgba(u.squad.look[i].secondary);r.pack=u.squad.look[i].pack;
    return r;
}
inline ViewRow CrewViewRow(const Unit& u,int i) noexcept {
    ViewRow r;r.index=i;r.text=RowText::crew;r.inherit=!u.crew.set;r.refused=u.crewRefused;
    r.primary=Rgba(u.crew.look.primary);r.secondary=Rgba(u.crew.look.secondary);
    return r;
}
// A vehicle's or a crew unit's row `i`.
inline ViewRow VehicleRow(const Unit& u,int i) noexcept {
    if(i==CrewRow(u))return CrewViewRow(u,i);
    ViewRow r;r.index=i;
    if(!u.vehicle.On()){r.text=IsParts(u) ? RowText::stockMech : RowText::stockVehicle;return r;}
    if(IsParts(u)) {
        int values[kPartsValuesMost];
        r.text=RowText::mechPart;r.part=PartsRowValue(u.vehicle,i);
        r.choices=PartsRowValues(u.vehicle,i,values);
        for(int k=0;k<r.choices;++k)if(values[k]==r.part)r.choice=k+1;
        return r;
    }
    if(i==0){r.text=IsTank(u) ? (u.vehicle.apGun ? RowText::gunAP : RowText::gunHE) : RowText::guns;return r;}
    const LoadStore* s=LoadStoreOf(u.vehicle.store[i-1]);
    r.text=RowText::pylon;r.index=i-1;r.store=u.vehicle.store[i-1];r.label=s ? i18n::Tr(s->label) : nullptr;
    r.rounds=kRoundCounts[u.vehicle.rounds[i-1]&0xF];
    return r;
}
template<class RowOf> void Fill(ViewColumn& c,int first,int total,int rows,RowOf rowOf) noexcept {
    c.first=first;c.total=total;c.count=0;
    for(int i=first;i<total && c.count<rows;++i)c.row[c.count++]=rowOf(i);
}
}  // namespace detail
inline View Snapshot(const Menu& m) noexcept {
    View v;v.open=m.open;v.dirty=Dirty(m);v.level=m.level;
    const int rows=PageRows(m);
    detail::Fill(v.units,m.unitFirst,m.unitCount+1,rows,[&](int i) noexcept {return detail::UnitRow(m,i);});
    if(m.unitAt>=m.unitCount)return v;
    const Unit& u=m.unit[m.unitAt];
    const bool inside=m.level!=Level::units;
    detail::Fill(v.rows,m.rowFirst,RowCount(u),rows,[&](int i) noexcept {
        ViewRow r=IsSquad(u) ? detail::SquadRow(u,i) : detail::VehicleRow(u,i);
        r.key=u.key;
        r.cursor=inside && i==m.rowAt;
        r.editing=r.cursor && m.level==Level::fields;r.field=r.editing ? m.fieldAt : -1;
        return r;
    });
    return v;
}
}  // namespace crew::roommenu
