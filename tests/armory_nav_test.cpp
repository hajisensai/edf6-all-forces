// 出击准备 hub (src/armory_nav.h), offline, driven over fake Cards (one per Kind: a settable count, a Line per row) and
// fake DrawerViews (they count Open / Frame / Commit / Search, record what the shell hands them, refuse a Commit on
// demand): the focus moves over the class buttons and card rows (empty rows skipped), a class button / LT / RT write
// the class at once (refused: the notice says so), a card opens its drawer on its row and the player's class, B closes
// the drawer back to the card (its edits committed first, a failed commit keeps it and says why; a view that took the
// Cancel keeps it too), LT / RT go to the drawer unless it StepsClass, Space / the sortie button ask the mission
// select, typing on the hub starts the weapons drawer's search (typed in a drawer: its Search, once; its own search box
// on: the shell's keys off), the presets' keys / chips and the drawer's Takes, TakeNote, the room's 对战 card and the
// guest's 准备, the preview's spin, the bottom bar's keys (the hub's at most six, the drawer's from DrawerView::Hints),
// the notice line, and a long random walk keeping every index in range and every View inside its capacity.
#include "../src/armory_nav.h"
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <random>

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
using namespace crew::armory;
namespace nv=crew::armory::nav;

// One kind's cards: `n` of them whatever the class (what Count was last asked for is kept).
class FakeCards final : public nv::Cards {
public:
    int n=3;
    int swatches=0;
    const wchar_t* prefix=L"C";
    const wchar_t* value=L"";
    mutable int lastCls=-2,swatchCalls=0;
    int Count(int cls) const noexcept override { lastCls=cls;return n; }
    void CardLine(int cls,int row,Line* out) const noexcept override {
        lastCls=cls;
        std::swprintf(out->label,kTextMost,L"%ls %d",prefix,row);
        CopyText(out->value,kTextMost,value);
    }
    int Swatches(int,std::uint32_t* out,int most) const noexcept override {
        ++swatchCalls;
        const int k=swatches<most ? swatches : most;
        for(int i=0;i<k;++i)out[i]=0xFF000000u+static_cast<std::uint32_t>(i)*0x1111u;
        return k;
    }
};

class FakeView final : public nv::DrawerView {
public:
    const FakeCards* cards=nullptr;
    int opens=0,openRow=-1,openCls=-2;
    int frames=0,commits=0,searches=0,searchN=0,hintN=2;
    int lastCls=-2,lastNtyped=-1;
    bool failCommit=false,typing=false,stepsClass=false,took=false;
    bool takes[kKeyCount]{};
    bool saw[kKeyCount]{};      // pressed in a Frame since Forget
    wchar_t lastSearch[8]{};
    wchar_t note[32]{};         // handed to TakeNote once
    void Forget() { for(bool& b:saw)b=false; }
    void Open(int row,int cls) noexcept override {
        Check(row>=0 && cards && (row==0 || row<cards->n),"a drawer is opened on a real card");
        ++opens;openRow=row;openCls=cls;
    }
    bool Frame(const nv::DrawerKeys& k) noexcept override {
        ++frames;
        lastCls=k.cls;
        lastNtyped=k.in ? k.in->ntyped : -1;
        for(int i=0;i<kKeyCount;++i)if(k.press[i])saw[i]=true;
        return took;
    }
    void Build(Layer* base) const noexcept override {
        base->Say(L"DRAWER",100,100,20,skin::kText,Align::left,false,300);
    }
    int Hints(crew::uichrome::Key* out,int most) const noexcept override {
        static const wchar_t* const labels[8]={L"VH0",L"VH1",L"VH2",L"VH3",L"VH4",L"VH5",L"VH6",L"VH7"};
        const int k=hintN<most ? hintN : most;
        for(int i=0;i<k;++i)out[i]=crew::uichrome::Caps(labels[i%8],L"A",nullptr,L"Enter",nullptr);
        return k;
    }
    bool Commit(wchar_t* why,std::size_t cap) noexcept override {
        ++commits;
        if(failCommit){CopyText(why,cap,L"nope");return false;}
        return true;
    }
    bool Typing() const noexcept override { return typing; }
    bool Takes(int key) const noexcept override { return key>=0 && key<kKeyCount && takes[key]; }
    void Search(const wchar_t* chars,int n) noexcept override {
        ++searches;searchN+=n;
        for(int i=0;i<8;++i)lastSearch[i]=i<n ? chars[i] : 0;
    }
    bool TakeNote(wchar_t* out,std::size_t cap) noexcept override {
        if(!note[0])return false;
        CopyText(out,cap,note);
        note[0]=0;
        return true;
    }
    bool StepsClass() const noexcept override { return stepsClass; }
};

class FakeClasses final : public nv::Classes {
public:
    int n=4,cur=0,uses=0;
    bool refuse=false;
    int Count() const noexcept override { return n; }
    int Current() const noexcept override { return cur; }
    const wchar_t* Name(int) const noexcept override { return L"Class"; }
    bool Use(int cls) noexcept override {
        ++uses;
        if(refuse || cls<0 || cls>=n)return false;
        cur=cls;
        return true;
    }
};

