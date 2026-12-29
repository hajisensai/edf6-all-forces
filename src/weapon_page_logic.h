#pragma once
// 整备的「武器」数据与编辑（docs/plans/plan-2026-11-24-ui-rewrite.md 阶段 5），纯逻辑：游戏侧（读装备 / 写一格 / 3D
// 预览 / 存收藏）经 Game 接口，运行时 src/armory.cpp 接 wequip / roompreview / ini，离线测试
// tests/weapon_page_logic_test.cpp 接假的。列表、判定、搜索、收藏、光标归位都是 weapon_list_logic.h 的。抽屉的光标与
// 画面是 src/weapon_view_logic.h 的 WeaponView，出击准备的武器卡读 Rows / RowLine。
//
// 内容（Pos：sub 兵种、row 槽、item 武器列表的行）：
//   槽     每个槽一行（Rows / RowLine），值是这一槽当前装备的名字。
//   筛选   类别（StepCategory / SetCategory）、来源 EDF6 / EDF5 / EDF4.1、显示未持有、只看收藏、搜索。
//   列表   本槽的武器列表：同系列两把以上折叠成「▸ 系列名 持有 n/m Lv a–b」，确认键展开 / 折叠；单把或展开后的
//          成员确认键直接装备（像原版一样立即写进 GameStatus，没有「保存」一步）；超过等级上限、未持有、本兵种别的槽
//          已装（不可重复的槽）的灰显，确认时在提示栏说原因。◆ 本槽装着，★ 收藏；值前的 NEW / UP 与原版选择界面同一判定
//          （WeaponRecord flags，只读不清，wlist::BadgeOf）。
//   操作   ActAt（装备 / 展开）、FavouriteAt（收藏）、筛选的开关；3D 预览（Tick，CanPreview：玩家拿着光标所指的武器，
//          只能显示当前兵种）；与本槽当前装备的对比 Compare：原版说明栏的每一行属性（数据与格式同 0xD8A90 / 0xD9B80，
//          按标签配对；▲ 光标这把更好 ▼ 更差 = 相同，说不出方向的不标）。换兵种是出击准备的兵种按钮（Game::UseClass）。
// 搜索不做屏幕键盘：键盘按 Tab（或点搜索框）直接打字，Enter 保留、Esc 清空；手柄用首字跳转（PgUp / PgDn、右摇杆
// 上下）在列表里按名字首字循环跳。搜索的匹配不分大小写与全半角，片假名与平假名等同（wlist::Fold）。
#include "armory_logic.h"
#include "weapon_category_names.h"
#include "weapon_list_logic.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace crew::armory::wpage {

// 页面最多几个兵种页（GS 兵种号）：原版 0 Ranger、1 Wing Diver、2 Air Raider、3 Fencer，插件 4 载具手、5 刻印剑士
// （docs/plans/plan-2026-11-28-new-classes-impl.md §1）。实际显示几个按 Game::Classes()（游戏的 SoldierInit 现有几个）。
inline constexpr int kClasses=6;
inline constexpr int kStockClasses=4;
inline constexpr std::size_t kSearchMost=32;

// 游戏侧。只在 UI 线程调。
class Game {
public:
    virtual bool Ready() const noexcept=0;                           // 武器表与 GameStatus 可读
    virtual int CurrentClass() const noexcept=0;                     // 玩家当前兵种，-1 读不到
    virtual int Classes() const noexcept=0;                          // 游戏现有兵种数（SoldierInit），-1 读不到
    virtual bool Read(int cls,wlist::Loadout* out) noexcept=0;       // 装备、持有、上限（favourites 不用）
    // 写一格：判定同 wlist::CheckEquipRow，ok 才写。返回判定。
    virtual wlist::Verdict Equip(int cls,int slot,int row) noexcept=0;
    // 3D 预览让玩家拿这一把（cls 是当前兵种时才有意义）；row -1 空手。
    virtual void Preview(int cls,int slot,int row) noexcept=0;
    // 把玩家的当前兵种换成 cls（GS+0x6E90，原版兵种选择界面写的同一格）；false：没写成。
    virtual bool UseClass(int cls) noexcept=0;
    virtual void SaveFavourites(const std::set<std::wstring>& ids) noexcept=0;
    // 原版说明栏的属性（wlist::WeaponSpec，按该行当前星级）；false：读不到。
    virtual bool ReadSpec(int row,wlist::WeaponSpec* out) noexcept=0;
protected:
    ~Game()=default;
};

