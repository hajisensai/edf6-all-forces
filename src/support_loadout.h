// Out-of-game support loadouts (the user, 2026-10-09: "在游戏外可以编辑小组，还有载具、npc的挂载，npc的外观颜色等";
// corrected the same day: "我说的是战前配置载具的挂载分布。比如我飞机可以全带炸弹，或者全带导弹，或者带机炮"). Pure logic, no
// Windows or game: tests/support_loadout_test.cpp runs it offline, tools/support_loadout.py (the installer's editor and
// the SGO generator) mirrors it and tests/support_loadout_ini_test.py keeps the two equal. Feasibility and evidence:
// docs/plans/feature-2026-10-09-loadout-editor.md.
//
// EDF6VehicleCrew.ini [VehicleCrew], the one source of truth (the plugin rereads it on every save):
//   SupportPreset_<KEY>=rifle@1E3A8A*2,rocket,sniper   a seated entry's soldiers in seat order (a leader every four):
//       kind      one of kSupportKindNames (the 17 kinds: 5 Ranger, 5 Wing Diver, 4 Fencer weapons, the X-Morph infantry, the Vehicler, the Rune Blade)
//       @RRGGBB   its primary colour (soldier_color change_color0); @RRGGBB:RRGGBB primary and secondary (change_color1);
//                 X a colour left stock (@X:FFFFFF). No @: the stock look.
//       #R:L      a Fencer's two hands (2026-11-21, docs/plans/feature-npc-weapon-tier.md 2.5): weapon table row ids of any
//                 Fencer hand weapons (npc_tier.h kFencerHands), R in WeaponSet 0 (the template's main weapon), L in
//                 WeaponSet 1 (in place of its AI shield), e.g. pilebanker#715:773; with the planning machine's player's
//                 stars, each one less (npc_tier.h PresetHand). No #: the requester's own pick (npc_tier.h PickHands).
//                 Not a look: no file is generated for it, it travels in the plan unit's weapon words.
//       +PACK     its backpack weapon (npc_pack_table.h kPackWeapons: the WEAPONTABLE name, e.g. +aHandGrenade01,
//                 +pWeapon216), one of its class's; none: no backpack (docs/re/npc-backpack-re.md)
//       *n        n soldiers of that spec (1-12)
//   SupportVehicle_<KEY>=...                            the vehicle's pylons, before the battle (kVehicleKeys):
//       a tank (TANK_CREWED / TANK_DELIVERY): its main gun HE or AP, then the rounds it carries besides, each a pylon:
//           HE,AP:25          the stock 105 mm howitzer's 25 HE and 25 APFSDS beside it (half and half)
//           AP,AP:20,GLM:4    the 90 mm smooth-bore's 30 AP, 20 more, 4 gun-launched missiles
//       a jet (STRIKE, FIGHTER, INTERCEPTOR, MULTIROLE, each guard and _F follow): its pylons, the guns always aboard:
//           MK82:6,MK82:6     all bombs        AAM_M:4,AAM_S:2   all missiles        GUNS   the guns alone
//     Empty or absent: the vehicle as it always came. A malformed value: refused whole, the stock vehicle, the problem named.
// A pylon is STORE:rounds, STORE one of kLoadStores (the stores the plugin already flies and fires: pylib/vcobjects.py
// STORES), rounds one of kRoundCounts. A coloured soldier and a loaded vehicle are generated SGOs whose names say what
// they are (SupportLookFile, VehicleVariantFile): the installer writes them, a peer missing one writes its name to its
// pending list and its installer makes it from the name alone. Online they are shared through each unit's 64-bit
// variant (support_net.h Unit::variant, sent in the unit message's unused `challenge`) and each peer's hello (an
// extension word and a Bloom filter of the files it has, in the hello's unused unit fields): support_protocol.h.
#pragma once
#include "mech_loadout.h"
#include "ground_loadout.h"
#include "npc_pack_table.h"
#include "npc_tier.h"
#include "store_burden.h"
#include "store_table.h"
#include "support_call.h"
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include "i18n.h"   // N_ marks the texts; Say translates them