struct Rig {
    FakeCards cards[nv::kKinds];
    FakeView views[nv::kKinds];
    FakeClasses classes;
    nv::Hub hub;
    nv::HubState h;
    Presets ps;
    Words w;
    nv::HubWords hw;
    FakeCards& weaponCards() { return cards[nv::kWeapons]; }
    FakeView& weapons() { return views[nv::kWeapons]; }
    FakeView& squads() { return views[nv::kSquads]; }
    FakeView& vehicles() { return views[nv::kVehicles]; }
    FakeView& look() { return views[nv::kLook]; }
    Rig() {
        cards[nv::kLook].n=1;
        cards[nv::kWeapons].prefix=L"W";cards[nv::kSquads].prefix=L"S";cards[nv::kVehicles].prefix=L"V";
        cards[nv::kLook].prefix=L"LOOKL";cards[nv::kLook].value=L"LOOKV";
        for(int k=0;k<nv::kKinds;++k){hub.cards[k]=&cards[k];hub.views[k]=&views[k];views[k].cards=&cards[k];}
        look().stepsClass=true;
        hub.classes=&classes;hub.preview=true;
        ps.count=2;ps.current=0;
        CopyText(ps.names[0],kTextMost,L"A");CopyText(ps.names[1],kTextMost,L"B");
        for(int k=0;k<nv::kHintCount;++k)hw.hint[k]=L"hint";
        hw.classFailed=L"CLASSFAIL";hw.look=L"LOOKHEAD";
        nv::Open(h,Input{},hub);
    }
    nv::HubEffects Frame(const Input& in) { return nv::Step(h,hub,ps,w,hw,in); }
    // A key pressed and released (two frames); the effects of the press.
    nv::HubEffects Tap(int key) {
        Input in;in.held[key]=true;
        const nv::HubEffects e=Frame(in);
        Frame(Input{});
        return e;
    }
    nv::HubEffects Click(float x,float y,int key=kMouseLeft) {
        Input in;in.pointer=true;in.x=x;in.y=y;
        Frame(in);
        in.held[key]=true;
        const nv::HubEffects e=Frame(in);
        in.held[key]=false;
        Frame(in);
        return e;
    }
    // The weapons drawer open on card `row`.
    void OpenWeapons(int row=0) {
        h.section=nv::kWeaponCards;h.index[nv::kWeaponCards]=row;
        Tap(kConfirm);
    }
};

// A text of the screen's layers (including floating toasts on layer 1), or of its bars (View::chrome).
bool Said(const View& v,const wchar_t* s) {
    for(int l=0;l<2;++l)
        for(int i=0;i<v.layer[l].nt;++i)if(!std::wcscmp(v.layer[l].texts[i].s,s))return true;
    const Chrome& c=v.chrome;
    if(c.top && (!std::wcscmp(c.title,s) || !std::wcscmp(c.subtitle,s) || !std::wcscmp(c.right,s)))return true;
    for(int i=0;i<c.keys;++i)if(!std::wcscmp(c.key[i].label,s))return true;
    return false;
}

void LocalPlayer() {
    Rig r;
    r.hub.flatShell=true;
    nv::Open(r.h,Input{},r.hub,nv::kWeapons);
    Check(!r.Tap(kNextPlayer).nextPlayer,"no player switch at solo HQ");
    r.hub.localPlayer=0;
    Input in;
    in.held[kNextPlayer]=true;
    Check(r.Frame(in).nextPlayer && !r.Frame(in).nextPlayer,"one local player switch per press");
    r.Frame(Input{});
    const auto button=nv::geo::kShellOffer;
    Check(r.Click(button.x0+3,button.y0+3).nextPlayer,"the split HQ player button switches the target");
    r.weapons().failCommit=true;
    Check(!r.Tap(kNextPlayer).nextPlayer,"a refused drawer commit keeps the old player");
    r.weapons().failCommit=false;
    r.weapons().typing=true;
    Check(!r.Tap(kNextPlayer).nextPlayer,"a search keeps its player");
    r.weapons().typing=false;
    r.hub.localPlayer=1;
    static View view;
    nv::Build(r.h,r.hub,r.ps,r.w,r.hw,nullptr,&view);
    Check(Said(view,L"2P  F1 / BACK"),"the active player and controls are visible");
    r.hub.pvp=true;
    r.ps.roomOffer=true;
    Check(!r.Tap(kNextPlayer).nextPlayer,"no player switch in an online room");
    Check(r.Click(button.x0+3,button.y0+3).fx.op==Op::takeRoom,"room offers keep the same click target");
}

void Opening() {
    Rig r;
    Check(r.h.screen.open && r.h.drawer<0,"opens on the hub");
    Check(r.h.section==nv::kWeaponCards && r.h.index[nv::kWeaponCards]==0,"the focus starts on the first weapon card");
    Check(r.weaponCards().lastCls==r.classes.cur,"the cards are asked for the player's class");
    // the key that opened it, still held, does nothing
    Input in;in.held[kConfirm]=true;
    Rig r2;
    nv::Open(r2.h,in,r2.hub);
    r2.Frame(in);
    Check(r2.h.drawer<0 && r2.weapons().opens==0,"the opening key held does not open a drawer");
    // opened at a drawer: that one, on its first card
    Rig r3;
    nv::Open(r3.h,Input{},r3.hub,nv::kSquads);
    Check(r3.h.drawer==nv::kSquads && r3.squads().opens==1 && r3.squads().openRow==0 && r3.squads().openCls==r3.classes.cur,
          "opened at a drawer: that drawer, on the player's class");
    Check(r3.weapons().opens==0,"no other drawer opened");
    r3.Tap(kCancel);
    Check(r3.h.drawer<0 && r3.h.screen.open && r3.squads().commits==1,"B from it: its edits written, the hub");
    // a kind with no view opens nothing
    Rig r4;
    r4.hub.views[nv::kSquads]=nullptr;
    nv::Open(r4.h,Input{},r4.hub,nv::kSquads);
    Check(r4.h.drawer<0,"opened at a drawer that has no view: the hub");
    r4.Tap(kDown);
    r4.Tap(kConfirm);
    Check(r4.h.drawer<0 && r4.h.screen.open,"a card whose kind has no view opens nothing");
}