// 本地化文字（hudtext），运行时给。
struct Texts {
    const wchar_t* name=L"Weapons";
    const wchar_t* cls[kClasses]{L"R",L"W",L"A",L"F",L"V",L"S"};
    const wchar_t* slotFormat=L"Slot %d";       // 一个 %d：槽号（1 起）
    const wchar_t* empty=L"-";
    const wchar_t* notReady=L"";                // 武器表未载入
    const wchar_t* noWeapons=L"";               // 列表为空（筛掉了 / 没持有）
    const wchar_t* all=L"All";                  // 类别「全部」
    const wchar_t* search=L"Search";            // 搜索框空时的提示
    const wchar_t* owned=L"Owned";              // 系列行「持有 n/m」
    const wchar_t* expand=L"Expand";            // 系列行的操作
    const wchar_t* collapse=L"Collapse";
    const wchar_t* badgeNew=L"NEW";             // 原版 WeaponNew
    const wchar_t* badgeUp=L"UP";               // 原版 WeaponUp
    const wchar_t* previewOther=L"";            // 不是当前兵种：3D 预览只显示当前兵种
    const wchar_t* verdict[8]{};                // wlist::Verdict 顺序：装备不了的原因（ok / same / header 不用）
    int lang=0;                                 // hudtext::Lang（名字的语言）
};

// 来源开关：EDF6 / EDF5 / EDF4.1（别的 mod 追加的行跟 EDF6 一起开关）。
inline constexpr unsigned kSourceBits[3]={(1u<<wlist::kSourceEdf6)|(1u<<wlist::kSourceOther),1u<<wlist::kSourceEdf5,
                                          1u<<wlist::kSourceEdf41};
inline constexpr const wchar_t* kSourceNames[3]={L"EDF6",L"EDF5",L"EDF4.1"};


class WeaponsPage final {
public:
    void Attach(Game* game,const wlist::Catalog* catalog,const Texts* texts) noexcept {
        game_=game;catalog_=catalog;texts_=texts;
        Refresh();
    }
    void SetFavourites(std::set<std::wstring> ids) { favourites_=std::move(ids); ++gen_; }
    const std::set<std::wstring>& Favourites() const noexcept { return favourites_; }
    // 重读各兵种的装备（打开整备、切方案之后：GameStatus 可能被别处改过）。兵种数也在这里重取。
    void Refresh() noexcept {
        shown_=kStockClasses;
        if(game_){
            const int n=game_->Classes();
            if(n>kStockClasses)shown_=(std::min)(n,kClasses);
        }
        for(int c=0;c<kClasses;++c){
            have_[c]=c<shown_ && Ready() && game_->Read(c,&loadout_[c]);
            if(!have_[c])loadout_[c]=wlist::Loadout{};
        }
        specs_.clear();   // 星级可能变了
        ++gen_;
    }

