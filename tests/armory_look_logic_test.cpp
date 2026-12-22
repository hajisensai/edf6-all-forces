// 整备「外观」（src/armory_look_logic.h 的 LookEdit、src/look_view_logic.h 的 LookView / LookCards）离线测试：假的游戏侧。
// 覆盖：GameStatus 偏移（与原版 0x882790 / 0x8817A3 / 0x8AD5DC 同一套）、色块 ARGB 换算、选项表（解锁 / 未解锁 /
// EDF4.1）、行值与 ◆、写外观 / 配色（写的是本兵种现在穿的外观那一块）、没写成时提示、新兵种 4 / 5、未就绪；
// 抽屉 LookView：按键移动 / 选择 / 换上、LT RT 换兵种、底栏键、3D 预览的洞、Build；卡片 LookCards：Count / CardLine / Swatches；
// 以及随机操作下的不变式。
#include "../src/look_view_logic.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <iterator>
#include <random>
#include <string>
#include <vector>
#include "../src/i18n_lang.h"

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
using namespace crew;
using namespace crew::armory;
using namespace crew::armory::look;
namespace lv=crew::armory::lookview;

struct Pick { int cls,outfit,ch,idx; };

struct FakeGame final : Game {
    bool ready=true;
    int accessory=-1;
    bool listening=false;
    int Accessory() const noexcept override { return accessory; }
    bool Listening() const noexcept override { return listening; }
    void Equip(int item) noexcept override { accessory=item; }
    void Listen(bool on) noexcept override { listening=on; }
    bool armorKnown=false;
    Armor armor{100,100,false,200.0f,8.0f};
    std::vector<Armor> armors;
    bool ReadArmor(int,Armor* out) const noexcept override { if(armorKnown)*out=armor;return armorKnown; }
    bool PickArmor(int,int points,bool fixed) noexcept override {
        if(fail)return false;
        armor.used=points;armor.fixed=fixed;armors.push_back(armor);
        return true;
    }
    int current=0, classes=6, outfit=kMission, mission=1;
    bool unlocked=true, chosen41=false, fail=false;
    bool offered41[kClasses]{true,true,true,true,false,false};
    Palette pal[kClasses][kOutfits]{};
    std::vector<Option> outfits;
    std::vector<Pick> colours;
    FakeGame() {
        for(int c=0;c<kClasses;++c)
            for(int o=0;o<kOutfits;++o){
                for(int ch=0;ch<kChannels;++ch){
                    pal[c][o].selected[ch]=o;   // 原版默认：选中号 = 外观号（0x88177C）
                    for(int i=0;i<kSwatches;++i){
                        float* f=pal[c][o].rgba[ch][i];
                        f[0]=static_cast<float>(i)/11.0f;f[1]=static_cast<float>(c)/5.0f;f[2]=static_cast<float>(ch);
                        f[3]=1.0f;
                    }
                }
            }
    }
    bool Ready() const noexcept override { return ready; }
    int CurrentClass() const noexcept override { return current; }
    int Classes() const noexcept override { return classes; }
    int Outfit() const noexcept override { return outfit; }
    int WornOutfit() const noexcept override { return outfit>=0 ? outfit : mission; }
    bool Unlocked() const noexcept override { return unlocked; }
    bool Edf41Offered(int cls) const noexcept override { return cls>=0 && cls<kClasses && offered41[cls]; }
    bool Edf41Chosen() const noexcept override { return chosen41; }
    bool PickOutfit(const Option& o) noexcept override {
        outfits.push_back(o);
        if(fail)return false;
        if(o.edf41)chosen41=true;
        else{chosen41=false;outfit=o.outfit;}
        return true;
    }
    bool ReadColours(int cls,int o,Palette* out) noexcept override {
        if(!ValidClass(cls) || !ValidOutfit(o))return false;
        *out=pal[cls][o];
        return true;
    }
    bool PickColour(int cls,int o,int ch,int idx) noexcept override {
        colours.push_back(Pick{cls,o,ch,idx});
        if(fail)return false;
        pal[cls][o].selected[ch]=idx;
        return true;
    }
};