void Moving() {
    Rig r;
    r.Tap(kUp);
    Check(r.h.section==nv::kClassRow,"up: the class buttons");
    r.Tap(kKeyS);
    Check(r.h.section==nv::kWeaponCards,"S: down again");
    r.Tap(kRight);r.Tap(kRight);r.Tap(kRight);
    Check(r.h.index[nv::kWeaponCards]==2,"right stops at the last card");
    r.Tap(kAltPrev);
    Check(r.h.index[nv::kWeaponCards]==1,"A (the keyboard's) moves left on the hub");
    // the stick's kAltPrev is not a cursor key
    Input in;in.held[kAltPrev]=true;in.stickKeys=1u<<kAltPrev;
    r.Frame(in);r.Frame(Input{});
    Check(r.h.index[nv::kWeaponCards]==1,"the right stick does not move the cursor");
    // the wheel
    Input wheel;wheel.wheel=1;
    r.Frame(wheel);
    Check(r.h.index[nv::kWeaponCards]==0,"the wheel up moves left");
    // empty rows are skipped
    r.cards[nv::kSquads].n=0;
    r.Tap(kDown);
    Check(r.h.section==nv::kVehicleCards,"down skips the empty squad row");
    r.Tap(kTabPrev);
    Check(r.h.section==nv::kWeaponCards,"LB: the previous row with cards");
    r.Tap(kUp);
    Check(r.h.section==nv::kClassRow,"up from the first card row: the class buttons");
    r.Tap(kUp);
    Check(r.h.section==nv::kClassRow,"up at the top stays");
    // windowing: more cards than shown
    r.cards[nv::kVehicles].n=9;
    r.Tap(kTabNext);
    Check(r.h.section==nv::kWeaponCards,"RB from the class buttons: the first card row");
    r.Tap(kTabNext);
    Check(r.h.section==nv::kVehicleCards,"RB: the next row with cards");
    for(int i=0;i<8;++i)r.Tap(kRight);
    Check(r.h.index[nv::kVehicleCards]==8 && r.h.first[nv::kVehicleCards]==8-nv::VisibleOf(r.hub,nv::kVehicleCards)+1,
          "the row scrolls to show the focused card");
    Check(nv::CardCount(r.hub,nv::kVehicleCards)==9+1,"vehicle cards: the vehicles and the look card (no 对战 off the room)");
    // the arrow of a long row pages it
    Rig a;
    a.cards[nv::kVehicles].n=9;
    const skin::Rect next=nv::geo::Arrow(nv::kVehicleCards,true);
    a.Click(next.x0+5,next.y0+5);
    const int vis=nv::VisibleOf(a.hub,nv::kVehicleCards);
    Check(a.h.first[nv::kVehicleCards]==vis && a.h.index[nv::kVehicleCards]>=vis && a.h.section==nv::kVehicleCards,
          "the row's › arrow shows the next cards");
    // no class known: no weapon cards (they are the class's)
    Rig n;
    n.classes.cur=-1;
    n.Frame(Input{});
    Check(nv::CardCount(n.hub,nv::kWeaponCards)==0 && n.h.section!=nv::kWeaponCards,"no class: no weapon cards, the focus elsewhere");
    // no cards at all: the focus stays in range
    Rig e;
    for(FakeCards& c:e.cards)c.n=0;
    e.Frame(Input{});
    e.Tap(kDown);e.Tap(kRight);e.Tap(kConfirm);
    Check(e.h.drawer<0 && e.h.section==nv::kClassRow,"no cards: only the class buttons are focusable");
}

void Classes() {
    Rig r;
    r.Tap(kUp);
    r.Tap(kRight);r.Tap(kRight);
    const nv::HubEffects e=r.Tap(kConfirm);
    Check(r.classes.cur==2 && e.classChanged,"confirm on a class button writes it");
    Check(r.weaponCards().lastCls==2,"the cards follow the class");
    r.Tap(kSubNext);
    Check(r.classes.cur==3,"RT: the next class");
    r.Tap(kSubNext);
    Check(r.classes.cur==0,"wrapping");
    r.Tap(kSubPrev);
    Check(r.classes.cur==3,"LT: the previous class, wrapping");
    r.classes.refuse=true;
    const int uses=r.classes.uses;
    nv::HubEffects ef=r.Tap(kSubPrev);
    Check(r.classes.cur==3 && r.classes.uses==uses+1 && !ef.classChanged && !std::wcscmp(r.h.screen.note,L"CLASSFAIL"),
          "refused: stays, says why");
    r.classes.refuse=false;
    // a click on a class button
    const skin::Rect b=nv::geo::ClassButton(1,4);
    r.Click(b.x0+5,b.y0+5);
    Check(r.classes.cur==1,"a click on a class button writes it");
    // the class already in force: not written again
    const int before=r.classes.uses;
    r.Click(b.x0+5,b.y0+5);
    Check(r.classes.uses==before,"the player's own class button writes nothing");
    // one class: LT / RT do nothing
    Rig one;
    one.classes.n=1;
    one.Tap(kSubNext);
    Check(one.classes.uses==0,"one class: LT / RT write nothing");
}

