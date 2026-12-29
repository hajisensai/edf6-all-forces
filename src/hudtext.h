// The HUD's words in each language (docs/re/hud-re.md §11): every text the plugin's own HUD shows is a key of
// src/hudtext.inc with its English, Simplified Chinese, Traditional Chinese and Japanese, and the code asks for it by
// key (Tr). The language is the one of src/i18n_lang.h (one for every text of the plugin, docs/notes/i18n.md): the game's own
// text language (Option_Language: the value EDF.dll keeps at EDF+0x20B2B30, hud.cpp GameTextLanguage) unless the ini's
// Language names one. These tables have four columns (Lang); a language without a column of its own reads its fallback
// chain's (i18n::Column). New texts go through src/i18n.h EDF_TR() instead of new keys here.
//
// A text is a printf format: every language's must take the same arguments in the same order as the English one
// (tools/hudtext_check.cpp checks it, and that no language is missing a text). The words the HUD gets at run time as
// identifiers (a jet's role, a round's class label, a carrier part's name: logged in English) go through Word, which
// gives the language's word for an identifier the table knows and nullptr for one it does not (shown as it is).
//
// What is translated: states, warnings, prompts, panel and legend labels, the instruments' names. What is not:
// weapon and ammunition designations (AIM-9X, Mk 82, Hydra 70), vehicle class names, key and button names (the
// keyboard's, as Windows names them; the pad's LB / RT / A ...), units (m, km, km/h, s, %) and the g symbol (G).
#pragma once
#include <cstring>
#include <cwchar>
#include "i18n_lang.h"

namespace hudtext {

// A column of the four-column tables (i18n::Column): en, zh-CN, zh-TW, ja.
enum class Lang : int { en, zhCN, zhTW, ja };
constexpr int kLangs=4;
static_assert(kLangs==i18n::kColumns,"hudtext's columns are i18n's");

enum class Tx : int {
#define HUDTEXT(key,en,zhCN,zhTW,ja) key,
#include "hudtext.inc"
#undef HUDTEXT
    count
};
constexpr int kTexts=static_cast<int>(Tx::count);

struct Entry { const char* key; const wchar_t* text[kLangs]; };
inline constexpr Entry kTable[kTexts]={
#define HUDTEXT(key,en,zhCN,zhTW,ja) {#key,{en,zhCN,zhTW,ja}},
#include "hudtext.inc"
#undef HUDTEXT
};

// The column a language (i18n_lang.h index) reads.
inline Lang ColumnOf(int lang) noexcept { return static_cast<Lang>(i18n::Column(lang)); }
// The column of the language in use now (i18n::InUse; read by any thread). Use(column) makes the language whose own
// column it is the one in use (for every text: i18n::Use).
inline void Use(Lang l) noexcept { i18n::Use(i18n::OfColumn(static_cast<int>(l))); }
inline Lang InUse() noexcept { return ColumnOf(i18n::InUse()); }

inline const wchar_t* Tr(Tx k,Lang l) noexcept {
    const int i=static_cast<int>(k),n=static_cast<int>(l);
    if(i<0 || i>=kTexts)return L"";
    const wchar_t* t=n>=0 && n<kLangs ? kTable[i].text[n] : nullptr;
    return t ? t : kTable[i].text[0];
}
inline const wchar_t* Tr(Tx k) noexcept { return Tr(k,InUse()); }

// The run-time identifiers the HUD shows (see the top) and their texts.
struct WordEntry { const char* id; Tx text; };
inline constexpr WordEntry kWords[]={
    // a round's class (rounds.cpp kClasses, vhud.cpp ArmOf)
    {"GUN",Tx::wordGun},{"CANNON",Tx::wordCannon},{"MSL",Tx::wordMissile},{"RKT",Tx::wordRocket},{"GREN",Tx::wordGrenade},
    {"LASER",Tx::wordLaser},{"HLASER",Tx::wordHomingLaser},{"BEAM",Tx::wordBeam},{"MASER",Tx::wordMaser},{"FLAME",Tx::wordFlame},{"ACID",Tx::wordAcid},
    {"NAPALM",Tx::wordNapalm},{"WPN",Tx::wordWeapon},{"ROCKETS",Tx::wordRocketPods},{"FLAK",Tx::wordFlak},
    // a plugin unit's kind (jet_internal.h kKinds, hud.cpp HudSee, ground.cpp, heli.cpp kHeliTypes)
    {"strike",Tx::kindStrike},{"fighter",Tx::kindFighter},{"interceptor",Tx::kindInterceptor},{"multirole",Tx::kindMultirole},
    {"carrier",Tx::kindCarrier},{"drone",Tx::kindDrone},{"blast",Tx::kindBlast},{"doll",Tx::kindDoll},{"gunship",Tx::kindGunship},
    {"primer",Tx::kindPrimer},{"centipede",Tx::kindCentipede},{"dragonfly",Tx::kindDragonfly},{"hawkmoth",Tx::kindHawkmoth},{"emperor",Tx::kindEmperor},{"butterfly",Tx::kindButterfly},{"arsenal",Tx::kindArsenal},{"jet",Tx::kindJet},
    {"heli",Tx::kindHeli},{"base",Tx::kindHeliBase},{"crawler",Tx::kindCrawler},{"CRAWLER",Tx::unitCrawler},{"MECH",Tx::unitMech},
    {"drill",Tx::kindDrill},{"npc",Tx::kindNpc},
    // NPC class and control-state identifiers (npcai.cpp).
    {"RANGER",Tx::npcRanger},{"WING DIVER",Tx::npcWingDiver},{"FENCER",Tx::npcFencer},{"AIR RAIDER",Tx::npcAirRaider},
    {"RECRUITED",Tx::npcRecruited},{"FREE",Tx::npcFree},{"SCRIPT",Tx::npcScript},{"SQUAD",Tx::squadTitle},
    {"HOLD",Tx::npcHold},{"ESCORT",Tx::npcEscort},{"RIDING",Tx::npcRiding},
    // a submarine carrier's deck part (subcarrier.cpp kSystems)
    {"turretA",Tx::partTurretA},{"turretB",Tx::partTurretB},{"missiles",Tx::partMissiles},{"dronebay",Tx::partDroneBay},
};
inline const wchar_t* Word(const char* id,Lang l) noexcept {
    if(!id)return nullptr;
    for(const WordEntry& w:kWords)if(std::strcmp(w.id,id)==0)return Tr(w.text,l);
    return nullptr;
}
inline const wchar_t* Word(const char* id) noexcept { return Word(id,InUse()); }
// `id`'s word in `out` (wide): the language's, else the identifier as it is ("?" for none).
inline void WordTo(const char* id,wchar_t* out,std::size_t size) noexcept {
    if(!size)return;
    const wchar_t* w=Word(id);
    if(w){wcsncpy_s(out,size,w,_TRUNCATE);return;}
    std::size_t n=0;
    for(const char* p=id ? id : "?";*p && n+1<size;++p)out[n++]=static_cast<wchar_t>(static_cast<unsigned char>(*p));
    out[n]=L'\0';
}

// A column's language code.
inline const char* Name(Lang l) noexcept { return i18n::Code(i18n::OfColumn(static_cast<int>(l))); }

}  // namespace hudtext