Texts MakeTexts() {
    Texts t;
    t.name=L"外观";
    t.outfit=L"外观";t.primary=L"主色";t.secondary=L"副色";
    t.mission=L"随任务";t.numbered=L"外观 %d";t.colour=L"颜色 %d";t.edf41=L"EDF4.1 外观";
    t.locked=L"未解锁";t.failed=L"没写成";t.notReady=L"未载入";t.previewOther=L"只显示当前兵种";t.previewOff=L"预览关";
    t.hub=L"出击准备";t.hintRow=L"行";t.hintPick=L"选项";t.hintUse=L"换上";t.hintClass=L"兵种";t.hintBack=L"关闭";
    return t;
}

struct Rig {
    FakeGame game;
    Texts texts=MakeTexts();
    LookEdit edit;
    lv::LookView view;
    lv::LookCards cards;
    Input in;
    int cls=0;
    explicit Rig(bool previewOn=true) {
        edit.Attach(&game,&texts);
        view.Attach(&edit,previewOn);
        cards.Attach(&edit);
        view.Open(0,cls);
    }
    bool Frame(int key=-1) {
        nav::DrawerKeys k;
        k.in=&in;k.cls=cls;
        if(key>=0)k.press[key]=true;
        return view.Frame(k);
    }
    bool Tap(int key) { return Frame(key); }
    Line RowL(int c,int row) { Line l; edit.RowLine(c,row,&l); return l; }
    Line ItemL(int c,int row,int i) { Line l; edit.ItemLine(c,row,i,&l); return l; }
    std::wstring Item(int c,int row,int i) { return ItemL(c,row,i).label; }
    std::wstring Value(int c,int row) { return RowL(c,row).value; }
};

bool Said(const Layer& l,const wchar_t* s) {
    for(int i=0;i<l.nt;++i)if(std::wcscmp(l.texts[i].s,s)==0)return true;
    return false;
}

void Offsets() {
    // 0x882790：选中号在 +0x7070 + ((cls*4+outfit)*2+ch)*0xC4；0x8817A3：色块 idx*0x10；玩家 stride 0x3E60
    Check(SelectedOffset(0,0,0,0)==0x7070,"selected primary");
    Check(SelectedOffset(0,0,0,1)==0x7134,"selected secondary");
    Check(SelectedOffset(1,2,3,1)==0x3E60+0x7070+((2*4+3)*2+1)*0xC4,"selected p2 cls2 outfit3");
    Check(SwatchOffset(0,1,2,0,11)==0x6FB0+((1*4+2)*2)*0xC4+11*0x10,"swatch");
    // 新兵种 5 外观 3 的块还在 GameStatus 留的 10 兵种 × 4 外观里
    Check(ChannelOffset(0,5,3,1)+kChannelStride<=kGsColours+kColourClasses*kOutfits*kChannels*kChannelStride,
          "class 5 block inside");
    Check(kColourClasses*kOutfits*kChannels*kChannelStride<=kPlayerStride,"a player's blocks inside its stride");
    Check(kSwatches*kSwatchStride<=kSelected,"swatches before the selected index");
    Check(ValidColour(5,3,1,11) && !ValidColour(6,0,0,0) && !ValidColour(0,-1,0,0) && !ValidColour(0,0,2,0) &&
          !ValidColour(0,0,0,12),"valid colour");
}

void Colours() {
    const float red[4]{1,0,0,1}, mid[4]{0.5f,0.25f,1,0}, wild[4]{-1,2,0,1};
    Check(Argb(red)==0xFFFF0000u,"red");
    Check(Argb(mid)==0xFF8040FFu,"mid, alpha ignored");
    Check(Argb(wild)==0xFF00FF00u,"clamped");
    const float nanv[4]{std::nanf(""),0,0,1};
    Check(Argb(nanv)==0xFF000000u,"nan is 0");
}

void OptionTables() {
    Option o[kOptionMost];
    int n=Options(true,true,o);
    Check(n==6 && o[0].outfit==kMission && !o[0].edf41 && o[1].outfit==0 && o[4].outfit==3 && o[5].edf41,
          "unlocked with 4.1");
    Check(OptionIndex(o,n,2,false)==3 && OptionIndex(o,n,kMission,false)==0 && OptionIndex(o,n,1,true)==5,
          "option index");
    n=Options(true,false,o);
    Check(n==5 && OptionIndex(o,n,1,true)==2,"no 4.1 here: the stock outfit");
    n=Options(false,true,o);
    Check(n==2 && o[0].outfit==kMission && o[1].edf41,"locked: mission + 4.1");
    Check(OptionIndex(o,n,2,false)==-1,"locked: outfit 2 not offered");
    n=Options(false,false,o);
    Check(n==1,"locked, no 4.1");
}