void Drawers() {
    Rig r;
    r.Tap(kRight);
    Input in;in.held[kConfirm]=true;
    r.Frame(in);
    Check(r.h.drawer==nv::kWeapons && r.weapons().opens==1 && r.weapons().openRow==1 && r.weapons().openCls==r.classes.cur,
          "a weapon card: its drawer on its row and the player's class");
    Check(r.squads().opens==0,"no other drawer opened");
    // the key that opened it, still held, does not fire again in it
    r.Frame(in);
    Check(!r.weapons().saw[kConfirm],"the opening confirm held does nothing in the drawer");
    r.Frame(Input{});
    Check(r.weapons().frames>=2,"the open drawer is framed");
    r.Tap(kTabNext);
    Check(r.weapons().saw[kTabNext],"RB in a drawer: the drawer's");
    // LT / RT: the weapons drawer has them as its own, the class is not written
    r.Tap(kSubNext);
    Check(r.weapons().saw[kSubNext] && r.classes.uses==0 && r.classes.cur==0,"RT in a drawer that does not step the class: the drawer's");
    // the drawer follows the player's class written elsewhere
    r.classes.cur=2;
    r.Frame(Input{});
    Check(r.weapons().lastCls==2,"the drawer's class follows the player's");
    // B: a view that takes the Cancel keeps the drawer
    r.weapons().took=true;
    r.Tap(kCancel);
    Check(r.h.drawer==nv::kWeapons && r.weapons().commits==0,"B taken by the view: the drawer stays, nothing committed");
    r.weapons().took=false;
    // a failed commit keeps the drawer and says why
    r.weapons().failCommit=true;
    r.Tap(kCancel);
    Check(r.h.drawer==nv::kWeapons && !std::wcscmp(r.h.screen.note,L"nope") && r.weapons().commits==1,
          "a failed commit keeps the drawer, says why");
    View v;
    nv::Build(r.h,r.hub,r.ps,r.w,r.hw,nullptr,&v);
    Check(Said(v,L"nope"),"the drawer's bottom bar carries the note");
    r.weapons().failCommit=false;
    r.Tap(kCancel);
    Check(r.h.drawer<0 && r.weapons().commits==2 && r.h.screen.open,"B closes the drawer, its edits written first (no prompt)");
    Check(r.h.section==nv::kWeaponCards && r.h.index[nv::kWeaponCards]==1,"back on the card it came from");
    // a right click on nothing closes it too
    r.Tap(kConfirm);
    Check(r.h.drawer==nv::kWeapons,"reopened");
    r.Click(1000,600,kMouseRight);
    Check(r.h.drawer<0 && r.weapons().commits==3,"a right click on nothing: back to the hub, committed");
    // squads: Z / C stay the drawer's
    r.Tap(kDown);
    r.Tap(kConfirm);
    Check(r.h.drawer==nv::kSquads && r.squads().opens==1,"a squad card: the squad drawer");
    r.Tap(kSubNext);
    Check(r.squads().saw[kSubNext] && r.classes.uses==0,"RT in the squad drawer: its own");
    r.Tap(kCancel);
    // the look card: StepsClass, the hub writes the class and the view follows
    r.Tap(kDown);
    for(int i=0;i<3;++i)r.Tap(kRight);
    r.Tap(kConfirm);
    Check(r.h.drawer==nv::kLook && r.look().opens==1 && r.look().openRow==0,"the look card: the look drawer");
    r.classes.cur=0;
    r.look().Forget();
    r.Tap(kSubNext);
    Check(r.classes.cur==1 && r.classes.uses==1 && !r.look().saw[kSubNext] && r.look().lastCls==1,
          "RT in the look drawer: the class written, not the view's, which follows it");
    r.Tap(kSubPrev);
    Check(r.classes.cur==0 && !r.look().saw[kSubPrev] && r.look().lastCls==0,"LT: the previous class");
    r.classes.refuse=true;
    r.Tap(kSubNext);
    Check(r.classes.cur==0 && r.look().lastCls==0 && !std::wcscmp(r.h.screen.note,L"CLASSFAIL"),
          "refused: the drawer stays on the player's class, the note says why");
    r.classes.refuse=false;
    // a drawer with its search box on: the shell's keys are off
    Rig t;
    t.OpenWeapons();
    t.weapons().typing=true;
    t.weapons().Forget();
    nv::HubEffects e=t.Tap(kSortie);
    Check(!e.sortie && t.h.screen.open && t.weapons().saw[kSortie],"typing in a drawer: Space is the view's, not the sortie");
    e=t.Tap(kDigit1+1);
    Check(e.fx.op==Op::none && t.weapons().saw[kDigit1+1],"typing: a digit is the view's, not a preset");
    t.Tap(kCancel);
    Check(t.h.drawer==nv::kWeapons && t.weapons().commits==0,"typing: B does not close the drawer");
    t.weapons().typing=false;
    t.Tap(kCancel);
    Check(t.h.drawer<0,"search closed: B closes the drawer");
    // the view's note: on the notice of the drawer, and of the hub
    Rig n;
    n.OpenWeapons();
    wchar_t* note=n.weapons().note;
    CopyText(note,32,L"NOTE1");
    n.Frame(Input{});
    Check(!std::wcscmp(n.h.screen.note,L"NOTE1"),"a drawer's note shows on the notice");
    n.Tap(kCancel);
    CopyText(n.squads().note,32,L"NOTE2");
    n.Frame(Input{});
    Check(!std::wcscmp(n.h.screen.note,L"NOTE2"),"a note of a drawer, read on the hub, shows too");
}