    const wchar_t* Name() const noexcept { return texts_ ? texts_->name : L""; }
    int Subs() const noexcept { return shown_; }
    const wchar_t* SubName(int sub) const noexcept {
        return texts_ && sub>=0 && sub<shown_ ? texts_->cls[sub] : L"";
    }
    int Rows(int sub) const noexcept {
        return Ready() && sub>=0 && sub<kClasses && have_[sub] ? (std::min)(catalog_->SlotCount(sub),wlist::kSlotsMost) : 0;
    }
    void RowLine(int sub,int row,Line* out) const noexcept {
        std::swprintf(out->label,kTextMost,texts_->slotFormat,row+1);
        const int r=Equipped(sub,row);
        const wlist::Entry* e=r>=0 ? catalog_->ByRow(r) : nullptr;
        if(e)CopyName(out->value,e->Name(texts_->lang));
        else CopyText(out->value,kTextMost,r>=0 ? L"?" : texts_->empty);
    }
    // The 3D preview can show the player holding p's weapon: only the player's class now.
    bool CanPreview(const Pos& p) const noexcept { return Ready() && Rows(p.sub)>0 && game_->CurrentClass()==p.sub; }
    // 一个键：类别（A / D）、首字跳转、开始搜索、确认（装备 / 展开）；打字时 Enter / Esc / Backspace 管搜索框。
    bool Key(Pos& p,int key) noexcept {
        if(Rows(p.sub)<=0)return false;
        if(typing_){
            switch(key){
            case kConfirm:typing_=false;return true;
            case kCancel:typing_=false;search_.clear();++gen_;return true;
            case kBackspace:if(!search_.empty()){search_.pop_back();++gen_;}return true;
            default:return false;
            }
        }
        switch(key){
        case kAltPrev:case kAltNext:StepCategory(p,key==kAltNext ? 1 : -1);return true;
        case kJumpPrev:case kJumpNext:{
            const int to=JumpTarget(p,key==kJumpNext ? 1 : -1);
            if(to>=0)p.item=to;
            return true;
        }
        case kSearch:typing_=true;return true;
        case kConfirm:
            if(!LineAt(p))return false;
            Act(p);
            return true;
        default:return false;
        }
    }
    bool Typing() const noexcept { return typing_; }
    void Type(const wchar_t* chars,int n) noexcept {
        for(int i=0;i<n;++i){
            const wchar_t c=chars[i];
            if(c<0x20 || c==0x7F || search_.size()>=kSearchMost)continue;
            search_.push_back(c);
            ++gen_;
        }
    }
    void Relocate(Pos* p) noexcept {
        if(Rows(p->sub)<=0){lastSub_=-1;return;}
        if(p->sub!=lastSub_ || p->row!=lastRow_){
            // 换了槽：类别回到全部，光标放到这一槽当前装备上（展开它的系列）
            if(lastSub_>=0)category_=-1;
            const int here=Equipped(p->sub,p->row);
            if(const auto s=wlist::SeriesOfRow(*catalog_,here))expand_.Open(*s);
            ++gen_;
            const int at=wlist::FindRowLine(LinesOf(*p),here);
            p->item=at>=0 ? at : 0;
        }else if(gen_!=placedGen_){
            const std::vector<wlist::Line>& lines=LinesOf(*p);
            const int at=lastKnown_ ? wlist::RelocateCursor(lines,lastKey_,lastItem_) : p->item;
            p->item=at>=0 ? at : 0;
        }
        lastSub_=p->sub;lastRow_=p->row;placedGen_=gen_;
        const wlist::Line* ln=LineAt(*p);
        lastKnown_=ln!=nullptr;
        if(ln)lastKey_=wlist::KeyOf(*ln);
        lastItem_=p->item;
    }
    bool TakeNote(wchar_t* out,std::size_t cap) noexcept {
        if(!note_)return false;
        CopyText(out,cap,note_);
        note_=nullptr;
        return true;
    }
    // 每帧：3D 预览。onItem：光标在列表的行上（抽屉里；出击准备的卡上只拿本槽的装备）。active 假（整备关了 / 不在
    // 武器上）时把试拿的武器换回装备。
    void Tick(const Pos& p,bool onItem,bool active) noexcept {
        if(!Ready())return;
        const int cur=game_->CurrentClass();
        int slot=-1,row=-1;
        if(active && cur==p.sub && Rows(p.sub)>0){
            slot=p.row;
            row=Equipped(cur,slot);
            const wlist::Line* ln=onItem ? LineAt(p) : nullptr;
            if(ln && ln->kind!=wlist::LineKind::series)row=ln->row;
        }
        // 先把别的槽上试拿的换回去
        if(shownSlot_>=0 && (shownClass_!=cur || shownSlot_!=slot)){
            if(shownClass_==cur && shownRow_!=Equipped(cur,shownSlot_))game_->Preview(cur,shownSlot_,Equipped(cur,shownSlot_));
            shownSlot_=-1;
        }
        if(slot<0)return;
        if(shownSlot_!=slot || shownRow_!=row){
            game_->Preview(cur,slot,row);
            shownClass_=cur;shownSlot_=slot;shownRow_=row;
        }
    }