void RowsAndValues() {
    Rig r;
    Check(r.edit.Classes()==6 && r.edit.Rows(0)==3 && r.edit.Rows(5)==3 && r.edit.Rows(6)==0 && r.edit.Rows(-1)==0,
          "six classes, three rows each");
    Line l=r.RowL(0,0);
    Check(std::wstring(l.value)==L"随任务","outfit value: mission");
    l=r.RowL(0,1);
    Check(std::wstring(l.value)==L"颜色 2" && l.chip==Argb(r.game.pal[0][1].rgba[0][1]),
          "primary of the worn (mission -> 1) outfit");
    r.game.classes=4;
    r.edit.Refresh();
    Check(r.edit.Classes()==4 && r.edit.Rows(4)==0,"4 stock classes when the game has 4");
    r.game.classes=-1;
    r.edit.Refresh();
    Check(r.edit.Classes()==4,"unknown: 4");
}

void PickOutfit() {
    Rig r;
    Check(r.edit.Items(0,0)==6 && r.edit.Current(0,0)==0,"outfit row: 6 options, mission current");
    Check(r.Item(0,0,0)==L"\x25C6随任务" && r.Item(0,0,3)==L"外观 3" && r.Item(0,0,5)==L"EDF4.1 外观","outfit items");
    Check(r.ItemL(0,0,3).acts,"item acts");
    Check(r.edit.Activate(0,0,3),"activate outfit 3");
    Check(r.game.outfits.size()==1 && r.game.outfits[0].outfit==2 && !r.game.outfits[0].edf41,"wrote outfit 2");
    Check(r.game.outfit==2 && r.Item(0,0,3)==L"\x25C6外观 3" && r.edit.Current(0,0)==3,"marked");
    Check(!r.edit.Activate(0,0,3) && r.game.outfits.size()==1,"the same outfit again: nothing written");
    Check(!r.edit.Activate(0,0,6) && !r.edit.Activate(0,0,-1),"out of range");
    Check(r.edit.Activate(0,0,5),"4.1");
    Check(r.game.chosen41 && r.game.outfits.back().edf41,"4.1 chosen");
    Check(r.Value(0,0)==L"EDF4.1 外观","row value 4.1");
    // 4.1 不在这个兵种（4 载具手）：显示原版外观格
    Check(r.Value(4,0)==L"外观 3" && r.edit.Items(4,0)==5,"class 4: no 4.1 option");
}

void PickColourWorn() {
    Rig r;
    r.game.outfit=kMission;r.game.mission=2;
    r.edit.Refresh();
    Check(r.edit.Current(0,2)==2,"current swatch is outfit 2's default");
    Check(r.Item(0,2,2)==L"\x25C6颜色 3" && r.ItemL(0,2,7).chip==Argb(r.game.pal[0][2].rgba[1][7]),"swatch items");
    Check(r.edit.Items(0,2)==kSwatches,"12 swatches");
    Check(r.edit.Activate(0,2,7),"activate swatch");
    Check(r.game.colours.size()==1 && r.game.colours[0].cls==0 && r.game.colours[0].outfit==2 &&
          r.game.colours[0].ch==1 && r.game.colours[0].idx==7,"wrote the worn outfit's secondary");
    Check(r.game.pal[0][2].selected[1]==7 && r.Value(0,2)==L"颜色 8","row value follows");
    Check(!r.edit.Activate(0,2,7) && r.game.colours.size()==1,"same swatch: nothing written");
    Check(r.edit.Activate(5,1,4),"class 5 primary");
    Check(r.game.colours.back().cls==5 && r.game.colours.back().outfit==2 && r.game.colours.back().ch==0 &&
          r.game.colours.back().idx==4,"class 5 primary written");
}

void Locked() {
    Rig r;
    r.game.unlocked=false;
    r.game.offered41[0]=false;
    r.edit.Refresh();
    Check(r.edit.Locked() && r.edit.Items(0,0)==1,"locked: mission only");
    Check(!r.edit.Activate(0,0,1) && r.game.outfits.empty(),"locked: outfit 2 does nothing");
    r.game.offered41[0]=true;
    r.edit.Refresh();
    Check(r.edit.Items(0,0)==2 && r.Item(0,0,1)==L"EDF4.1 外观","locked, 4.1 offered");
    r.game.unlocked=true;
    r.edit.Refresh();
    Check(!r.edit.Locked(),"unlocked");
}