void Sortie() {
    Rig r;
    nv::HubEffects e=r.Tap(kSortie);
    Check(e.sortie && !r.h.screen.open,"Space: the mission select");
    Rig r2;
    r2.OpenWeapons();
    r2.Tap(kRight);
    e=r2.Tap(kSortie);
    Check(e.sortie && r2.weapons().commits==1 && !r2.h.screen.open && r2.h.drawer<0,"from a drawer: its edits written first");
    Rig bad;
    bad.OpenWeapons();
    bad.weapons().failCommit=true;
    e=bad.Tap(kSortie);
    Check(!e.sortie && bad.h.screen.open && bad.h.drawer==nv::kWeapons && bad.h.screen.note[0],
          "from a drawer whose commit fails: it stays, no sortie");
    Rig r3;
    e=r3.Click((nv::geo::kSortie.x0+nv::geo::kSortie.x1)/2,(nv::geo::kSortie.y0+nv::geo::kSortie.y1)/2);
    Check(e.sortie,"the sortie button");
    Rig r4;
    e=r4.Tap(kCancel);
    Check(e.fx.close && e.fx.backToTasks && !r4.h.screen.open,"B on the hub closes the screen (the runtime picks where)");
    Rig r5;
    e=r5.Tap(kToggle);
    Check(e.fx.close && !e.fx.backToTasks,"the toggle closes");
    Rig r6;
    r6.OpenWeapons();
    e=r6.Tap(kToggle);
    Check(e.fx.close && !r6.h.screen.open && r6.h.drawer<0 && r6.weapons().commits==1,"the toggle in a drawer: committed, closed");
    Rig r7;
    e=r7.Click(1000,600,kMouseRight);
    Check(e.fx.close && e.fx.backToTasks,"a right click on nothing on the hub closes the screen");
}

void Presets_() {
    Rig r;
    nv::HubEffects e=r.Tap(kDigit1+1);
    Check(e.fx.op==Op::switchTo && e.fx.index==1,"2: switch to the second preset");
    e=r.Tap(kDigit1+5);
    Check(e.fx.op==Op::none,"a digit past the presets does nothing");
    e=r.Tap(kStore);
    Check(e.fx.op==Op::store && e.fx.index==0,"X: store into the current");
    r.ps.canUndo=true;
    e=r.Tap(kUndo);
    Check(e.fx.op==Op::undo,"Ctrl+Z: undo");
    r.ps.canUndo=false;
    r.Tap(kPresetMenu);
    Check(r.h.screen.popup==Popup::actions,"Y: the preset popup");
    int hints[nv::kHintsShown];
    Check(nv::HintsOf(r.h,r.hub,r.ps,hints)==0,"the popup says its own keys");
    r.Tap(kCancel);
    Check(r.h.screen.popup==Popup::none && r.h.screen.open,"B closes the popup only");
    const skin::Rect c=nv::geo::Chip(1);
    e=r.Click(c.x0+4,c.y0+4);
    Check(e.fx.op==Op::switchTo && e.fx.index==1,"a chip click switches");
    r.Click(c.x0+4,c.y0+4,kMouseRight);
    Check(r.h.screen.popup==Popup::actions && r.h.screen.popupTarget==1,"a right click on a chip: its popup");
    Rig n;
    n.ps.current=-1;
    e=n.Tap(kStore);
    Check(e.fx.op==Op::none,"no current preset: X stores nothing");

    // in a drawer: the shell commits the view first, then asks
    Rig d;
    d.OpenWeapons();
    e=d.Tap(kDigit1+1);
    Check(e.fx.op==Op::switchTo && e.fx.index==1 && d.weapons().commits==1 && d.h.drawer==nv::kWeapons,
          "a digit in a drawer: committed, then the switch (the drawer stays)");
    d.weapons().failCommit=true;
    e=d.Tap(kDigit1+1);
    Check(e.fx.op==Op::none && d.h.screen.note[0],"a digit in a drawer whose commit fails: nothing asked");
    d.weapons().failCommit=false;
    d.weapons().Forget();
    e=d.Tap(kStore);
    Check(e.fx.op==Op::store && e.fx.index==0 && !d.weapons().saw[kStore],"X in a drawer: committed, then store");
    d.weapons().takes[kStore]=true;
    const int commits=d.weapons().commits;
    e=d.Tap(kStore);
    Check(e.fx.op==Op::none && d.weapons().saw[kStore] && d.weapons().commits==commits,"X taken by the view: its own, no store");
    d.ps.canUndo=true;
    e=d.Tap(kUndo);
    Check(e.fx.op==Op::undo,"Ctrl+Z in a drawer: undo");
    d.weapons().takes[kPresetMenu]=true;
    d.Tap(kPresetMenu);
    Check(d.h.screen.popup==Popup::none && d.weapons().saw[kPresetMenu],"Y taken by the view: no popup");
    d.weapons().takes[kPresetMenu]=false;
    d.Tap(kPresetMenu);
    Check(d.h.screen.popup==Popup::actions,"Y in a drawer: the popup over it");
    const int frames=d.weapons().frames;
    d.Frame(Input{});
    Check(d.weapons().frames==frames,"a popup over a drawer: the view is not framed");
    View v;
    nv::Build(d.h,d.hub,d.ps,d.w,d.hw,nullptr,&v);
    Check(!Said(v,L"VH0"),"a popup over a drawer: the bottom bar says the popup's own");
    d.Tap(kCancel);
    Check(d.h.screen.popup==Popup::none && d.h.drawer==nv::kWeapons,"B closes the popup, not the drawer");
}

