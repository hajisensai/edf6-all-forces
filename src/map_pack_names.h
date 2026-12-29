// The names the map packs' indexes answer (map_packs.h): what map_packs.cpp files a pack's <name>.IDX under and looks a resource up
// in. Nothing of the game (tests/map_pack_names_test.cpp reads the packs' own indexes with it).
#pragma once
#include "map_packs.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <cstring>
#include <iterator>
#include <string>
#include <string_view>
#include <unordered_map>

namespace crew::mappacks {
class Names {
public:
    // Whether the file is a pack's index at all: an .IDX of another format may share the folder.
    static bool IsIndex(std::string_view text) noexcept {
        return text.size()>kMagic.size() && text.compare(0,kMagic.size(),kMagic)==0 && text[kMagic.size()]=='\n';
    }
    struct Taken { bool ok=false; int names=0,twice=0; std::size_t badAt=0; };
    // Every name of the index filed under pack `id`, a higher one than any before. A name another pack has stays that one's:
    // `twice` counts them, the first is told: said(name, its pack). A line that is not "<mb|hkt|tex|mac>\t<name>" (badAt): none
    // of them is filed. Throws std::bad_alloc.
    template<class F> Taken Take(std::string_view text,int id,F&& said) {
        Taken t;
        for(std::size_t at=kMagic.size()+1;at<text.size();) {
            std::size_t end=text.find('\n',at);
            if(end==std::string_view::npos)end=text.size();
            const std::string_view line=text.substr(at,end-at);
            const std::size_t tab=line.find('\t');
            Kind kind{};
            if(tab!=std::string_view::npos && tab+1<line.size() && KindOf(line.substr(0,tab),kind)) {
                const std::string_view given=line.substr(tab+1);
                const int len=static_cast<int>(given.size());
                std::wstring name(given.size(),L'\0');
                const int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,given.data(),len,name.data(),len);
                if(n>0) {
                    name.resize(static_cast<std::size_t>(n));
                    FoldCase(name);
                    const auto [it,fresh]=byName_[static_cast<int>(kind)].emplace(std::move(name),id);
                    if(fresh)++t.names;
                    else if(it->second!=id && t.twice++==0)said(it->first.c_str(),it->second);
                }
            } else if(!line.empty()) {
                t.badAt=at;
                DropFrom(id);
                return t;
            }
            at=end+1;
        }
        t.ok=true;
        return t;
    }
    // The pack that has it, -1: none. The whole name as the pack's file spells it, its extension with it, in any case.
    int Of(Kind kind,const wchar_t* name) const {
        std::wstring key(name ? name : L"");
        FoldCase(key);
        const auto& map=byName_[static_cast<int>(kind)];
        const auto it=map.find(key);
        return it==map.end() ? -1 : it->second;
    }
    void DropFrom(int id) noexcept {
        for(auto& map:byName_)for(auto it=map.begin();it!=map.end();)it=it->second>=id ? map.erase(it) : std::next(it);
    }
    void Clear() noexcept { for(auto& map:byName_)map.clear(); }

private:
    static constexpr std::string_view kMagic="EDF6 map pack index 1";
    static bool KindOf(std::string_view word,Kind& out) noexcept {
        static constexpr struct { std::string_view word; Kind kind; } kWords[]={
            {"mb",Kind::kModel},{"hkt",Kind::kCollision},{"tex",Kind::kTexture},{"mac",Kind::kMember}};
        for(const auto& w:kWords)if(w.word==word){out=w.kind;return true;}
        return false;
    }
    // The cache lookup 0x18DD30 matches regardless of case (a stock record asks for ktg_yy_tvtower.mdb, the stock RAB's member is
    // ktg_yy_TVTower.mdb), so the index must too: ASCII folded to lower case.
    static void FoldCase(std::wstring& s) noexcept {
        for(wchar_t& c:s)if(c>=L'A' && c<=L'Z')c=static_cast<wchar_t>(c-L'A'+L'a');
    }
    std::unordered_map<std::wstring,int> byName_[4];
};
}  // namespace crew::mappacks