    // 给测试看的状态。
    int Category() const noexcept { return category_; }
    unsigned Sources() const noexcept { return sources_; }
    const std::wstring& Search() const noexcept { return search_; }
    std::vector<wlist::Line> Lines(const Pos& p) const { return LinesOf(p); }
    int Equipped(int cls,int slot) const noexcept {
        if(cls<0 || cls>=kClasses || slot<0 || slot>=wlist::kSlotsMost || !have_[cls])return -1;
        return loadout_[cls].equipped[static_cast<std::size_t>(slot)];
    }
    // 本槽的类别标签：-1（全部）然后是槽规则里的类别。
    std::vector<int> Categories(const Pos& p) const {
        std::vector<int> out{-1};
        const WeaponSlotRuleRef r=catalog_ ? catalog_->Rule(p.sub,p.row) : nullptr;
        if(r)
            for(int k=0;k<wlist::kSlotCategoriesMost && r->categories[k]>=0;++k)out.push_back(r->categories[k]);
        return out;
    }

    // 抽屉（weapon_view_logic.h）的操作。
    bool ActAt(const Pos& p) noexcept { return Act(p); }
    bool FavouriteAt(const Pos& p) { return ToggleFavourite(p); }
    void SetCategory(int c) noexcept { category_=c;++gen_; }
    void FlipSource(int i) noexcept {
        if(i<0 || i>=3)return;
        const unsigned next=sources_^kSourceBits[i];
        if(next&0x7u){sources_=next;++gen_;}   // 不许全关
    }
    bool ShowUnowned() const noexcept { return showUnowned_; }
    void SetShowUnowned(bool on) noexcept { showUnowned_=on;++gen_; }
    bool FavouritesOnly() const noexcept { return favouritesOnly_; }
    void SetFavouritesOnly(bool on) noexcept { favouritesOnly_=on;++gen_; }
    void StartTyping() noexcept { typing_=true; }
    void ClearSearch() noexcept { typing_=false; if(!search_.empty()){search_.clear();++gen_;} }
    std::vector<wlist::SpecDiff> Compare(const Pos& p) const { return Diffs(p); }
    // 行的名字（系列行是系列名），不带列表的标记；名字都是显示用的半角写法。
    std::wstring NameOf(const wlist::Line& ln) const {
        if(!Ready())return {};
        return Shown(ln.kind==wlist::LineKind::series
            ? catalog_->series[ln.series].Label(texts_->lang,catalog_->entries)
            : catalog_->entries[ln.entry].Name(texts_->lang));
    }
    // A series' weapons, by level.
    struct Member { std::wstring name; int level=0; bool owned=false; };
    std::vector<Member> MembersOf(int cls,const wlist::Line& ln) const {
        std::vector<Member> out;
        if(!Ready() || ln.series>=catalog_->series.size() || cls<0 || cls>=kClasses || !have_[cls])return out;
        for(const std::uint32_t i:catalog_->series[ln.series].entries){
            const wlist::Entry& e=catalog_->entries[i];
            if(e.row>=0)out.push_back({Shown(e.Name(texts_->lang)),e.level,loadout_[cls].owned && loadout_[cls].owned(e.row)});
        }
        return out;
    }
    int LevelOf(const wlist::Line& ln) const noexcept { return Ready() ? catalog_->entries[ln.entry].level : 0; }
    int LevelCap(int cls) const noexcept { return cls>=0 && cls<kClasses && have_[cls] ? loadout_[cls].levelCap : -1; }
    std::wstring EquippedName(int cls,int slot) const {
        const int r=Equipped(cls,slot);
        const wlist::Entry* e=r>=0 && Ready() ? catalog_->ByRow(r) : nullptr;
        return e ? Shown(e->Name(texts_->lang)) : std::wstring();
    }
    const Texts* Words() const noexcept { return texts_; }
    bool Loaded() const noexcept { return Ready(); }

private:
    using WeaponSlotRuleRef=const wlist::WeaponSlotRule*;
    Game* game_=nullptr;
    const wlist::Catalog* catalog_=nullptr;
    const Texts* texts_=nullptr;
    std::array<wlist::Loadout,kClasses> loadout_{};
    std::array<bool,kClasses> have_{};
    int shown_=kStockClasses;   // 兵种页数（Refresh）：原版 4，插件兵种注入后 6
    std::set<std::wstring> favourites_;
    wlist::ExpandState expand_;
    int category_=-1;
    unsigned sources_=0xFu;
    bool showUnowned_=false, favouritesOnly_=false;
    std::wstring search_;
    bool typing_=false;
    const wchar_t* note_=nullptr;
    unsigned gen_=1;
    // 列表缓存（抽屉每帧读很多次）
    mutable std::vector<wlist::Line> cache_;
    mutable int cacheSub_=-1,cacheRow_=-1;
    mutable unsigned cacheGen_=0;
    // 光标归位
    int lastSub_=-1,lastRow_=-1,lastItem_=0;
    unsigned placedGen_=0;
    bool lastKnown_=false;
    wlist::LineKey lastKey_{};
    // 属性：每行一份（Refresh 清）；当前对比
    mutable std::map<int,std::optional<wlist::WeaponSpec>> specs_;
    mutable std::vector<wlist::SpecDiff> diffs_;
    mutable int diffHad_=-2,diffWant_=-2;
    mutable unsigned diffGen_=0;
    // 3D 预览当前让玩家拿着的
    int shownClass_=-1,shownSlot_=-1,shownRow_=-1;