namespace crew {
struct SupportKindName { SupportWeapon kind; const wchar_t* name; const wchar_t* label; };
// The ini spelling and the editor's label of every kind, SupportWeapon order. The Rangers' names are the ini weapons'
// (support_config.cpp kWeaponNames) so a preset reads like the older weapon keys.
inline constexpr SupportKindName kSupportKindNames[]={
    {SupportWeapon::rifle,L"rifle",N_(L"突击兵·步枪")},{SupportWeapon::flame,L"flame",N_(L"突击兵·火焰")},
    {SupportWeapon::rocket,L"rocket",N_(L"突击兵·火箭")},{SupportWeapon::shotgun,L"shotgun",N_(L"突击兵·霰弹")},
    {SupportWeapon::sniper,L"sniper",N_(L"突击兵·狙击")},
    {SupportWeapon::wingLance,L"lance",N_(L"飞翼潜行兵·长矛")},{SupportWeapon::wingLaser,L"laser",N_(L"飞翼潜行兵·激光")},
    {SupportWeapon::wingMonster,L"monster",N_(L"飞翼潜行兵·狙击")},{SupportWeapon::wingIzuna,L"izuna",N_(L"飞翼潜行兵·雷链")},
    {SupportWeapon::wingThunderBow,L"thunderbow",N_(L"飞翼潜行兵·雷弓")},
    {SupportWeapon::fencerCannon,L"cannon",N_(L"剑兵·重炮")},{SupportWeapon::fencerMiddleCannon,L"midcannon",N_(L"剑兵·中炮")},
    {SupportWeapon::fencerPileBanker,L"pilebanker",N_(L"剑兵·打桩")},{SupportWeapon::fencerShotgun,L"fshotgun",N_(L"剑兵·霰弹")},
    {SupportWeapon::xmInfantry,L"xminfantry",N_(L"X-Morph 步兵")},
    {SupportWeapon::zwVehicler,L"zwvehicler",N_(L"载具手")},{SupportWeapon::zwRuneBlade,L"zwruneblade",N_(L"刻印剑士")},
    {SupportWeapon::airRaider,L"airraider",N_(L"空袭兵")},
};
static_assert(sizeof(kSupportKindNames)/sizeof(kSupportKindNames[0])==static_cast<std::size_t>(kSupportWeaponCount),
              "one name per soldier kind");
constexpr const wchar_t* SupportKindIniName(SupportWeapon kind) noexcept {
    const auto i=static_cast<int>(kind);
    return i>=0 && i<kSupportWeaponCount ? kSupportKindNames[i].name : L"rifle";
}

// A soldier's colours, 0xRRGGBB each; kStockColour keeps the template's. `pack`: its backpack weapon (npc_pack_table.h
// code, 0 none): a soldier generated from its template like its colours (tools/support_loadout.py soldier_file). A crew
// never carries one (CrewColour: colours only).
inline constexpr std::int32_t kStockColour=-1;
struct SupportLook {
    std::int32_t primary=kStockColour,secondary=kStockColour;
    std::uint8_t pack=0;
    constexpr bool Coloured() const noexcept { return primary!=kStockColour || secondary!=kStockColour; }
    constexpr bool On() const noexcept { return Coloured() || pack!=0; }
    constexpr bool operator==(const SupportLook& o) const noexcept {
        return primary==o.primary && secondary==o.secondary && pack==o.pack;
    }
};
// A preset Fencer's two hands (#R:L): weapon table rows of Fencer hand weapons (npc_tier.h HandOf), both or neither
// (-1: the requester's own pick). The interface a preset editor sets (docs/plans/feature-npc-weapon-tier.md 2.5).
struct FencerHands {
    std::int32_t right=-1,left=-1;
    constexpr bool On() const noexcept { return right>=0; }
    constexpr bool operator==(const FencerHands& o) const noexcept { return right==o.right && left==o.left; }
};
// Whether `h` may go on a soldier of `kind`: none, or both hands Fencer hand weapons on a Fencer kind.
constexpr bool HandsFit(const FencerHands& h,SupportWeapon kind) noexcept {
    if(!h.On())return h.left<0;
    return npctier::FencerKind(kind) && npctier::HandOf(h.right) && h.left>=0 && npctier::HandOf(h.left);
}
struct SupportPreset {
    int count=0;   // 0: none (the entry's own load)
    SupportWeapon kind[kSupportLoadoutMost]{};
    SupportLook look[kSupportLoadoutMost]{};
    FencerHands hands[kSupportLoadoutMost]{};
};

namespace loadout_detail {
inline bool Separator(wchar_t c) noexcept { return c==L',' || c==L'，' || c==L';' || c==L'、'; }
inline void Trim(const wchar_t*& a,const wchar_t*& b) noexcept {
    while(a<b && std::iswspace(*a))++a;
    while(b>a && std::iswspace(b[-1]))--b;
}
inline bool Same(const wchar_t* a,const wchar_t* b,const wchar_t* word) noexcept {
    for(;a<b;++a,++word)if(!*word || std::towlower(*a)!=std::towlower(*word))return false;
    return !*word;
}
inline int Hex(wchar_t c) noexcept {
    return c>=L'0' && c<=L'9' ? c-L'0' : c>=L'a' && c<=L'f' ? c-L'a'+10 : c>=L'A' && c<=L'F' ? c-L'A'+10 : -1;
}
// RRGGBB, or X / x (stock). False for anything else.
inline bool Colour(const wchar_t* a,const wchar_t* b,std::int32_t* out) noexcept {
    Trim(a,b);
    if(b-a==1 && (*a==L'X' || *a==L'x')){*out=kStockColour;return true;}
    if(b-a!=6)return false;
    std::int32_t v=0;
    for(;a<b;++a){const int h=Hex(*a);if(h<0)return false;v=v*16+h;}
    *out=v;return true;
}
// A whole number 1..most (no sign, no spaces inside).
inline bool Count(const wchar_t* a,const wchar_t* b,int most,int* out) noexcept {
    Trim(a,b);
    if(a==b || b-a>5)return false;
    int v=0;
    for(;a<b;++a){if(*a<L'0' || *a>L'9')return false;v=v*10+(*a-L'0');}
    if(v<1 || v>most)return false;
    *out=v;return true;
}
inline void Say(wchar_t* why,std::size_t capacity,const wchar_t* text,const wchar_t* a=nullptr,const wchar_t* b=nullptr) noexcept {
    if(!why || !capacity)return;
    text=i18n::Tr(text);
    std::size_t n=0;
    for(;*text && n+1<capacity;++text)why[n++]=*text;
    if(a)for(;a<b && n+1<capacity;++a)why[n++]=*a;
    why[n]=0;
}
inline const wchar_t* Find(const wchar_t* a,const wchar_t* b,wchar_t c) noexcept {
    for(;a<b;++a)if(*a==c)return a;
    return b;
}
// Calls each(a, b) for every non-empty trimmed token; stops (false) at the first each() refusing.
template<class Each> bool Tokens(const wchar_t* text,Each each) noexcept {
    for(const wchar_t* p=text;p && *p;) {
        const wchar_t* end=p;while(*end && !Separator(*end))++end;
        const wchar_t *a=p,*b=end;Trim(a,b);
        if(b>a && !each(a,b))return false;
        p=*end ? end+1 : end;
    }
    return true;
}
}  // namespace loadout_detail

// A weapon table row id: digits only, at most 5.
inline bool RowId(const wchar_t* a,const wchar_t* b,std::int32_t* out) noexcept {
    loadout_detail::Trim(a,b);
    if(a==b || b-a>5)return false;
    std::int32_t v=0;
    for(;a<b;++a){if(*a<L'0' || *a>L'9')return false;v=v*10+(*a-L'0');}
    *out=v;return true;
}
inline bool ParseSupportKind(const wchar_t* a,const wchar_t* b,SupportWeapon* out) noexcept {
    loadout_detail::Trim(a,b);
    for(const auto& k:kSupportKindNames)if(loadout_detail::Same(a,b,k.name)){*out=k.kind;return true;}
    return false;
}
// `text` (one SupportPreset_<KEY> value) into *out. `seatCount`: the entry's (SupportCallSeats; 0 = no seats, so any preset is
// refused). False with *out empty and `why` naming the fault; an empty text is true with count 0.
inline bool ParseSupportPreset(const wchar_t* text,int seatCount,SupportPreset* out,wchar_t* why,std::size_t whyCapacity) noexcept {
    using namespace loadout_detail;
    SupportPreset p{};
    if(why && whyCapacity)why[0]=0;
    bool parsed=Tokens(text,[&](const wchar_t* a,const wchar_t* b) noexcept {
        const wchar_t* star=Find(a,b,L'*');
        const wchar_t* plus=Find(a,star,L'+');
        const wchar_t* hash=Find(a,plus,L'#');
        const wchar_t* at=Find(a,hash,L'@');
        SupportWeapon kind;
        if(!ParseSupportKind(a,at,&kind)){Say(why,whyCapacity,N_(L"未知兵种："),a,at);return false;}
        // A kind whose bodies this install lacks (support_call.h SupportKindInstalled: the X-Morph model pack) is never
        // composed: the value is refused whole, the reason named, like any other fault.
        if(!SupportKindInstalled(kind)){Say(why,whyCapacity,N_(L"该兵种未安装（缺少它的模型文件）："),a,at);return false;}
        SupportLook look;
        if(!SupportKindHasLooks(kind) && (at<hash || plus<star)) {
            Say(why,whyCapacity,N_(L"该兵种没有涂装与背包："),a,star);return false;
        }
        if(at<hash) {
            const wchar_t* colon=Find(at+1,hash,L':');
            if(!Colour(at+1,colon,&look.primary) || (colon<hash && !Colour(colon+1,hash,&look.secondary))) {
                Say(why,whyCapacity,N_(L"颜色应为 @RRGGBB 或 @RRGGBB:RRGGBB（X = 原色）："),at,hash);return false;
            }
        }
        FencerHands hands;
        if(hash<plus) {
            if(!npctier::FencerKind(kind)){Say(why,whyCapacity,N_(L"只有剑兵能指定左右手武器："),hash,plus);return false;}
            const wchar_t* colon=Find(hash+1,plus,L':');
            if(colon==plus || !RowId(hash+1,colon,&hands.right) || !RowId(colon+1,plus,&hands.left)) {
                Say(why,whyCapacity,N_(L"左右手应为 #右手行号:左手行号（武器表行号）："),hash,plus);return false;
            }
            if(!HandsFit(hands,kind)){Say(why,whyCapacity,N_(L"不是剑兵的手持武器（武器表 200-205 类）："),hash,plus);return false;}
        }
        if(plus<star) {
            const wchar_t *pa=plus+1,*pb=star;Trim(pa,pb);
            const PackWeapon* pack=PackNamed(pa,pb);
            if(!pack){Say(why,whyCapacity,N_(L"未知或不支持的背包武器："),pa,pb);return false;}
            if(!PackFits(pack->code,SupportSoldierClass(kind))) {
                Say(why,whyCapacity,SupportSoldierClass(kind)==2 ? N_(L"剑兵没有背包武器：") : N_(L"背包武器与兵种不符："),pa,pb);
                return false;
            }
            look.pack=pack->code;
        }
        int n=1;
        if(star<b && !Count(star+1,b,kSupportLoadoutMost,&n)){Say(why,whyCapacity,N_(L"人数应为 *1 到 *12："),star,b);return false;}
        if(p.count+n>kSupportLoadoutMost){Say(why,whyCapacity,N_(L"超过 12 人"));return false;}
        for(int i=0;i<n;++i){p.kind[p.count]=kind;p.look[p.count]=look;p.hands[p.count]=hands;++p.count;}
        return true;
    });
    if(parsed && p.count>0 && p.count>seatCount) {
        parsed=false;
        if(seatCount<=0)Say(why,whyCapacity,N_(L"该单位没有可编组的座位"));
        else Say(why,whyCapacity,N_(L"人数超过该单位的座位数"));
    }
    if(out)*out=parsed ? p : SupportPreset{};
    return parsed;
}
constexpr SupportLoadout PresetLoadout(const SupportPreset& p) noexcept {
    SupportLoadout l{};
    l.count=p.count>kSupportLoadoutMost ? kSupportLoadoutMost : p.count<0 ? 0 : p.count;
    for(int i=0;i<l.count;++i)l.soldier[i]=p.kind[i];
    return l;
}
// The colours of composed soldier i: the preset's where the load still has the preset's kind in that seat (the player may
// have changed the load on the bar's composition panel: a changed seat comes stock).
constexpr SupportLook PresetLookFor(const SupportPreset& p,const SupportLoadout& load,int i) noexcept {
    return i>=0 && i<p.count && i<load.count && load.soldier[i]==p.kind[i] ? p.look[i] : SupportLook{};
}
// The same for a Fencer's hands (#R:L): none where the seat's kind changed.
constexpr FencerHands PresetHandsFor(const SupportPreset& p,const SupportLoadout& load,int i) noexcept {
    return i>=0 && i<p.count && i<load.count && load.soldier[i]==p.kind[i] ? p.hands[i] : FencerHands{};
}

// --- Crew colours (docs/plans/feature-2026-10-12-room-loadout-menu.md 阶段 5) ---
// Every support unit's real crew (a vehicle's driver and crew, an aircraft's pilot and door gunners, a transport's pilot,
// the mission vehicles' support crews) wears one look, the same generated soldier file a preset's soldier would:
//   SupportCrewColour_<KEY>=RRGGBB[:RRGGBB]   that unit's crew (X a colour left stock; X alone: stock, whatever the default)
//   SupportCrewColour=RRGGBB[:RRGGBB]         every crew without its own key
//   SupportCrewColour_MISSION=...             the mission vehicles' support crews (src/mission_crew_support.cpp)
// Empty or absent: the default (the global one's: stock). A squad's soldiers are not a crew (SupportPreset_ colours them).
struct CrewColour {
    bool set=false;     // false: the default applies
    SupportLook look{};
    constexpr bool operator==(const CrewColour& o) const noexcept { return set==o.set && (!set || look==o.look); }
};
inline constexpr const wchar_t* kCrewMissionKey=L"MISSION";
// The catalog entries that bring no crew (infantry squad/platoon and fire-support strikes without vehicles).
inline constexpr const wchar_t* kCrewlessKeys[]={L"SQUAD",L"PLATOON",L"BARRAGE_ROCKETS",L"BARRAGE_GUIDED",L"BARRAGE_THERMO",L"BARRAGE_CLUSTER",L"BARRAGE_CREEPING",L"BARRAGE_MRSI",L"BARRAGE_HEAVY",L"BARRAGE_CRUISE",L"BARRAGE_BALLISTIC",L"ULTIMATE",L"BLACKHOLE"};
inline bool HasCrew(const wchar_t* key) noexcept {
    if(!key)return false;
    for(const wchar_t* k:kCrewlessKeys)if(!_wcsicmp(k,key))return false;
    return true;
}
// A ground vehicle's crew (support_dispatch.cpp: its driver carries SupportVehicleCrewWeapon); every other crew is an
// aircraft's (SupportAircraftCrewWeapon), the *_AIRDROP entries' too: their crew is the transport helicopter's pilot
// (support_dispatch.cpp, the container delivery: SupportCfg().aircraftCrew), whatever vehicle the container holds.
// The exact keys, never a prefix: tools/support_loadout.py VEHICLE_CREW_KEYS (tests/support_loadout_ini_test.py compares).
inline constexpr const wchar_t* kGroundCrewKeys[]={L"TANK_CREWED",L"TANK_DELIVERY",L"TRANSPORT_CREWED",L"TRANSPORT_DELIVERY",
                                                   L"TRUCK_CREWED",L"TRUCK_DELIVERY"};
inline bool IsGroundCrewKey(const wchar_t* key) noexcept {
    if(!key)return false;
    for(const wchar_t* k:kGroundCrewKeys)if(!_wcsicmp(k,key))return true;
    return false;
}
// One SupportCrewColour value. Empty: true, not set. False: *out not set, `why` says why.
inline bool ParseCrewColour(const wchar_t* text,CrewColour* out,wchar_t* why,std::size_t whyCapacity) noexcept {
    using namespace loadout_detail;
    CrewColour c{};
    if(why && whyCapacity)why[0]=0;
    const wchar_t *a=text ? text : L"",*b=a+std::wcslen(a);Trim(a,b);
    bool parsed=true;
    if(a<b) {
        const wchar_t* colon=Find(a,b,L':');
        c.set=true;
        if(!Colour(a,colon,&c.look.primary) || (colon<b && !Colour(colon+1,b,&c.look.secondary))) {
            parsed=false;Say(why,whyCapacity,N_(L"乘员颜色应为 RRGGBB 或 RRGGBB:RRGGBB（X = 原色）："),a,b);
        }
    }
    if(out)*out=parsed ? c : CrewColour{};
    return parsed;
}
// The look a crew wears: its own key's when set, else the default's.
constexpr SupportLook CrewLookOf(const CrewColour& own,const CrewColour& fallback) noexcept {
    return own.set ? own.look : fallback.set ? fallback.look : SupportLook{};
}

// --- Vehicle pylons ---
// The stores a pylon may carry (pylib/vcobjects.py STORES: the files EDF6VC_<NAME>_<rounds>.SGO the plugin already
// knows, src/stores.inc kStores), a code each (1..15, 0 = none) for the 64-bit variant. `jet` / `tank`: whom it may go on
// (a jet fires its missiles, rockets and bombs itself, src/jet_combat.cpp; a tank's rounds and its gun-launched missile
// ride its main gun's control, src/payload.cpp).
enum class LoadRole : std::uint8_t { air, ground, bomb, rocket, gun };
// What a pylon weighs is not written here: its store's own StoreSpec (StoreSpecOfKind(name): the file
// EDF6VC_<name>_<rounds>.SGO its holder fires) weighed the way the vehicle in flight weighs it (LoadoutMassKg below:
// store_burden.h HolderLoad, its rounds and the pylons they hang on; 2026-11-29, the user: 「算挂架，和载具统一」).
struct LoadStore { std::uint8_t code; const wchar_t* name; const wchar_t* label; LoadRole role; bool jet,tank; };
inline constexpr LoadStore kLoadStores[]={
    {1,L"AAM_S",N_(L"AIM-9X 近程空空导弹"),LoadRole::air,true,false},
    {2,L"AAM_M",N_(L"AIM-120 中程空空导弹"),LoadRole::air,true,false},
    {3,L"AAM_L",N_(L"AIM-54 远程空空导弹"),LoadRole::air,true,false},
    {4,L"AGM",N_(L"AGM-65 空地导弹"),LoadRole::ground,true,false},
    {5,L"AGM_L",N_(L"AGM-114 轻型空地导弹"),LoadRole::ground,true,false},
    {6,L"MK82",N_(L"Mk 82 炸弹"),LoadRole::bomb,true,false},
    {7,L"RKT",N_(L"Hydra 70 火箭巢"),LoadRole::rocket,true,false},
    {8,L"AP",N_(L"APFSDS 穿甲弹"),LoadRole::gun,false,true},
    {9,L"HE",N_(L"HE 榴弹"),LoadRole::gun,false,true},
    {10,L"GLM",N_(L"LAHAT 炮射导弹"),LoadRole::ground,false,true},
};
inline constexpr int kLoadStoreCount=static_cast<int>(sizeof(kLoadStores)/sizeof(kLoadStores[0]));
// The round counts a pylon may hold, a 4-bit code each (the store file is EDF6VC_<NAME>_<count>.SGO).
inline constexpr int kRoundCounts[16]={1,2,3,4,5,6,8,10,12,15,19,20,25,30,38,40};
constexpr int RoundCode(int rounds) noexcept {
    for(int i=0;i<16;++i)if(kRoundCounts[i]==rounds)return i;
    return -1;
}
constexpr const LoadStore* LoadStoreOf(int code) noexcept {
    for(const auto& s:kLoadStores)if(s.code==code)return &s;
    return nullptr;
}
// The store a kLoadStores code hangs (its weapon files EDF6VC_<name>_<rounds>.SGO, src/stores.inc kStores), else nullptr.
constexpr const StoreSpec* LoadSpecOf(int code) noexcept {
    const LoadStore* s=LoadStoreOf(code);
    return s ? StoreSpecOfKind(s->name) : nullptr;
}
// Every pylon store is one the vehicle in flight knows and weighs (stores.cpp SpecOf): a code without its StoreSpec
// would weigh nothing here and something aloft.
constexpr bool EveryLoadStoreHasSpec() noexcept {
    for(const auto& s:kLoadStores)if(!StoreSpecOfKind(s.name))return false;
    return true;
}
static_assert(EveryLoadStoreHasSpec(),"every kLoadStores name is a kStores EDF6VC_<name>_ store");

// The vehicles a support entry brings that take pylons, and what they are made from: the support tank (the stock
// V505_TANK_MISSION, src/support_spawn.h; the plugin builds its holders past the stock one, src/stores.cpp) and the
// plugin's jets (tools/make_jets.py: the guns L / R, the stores, the fuel tank fourth). The helicopters are not offered:
// their NPC pilot fires only the stock holders (src/heli.cpp kStoreHolder), pylons past those would never fire.
// The last five (2026-10-25, the user: "换载具要能换自己召唤的啊，不只是npc的载具"): the jets a player summons
// with a vehicle request (tools/calls.py: the player fighter / strike jet, the requested twins of the fighter, the
// interceptor and the multirole jet), the twin the request brings their base (player_vehicle_logic.h).
// The mech (2026-11-21, docs/plans/feature-2026-11-21-mech-custom.md): a player's mech request, its four weapon slots, frame
// and core (mech_loadout.h) instead of pylons; its base is whichever frame the loadout names.
// The ground vehicles (2026-12-01, docs/plans/feature-2026-12-01-ground-custom.md): a player's tank / AA vehicle / rocket
// vehicle request (ground) or Depth Crawler request (crawler), its hull, four weapon slots and engine (ground_loadout.h),
// the two families apart.
enum class VehicleBody : std::uint8_t { none, tank, strike, fighter, interceptor, multirole,
                                        pfighter, pstrike, rfighter, rinterceptor, rmultirole, mech, ground, crawler };
inline constexpr int kVehicleBodyLast=static_cast<int>(VehicleBody::crawler);
// A body built of parts (no pylons): the mech, the ground vehicle, the crawler.
constexpr bool IsPartsBody(VehicleBody b) noexcept {
    return b==VehicleBody::mech || b==VehicleBody::ground || b==VehicleBody::crawler;
}
constexpr bool IsGroundBody(VehicleBody b) noexcept { return b==VehicleBody::ground || b==VehicleBody::crawler; }
constexpr GroundFamily GroundFamilyOfBody(VehicleBody b) noexcept {
    return b==VehicleBody::crawler ? GroundFamily::crawler : GroundFamily::vehicle;
}
// `most` pylons: a tank's stock gun and 4 (src/payload.h kMostPayload 8 a seat), a jet's 5 (its guns L / R, the fuel tank
// and 5 make 8 holders: src/jet_combat.cpp ReadArms reads at most 8, src/stores.h kMostStores 7 stores).
// `payloadKg`: the most its pylons may weigh (LoadoutMassKg: the stores and the pylons they hang on), 0 = not weighed (2026-10-25, the user: "支援
// 战前配置是合理的改，不是完全随心所欲"; before, five pylons of 40 AIM-54 each, 90 t, were accepted). A jet's is
// kPayloadSharePercent of its clean mass, the mass its flight model weighs the stores against (pylib/vcobjects.py JET_MASSES,
// src/stores.inc kJetMasses: strike 7001 21.6 t, fighter 7002 19.3 t, interceptor 7003 27.2 t, multirole 7004 21.2 t): a real
// multirole fighter's external stores in a combat configuration (an F-16C's twelve Mk 82, 2.8 t, sit well inside the
// fighter's 7.7 t). Every stock loadout fits, its pylons counted (tests/support_loadout_ini_test.py); all bombs, all missiles or guns alone stay
// possible (the user, 2026-10-09: "我飞机可以全带炸弹，或者全带导弹，或者带机炮"). tests/support_loadout_ini_test.py derives
// the four numbers from vcobjects. The tank is not weighed: its rounds and their racks carry no mass in kStores; its limits stay its
// 4 pylons of AP / HE / GLM.
inline constexpr int kPayloadSharePercent=40;   // 40 % of the clean mass
struct VehicleBodyRow { VehicleBody body; const wchar_t* name; const wchar_t* base; int most; bool tank; int payloadKg; };
inline constexpr VehicleBodyRow kVehicleBodies[]={
    {VehicleBody::tank,L"TANK",L"V505_TANK_MISSION.SGO",4,true,0},
    {VehicleBody::strike,L"STRIKE",L"EDF6VC_REALJET_SUPPORT_STRIKE.SGO",5,false,21600*kPayloadSharePercent/100},
    {VehicleBody::fighter,L"FIGHTER",L"EDF6VC_REALJET_SUPPORT_FIGHTER.SGO",5,false,19300*kPayloadSharePercent/100},
    {VehicleBody::interceptor,L"INTERCEPTOR",L"EDF6VC_REALJET_SUPPORT_INTERCEPTOR.SGO",5,false,27200*kPayloadSharePercent/100},
    {VehicleBody::multirole,L"MULTIROLE",L"EDF6VC_REALJET_SUPPORT_MULTIROLE.SGO",5,false,21200*kPayloadSharePercent/100},
    // A player's own (their clean masses: pylib/vcobjects.py JET_MASSES of marks 7201 / 7202 / 7002 / 7003 / 7004).
    {VehicleBody::pfighter,L"PFIGHTER",L"EDF6VC_PJET_FIGHTER.SGO",5,false,19300*kPayloadSharePercent/100},
    {VehicleBody::pstrike,L"PSTRIKE",L"EDF6VC_PJET_STRIKE.SGO",5,false,21600*kPayloadSharePercent/100},
    {VehicleBody::rfighter,L"RFIGHTER",L"EDF6VC_FLY_FIGHTER.SGO",5,false,19300*kPayloadSharePercent/100},
    {VehicleBody::rinterceptor,L"RINTERCEPTOR",L"EDF6VC_FLY_INTERCEPTOR.SGO",5,false,27200*kPayloadSharePercent/100},
    {VehicleBody::rmultirole,L"RMULTIROLE",L"EDF6VC_FLY_MULTIROLE.SGO",5,false,21200*kPayloadSharePercent/100},
    // No pylons (VehicleLoadout::mech): built on the frame the loadout names; the Nix stands for the family here.
    {VehicleBody::mech,L"MECH",L"V504_BEGARUTA.SGO",0,false,0},
    // No pylons (VehicleLoadout::ground): built on the hull the loadout names; the Blacker / the Depth Crawler stand for
    // each family here.
    {VehicleBody::ground,L"GROUND",L"V505_TANK.SGO",0,false,0},
    {VehicleBody::crawler,L"CRAWLER",L"VEHICLE502_GROUNDROBO.SGO",0,false,0},
};
constexpr const VehicleBodyRow* VehicleBodyOf(VehicleBody b) noexcept {
    for(const auto& r:kVehicleBodies)if(r.body==b)return &r;
    return nullptr;
}
// The catalog keys whose vehicle takes a SupportVehicle_<KEY> (support_dispatch.cpp SupportCallKey, airstrike.cpp's calls).
struct VehicleKey { const wchar_t* key; VehicleBody body; };
inline constexpr VehicleKey kVehicleKeys[]={
    {L"TANK_CREWED",VehicleBody::tank},{L"TANK_DELIVERY",VehicleBody::tank},
    {L"STRIKE",VehicleBody::strike},{L"FIGHTER",VehicleBody::fighter},
    {L"INTERCEPTOR",VehicleBody::interceptor},{L"MULTIROLE",VehicleBody::multirole},
    // A player's own summons (kPlayerVehicles): SupportVehicle_OWN_<...>, the same grammar and weight.
    {L"OWN_PFIGHTER",VehicleBody::pfighter},{L"OWN_PSTRIKE",VehicleBody::pstrike},{L"OWN_FIGHTER",VehicleBody::rfighter},
    {L"OWN_INTERCEPTOR",VehicleBody::rinterceptor},{L"OWN_MULTIROLE",VehicleBody::rmultirole},
    {L"OWN_MECH",VehicleBody::mech},
    {L"OWN_GROUND",VehicleBody::ground},{L"OWN_CRAWLER",VehicleBody::crawler},
};
// The vehicles a player summons with a vehicle request and may load before the battle: the key of its
// SupportVehicle_<KEY>, its body, the twin the request's container makes (its CreateObject path's file name: tools/calls.py
// `vehicle`, written by tools/make_jets.py). These entries are independent of the host's support catalog.
// Jets are identified by their dedicated twin. Parts builds use CustomRequestOfPath for
// dispatch; their twin here identifies the default vehicle used to build that family.
struct PlayerVehicle {
    const wchar_t* key;
    VehicleBody body;
    const wchar_t* twin;
    // Preserve indices for the loadout protocol. Only the parts requests are still in the equipment menu.
    constexpr bool Active() const noexcept { return IsPartsBody(body); }
};
inline constexpr PlayerVehicle kPlayerVehicles[]={
    {L"OWN_PFIGHTER",VehicleBody::pfighter,L"EDF6VC_PJET_FIGHTER.SGO"},
    {L"OWN_PSTRIKE",VehicleBody::pstrike,L"EDF6VC_PJET_STRIKE.SGO"},
    {L"OWN_FIGHTER",VehicleBody::rfighter,L"EDF6VC_FLY_FIGHTER.SGO"},
    {L"OWN_INTERCEPTOR",VehicleBody::rinterceptor,L"EDF6VC_FLY_INTERCEPTOR.SGO"},
    {L"OWN_MULTIROLE",VehicleBody::rmultirole,L"EDF6VC_FLY_MULTIROLE.SGO"},
    {L"OWN_MECH",VehicleBody::mech,L"V504_BEGARUTA.SGO"},
    {L"OWN_GROUND",VehicleBody::ground,L"V505_TANK.SGO"},
    {L"OWN_CRAWLER",VehicleBody::crawler,L"VEHICLE502_GROUNDROBO.SGO"},
};
inline constexpr int kPlayerVehicleCount=static_cast<int>(sizeof(kPlayerVehicles)/sizeof(kPlayerVehicles[0]));
// The player vehicle `key` names, or -1.
inline int PlayerVehicleOfKey(const wchar_t* key) noexcept {
    for(int i=0;key && i<kPlayerVehicleCount;++i)if(!_wcsicmp(kPlayerVehicles[i].key,key))return i;
    return -1;
}
inline int PlayerVehicleOfBody(VehicleBody body) noexcept {
    for(int i=0;i<kPlayerVehicleCount;++i)if(kPlayerVehicles[i].body==body)return i;
    return -1;
}
constexpr bool IsPlayerBody(VehicleBody b) noexcept {
    return b==VehicleBody::pfighter || b==VehicleBody::pstrike || b==VehicleBody::rfighter || b==VehicleBody::rinterceptor ||
           b==VehicleBody::rmultirole || IsPartsBody(b);
}
inline VehicleBody VehicleBodyOfKey(const wchar_t* key) noexcept {
    if(!key)return VehicleBody::none;
    for(const auto& k:kVehicleKeys)if(!_wcsicmp(k.key,key))return k.body;
    return VehicleBody::none;
}

inline constexpr int kPylonsMost=7;
struct VehicleLoadout {
    VehicleBody body=VehicleBody::none;   // none: no loadout (the vehicle as it always came)
    bool apGun=false;                     // a tank's main gun: the 90 mm smooth-bore (AP) rather than the howitzer (HE)
    int count=0;                          // pylons
    std::uint8_t store[kPylonsMost]{};    // kLoadStores code
    std::uint8_t rounds[kPylonsMost]{};   // kRoundCounts code
    MechLoadout mech{};                   // a mech's (body mech: count 1, no pylons)
    GroundLoadout ground{};               // a ground vehicle's / crawler's (body ground / crawler: count 1, no pylons)
    constexpr bool On() const noexcept { return body!=VehicleBody::none; }
};
// What `l`'s pylons weigh (kg), loaded as the battle starts: each pylon's holder of its rounds weighed exactly as the
// vehicle in flight weighs it (store_burden.h HolderLoad, which stores.cpp BurdenOver sums over the holders it reads):
// its rounds and the ceil(rounds / perPylon) rails, racks or pods they hang on (test hub #39; 2026-11-29, the user:
// 「算挂架，和载具统一」). The menu's weight, the budget's check, a peer's variant's check and the jet's own weight at
// take-off are this one number.
constexpr int LoadoutMassKg(const VehicleLoadout& l) noexcept {
    float kg=0.0f;
    for(int i=0;i<l.count && i<kPylonsMost;++i)
        if(const StoreSpec* s=LoadSpecOf(l.store[i])) {
            const std::int32_t rounds=kRoundCounts[l.rounds[i]&0xF];
            kg+=burden::HolderLoad(*s,rounds,rounds).kg;
        }
    return static_cast<int>(kg+0.5f);
}
// The most `body`'s pylons may weigh (kg); 0: not weighed (the tank).
constexpr int PayloadBudgetKg(VehicleBody body) noexcept {
    const VehicleBodyRow* row=VehicleBodyOf(body);
    return row ? row->payloadKg : 0;
}
// Whether `l` is within its body's budget (a body not weighed: always).
constexpr bool WithinPayload(const VehicleLoadout& l) noexcept {
    const int budget=PayloadBudgetKg(l.body);
    return budget<=0 || LoadoutMassKg(l)<=budget;
}
// `text` (one SupportVehicle_<KEY> value) for `body`. Empty: true, no loadout. False: *out none, `why` says why.
// The mech's value (mech_loadout.h): request, frame, right arm, left arm, right shoulder, left shoulder, core; - empty
// (the frame / core: the request's own). Empty: true, no loadout. False: *out none, `why` says why.
inline bool ParseMechLoadout(const wchar_t* text,VehicleLoadout* out,wchar_t* why,std::size_t whyCapacity) noexcept {
    using namespace loadout_detail;
    static constexpr const wchar_t* kSlotFault[kMechSlots]={N_(L"右臂装不了："),N_(L"左臂装不了："),N_(L"右肩装不了："),N_(L"左肩装不了：")};
    if(why && whyCapacity)why[0]=0;
    MechLoadout m;
    int tokens=0;
    bool parsed=Tokens(text,[&](const wchar_t* a,const wchar_t* b) noexcept {
        const int at=tokens++;
        if(at>=kMechFields)return true;   // counted: refused below
        const bool none=b-a==1 && *a==L'-';
        if(at==0) {
            if(none){Say(why,whyCapacity,N_(L"机甲的第一项是底座请求"));return false;}
            m.request=MechIndexOf(kMechRequests,a,b);
            if(m.request<0){Say(why,whyCapacity,N_(L"未知的机甲请求："),a,b);return false;}
        } else if(at==1) {
            if(!none && (m.frame=MechIndexOf(kMechFrames,a,b))<0){Say(why,whyCapacity,N_(L"未知的机体："),a,b);return false;}
        } else if(at==kMechFields-1) {
            if(!none && (m.core=MechIndexOf(kMechCores,a,b))<0){Say(why,whyCapacity,N_(L"未知的核心："),a,b);return false;}
            if(m.core>=0 && !MechCoreAllowed(m.core,m.request)){Say(why,whyCapacity,N_(L"核心等级高于底座请求："),a,b);return false;}
        } else if(!none) {
            const int slot=at-2,w=MechIndexOf(kMechWeapons,a,b);
            if(w<0){Say(why,whyCapacity,N_(L"未知的机甲武器："),a,b);return false;}
            if(!MechWeaponFits(w,slot)){Say(why,whyCapacity,kSlotFault[slot],a,b);return false;}
            if(!MechWeaponAllowed(w,slot,m.request)){Say(why,whyCapacity,N_(L"武器等级高于底座请求："),a,b);return false;}
            m.weapon[slot]=w;
        }
        return true;
    });
    if(parsed && tokens && tokens!=kMechFields) {
        parsed=false;Say(why,whyCapacity,N_(L"机甲写成 底座请求,机体,右臂,左臂,右肩,左肩,核心（7 项，空槽写 -）"));
    }
    if(parsed && tokens && MechCheck(m)==MechFault::noWeapon){parsed=false;Say(why,whyCapacity,N_(L"至少装一件武器"));}
    VehicleLoadout l{};
    if(parsed && tokens){l.body=VehicleBody::mech;l.count=1;l.mech=m;}
    if(out)*out=parsed ? l : VehicleLoadout{};
    return parsed;
}
// The value of a mech loadout (what ParseMechLoadout reads back), 0 when it is none or does not fit.
inline std::size_t FormatMechLoadout(const MechLoadout& m,wchar_t* out,std::size_t capacity) noexcept {
    if(!out || !capacity || !MechValid(m)){if(out && capacity)out[0]=0;return 0;}
    const auto token=[](const wchar_t* t) noexcept { return t ? t : L"-"; };
    const int n=std::swprintf(out,capacity,L"%ls,%ls,%ls,%ls,%ls,%ls,%ls",kMechRequests[m.request].token,
                              token(m.frame>=0 ? kMechFrames[m.frame].token : nullptr),
                              token(m.weapon[0]>=0 ? kMechWeapons[m.weapon[0]].token : nullptr),
                              token(m.weapon[1]>=0 ? kMechWeapons[m.weapon[1]].token : nullptr),
                              token(m.weapon[2]>=0 ? kMechWeapons[m.weapon[2]].token : nullptr),
                              token(m.weapon[3]>=0 ? kMechWeapons[m.weapon[3]].token : nullptr),
                              token(m.core>=0 ? kMechCores[m.core].token : nullptr));
    if(n<=0 || static_cast<std::size_t>(n)>=capacity){out[0]=0;return 0;}
    return static_cast<std::size_t>(n);
}
// The ground vehicle's / crawler's value (ground_loadout.h): request, hull, four slots, engine; - as it comes. Empty: true,
// no loadout. False: *out none, `why` says why.
inline bool ParseGroundLoadout(const wchar_t* text,VehicleBody body,VehicleLoadout* out,wchar_t* why,std::size_t whyCapacity) noexcept {
    using namespace loadout_detail;
    if(why && whyCapacity)why[0]=0;
    const GroundFamily family=GroundFamilyOfBody(body);
    GroundLoadout g;
    int tokens=0;
    bool parsed=Tokens(text,[&](const wchar_t* a,const wchar_t* b) noexcept {
        const int at=tokens++;
        if(at>=kGroundFields)return true;   // counted: refused below
        const bool none=b-a==1 && *a==L'-';
        if(at==0) {
            if(none){Say(why,whyCapacity,N_(L"第一项是底座请求"));return false;}
            g.request=GroundIndexOf(kGroundRequests,a,b);
            if(g.request<0){Say(why,whyCapacity,N_(L"未知的载具请求："),a,b);return false;}
            if(GroundFamilyOfRequest(g.request)!=family){Say(why,whyCapacity,N_(L"请求不是这一类载具的："),a,b);return false;}
        } else if(at==1) {
            if(none)return true;
            g.hull=GroundIndexOf(kGroundHulls,a,b);
            if(g.hull<0){Say(why,whyCapacity,N_(L"未知的车体："),a,b);return false;}
            if(kGroundHulls[g.hull].family!=family){Say(why,whyCapacity,N_(L"车体不是这一类载具的："),a,b);return false;}
            if(!GroundHullAllowed(g.hull,g.request)){Say(why,whyCapacity,N_(L"车体等级高于底座请求："),a,b);return false;}
        } else if(at==kGroundFields-1) {
            if(none)return true;
            g.engine=GroundIndexOf(kGroundEngines,a,b);
            if(g.engine<0){Say(why,whyCapacity,N_(L"未知的引擎："),a,b);return false;}
            if(kGroundEngines[g.engine].family!=family){Say(why,whyCapacity,N_(L"引擎不是这一类载具的："),a,b);return false;}
            if(!GroundEngineAllowed(g.engine,g.request)){Say(why,whyCapacity,N_(L"引擎等级高于底座请求："),a,b);return false;}
        } else if(!none) {
            static constexpr const wchar_t* kSlotFault[kGroundSlots]={N_(L"第 1 槽装不了："),N_(L"第 2 槽装不了："),N_(L"第 3 槽装不了："),N_(L"第 4 槽装不了：")};
            const int slot=at-2,w=GroundIndexOf(kGroundWeapons,a,b),h=GroundHullOf(g);
            if(w<0){Say(why,whyCapacity,N_(L"未知的载具武器："),a,b);return false;}
            if(!GroundWeaponFits(w,slot,h)){Say(why,whyCapacity,kSlotFault[slot],a,b);return false;}
            if(!GroundWeaponAllowed(w,slot,h,g.request)){Say(why,whyCapacity,N_(L"武器等级高于底座请求："),a,b);return false;}
            g.weapon[slot]=w;
        }
        return true;
    });
    if(parsed && tokens && tokens!=kGroundFields) {
        parsed=false;Say(why,whyCapacity,N_(L"写成 底座请求,车体,槽1,槽2,槽3,槽4,引擎（7 项，原样写 -）"));
    }
    VehicleLoadout l{};
    if(parsed && tokens){l.body=body;l.count=1;l.ground=g;}
    if(out)*out=parsed ? l : VehicleLoadout{};
    return parsed;
}
// The value of a ground loadout (what ParseGroundLoadout reads back), 0 when it is none or not valid for `family`.
inline std::size_t FormatGroundLoadout(const GroundLoadout& g,GroundFamily family,wchar_t* out,std::size_t capacity) noexcept {
    if(!out || !capacity || !GroundValid(g,family)){if(out && capacity)out[0]=0;return 0;}
    const auto token=[](const wchar_t* t) noexcept { return t ? t : L"-"; };
    const auto weapon=[&](int i) noexcept { return token(g.weapon[i]>=0 ? kGroundWeapons[g.weapon[i]].token : nullptr); };
    const int n=std::swprintf(out,capacity,L"%ls,%ls,%ls,%ls,%ls,%ls,%ls",kGroundRequests[g.request].token,
                              token(g.hull>=0 ? kGroundHulls[g.hull].token : nullptr),weapon(0),weapon(1),weapon(2),weapon(3),
                              token(g.engine>=0 ? kGroundEngines[g.engine].token : nullptr));
    if(n<=0 || static_cast<std::size_t>(n)>=capacity){out[0]=0;return 0;}
    return static_cast<std::size_t>(n);
}
inline bool ParseVehicleLoadout(const wchar_t* text,VehicleBody body,VehicleLoadout* out,wchar_t* why,std::size_t whyCapacity) noexcept {
    using namespace loadout_detail;
    if(body==VehicleBody::mech)return ParseMechLoadout(text,out,why,whyCapacity);
    if(IsGroundBody(body))return ParseGroundLoadout(text,body,out,why,whyCapacity);
    VehicleLoadout l{};
    if(why && whyCapacity)why[0]=0;
    const VehicleBodyRow* row=VehicleBodyOf(body);
    int tokens=0;bool guns=false,gun=false;
    bool parsed=Tokens(text,[&](const wchar_t* a,const wchar_t* b) noexcept {
        ++tokens;
        if(!row){Say(why,whyCapacity,N_(L"该单位没有可配置的挂点"));return false;}
        if(guns){Say(why,whyCapacity,N_(L"GUNS 表示只带机炮，不能再写挂载"));return false;}
        if(!row->tank && Same(a,b,L"GUNS")){guns=true;return true;}
        if(row->tank && tokens==1) {
            if(Same(a,b,L"HE") || Same(a,b,L"AP")){gun=true;l.apGun=Same(a,b,L"AP");return true;}
            Say(why,whyCapacity,N_(L"坦克的第一项是主炮 HE 或 AP："),a,b);return false;
        }
        const wchar_t* colon=Find(a,b,L':');
        const wchar_t *na=a,*nb=colon;Trim(na,nb);
        const LoadStore* store=nullptr;
        for(const auto& s:kLoadStores)if(Same(na,nb,s.name))store=&s;
        if(!store || !(row->tank ? store->tank : store->jet)) {
            Say(why,whyCapacity,row->tank ? N_(L"坦克可挂：AP / HE / GLM，不能挂：") : N_(L"飞机可挂：AAM_S / AAM_M / AAM_L / AGM / AGM_L / MK82 / RKT，不能挂："),na,nb);
            return false;
        }
        int n=0;
        if(colon>=b || !Count(colon+1,b,99,&n) || RoundCode(n)<0) {
            Say(why,whyCapacity,N_(L"挂点写成 名称:数量，数量可选 1 2 3 4 5 6 8 10 12 15 19 20 25 30 38 40："),a,b);return false;
        }
        if(l.count>=row->most){Say(why,whyCapacity,row->tank ? N_(L"坦克最多 4 个挂点") : N_(L"飞机最多 5 个挂点"));return false;}
        l.store[l.count]=store->code;l.rounds[l.count]=static_cast<std::uint8_t>(RoundCode(n));++l.count;
        return true;
    });
    if(parsed && tokens && row && row->tank && !gun){parsed=false;Say(why,whyCapacity,N_(L"坦克的第一项是主炮 HE 或 AP"));}
    if(parsed && tokens)l.body=body;
    if(parsed && tokens && !WithinPayload(l)) {
        parsed=false;
        if(why && whyCapacity)std::swprintf(why,whyCapacity,EDF_TR(L"挂载共重 %d kg，超过该机可挂的 %d kg"),LoadoutMassKg(l),PayloadBudgetKg(body));
    }
    if(out)*out=parsed ? l : VehicleLoadout{};
    return parsed;
}

// --- What an unset SupportVehicle_<KEY> (absent or empty) means ---
// Each body's default loadout. `base`: the body's own file already carries exactly it (the jets: pylib/vcobjects.py _FIGHTER /
// _INTERCEPTOR / _MULTIROLE / _STRIKE), so an unset key needs no variant file. The others are made like any loadout: the
// tank's is the stock Blacker's own ammunition mix (tools/make_stock_stores.py _MBT); a parts body's is the request named,
// as it comes, the first of its family every player has. tools/support_loadout.py DEFAULTS is the same table
// (tests/support_loadout_ini_test.py). A player who wants nothing hung says so (GUNS, HE): that is never the default.
struct VehicleDefault { VehicleBody body; const wchar_t* value; bool base; };
inline constexpr VehicleDefault kVehicleDefaults[]={
    {VehicleBody::tank,L"HE,AP:20,GLM:4",false},
    {VehicleBody::strike,L"AGM:6,RKT:38,MK82:6,AAM_S:2",true},
    {VehicleBody::fighter,L"AAM_M:4,AAM_S:2",true},
    {VehicleBody::interceptor,L"AAM_L:4,AAM_M:2,AAM_S:2",true},
    {VehicleBody::multirole,L"AAM_M:2,AAM_S:2,AGM:2,RKT:19,MK82:4",true},
    {VehicleBody::pfighter,L"AAM_M:4,AAM_S:2",true},
    {VehicleBody::pstrike,L"AGM:6,RKT:38,MK82:6,AAM_S:2",true},
    {VehicleBody::rfighter,L"AAM_M:4,AAM_S:2",true},
    {VehicleBody::rinterceptor,L"AAM_L:4,AAM_M:2,AAM_S:2",true},
    {VehicleBody::rmultirole,L"AAM_M:2,AAM_S:2,AGM:2,RKT:19,MK82:4",true},
    {VehicleBody::mech,L"EWEAPON356",false},        // Powered Exoskeleton Nix A
    {VehicleBody::ground,L"EWEAPON418",false},      // Blacker E1
    {VehicleBody::crawler,L"GROUNDROBO01",false},   // Depth Crawler I
};
constexpr const VehicleDefault* DefaultOf(VehicleBody body) noexcept {
    for(const auto& d:kVehicleDefaults)if(d.body==body)return &d;
    return nullptr;
}
inline VehicleLoadout DefaultVehicleLoadout(VehicleBody body) noexcept {
    VehicleLoadout l{};
    const VehicleDefault* d=DefaultOf(body);
    if(!d)return l;
    const wchar_t* const end=d->value+std::wcslen(d->value);
    if(body==VehicleBody::mech){l.body=body;l.count=1;l.mech=MechStock(MechIndexOf(kMechRequests,d->value,end));}
    else if(IsGroundBody(body)){l.body=body;l.count=1;l.ground=GroundStock(GroundIndexOf(kGroundRequests,d->value,end));}
    else ParseVehicleLoadout(d->value,body,&l,nullptr,0);
    return l;
}
// A SupportVehicle_<KEY> as a mission uses it: unset, the default, as no loadout where the body's own file is it.
inline bool ParseVehicleSetting(const wchar_t* text,VehicleBody body,VehicleLoadout* out,wchar_t* why,std::size_t whyCapacity) noexcept {
    if(!ParseVehicleLoadout(text,body,out,why,whyCapacity))return false;
    const VehicleDefault* d=out->On() ? nullptr : DefaultOf(body);
    if(d && !d->base)*out=DefaultVehicleLoadout(body);
    return true;
}

// --- The 64-bit variant of a plan unit (support_net.h Unit::variant) ---
// Bit 63: applied (the unit is made from the variant's file; clear: the host only tells what it wanted, the unit is
// stock, a peer without the file writes it to its pending list). Bit 62: a vehicle loadout (else a soldier look).
// A look: bit 0 primary set, bit 1 secondary set, bits 2-25 primary, 26-49 secondary, 50-57 the backpack weapon
// (npc_pack_table.h code). A loadout: bits 0-2 pylons,
// bit 3 the tank's AP gun, bits 4-59 a pylon a byte (store code, then the round code in the high nibble).
// A mech loadout (body mech): bits 62 and 61, bits 0-37 mech_loadout.h MechVariantBits. A ground vehicle's / crawler's
// (body ground / crawler, the body telling the family): bits 62 and 60, bits 0-40 ground_loadout.h GroundVariantBits.
inline constexpr std::uint64_t kVariantApplied=1ull<<63,kVariantVehicle=1ull<<62,kVariantMech=1ull<<61,kVariantGround=1ull<<60;
constexpr std::uint64_t LookVariant(const SupportLook& l) noexcept {
    if(!l.On())return 0;
    std::uint64_t v=0;
    if(l.primary!=kStockColour)v|=1ull|(static_cast<std::uint64_t>(l.primary&0xFFFFFF)<<2);
    if(l.secondary!=kStockColour)v|=2ull|(static_cast<std::uint64_t>(l.secondary&0xFFFFFF)<<26);
    if(l.pack)v|=static_cast<std::uint64_t>(l.pack)<<50;
    return v;
}
constexpr bool LookOfVariant(std::uint64_t v,SupportLook* out) noexcept {
    const std::uint64_t bits=v&~kVariantApplied;
    if(!bits || (bits&kVariantVehicle) || (bits>>58))return false;
    SupportLook l;
    l.pack=static_cast<std::uint8_t>((bits>>50)&0xFFu);
    if(l.pack && !PackOf(l.pack))return false;
    if(bits&1ull)l.primary=static_cast<std::int32_t>((bits>>2)&0xFFFFFF);
    else if((bits>>2)&0xFFFFFF)return false;
    if(bits&2ull)l.secondary=static_cast<std::int32_t>((bits>>26)&0xFFFFFF);
    else if((bits>>26)&0xFFFFFF)return false;
    if(!l.On())return false;
    if(out)*out=l;
    return true;
}
constexpr std::uint64_t LoadoutVariant(const VehicleLoadout& l) noexcept {
    if(l.body==VehicleBody::mech)return MechValid(l.mech) ? kVariantVehicle|kVariantMech|MechVariantBits(l.mech) : 0;
    if(IsGroundBody(l.body))
        return GroundValid(l.ground,GroundFamilyOfBody(l.body)) ? kVariantVehicle|kVariantGround|GroundVariantBits(l.ground) : 0;
    if(!l.On() || l.count<0 || l.count>kPylonsMost)return 0;
    std::uint64_t v=kVariantVehicle|static_cast<std::uint64_t>(l.count)|(l.apGun ? 8ull : 0ull);
    for(int i=0;i<l.count;++i)
        v|=static_cast<std::uint64_t>((l.store[i]&0xF)|((l.rounds[i]&0xF)<<4))<<(4+8*i);
    return v;
}
// Back into a loadout for `body` (whatever a peer sent: every field checked as the parser would).
inline bool LoadoutOfVariant(std::uint64_t v,VehicleBody body,VehicleLoadout* out) noexcept {
    const std::uint64_t bits=v&~kVariantApplied;
    const VehicleBodyRow* row=VehicleBodyOf(body);
    if(body==VehicleBody::mech) {
        VehicleLoadout l{};
        if((bits&(kVariantVehicle|kVariantMech))!=(kVariantVehicle|kVariantMech) ||
           !MechOfVariantBits(bits&~(kVariantVehicle|kVariantMech),&l.mech))return false;
        l.body=body;l.count=1;
        if(out)*out=l;
        return true;
    }
    if(IsGroundBody(body)) {
        VehicleLoadout l{};
        if((bits&(kVariantVehicle|kVariantMech|kVariantGround))!=(kVariantVehicle|kVariantGround) ||
           !GroundOfVariantBits(bits&~(kVariantVehicle|kVariantGround),GroundFamilyOfBody(body),&l.ground))return false;
        l.body=body;l.count=1;
        if(out)*out=l;
        return true;
    }
    if(!row || !(bits&kVariantVehicle) || ((bits>>60)&3u))return false;
    VehicleLoadout l{};l.body=body;l.count=static_cast<int>(bits&7u);l.apGun=(bits&8u)!=0;
    if(l.count>row->most || (l.apGun && !row->tank))return false;
    for(int i=0;i<kPylonsMost;++i) {
        const auto byte=static_cast<std::uint8_t>((bits>>(4+8*i))&0xFFu);
        if(i>=l.count){if(byte)return false;continue;}
        const LoadStore* s=LoadStoreOf(byte&0xF);
        if(!s || !(row->tank ? s->tank : s->jet))return false;
        l.store[i]=byte&0xF;l.rounds[i]=byte>>4;
    }
    if(!WithinPayload(l))return false;   // a peer's / a host list's loadout over its body's weight: not a loadout
    if(out)*out=l;
    return true;
}

// --- Generated files (tools/support_loadout.py writes them, from the name alone; the plugin derives the same names) ---
namespace loadout_detail {
struct Name {
    wchar_t buf[96];std::size_t n=0;
    void Put(wchar_t c) noexcept {if(n+1<sizeof(buf)/sizeof(buf[0]))buf[n++]=c;}
    void Puts(const wchar_t* s) noexcept {for(;*s;++s)Put(*s);}
    void HexOf(std::uint64_t v,int digits) noexcept {for(int s=(digits-1)*4;s>=0;s-=4)Put(L"0123456789ABCDEF"[(v>>s)&0xF]);}
    std::size_t Out(wchar_t* out,std::size_t capacity,bool path) noexcept {
        buf[n]=0;
        const wchar_t* prefix=path ? L"app:/object/" : L"";
        const std::size_t total=std::wcslen(prefix)+n;
        if(!out || !capacity)return 0;
        if(total+1>capacity){out[0]=0;return 0;}
        std::size_t o=0;
        for(const wchar_t* s=prefix;*s;++s)out[o++]=*s;
        for(std::size_t i=0;i<n;++i)out[o++]=path ? static_cast<wchar_t>(std::towlower(buf[i])) : buf[i];
        out[o]=0;
        return o;
    }
};
}  // namespace loadout_detail
// EDF6VC_NPC_<KIND>[_L]_<PRIMARY|X>_<SECONDARY|X>[_<PACK>].SGO, e.g. EDF6VC_NPC_RIFLE_L_1E3A8A_X.SGO: the stock template
// of that kind (its _LEADER for a leader) with its soldier_color entries recoloured; with a backpack weapon its upper-case
// WEAPONTABLE name last (EDF6VC_NPC_RIFLE_X_X_AHANDGRENADE01.SGO): the template carrying that weapon in a sub weapon slot.
// `path`: the CreateObject spelling instead (app:/object/<lower case>). Returns the length, 0 when it does not fit or
// the pack is not one of the kind's class (npc_pack_table.h PackFits).
inline std::size_t SupportLookFile(SupportWeapon kind,bool leader,const SupportLook& look,wchar_t* out,std::size_t capacity,
                                   bool path=false) noexcept {
    if(!SupportKindHasLooks(kind) || !PackFits(look.pack,SupportSoldierClass(kind))){if(out && capacity)out[0]=0;return 0;}
    loadout_detail::Name n;
    const auto colour=[&](std::int32_t v) noexcept {if(v==kStockColour)n.Put(L'X');else n.HexOf(static_cast<std::uint64_t>(v),6);};
    n.Puts(L"EDF6VC_NPC_");
    for(const wchar_t* s=SupportKindIniName(kind);*s;++s)n.Put(static_cast<wchar_t>(std::towupper(*s)));
    if(leader)n.Puts(L"_L");
    n.Put(L'_');colour(look.primary);n.Put(L'_');colour(look.secondary);
    if(const PackWeapon* pack=look.pack ? PackOf(look.pack) : nullptr) {
        n.Put(L'_');
        for(const wchar_t* s=pack->sgo;*s;++s)n.Put(static_cast<wchar_t>(std::towupper(*s)));
    }
    n.Puts(L".SGO");
    return n.Out(out,capacity,path);
}
// Every file a preset can ask for: its full look and, when a backpack accompanies colours, the colours alone for an
// older peer. Both room pre-sync and mission preload use this enumeration, including after pending is cleared.
template<class Each>
inline int ForEachPresetVariant(const SupportPreset& preset,Each&& each) noexcept {
    int count=0;
    for(int i=0;i<preset.count && i<kSupportLoadoutMost;++i) {
        const auto give=[&](const SupportLook& look) noexcept {
            wchar_t file[96];
            if(look.On() && SupportLookFile(preset.kind[i],i%4==0,look,file,96)){each(file);++count;}
        };
        const SupportLook& full=preset.look[i];
        give(full);
        if(full.pack && full.Coloured()){SupportLook compatible=full;compatible.pack=0;give(compatible);}
    }
    return count;
}
// EDF6VC_LO_<BODY>_<the variant in 16 hex digits, applied bit clear>.SGO: the body's base SGO with these pylons.
inline std::size_t VehicleVariantFile(const VehicleLoadout& l,wchar_t* out,std::size_t capacity,bool path=false) noexcept {
    const VehicleBodyRow* row=VehicleBodyOf(l.body);
    const std::uint64_t v=LoadoutVariant(l);
    if(!row || !v){if(out && capacity)out[0]=0;return 0;}
    loadout_detail::Name n;
    n.Puts(L"EDF6VC_LO_");n.Puts(row->name);n.Put(L'_');n.HexOf(v,16);n.Puts(L".SGO");
    return n.Out(out,capacity,path);
}

// --- Which variant files a peer has (its hello's Bloom filter: 256 bits, three probes) ---
// FNV-1a 64 of the file name, upper case (the plugin and the installer write upper-case names; Windows matches either).
inline std::uint64_t VariantHash(const wchar_t* file) noexcept {
    std::uint64_t h=1469598103934665603ull;
    for(;file && *file;++file) {
        const auto c=static_cast<std::uint32_t>(std::towupper(*file));
        h^=c&0xFFu;h*=1099511628211ull;h^=(c>>8)&0xFFu;h*=1099511628211ull;
    }
    return h;
}
inline constexpr std::size_t kVariantBloomBytes=32;
inline void BloomAdd(unsigned char* bloom,std::uint64_t hash) noexcept {
    for(int k=0;k<3;++k){const auto bit=(hash>>(k*8))&0xFFu;bloom[bit>>3]|=static_cast<unsigned char>(1u<<(bit&7u));}
}
inline bool BloomHas(const unsigned char* bloom,std::uint64_t hash) noexcept {
    for(int k=0;k<3;++k){const auto bit=(hash>>(k*8))&0xFFu;if(!(bloom[bit>>3]&(1u<<(bit&7u))))return false;}
    return true;
}
}  // namespace crew