void Failure() {
    Rig r;
    r.game.fail=true;
    Check(!r.edit.Activate(0,1,5),"failed write");
    Check(r.game.colours.size()==1 && r.game.pal[0][1].selected[0]==1,"failed: unchanged");
    wchar_t note[kTextMost]{};
    Check(r.edit.TakeNote(note,kTextMost) && std::wcscmp(note,L"没写成")==0,"failed note");
    Check(!r.edit.TakeNote(note,kTextMost),"note taken once");
}

void NotReady() {
    Rig r;
    r.game.ready=false;
    r.edit.Refresh();
    Check(!r.edit.Ready() && r.edit.Rows(0)==0 && !r.edit.CanPreview(0),"not ready: no rows");
    r.game.ready=true;
    r.game.outfit=kMission;r.game.mission=-1;   // 现在穿的读不到：只有外观行
    r.edit.Refresh();
    Check(r.edit.Rows(0)==1,"worn unknown: outfit row only");
    std::uint32_t sw[4];
    Check(r.edit.Swatches(0,sw,4)==0,"no swatches without a palette");
}

void Preview() {
    Rig r;
    Check(r.edit.CanPreview(0) && !r.edit.CanPreview(1),"preview only the current class");
    skin::Rect hole{};
    Check(r.view.Hole(&hole) && hole.x0==lv::geo::kHole.x0 && hole.y1==lv::geo::kHole.y1,"hole on the current class");
    r.cls=1;r.Frame();
    Check(r.view.Class()==1 && !r.view.Hole(&hole),"no hole on another class");
    static Layer b;
    b=Layer{};
    r.view.Build(&b);
    Check(Said(b,L"只显示当前兵种") && b.hole.W()==0,"preview-other said, no hole");
    Rig off(false);
    Check(!off.view.Hole(&hole),"preview off: no hole");
    b=Layer{};
    off.view.Build(&b);
    Check(Said(b,L"预览关"),"preview-off said");
    Rig lk;
    lk.game.unlocked=false;
    lk.edit.Refresh();
    b=Layer{};
    lk.view.Build(&b);
    Check(Said(b,L"未解锁"),"locked line said");
}

void ViewKeys() {
    Rig r;
    Check(r.view.StepsClass(),"LT / RT step the class");
    Check(r.view.Row()==0 && r.view.Item()==0 && r.view.Class()==0,"opened on the outfit row, current option");
    r.Tap(kRight);
    Check(r.view.Item()==1,"right: next option");
    r.Tap(kLeft);r.Tap(kLeft);
    Check(r.view.Item()==5,"left wraps");
    r.Tap(kDown);
    Check(r.view.Row()==1 && r.view.Item()==1,"down: next row, cursor on its current swatch");
    r.Tap(kDown);r.Tap(kDown);
    Check(r.view.Row()==2,"rows clamp");
    r.Tap(kUp);
    Check(r.view.Row()==1,"up");
    r.Tap(kKeyS);
    Check(r.view.Row()==2,"S = down");
    r.Tap(kKeyW);
    Check(r.view.Row()==1,"W = up");
    r.Tap(kRight);r.Tap(kRight);
    Check(r.view.Item()==3,"swatch cursor");
    r.Tap(kConfirm);
    Check(r.game.colours.size()==1 && r.game.colours[0].cls==0 && r.game.colours[0].outfit==1 &&
          r.game.colours[0].ch==0 && r.game.colours[0].idx==3,"confirm writes the primary swatch");
    Check(r.edit.Current(0,1)==3,"edit follows");
    r.Tap(kUp);
    Check(r.view.Row()==0 && r.view.Item()==0,"back to the outfit row");
    r.Tap(kRight);r.Tap(kRight);r.Tap(kRight);
    r.Tap(kConfirm);
    Check(r.game.outfits.size()==1 && r.game.outfits[0].outfit==2,"confirm writes the outfit (item 3 = outfit 2)");
    // LT / RT：外壳写兵种，抽屉跟着 DrawerKeys::cls
    r.cls=2;r.Tap(kDown);
    Check(r.view.Class()==2,"follows the class");
    Check(!r.Tap(kCancel),"Cancel is the shell's: the view doesn't take it");
    // 点击一个色块：选中并换上
    r.in.pointer=true;
    const skin::Rect t=lv::geo::Tile(1,9);
    r.in.x=(t.x0+t.x1)/2;r.in.y=(t.y0+t.y1)/2;
    r.Frame();
    Check(r.view.Row()==1 && r.view.Item()==9,"hover moves the cursor");
    Check(r.Tap(kMouseLeft) && r.game.colours.back().cls==2 && r.game.colours.back().ch==0 && r.game.colours.back().idx==9,
          "click uses the tile");
    r.in.pointer=false;
}