    bool Ready() const noexcept { return game_ && catalog_ && texts_ && game_->Ready(); }

    static std::wstring Shown(std::wstring_view s) {
        std::wstring out(s);
        for(wchar_t& c:out)c=HalfWidth(c);
        return out;
    }
    static void CopyName(wchar_t* to,std::wstring_view s) noexcept {
        std::size_t i=0;
        for(;i+1<kTextMost && i<s.size();++i)to[i]=HalfWidth(s[i]);
        to[i]=0;
    }
    const std::vector<wlist::Line>& LinesOf(const Pos& p) const {
        if(cacheSub_!=p.sub || cacheRow_!=p.row || cacheGen_!=gen_){
            cache_.clear();
            if(Ready() && p.sub>=0 && p.sub<kClasses && have_[p.sub]){
                wlist::Loadout l=loadout_[p.sub];
                l.favourites=favourites_;
                wlist::Filter f;
                f.cls=p.sub;f.slot=p.row;f.sources=sources_;f.category=category_;f.search=search_;
                f.showUnowned=showUnowned_;f.favouritesOnly=favouritesOnly_;f.lang=texts_->lang;
                cache_=wlist::BuildList(*catalog_,l,f,expand_);
            }
            cacheSub_=p.sub;cacheRow_=p.row;cacheGen_=gen_;
        }
        return cache_;
    }
    const wlist::Line* LineAt(const Pos& p) const {
        const std::vector<wlist::Line>& lines=LinesOf(p);
        return p.item>=0 && p.item<static_cast<int>(lines.size()) ? &lines[static_cast<std::size_t>(p.item)] : nullptr;
    }
    // 一行武器的属性（读一次，Refresh 时清）；读不到为空。
    const wlist::WeaponSpec* SpecOf(int row) const {
        if(row<0 || !Ready())return nullptr;
        auto it=specs_.find(row);
        if(it==specs_.end()){
            wlist::WeaponSpec spec;
            std::optional<wlist::WeaponSpec> got;
            if(game_->ReadSpec(row,&spec))got=std::move(spec);
            it=specs_.emplace(row,std::move(got)).first;
        }
        return it->second ? &*it->second : nullptr;
    }
    // 本槽装着的 vs 光标所在的（光标是武器行时）。
    const std::vector<wlist::SpecDiff>& Diffs(const Pos& p) const {
        const wlist::Line* ln=LineAt(p);
        const int had=Equipped(p.sub,p.row);
        const int want=ln && ln->kind!=wlist::LineKind::series ? ln->row : -1;
        if(had!=diffHad_ || want!=diffWant_ || gen_!=diffGen_){
            diffs_=want>=0 ? wlist::CompareSpecs(SpecOf(had),SpecOf(want)) : std::vector<wlist::SpecDiff>{};
            diffHad_=had;diffWant_=want;diffGen_=gen_;
        }
        return diffs_;
    }
    // 确认：系列行展开 / 折叠，武器行装备。
    bool Act(const Pos& p) noexcept {
        const wlist::Line* ln=LineAt(p);
        if(!ln)return false;
        if(ln->kind==wlist::LineKind::series){
            expand_.Toggle(ln->series);
            ++gen_;
            return true;
        }
        const int row=ln->row;
        const wlist::Verdict v=game_->Equip(p.sub,p.row,row);
        if(v==wlist::Verdict::ok){
            have_[p.sub]=game_->Read(p.sub,&loadout_[p.sub]);
            if(!have_[p.sub])loadout_[p.sub]=wlist::Loadout{};
            ++gen_;
            return true;
        }
        if(v!=wlist::Verdict::same){
            const int i=static_cast<int>(v);
            note_=texts_->verdict[i] && texts_->verdict[i][0] ? texts_->verdict[i] : L"!";
        }
        return false;
    }
    bool ToggleFavourite(const Pos& p) {
        const wlist::Line* ln=LineAt(p);
        if(!ln || ln->kind==wlist::LineKind::series)return false;
        const std::wstring_view id=catalog_->entries[ln->entry].Id();
        if(id.empty())return false;   // 别的 mod 追加的行没有生成数据里的名字：收藏存不住
        wlist::ToggleFavourite(&favourites_,id);
        game_->SaveFavourites(favourites_);
        ++gen_;
        return true;
    }
    void StepCategory(Pos& p,int delta) {
        const std::vector<int> cats=Categories(p);
        int at=0;
        for(std::size_t i=0;i<cats.size();++i)if(cats[i]==category_)at=static_cast<int>(i);
        category_=cats[static_cast<std::size_t>(detail::Wrap(at+delta,static_cast<int>(cats.size())))];
        ++gen_;
    }
    // 名字首字（折叠后的）：系列行用系列名，武器行用武器名。
    wchar_t Initial(const Pos& p,const wlist::Line& ln) const {
        const std::wstring_view name=ln.kind==wlist::LineKind::series
            ? catalog_->series[ln.series].Label(texts_->lang,catalog_->entries)
            : catalog_->entries[ln.entry].Name(texts_->lang);
        (void)p;
        const std::wstring f=wlist::Fold(name);
        for(const wchar_t c:f)if(c!=L' ')return c;
        return 0;
    }
    // 首字跳转：列表（顶层行：系列与单把，不算展开的成员）里出现的首字排好序，从光标这一行的首字往前 / 后一个，
    // 跳到列表里第一条这个首字的行；绕回。-1：没有行。
    int JumpTarget(const Pos& p,int delta) const {
        const std::vector<wlist::Line>& lines=LinesOf(p);
        std::set<wchar_t> initials;
        for(const wlist::Line& ln:lines)
            if(ln.kind!=wlist::LineKind::child)initials.insert(Initial(p,ln));
        if(initials.empty())return -1;
        const std::vector<wchar_t> order(initials.begin(),initials.end());
        const wlist::Line* here=LineAt(p);
        int at=-1;
        if(here){
            const wchar_t c=Initial(p,*here);
            for(std::size_t i=0;i<order.size();++i)if(order[i]==c)at=static_cast<int>(i);
        }
        const int n=static_cast<int>(order.size());
        const wchar_t want=order[static_cast<std::size_t>(at<0 ? (delta>0 ? 0 : n-1) : detail::Wrap(at+delta,n))];
        for(std::size_t i=0;i<lines.size();++i)
            if(lines[i].kind!=wlist::LineKind::child && Initial(p,lines[i])==want)return static_cast<int>(i);
        return -1;
    }
};

}  // namespace crew::armory::wpage
