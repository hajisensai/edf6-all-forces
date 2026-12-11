// The plugins' words in every language (docs/i18n.md), gettext style: a text is written where it is used in its
// source language, Simplified Chinese, and that text is its key (msgid). i18n/<code>.json holds each other language's
// {"<zh-CN text>": "<translation>"}; tools/gen_i18n.py collects the msgids from the sources and generates
// src/i18n_catalog.inc, each language's translations sorted by the msgid's hash.
//
//   T(L"支援已出动")              the text in the language in use (src/i18n_lang.h InUse): the literal is hashed at compile
//                                 time; at run time one binary search in that language's table, then its fallback chain,
//                                 then the msgid itself. Adjacent literals join as usual: T(L"甲" L"乙").
//   N_(L"火箭齐射")               marks a literal kept in a table / constexpr data as a msgid (tools/gen_i18n.py collects
//                                 it) and is the literal itself; where it is shown: i18n::Tr(ptr) (hashed at run time).
//   i18n::Tr(ptr[,lang])          any text: its translation, or the text itself when the catalog has none (a name the
//                                 game gave, a player's text): safe on every string, nullptr gives nullptr.
//
// A text that is a printf format keeps its conversions, in their order, in every language (gen_i18n.py --check).
// T needs a wide string literal; a pointer or array goes through Tr. Include this header after the system and
// third-party headers: T is a function-like macro (wrl/implements.h, Recast use T( as a type).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <type_traits>
#include "i18n_lang.h"

namespace i18n {

static_assert(sizeof(wchar_t)==2,"the msgids are hashed as UTF-16 code units");

using Hash=std::uint64_t;
inline constexpr Hash kFnvBasis=14695981039346656037ull;
inline constexpr Hash kFnvPrime=1099511628211ull;

// FNV-1a 64 over the text's UTF-16LE bytes (tools/gen_i18n.py text_hash: the same).
constexpr Hash HashOf(const wchar_t* s,std::size_t n) noexcept {
    Hash h=kFnvBasis;
    for(std::size_t i=0;i<n;++i) {
        const auto u=static_cast<std::uint16_t>(s[i]);
        h=(h^static_cast<Hash>(u&0xFFu))*kFnvPrime;
        h=(h^static_cast<Hash>(u>>8))*kFnvPrime;
    }
    return h;
}
// A literal's hash (its length known: the terminator not hashed).
template<std::size_t N> constexpr Hash HashLiteral(const wchar_t (&s)[N]) noexcept { return HashOf(s,N-1); }
inline Hash HashText(const wchar_t* s) noexcept { return HashOf(s,std::wcslen(s)); }

// A language's translations: (msgid hash, text) sorted by hash.
struct Entry { Hash hash; const wchar_t* text; };
struct Table { const Entry* entries; int count; };

#include "i18n_catalog.inc"   // kTables[kLanguageCount]

// `lang`'s own translation of the msgid hashed `h`, nullptr when its pack has none.
inline const wchar_t* Find(int lang,Hash h) noexcept {
    if(!Valid(lang))return nullptr;
    const Table& t=kTables[lang];
    int lo=0,hi=t.count;
    while(lo<hi) {
        const int mid=lo+(hi-lo)/2;
        if(t.entries[mid].hash<h)lo=mid+1;
        else hi=mid;
    }
    return lo<t.count && t.entries[lo].hash==h ? t.entries[lo].text : nullptr;
}
// The msgid `source` (hashed `h`) in `lang`: its pack, then its fallback chain, then the msgid.
inline const wchar_t* Lookup(Hash h,const wchar_t* source,int lang) noexcept {
    if(!Valid(lang) || lang==kSource)return source;
    if(const wchar_t* t=Find(lang,h))return t;
    for(const int next:kLanguages[lang].fallback) {
        if(next<0 || next==kSource)break;
        if(const wchar_t* t=Find(next,h))return t;
    }
    return source;
}
inline const wchar_t* Tr(const wchar_t* text,int lang) noexcept { return text && *text ? Lookup(HashText(text),text,lang) : text; }
inline const wchar_t* Tr(const wchar_t* text) noexcept { return Tr(text,InUse()); }

}  // namespace i18n

#ifdef T
#error "T is already a macro: src/i18n.h defines T(L\"...\")"
#endif
// The literal in the language in use (the hash a compile-time constant).
#define T(s) (::i18n::Lookup(::std::integral_constant< ::i18n::Hash,::i18n::HashLiteral(s)>::value,(s),::i18n::InUse()))
// A msgid kept as data: the literal itself (shown through i18n::Tr).
#define N_(s) s