void ViewHints() {
    Rig r;
    uichrome::Key k[8];
    int n=r.view.Hints(k,8);
    Check(n==5 && k[n-1].right && std::wcscmp(k[n-1].label,L"关闭")==0,"five hints, back at the right end");
    Check(r.view.Hints(k,2)==2,"at most `most`");
    r.game.ready=false;
    r.Frame();
    n=r.view.Hints(k,8);
    Check(n>=1 && n<5 && k[n-1].right,"not ready: only the keys that still work");
}

void ViewBuild() {
    Rig r;
    static Layer b;
    b=Layer{};
    r.view.Build(&b);
    Check(b.nt>0 && Said(b,L"外观") && Said(b,L"主色") && Said(b,L"副色"),"title and the three sections");
    Check(Said(b,L"护甲与外观") && Said(b,L"\x6B66\x5668\x88C5\x5907"),"equipment sub-bar modes");
    Check(b.hole.W()>0 && b.holeQuads>0,"3D hole");
    r.game.ready=false;
    r.Frame();
    b=Layer{};
    r.view.Build(&b);
    Check(Said(b,L"未载入"),"not ready said");
}

void Cards() {
    Rig r;
    Check(r.cards.Count(0)==3 && r.cards.Count(7)==0,"card count follows the rows");
    Line l;
    r.cards.CardLine(0,0,&l);
    Check(std::wstring(l.label)==L"外观" && std::wstring(l.value)==L"随任务","card line: the outfit row");
    std::uint32_t sw[4]{};
    Check(r.cards.Swatches(0,sw,4)==2,"two swatches: primary, secondary");
    Check(sw[0]==Argb(r.game.pal[0][1].rgba[0][1]) && sw[1]==Argb(r.game.pal[0][1].rgba[1][1]),"worn colours");
    Check(r.cards.Swatches(0,sw,1)==1,"at most `most`");
    Check(r.cards.Swatches(9,sw,4)==0,"no class: none");
    lv::LookCards none;
    Check(none.Count(0)==0 && none.Swatches(0,sw,4)==0,"detached cards are empty");
}

void Accessories() {
    Rig r;
    Check(!r.edit.Activate(0,kRowAccessory,1),"no local slot for player two");
    r.game.accessory=0;
    r.texts.shareSource=L"Fushi source";
    r.texts.shareRange=L"40 m online";
    r.Frame();
    Check(r.edit.Rows(0)==5 && r.cards.Count(0)==3,"two local rows outside the outfit card");
    r.Tap(kDown);r.Tap(kDown);r.Tap(kDown);r.Tap(kRight);
    Check(r.view.Row()==kRowAccessory && r.view.Item()==1 && r.game.accessory==0,"focus does not start sharing");
    static Layer b;
    r.view.Build(&b);
    Check(Said(b,r.texts.shareSource) && Said(b,r.texts.shareRange),"sharing scope visible before equipping");
    r.Tap(kConfirm);
    Check(r.game.accessory==1 && r.edit.Current(5,kRowAccessory)==1,"the CD spans classes");
    r.Tap(kDown);r.Tap(kRight);r.Tap(kConfirm);
    Check(r.game.listening && r.game.accessory==1,"independent reception");
    const auto badge=lv::geo::Tile(kRowAccessory,2);
    const auto listen=lv::geo::Tile(kRowReceive,1);
    Check(badge.y1+54<lv::geo::Head(kRowReceive).y0 && listen.y1<lv::geo::kList.y1,"text and controls fit the panel");
    r.in.pointer=true;
    r.in.x=(badge.x0+badge.x1)/2;r.in.y=(badge.y0+badge.y1)/2;
    r.Tap(kMouseLeft);
    Check(r.game.accessory==2 && r.game.listening,"clicking the badge replaces the CD");
    r.game.mission=-1;
    r.Frame();
    Check(r.edit.Rows(0)==3 && r.edit.Section(0,1)==kRowAccessory,"local options independent of palette");
    Check(r.edit.Activate(0,1,0) && r.game.accessory==0,"unequip without a palette");
    Check(!r.edit.Activate(0,1,3) && !r.edit.Activate(0,2,2),"no out-of-range local option");
    Check(r.game.colours.empty() && r.game.outfits.empty(),"local controls never write GameStatus");
}