void Typing() {
    Rig r;
    Input in;
    in.typed[0]=L'k';in.ntyped=1;
    r.Frame(in);
    Check(r.h.drawer==nv::kWeapons && r.weapons().opens==1 && r.weapons().searches==1 && r.weapons().searchN==1 &&
          r.weapons().lastSearch[0]==L'k',"typing a character: the weapons drawer's search with it");
    Rig r2;
    Input bound;
    bound.typed[0]=L'q';bound.typed[1]=L' ';bound.ntyped=2;
    r2.Frame(bound);
    Check(r2.h.drawer<0 && r2.weapons().searches==0,"a key's own character does not start a search");
    Rig r2b;
    Input mixed;
    mixed.typed[0]=L'q';mixed.typed[1]=L'x';mixed.typed[2]=L'y';mixed.ntyped=3;
    r2b.Frame(mixed);
    Check(r2b.weapons().searchN==2 && r2b.weapons().lastSearch[0]==L'x' && r2b.weapons().lastSearch[1]==L'y',
          "the search takes the characters from the first one no key uses");
    // opened on the focused weapon card, else the first
    Rig r2c;
    r2c.Tap(kRight);r2c.Tap(kRight);
    r2c.Frame(in);
    Check(r2c.weapons().openRow==2,"the search opens on the focused weapon card");
    Rig r2d;
    r2d.Tap(kDown);
    r2d.Frame(in);
    Check(r2d.h.drawer==nv::kWeapons && r2d.weapons().openRow==0,"the search from another row: the first weapon card");
    // Tab: the search with no characters
    Rig tab;
    tab.Tap(kSearch);
    Check(tab.h.drawer==nv::kWeapons && tab.weapons().searches==1 && tab.weapons().searchN==0,"Tab: the weapons drawer's search box");
    // no weapons drawer / no weapon cards: nothing starts
    Rig nov;
    nov.hub.views[nv::kWeapons]=nullptr;
    nov.Frame(in);
    Check(nov.h.drawer<0,"no weapons drawer: typing opens nothing");
    Rig noc;
    noc.cards[nv::kWeapons].n=0;
    noc.Frame(in);
    Check(noc.h.drawer<0 && noc.weapons().searches==0,"no weapon cards: typing opens nothing");
    // in a drawer: its Search, the characters not handed on
    Rig r3;
    r3.OpenWeapons();
    Input more;more.typed[0]=L'x';more.ntyped=1;
    r3.Frame(more);
    Check(r3.weapons().searches==1 && r3.weapons().searchN==1 && r3.weapons().lastNtyped==0,
          "typing in a drawer: its Search once, the characters not typed twice");
    r3.weapons().typing=true;
    r3.Frame(more);
    Check(r3.weapons().searches==1 && r3.weapons().lastNtyped==1,"its search box on: the characters are the view's own");
}

void Room() {
    Rig r;
    r.hub.pvp=true;
    Check(nv::CardCount(r.hub,nv::kVehicleCards)==3+1+1,"the room: a 对战 card");
    r.Tap(kDown);r.Tap(kDown);
    for(int i=0;i<4;++i)r.Tap(kRight);
    const nv::HubEffects e=r.Tap(kConfirm);
    Check(e.pvp && !r.h.screen.open,"the 对战 card asks the 对战 pages");
    Check(r.vehicles().opens==0 && r.look().opens==0,"the 对战 card opens no drawer");
    Rig host;
    host.hub.pvp=true;
    const nv::HubEffects he=host.Tap(kSortie);
    Check(he.sortie && !he.arm && !host.h.screen.open,"the room's host: Space is still the mission select");
}

// The room's guest (阶段 5): ≡ / Space / the button toggle 准备 and the screen stays; a 「开房者选的关」 card opens the
// mission select; the room's layout narrows the cards for the member column, which Build draws.
void RoomGuest() {
    Rig r;
    r.hub.pvp=true;r.hub.guest=true;
    r.hw.ready=L"READY";r.hw.unready=L"UNREADY";r.hw.sortie=L"SORTIE";r.hw.select=L"HOSTPICK";r.hw.hintArm=L"HINTARM";
    r.hw.hint[nv::kHintSortie]=L"HINTSORTIE";
    Check(nv::CardCount(r.hub,nv::kVehicleCards)==3+1+1+1,"the guest: a 对战 card and the host's mission card");
    nv::HubEffects e=r.Tap(kSortie);
    Check(e.arm && !e.sortie && r.h.screen.open,"Space: 准备, the screen stays");
    e=r.Click((nv::geo::kSortie.x0+nv::geo::kSortie.x1)/2,(nv::geo::kSortie.y0+nv::geo::kSortie.y1)/2);
    Check(e.arm && !e.sortie && r.h.screen.open,"the button: 准备 too");
    static View v;
    nv::Build(r.h,r.hub,r.ps,r.w,r.hw,nullptr,&v);
    Check(Said(v,L"READY") && !Said(v,L"SORTIE") && Said(v,L"HINTARM") && !Said(v,L"HINTSORTIE"),
          "the button and the hint say 准备");
    Check(v.chrome.top && v.chrome.bottom && v.chrome.at>0 && v.chrome.at<=v.layer[0].quads.n,
          "the shared bars: over the background, under the chips");
    Check(!Said(v,L"PICKHEAD"),"no mission known: no mission block");
    r.hw.hostPick=L"PICKHEAD";r.hw.next=L"NEXTHEAD";r.hub.mission=L"M1 · PLACE";r.hub.missionDifficulty=L"DIFF HARD";
    nv::Build(r.h,r.hub,r.ps,r.w,r.hw,nullptr,&v);
    Check(Said(v,L"PICKHEAD") && !Said(v,L"NEXTHEAD") && Said(v,L"M1 · PLACE") && Said(v,L"DIFF HARD"),
          "the room's top bar: the host's mission and difficulty");
    r.hub.mission=L"";
    r.hub.armed=true;
    nv::Build(r.h,r.hub,r.ps,r.w,r.hw,nullptr,&v);
    Check(Said(v,L"UNREADY"),"armed: the button says 取消准备");
    // from a drawer: 准备 without leaving it, nothing committed
    r.Tap(kConfirm);
    Check(r.h.drawer==nv::kWeapons,"a weapon drawer");
    const int commits=r.weapons().commits;
    e=r.Tap(kSortie);
    Check(e.arm && r.h.drawer==nv::kWeapons && r.h.screen.open && r.weapons().commits==commits,"in a drawer: 准备, it stays open");
    r.Tap(kCancel);
    Check(r.h.drawer<0,"closed");
    // the host's mission card: the last vehicle card
    r.Tap(kDown);r.Tap(kDown);
    for(int i=0;i<5;++i)r.Tap(kRight);
    Check(nv::CardAt(r.hub,nv::kVehicleCards,r.h.index[nv::kVehicleCards]).special==nv::Special::select,"on the host's mission card");
    Check(r.h.first[nv::kVehicleCards]==6-nv::VisibleOf(r.hub,nv::kVehicleCards),"the row scrolled by the room's window");
    e=r.Tap(kConfirm);
    Check(e.sortie && !r.h.screen.open,"the host's mission card: the mission select");
    // the room's layout: the cards end before the member column; the panel drawn
    Rig d;
    d.hub.pvp=true;d.hub.guest=true;
    Check(nv::geo::Card(nv::kVehicleCards,nv::VisibleOf(d.hub,nv::kVehicleCards)-1,true).x1<=crew::armory::roomview::geo::kMembers.x0,
          "the room's cards leave the member column free");
    crew::armory::roomview::Panel panel;
    crew::armory::CopyText(panel.membersHead,crew::armory::kTextMost,L"MEMBERS");
    d.hub.room=&panel;
    nv::Build(d.h,d.hub,d.ps,d.w,d.hw,nullptr,&v);
    Check(Said(v,L"MEMBERS"),"the member column drawn");
    // a click on a room card hits by the room's layout
    const skin::Rect c=nv::geo::Card(nv::kSquadCards,1,true);
    d.Click(c.x0+5,c.y0+5);
    Check(d.h.drawer==nv::kSquads && d.squads().openRow==1,"a click on a room card opens it on its row");
}

