// The language the plugins' words are in (docs/notes/i18n.md): the languages of i18n/languages.json (generated into
// src/i18n_languages.inc by tools/gen_i18n.py), the one in use now (one atomic for every text: the EDF_TR() catalog of
// src/i18n.h and the four-column tables of src/hudtext.h alike), and how it is chosen: the ini's Language (auto or a
// language's code) over the game's own text language (Option_Language, hud.cpp GameTextLanguage).
//
// No EDF_TR() macro here: this header is safe to include anywhere (src/hudtext.h includes it); src/i18n.h adds the texts.
#pragma once
#include <atomic>
#include <cwchar>

namespace i18n {

// The four fixed columns of the older per-language tables (hudtext.inc, weapon_series.inc, worldmap.inc, ...):
// en, zh-CN, zh-TW, ja, in this order. A language without a column of its own uses its fallback chain's first column.
inline constexpr int kColumns=4;
inline constexpr int kMaxFallbacks=4;

// A language of i18n/languages.json: its code (also the ini's spelling), native name, the game's Option_Language
// index (-1 none), the languages tried after its own pack (indexes, -1 padded; the source language ends every chain:
// the msgid itself) and its column in the four-column tables.
struct Language { const char* code; const wchar_t* wide; const wchar_t* name; int game; int fallback[kMaxFallbacks]; int column; };
// Another spelling the ini may use for a language (zh, zh-Hant, ...).
struct Alias { const wchar_t* name; int language; };

#include "i18n_languages.inc"   // kLanguages, kLanguageCount, kSource, kGameDefault, kColumnLanguage, kAliases

// A language index (kLanguages' order): the one in use now (Use; read by any thread). Before anything sets it:
// kGameDefault (what the game's language not read gives).
inline std::atomic<int> current{kGameDefault};
inline bool Valid(int lang) noexcept { return lang>=0 && lang<kLanguageCount; }
inline void Use(int lang) noexcept { if(Valid(lang))current.store(lang,std::memory_order_relaxed); }
inline int InUse() noexcept { return current.load(std::memory_order_relaxed); }

inline const char* Code(int lang) noexcept { return Valid(lang) ? kLanguages[lang].code : kLanguages[kGameDefault].code; }
inline const wchar_t* NativeName(int lang) noexcept { return Valid(lang) ? kLanguages[lang].name : kLanguages[kGameDefault].name; }
// The column of the four-column tables `lang` reads (0 en, 1 zh-CN, 2 zh-TW, 3 ja).
inline int Column(int lang) noexcept { return Valid(lang) ? kLanguages[lang].column : kLanguages[kGameDefault].column; }
// The language whose own column `column` is.
inline int OfColumn(int column) noexcept { return column>=0 && column<kColumns ? kColumnLanguage[column] : kGameDefault; }

// The game's text language (EDF.dll's Option_Language: 0 ja, 1 en, 2 kr, 3 cn = Traditional, 4 sc = Simplified;
// docs/re/hud-re.md §11) as a language: the one whose game index it is, else kGameDefault (Korean until a ko pack exists,
// -1 = not read).
inline int FromGame(int game) noexcept {
    if(game<0)return kGameDefault;
    for(int i=0;i<kLanguageCount;++i)if(kLanguages[i].game==game)return i;
    return kGameDefault;
}

// The ini's Language as a setting: 0 auto (the game's), else a language index + 1.
inline constexpr int kAuto=0;
// "auto" / "" (auto) or a language's code or alias, any case; -1 for anything else.
inline int ParseSetting(const wchar_t* s) noexcept {
    if(!s || !*s || _wcsicmp(s,L"auto")==0)return kAuto;
    for(int i=0;i<kLanguageCount;++i)if(_wcsicmp(kLanguages[i].wide,s)==0)return i+1;
    for(const Alias& a:kAliases)if(a.name && _wcsicmp(a.name,s)==0)return a.language+1;
    return -1;
}
// The language a setting picks given the game's text language.
inline int Resolve(int setting,int game) noexcept { return setting>0 && Valid(setting-1) ? setting-1 : FromGame(game); }

}  // namespace i18n