void ArmorRow() {
    Rig r;
    r.game.armorKnown=true;r.game.accessory=0;
    r.Frame();
    const int row=r.edit.Rows(0)-1;
    Check(row==5 && r.edit.Section(0,row)==kRowArmor && r.edit.Items(0,row)==kArmorItems,"the armor is the last row");
    Check(r.edit.Current(0,row)==0,"all the pickups: the maximum");
    Line l;
    r.edit.RowLine(0,row,&l);
    Check(std::wstring(l.value)==L"1000 / 1000","the row says the HP");
    Check(r.edit.Activate(0,row,2) && r.game.armor.fixed && r.game.armor.used==50 && r.edit.Current(0,row)==2,"60% of the HP: 600");
    Check(!r.edit.Activate(0,row,2) && r.game.armors.size()==1,"already it: not written");
    Check(r.edit.Activate(0,row,kArmorItems-1) && r.game.armor.used==0,"the class's own HP");
    Check(r.edit.Activate(0,row,0) && r.game.armor.used==100 && !r.game.armor.fixed,"the maximum follows the pickups again");
    r.game.armor.fixed=true;r.game.armor.used=33;r.Frame();
    Check(r.edit.Current(0,row)==-1,"the stock slider's own value stays");
    r.game.fail=true;
    Check(!r.edit.Activate(0,row,1),"not written");
    r.game.fail=false;
    const auto last=lv::geo::Tile(kRowArmor,kArmorItems-1);
    Check(last.y1<lv::geo::kList.y1 && last.x1<=lv::geo::kX1+0.5f,"the row fits the panel");
    r.in.pointer=true;r.in.x=(last.x0+last.x1)/2;r.in.y=(last.y0+last.y1)/2;
    r.Tap(kMouseLeft);
    Check(r.game.armor.used==0 && r.game.armor.fixed,"clicked");
    r.game.accessory=-1;r.Frame();
    Check(r.edit.Section(0,r.edit.Rows(0)-1)==kRowArmor,"player two has it too");
}

void RandomWalk() {
    std::mt19937 rng(20261128u);
    Rig r;
    const int keys[]={kUp,kDown,kLeft,kRight,kConfirm,kCancel,kKeyW,kKeyS};
    static Layer b;
    for(int i=0;i<3000;++i){
        r.Tap(keys[rng()%std::size(keys)]);
        if(rng()%97==0)r.game.unlocked=!r.game.unlocked;
        if(rng()%89==0)r.game.current=static_cast<int>(rng()%6);
        if(rng()%53==0)r.cls=static_cast<int>(rng()%6);
        if(rng()%211==0)r.game.ready=!r.game.ready;
        const int rows=r.edit.Rows(r.view.Class());
        Check(r.view.Class()>=-1 && r.view.Class()<kClasses,"class in range");
        Check(rows==0 || (r.view.Row()>=0 && r.view.Row()<rows),"row in range");
        Check(r.game.outfit>=kMission && r.game.outfit<kOutfits,"outfit in range");
        for(const Pick& p:r.game.colours)Check(ValidColour(p.cls,p.outfit,p.ch,p.idx),"colour pick valid");
        b=Layer{};
        r.view.Build(&b);
        Check(b.droppedTexts==0,"the layer holds it");
    }
}
}  // namespace

int main() {
    i18n::Use(i18n::kSource);   // the tests assert the source (zh-CN) texts; the game default is en
    Offsets();
    Colours();
    OptionTables();
    RowsAndValues();
    PickOutfit();
    PickColourWorn();
    Locked();
    Failure();
    NotReady();
    Preview();
    ViewKeys();
    ViewHints();
    ViewBuild();
    Cards();
    Accessories();
    ArmorRow();
    RandomWalk();
    std::printf("armory_look_logic: %d checks ok\n",checks);
    return 0;
}
