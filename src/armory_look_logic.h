#pragma once
// 整备的「外观」：换外观（GS+0x6E94，含 EDF4.1 外观）与配色（原版 HUiHQColorSelect 写的同一块）的数据与编辑
// （LookEdit），纯逻辑：游戏侧经 Game 接口，运行时 src/armory.cpp 接 GameStatus / outfit41 / roompreview，离线测试
// tests/armory_look_logic_test.cpp 接假的。抽屉的光标与画面是 src/look_view_logic.h 的 LookView，出击准备的外观卡读
// CardLine / Swatches。原版整备里的外观 / 配色入口已随原版兵种选择一起去掉（c043e1f7）。
//
// 1P 的装饰品和收听开关仅本次运行有效，各兵种共用，不写存档或配装方案。
// 每兵种三行：外观（值是现在穿的）、主色、副色（值是选中的色号，带色块）。
//   外观行的选项：随任务、外观 1..4（未解锁时原版不让换，只剩随任务，Locked 说明）、EDF4.1 外观（outfit41 装了且本兵种
//   有）；主色 / 副色行：12 个色块（原版配色界面的同一组，GameStatus 里每兵种每外观一块）。◆ 现在的选择，Activate
//   立即写（像原版一样没有「保存」一步），写完 3D 预览重建（只能显示当前兵种：CanPreview）。
// 最后一行护甲：原版选兵种界面「变更护甲值」（Button07_ChangeArmorValue -> HUiHQArmorLimit）写的同两格。那个界面随
// 原版兵种选择去掉后，出击生命值就没有地方调了（用户 2026-12-21：「菜单没办法调整血量」）。最大＝跟着拾取数涨，
// 其余几档写死拾取点数；联机由各人的装备记录带给房间，房间的护甲上限照旧再截一次。
// 外观是每个玩家一格（不分兵种）；配色改的是本兵种「现在穿的外观」（随任务时按任务解析，0xD8700）那一块。
#include "armory_logic.h"
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace crew::armory::look {

inline constexpr int kClasses=6, kStockClasses=4;   // 兵种号：原版 0..3，插件 4 载具手、5 刻印剑士
inline constexpr int kOutfits=4;                    // 每兵种外观 0..3（新兵种同样 4 个）；-1 随任务
inline constexpr int kMission=-1;
inline constexpr int kSwatches=12, kChannels=2;     // 原版配色界面：主色 / 副色各 12 个

// GameStatus 里的位置（相对 GS = [EDF+0x20B2890]；0x882790 / 0x8817A3 / 0x8AD5DC 读写的同一套）。
inline constexpr std::uintptr_t kPlayerStride=0x3E60;
inline constexpr std::uintptr_t kGsClass=0x6E90, kGsOutfit=0x6E94;
inline constexpr std::uintptr_t kGsColours=0x6FB0, kChannelStride=0xC4, kSelected=0xC0, kSwatchStride=0x10;
// 出击用的护甲拾取点数（int，每兵种）与「自己定了值」标志（字节，每玩家 10 格；0 = 最大，结算捡到护甲时跟着涨）、总拾取数。
inline constexpr std::uintptr_t kGsArmorUsed=0x6F88, kGsArmorFixed=0x6E44, kArmorFixedStride=10, kGsArmorOwned=0x6E68;
inline constexpr int kColourClasses=10;   // GameStatus 留了 10 个兵种 × 4 外观的块（每玩家 0x6FB0 起 0x3D40）

constexpr bool ValidClass(int cls) noexcept { return cls>=0 && cls<kClasses; }
constexpr bool ValidOutfit(int outfit) noexcept { return outfit>=0 && outfit<kOutfits; }
// 一个通道（主 0 / 副 1）的块，相对 GS。
constexpr std::uintptr_t ChannelOffset(int player,int cls,int outfit,int ch) noexcept {
    return static_cast<std::uintptr_t>(player)*kPlayerStride+kGsColours+
           static_cast<std::uintptr_t>((cls*kOutfits+outfit)*kChannels+ch)*kChannelStride;
}
constexpr std::uintptr_t SelectedOffset(int player,int cls,int outfit,int ch) noexcept {
    return ChannelOffset(player,cls,outfit,ch)+kSelected;
}
constexpr std::uintptr_t SwatchOffset(int player,int cls,int outfit,int ch,int idx) noexcept {
    return ChannelOffset(player,cls,outfit,ch)+static_cast<std::uintptr_t>(idx)*kSwatchStride;
}
constexpr bool ValidColour(int cls,int outfit,int ch,int idx) noexcept {
    return ValidClass(cls) && ValidOutfit(outfit) && ch>=0 && ch<kChannels && idx>=0 && idx<kSwatches;
}

// 色块 RGBA（0..1 浮点）→ 0xFFRRGGBB（越界的夹住；色块总是不透明画）。
inline std::uint32_t Argb(const float rgba[4]) noexcept {
    std::uint32_t out=0xFF000000u;
    for(int i=0;i<3;++i){
        float v=rgba[i];
        if(!(v>0.0f))v=0.0f;   // NaN 也归 0
        if(v>1.0f)v=1.0f;
        const auto b=static_cast<std::uint32_t>(v*255.0f+0.5f);
        out|=b<<(16-8*i);
    }
    return out;
}

// 外观行的一个选项。
struct Option { int outfit=kMission; bool edf41=false; };
inline constexpr int kOptionMost=1+kOutfits+1;
// 选项表：随任务，解锁了再加外观 0..3，本兵种有 EDF4.1 外观时最后加它。返回个数。
inline int Options(bool unlocked,bool edf41,Option* out) noexcept {
    int n=0;
    out[n++]=Option{kMission,false};
    if(unlocked)
        for(int o=0;o<kOutfits;++o)out[n++]=Option{o,false};
    if(edf41)out[n++]=Option{kMission,true};
    return n;
}
// 现在的选择在表里第几项：穿着 EDF4.1（且表里有）就是它，否则按 GS 外观格；不在表里 -1。
inline int OptionIndex(const Option* opts,int n,int outfit,bool edf41Chosen) noexcept {
    for(int i=0;i<n;++i)
        if(edf41Chosen ? opts[i].edf41 : (!opts[i].edf41 && opts[i].outfit==outfit))return i;
    if(edf41Chosen)   // 本兵种没有 4.1：按原版外观格
        for(int i=0;i<n;++i)
            if(!opts[i].edf41 && opts[i].outfit==outfit)return i;
    return -1;
}

// 一个兵种一个外观的配色（GameStatus 里的原样）。
struct Palette {
    float rgba[kChannels][kSwatches][4]{};
    int selected[kChannels]{-1,-1};
};

// 一个兵种的护甲（点数＝拾取数，生命值＝base+gain*点数，0xDE250）。
struct Armor { int owned=0,used=0;bool fixed=false;float base=0,gain=0; };
inline constexpr int kArmorItems=6;   // 最大、最大生命值的 80 / 60 / 40 / 20%、最低
inline int ArmorHp(const Armor& a,int points) noexcept { return static_cast<int>(a.base+a.gain*static_cast<float>(points)); }
inline int ArmorPoints(const Armor& a,int item) noexcept {
    if(item<=0)return a.owned;
    if(item>=kArmorItems-1 || !(a.gain>0.0f))return 0;
    const float want=(a.base+a.gain*static_cast<float>(a.owned))*static_cast<float>(kArmorItems-1-item)/static_cast<float>(kArmorItems-1);
    const int points=static_cast<int>((want-a.base)/a.gain+0.5f);
    return points<0 ? 0 : points>a.owned ? a.owned : points;
}
inline int ArmorItem(const Armor& a) noexcept {
    if(!a.fixed)return 0;
    for(int i=1;i<kArmorItems;++i)
        if(ArmorPoints(a,i)==a.used)return i;
    return -1;   // 原版滑条留下的别的值
}

// 游戏侧。只在 UI 线程调。
class Game {
public:
    virtual bool Ready() const noexcept=0;                     // GameStatus 可读、地址核对过
    virtual int CurrentClass() const noexcept=0;               // -1 读不到
    virtual int Classes() const noexcept=0;                    // 游戏现有兵种数，-1 读不到
    virtual int Outfit() const noexcept=0;                     // GS 外观格（-1 随任务 .. 3）
    virtual int WornOutfit() const noexcept=0;                 // 现在穿的（随任务按任务解析，0xD8700），-1 读不到
    virtual bool Unlocked() const noexcept=0;                  // 原版的外观切换解锁（GS+0x300）
    virtual bool Edf41Offered(int cls) const noexcept=0;       // outfit41 装了、开着、本兵种有
    virtual bool Edf41Chosen() const noexcept=0;               // 现在穿着 EDF4.1 外观
    virtual bool PickOutfit(const Option& o) noexcept=0;       // 写外观（4.1 走 outfit41），false 没写成
    virtual bool ReadColours(int cls,int outfit,Palette* out) noexcept=0;
    virtual bool PickColour(int cls,int outfit,int ch,int idx) noexcept=0;
    virtual bool ReadArmor(int cls,Armor* out) const noexcept=0;
    virtual bool PickArmor(int cls,int points,bool fixed) noexcept=0;
    virtual int Accessory() const noexcept=0;                 // -1 when editing 2P
    virtual bool Listening() const noexcept=0;
    virtual void Equip(int item) noexcept=0;
    virtual void Listen(bool on) noexcept=0;
protected:
    ~Game()=default;
};

// 本地化文字（hudtext），运行时给。
struct Texts {
    const wchar_t* name=L"Look";
    const wchar_t* cls[kClasses]{L"R",L"W",L"A",L"F",L"V",L"S"};
    const wchar_t* outfit=L"Outfit";
    const wchar_t* primary=L"Primary colour";
    const wchar_t* secondary=L"Secondary colour";
    const wchar_t* accessory=L"Accessory";
    const wchar_t* accessories[3]{L"None",L"Share Fushi CD",L"HUD badge"};
    const wchar_t* shareSource=L"";
    const wchar_t* shareRange=L"";
    const wchar_t* receive=L"Nearby CDs";
    const wchar_t* reception[2]{L"Off",L"On"};
    const wchar_t* armor=L"Armor";
    const wchar_t* armorMost=L"Max %d";        // 一个 %d：生命值
    const wchar_t* mission=L"By mission";
    const wchar_t* numbered=L"Outfit %d";      // 一个 %d：外观号（1 起）
    const wchar_t* colour=L"Colour %d";        // 一个 %d：色号（1 起）
    const wchar_t* edf41=L"EDF4.1";
    const wchar_t* locked=L"";                 // 外观切换未解锁（灰显说明行）
    const wchar_t* failed=L"";                 // 没写成
    const wchar_t* notReady=L"";
    const wchar_t* previewOff=L"";             // 3D 预览没开
    const wchar_t* previewOther=L"";           // 3D 预览只显示当前兵种（读不到当前兵种时）
    // 抽屉（look_view_logic.h）：标题路径的上一级、底栏各键做什么
    const wchar_t* hub=L"";
    const wchar_t* hintRow=L"";                // ↑↓：外观 / 主色 / 副色
    const wchar_t* hintPick=L"";               // ←→：选项
    const wchar_t* hintUse=L"";                // A：换上
    const wchar_t* hintClass=L"";              // LT / RT：兵种
    const wchar_t* hintBack=L"";               // B：关闭
};

inline constexpr int kRowOutfit=0, kRowPrimary=1, kRowSecondary=2, kRowAccessory=3, kRowReceive=4, kRowArmor=5;

class LookEdit {
public:
    void Attach(Game* game,const Texts* texts) noexcept { game_=game;texts_=texts;Refresh(); }
    // 重读（打开整备、抽屉每帧、写完之后）：GameStatus 可能被别处改过（换兵种、房间同步、方案切换）。
    void Refresh() noexcept {
        ready_=game_ && texts_ && game_->Ready();
        shown_=kStockClasses;
        accessory_=ready_ ? game_->Accessory() : -1;
        if(accessory_>2)accessory_=-1;
        listening_=accessory_>=0 && game_->Listening();
        if(ready_){
            const int n=game_->Classes();
            if(n>kStockClasses)shown_=n<kClasses ? n : kClasses;
            outfit_=game_->Outfit();
            worn_=game_->WornOutfit();
            unlocked_=game_->Unlocked();
            chosen41_=game_->Edf41Chosen();
        }
        for(int c=0;c<kClasses;++c){
            offered41_[c]=ready_ && c<shown_ && game_->Edf41Offered(c);
            havePalette_[c]=ready_ && c<shown_ && ValidOutfit(worn_) && game_->ReadColours(c,worn_,&palette_[c]);
            haveArmor_[c]=ready_ && c<shown_ && game_->ReadArmor(c,&armor_[c]);
        }
    }
    bool Ready() const noexcept { return ready_; }
    const Texts* Words() const noexcept { return texts_; }
    int Classes() const noexcept { return shown_; }
    const wchar_t* ClassName(int cls) const noexcept {
        return texts_ && cls>=0 && cls<shown_ ? texts_->cls[cls] : L"";
    }
    // 兵种 cls 的行数：外观一行，配色读得到再加主色 / 副色两行；读不到 0。
    int OutfitRows(int cls) const noexcept {
        if(!ready_ || cls<0 || cls>=shown_)return 0;
        return havePalette_[cls] ? 3 : 1;
    }
    int Rows(int cls) const noexcept {
        const int n=OutfitRows(cls);
        return n>0 ? n+(accessory_>=0 ? 2 : 0)+(haveArmor_[cls] ? 1 : 0) : 0;
    }
    // Keep the local options reachable even when the current outfit has no palette.
    int Section(int cls,int row) const noexcept {
        const int n=OutfitRows(cls);
        if(row<n)return row;
        return haveArmor_[cls] && row==Rows(cls)-1 ? kRowArmor : kRowAccessory+(row-n);
    }
    void RowLine(int cls,int row,Line* out) const noexcept {
        if(Rows(cls)<=row || row<0)return;
        const int section=Section(cls,row);
        if(section==kRowArmor){
            CopyText(out->label,kTextMost,texts_->armor);
            std::swprintf(out->value,kTextMost,L"%d / %d",ArmorHp(armor_[cls],armor_[cls].used),ArmorHp(armor_[cls],armor_[cls].owned));
            return;
        }
        if(section>=kRowAccessory){
            CopyText(out->label,kTextMost,section==kRowAccessory ? texts_->accessory : texts_->receive);
            CopyText(out->value,kTextMost,LocalName(section,Current(cls,row)));
            return;
        }
        if(row==kRowOutfit){
            CopyText(out->label,kTextMost,texts_->outfit);
            Option opts[kOptionMost];
            const int n=OptionsOf(cls,opts);
            const int at=OptionIndex(opts,n,outfit_,chosen41_);
            if(at>=0)OptionName(opts[at],out->value);
            else NumberedName(outfit_,out->value);
            return;
        }
        const int ch=row-kRowPrimary;
        CopyText(out->label,kTextMost,ch==0 ? texts_->primary : texts_->secondary);
        const int sel=palette_[cls].selected[ch];
        if(sel>=0 && sel<kSwatches){
            std::swprintf(out->value,kTextMost,texts_->colour,sel+1);
            out->chip=Argb(palette_[cls].rgba[ch][sel]);
        }else CopyText(out->value,kTextMost,L"-");
    }
    // 一行的选项数（外观：可换的外观；配色：12 个色块）。
    int Items(int cls,int row) const noexcept {
        if(Rows(cls)<=row || row<0)return 0;
        const int section=Section(cls,row);
        if(section==kRowAccessory)return 3;
        if(section==kRowReceive)return 2;
        if(section==kRowArmor)return kArmorItems;
        if(row==kRowOutfit){
            Option opts[kOptionMost];
            return OptionsOf(cls,opts);
        }
        return kSwatches;
    }
    // 外观切换没解锁（外观行只剩随任务 / 4.1，抽屉写一行说明 Texts::locked）。
    bool Locked() const noexcept { return ready_ && !unlocked_; }
    void ItemLine(int cls,int row,int item,Line* out) const noexcept {
        if(item<0 || item>=Items(cls,row))return;
        const int section=Section(cls,row);
        if(section==kRowArmor){
            wchar_t name[kTextMost];
            std::swprintf(name,kTextMost,item==0 ? texts_->armorMost : L"%d",ArmorHp(armor_[cls],ArmorPoints(armor_[cls],item)));
            Mark(out->label,item==Current(cls,row),name);
            out->acts=true;
            return;
        }
        if(section>=kRowAccessory){
            Mark(out->label,item==Current(cls,row),LocalName(section,item));
            out->acts=true;
            return;
        }
        if(row==kRowOutfit){
            Option opts[kOptionMost];
            const int n=OptionsOf(cls,opts);
            wchar_t name[kTextMost];
            OptionName(opts[item],name);
            Mark(out->label,item==OptionIndex(opts,n,outfit_,chosen41_),name);
            out->acts=true;
            return;
        }
        const int ch=row-kRowPrimary;
        wchar_t name[kTextMost];
        std::swprintf(name,kTextMost,texts_->colour,item+1);
        Mark(out->label,palette_[cls].selected[ch]==item,name);
        out->chip=Argb(palette_[cls].rgba[ch][item]);
        out->acts=true;
    }
    // 本行现在的选择是第几项，-1 没有。
    int Current(int cls,int row) const noexcept {
        if(Rows(cls)<=row || row<0)return -1;
        const int section=Section(cls,row);
        if(section==kRowAccessory)return accessory_;
        if(section==kRowReceive)return listening_ ? 1 : 0;
        if(section==kRowArmor)return ArmorItem(armor_[cls]);
        if(row==kRowOutfit){
            Option opts[kOptionMost];
            const int n=OptionsOf(cls,opts);
            return OptionIndex(opts,n,outfit_,chosen41_);
        }
        const int sel=palette_[cls].selected[row-kRowPrimary];
        return sel>=0 && sel<kSwatches ? sel : -1;
    }
    // 换上第 item 项，立即写（已经是它：不写，false）；没写成留一句 note。
    bool Activate(int cls,int row,int item) noexcept {
        if(item<0 || item>=Items(cls,row))return false;
        const int section=Section(cls,row);
        if(section==kRowArmor){
            if(item==Current(cls,row))return false;
            const bool written=game_->PickArmor(cls,ArmorPoints(armor_[cls],item),item!=0);
            if(!written)note_=texts_->failed;
            Refresh();
            return written;
        }
        if(section>=kRowAccessory){
            if(item==Current(cls,row))return false;
            if(section==kRowAccessory)game_->Equip(item);
            else game_->Listen(item!=0);
            Refresh();
            return Current(cls,row)==item;
        }
        bool ok=false;
        if(row==kRowOutfit){
            Option opts[kOptionMost];
            const int n=OptionsOf(cls,opts);
            if(item==OptionIndex(opts,n,outfit_,chosen41_))return false;
            ok=game_->PickOutfit(opts[item]);
        }else{
            const int ch=row-kRowPrimary;
            if(!ValidColour(cls,worn_,ch,item))return false;
            if(palette_[cls].selected[ch]==item)return false;
            ok=game_->PickColour(cls,worn_,ch,item);
        }
        if(!ok)note_=texts_->failed;
        Refresh();
        return ok;
    }
    // 3D 预览能显示 cls：只能显示玩家现在的兵种。
    bool CanPreview(int cls) const noexcept { return Rows(cls)>0 && game_->CurrentClass()==cls; }
    bool TakeNote(wchar_t* out,std::size_t cap) noexcept {
        if(!note_)return false;
        CopyText(out,cap,note_);
        note_=nullptr;
        return true;
    }
    // 外观卡：外观行，外加现在穿的主色 / 副色色块（读不到配色：没有色块）。
    int Swatches(int cls,std::uint32_t* out,int most) const noexcept {
        int n=0;
        if(OutfitRows(cls)<=kRowSecondary)return 0;
        for(int ch=0;ch<kChannels && n<most;++ch){
            const int sel=palette_[cls].selected[ch];
            if(sel>=0 && sel<kSwatches)out[n++]=Argb(palette_[cls].rgba[ch][sel]);
        }
        return n;
    }

private:
    const wchar_t* LocalName(int section,int item) const noexcept {
        return section==kRowAccessory ? texts_->accessories[item] : texts_->reception[item];
    }
    int OptionsOf(int cls,Option* out) const noexcept {
        return Options(unlocked_,cls>=0 && cls<kClasses && offered41_[cls],out);
    }
    void NumberedName(int outfit,wchar_t* out) const noexcept {
        if(ValidOutfit(outfit))std::swprintf(out,kTextMost,texts_->numbered,outfit+1);
        else CopyText(out,kTextMost,texts_->mission);
    }
    void OptionName(const Option& o,wchar_t* out) const noexcept {
        if(o.edf41)CopyText(out,kTextMost,texts_->edf41);
        else NumberedName(o.outfit,out);
    }
    static void Mark(wchar_t* out,bool current,const wchar_t* name) noexcept {
        if(current)std::swprintf(out,kTextMost,L"\x25C6%ls",name);
        else CopyText(out,kTextMost,name);
    }

    Game* game_=nullptr;
    const Texts* texts_=nullptr;
    bool ready_=false;
    int shown_=kStockClasses;
    int accessory_=-1;
    bool listening_=false;
    int outfit_=kMission, worn_=-1;
    bool unlocked_=false, chosen41_=false;
    bool offered41_[kClasses]{};
    bool havePalette_[kClasses]{};
    Palette palette_[kClasses]{};
    bool haveArmor_[kClasses]{};
    Armor armor_[kClasses]{};
    const wchar_t* note_=nullptr;
};

}  // namespace crew::armory::look