void Preview() {
    Rig r;
    Input in;in.lookX=1.f;in.dt=0.05f;
    r.Frame(in);
    Check(r.h.spin.yaw>0.1f,"the right stick turns the preview");
    Input drag;drag.pointer=true;drag.x=300;drag.y=500;drag.held[kMouseLeft]=true;
    r.Frame(drag);
    const float before=r.h.spin.yaw;
    drag.x=350;
    r.Frame(drag);
    Check(r.h.spin.yaw>before,"dragging the preview turns it");
    static View v;
    nv::Build(r.h,r.hub,r.ps,r.w,r.hw,nullptr,&v);
    Check(v.open && v.layer[0].hole.W()==nv::geo::kPreviewHole.W() && v.layer[0].holeQuads>0,"the hub leaves the preview's hole");
    r.hub.preview=false;
    nv::Build(r.h,r.hub,r.ps,r.w,r.hw,nullptr,&v);
    Check(v.layer[0].hole.W()==0,"no preview: no hole");
    Rig off;
    off.hub.preview=false;
    Input spin;spin.lookX=1.f;spin.dt=0.05f;
    off.Frame(spin);
    Check(off.h.spin.yaw==0.f,"no preview: the stick turns nothing");
}

void Cards_() {
    Rig r;
    r.hw.weapons=L"WEAPONSHEAD";r.hw.empty=L"EMPTYROW";
    r.cards[nv::kLook].swatches=2;
    r.cards[nv::kSquads].n=0;
    static View v;
    nv::Build(r.h,r.hub,r.ps,r.w,r.hw,nullptr,&v);
    Check(Said(v,L"W 0") && Said(v,L"W 2") && Said(v,L"V 1"),"the cards' lines drawn");
    Check(Said(v,L"LOOKV") && Said(v,L"LOOKHEAD") && r.cards[nv::kLook].swatchCalls>0,"the look card: its value and swatches");
    Check(Said(v,L"EMPTYROW"),"a row with no cards says it is empty");
    Check(v.layer[0].droppedTexts==0 && v.layer[0].quads.dropped==0,"the hub fits its layer");
    // the look card opens the look drawer, the others their own kind on their row
    r.h.section=nv::kVehicleCards;r.h.index[nv::kVehicleCards]=1;
    r.Tap(kConfirm);
    Check(r.h.drawer==nv::kVehicles && r.vehicles().openRow==1,"a vehicle card: the vehicle drawer on its row");
    r.Tap(kCancel);
    r.h.index[nv::kVehicleCards]=3;
    r.Tap(kConfirm);
    Check(r.h.drawer==nv::kLook && r.look().openRow==0,"the look card: the look drawer on row 0");
    // a click on a card opens it
    Rig c;
    const skin::Rect rect=nv::geo::Card(nv::kSquadCards,1);
    c.Click(rect.x0+5,rect.y0+5);
    Check(c.h.drawer==nv::kSquads && c.squads().openRow==1,"a click on a card opens its drawer on its row");
    // a right click on a card: the preset popup, nothing opened
    Rig p;
    p.Click(rect.x0+5,rect.y0+5,kMouseRight);
    Check(p.h.drawer<0 && p.h.screen.popup==Popup::actions,"a right click on a card: the preset popup");
}

void Bars() {
    Rig r;
    int hints[nv::kHintsShown];
    int n=nv::HintsOf(r.h,r.hub,r.ps,hints);
    Check(n>=4 && n<=nv::kHintsShown && hints[n-1]==nv::kHintBack && hints[0]==nv::kHintChange,"a card: change ... back");
    r.classes.n=1;
    n=nv::HintsOf(r.h,r.hub,r.ps,hints);
    bool hasClass=false;
    for(int i=0;i<n;++i)if(hints[i]==nv::kHintClass)hasClass=true;
    Check(!hasClass,"one class: no LT / RT hint");
    r.classes.n=4;
    r.Tap(kUp);
    n=nv::HintsOf(r.h,r.hub,r.ps,hints);
    Check(n>=4 && n<=nv::kHintsShown && hints[0]==nv::kHintUseClass,"a class button: use ... back");
    StatusLines st;
    st.Add(L"one",false);st.Add(L"two",true);
    const wchar_t* text=nullptr;
    bool warn=false;
    Check(nv::NoticeOf(r.h,&st,&text,&warn)==1 && warn && std::wcscmp(text,L"two")==0,"the notice: a warning first");
    Note(r.h.screen,L"note");
    Check(nv::NoticeOf(r.h,&st,&text,&warn)==-1 && std::wcscmp(text,L"note")==0,"the notice: the screen's note first");
    static View v;
    nv::Build(r.h,r.hub,r.ps,r.w,r.hw,&st,&v);
    Check(v.layer[0].droppedTexts==0 && v.layer[0].quads.dropped==0,"the hub fits its layer");
    Check(v.chrome.bottom && v.chrome.keys>0 && v.chrome.keys<=nv::kHintsShown,"the hub's bottom bar: at most six keys");
    // a drawer: its page, its hints (at most what the bar has room for), the notice among them
    r.squads().hintN=100;
    r.Tap(kDown);r.Tap(kDown);r.Tap(kConfirm);
    Check(r.h.drawer==nv::kSquads,"a squad drawer");
    nv::Build(r.h,r.hub,r.ps,r.w,r.hw,&st,&v);
    Check(v.open && Said(v,L"DRAWER") && Said(v,L"VH0") && v.layer[0].droppedTexts==0,"a drawer: the view drawn, its keys on the bar");
    Check(v.chrome.keys<=crew::uichrome::kMostKeys,"a drawer's keys fit the bar");
    r.Tap(kCancel);
    // a drawer with fewer keys
    r.Tap(kConfirm);
    FakeView& open=r.views[r.h.drawer];
    open.hintN=0;
    nv::Build(r.h,r.hub,r.ps,r.w,r.hw,&st,&v);
    Check(!Said(v,L"VH0"),"a drawer with no keys: none on the bar");
    int none[nv::kHintsShown];
    Check(nv::HintsOf(r.h,r.hub,r.ps,none)==0,"in a drawer the hub's own hints are off");
}

void RandomWalk() {
    Rig r;
    std::mt19937 rng(1128);
    for(int frame=0;frame<40000;++frame){
        Input in;
        for(int k=0;k<kKeyCount;++k)if(rng()%23==0)in.held[k]=true;
        if(rng()%3==0){in.pointer=true;in.x=static_cast<float>(rng()%1920);in.y=static_cast<float>(rng()%1080);}
        if(rng()%31==0){in.typed[0]=static_cast<wchar_t>(L'a'+rng()%26);in.ntyped=1;}
        if(rng()%17==0)in.wheel=static_cast<int>(rng()%3)-1;
        if(rng()%41==0){
            r.cards[nv::kWeapons].n=static_cast<int>(rng()%7);r.cards[nv::kSquads].n=static_cast<int>(rng()%5);
            r.cards[nv::kVehicles].n=static_cast<int>(rng()%12);r.cards[nv::kLook].n=static_cast<int>(rng()%2);
        }
        if(rng()%97==0)r.classes.refuse=!r.classes.refuse;
        if(rng()%61==0){r.classes.n=static_cast<int>(rng()%9);r.classes.cur=static_cast<int>(rng()%static_cast<unsigned>(r.classes.n+1))-1;}
        if(rng()%53==0)r.weapons().failCommit=!r.weapons().failCommit;
        if(rng()%59==0)r.squads().failCommit=!r.squads().failCommit;
        if(rng()%43==0)r.vehicles().typing=!r.vehicles().typing;
        if(rng()%47==0)r.weapons().took=!r.weapons().took;
        if(rng()%67==0)r.look().stepsClass=!r.look().stepsClass;
        if(rng()%71==0)r.hub.pvp=!r.hub.pvp;
        if(rng()%73==0)r.ps.canUndo=!r.ps.canUndo;
        if(rng()%79==0)r.hub.views[nv::kSquads]=r.hub.views[nv::kSquads] ? nullptr : &r.views[nv::kSquads];
        int framed=0;
        for(const FakeView& v:r.views)framed-=v.frames;
        const nv::HubEffects e=r.Frame(in);
        for(const FakeView& v:r.views)framed+=v.frames;
        Check(framed<=1,"only the open drawer is framed");
        Check(!(e.sortie && e.pvp),"one request a frame");
        if(!r.h.screen.open){nv::Open(r.h,Input{},r.hub);continue;}
        for(int s=0;s<nv::kSections;++s){
            const int n=nv::CardCount(r.hub,s);
            Check(r.h.index[s]>=0 && (n==0 || r.h.index[s]<n),"every index on a card");
            Check(r.h.first[s]>=0 && r.h.first[s]<=r.h.index[s] && r.h.index[s]<r.h.first[s]+nv::VisibleOf(r.hub,s),
                  "the focused card shown");
        }
        Check(r.h.drawer>=-1 && r.h.drawer<nv::kKinds,"the drawer one of the kinds");
        if(r.h.drawer>=0 && r.hub.views[r.h.drawer])Check(r.views[r.h.drawer].opens>0,"an open drawer was opened");
        if(frame%97==0){
            static View v;
            nv::Build(r.h,r.hub,r.ps,r.w,r.hw,nullptr,&v);
            Check(v.layer[0].droppedTexts==0 && v.layer[0].quads.dropped==0 && v.layer[1].quads.dropped==0,"every View fits");
            Check(v.chrome.keys<=crew::uichrome::kMostKeys,"the bottom bar fits");
        }
    }
}
}  // namespace

int main() {
    LocalPlayer();
    Opening();
    Moving();
    Classes();
    Drawers();
    Sortie();
    Presets_();
    Typing();
    Room();
    RoomGuest();
    Preview();
    Cards_();
    Bars();
    RandomWalk();
    std::printf("armory_nav: %d checks passed\n",checks);
    return 0;
}
