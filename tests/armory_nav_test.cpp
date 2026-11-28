// 出击准备 hub (src/armory_nav.h), offline: the focus moves over the class buttons and card rows (empty rows skipped),
// a class button / LT / RT write the class at once (no browsing another class), a card opens its page as a drawer on
// its row and B closes it back to the card (its edits committed, a failed commit keeps it), LB / RB in a drawer are the
// page's category, a drawer's sub tab writes the class (refused: it stays), Space / the sortie button ask the mission
// select, typing starts the weapons search, the presets' keys / chips, the room's 对战 card, the preview's spin, the
// bottom bar's keys (at most six), the notice line, and a long random walk keeping every index in range and every View
// inside its capacity.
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

class FakePage : public Page {
public:
    int subs=0,rows=3,items=4,fields=2;
    int commits=0,searches=0,typed=0,alt=0,cycles=0;
    bool failCommit=false,dirty=false,typing=false;
    const wchar_t* Name() const noexcept override { return L"P"; }
    int Subs() const noexcept override { return subs; }
    const wchar_t* SubName(int) const noexcept override { return L"S"; }
    int Rows(int) const noexcept override { return rows; }
    void RowLine(int,int row,Line* out) const noexcept override {
        std::swprintf(out->label,kTextMost,L"row %d",row);
        std::swprintf(out->value,kTextMost,L"value %d",row);
    }
    int Items(const Pos&) const noexcept override { return items; }
    void ItemLine(const Pos&,Line* out) const noexcept override { CopyText(out->label,kTextMost,L"item"); }
    int Fields(const Pos&) const noexcept override { return fields; }
    void FieldLine(const Pos&,Line* out) const noexcept override { CopyText(out->label,kTextMost,L"field"); }
    bool Step(const Pos&,int) noexcept override { dirty=true;return true; }
    bool Commit(wchar_t* why,std::size_t cap) noexcept override {
        ++commits;
        if(failCommit){CopyText(why,cap,L"nope");return false;}
        dirty=false;
        return true;
    }
    bool Key(Pos&,int,int key,const Input&) noexcept override {
        if(typing){
            if(key==kCancel || key==kConfirm){typing=false;return true;}
            return false;
        }
        if(key==kSearch){++searches;typing=true;return true;}
        if(key==kAltPrev || key==kAltNext){++alt;return true;}
        return false;
    }
    bool Typing() const noexcept override { return typing; }
    void Type(const wchar_t*,int n) noexcept override { typed+=n; }
    bool Cycle(const Pos&,int) noexcept override { ++cycles;return true; }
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
    FakePage weapons,squads,vehicles,look;
    FakeClasses classes;
    nv::Hub hub;
    nv::HubState h;
    Presets ps;
    Words w;
    nv::HubWords hw;
    Input held;   // what is held now
    Rig() {
        weapons.subs=6;look.subs=6;look.rows=3;
        hub.pages.page[nv::kWeapons]=&weapons;hub.pages.page[nv::kSquads]=&squads;
        hub.pages.page[nv::kVehicles]=&vehicles;hub.pages.page[nv::kLook]=&look;
        hub.classes=&classes;hub.preview=true;
        ps.count=2;ps.current=0;
        CopyText(ps.names[0],kTextMost,L"A");CopyText(ps.names[1],kTextMost,L"B");
        for(int k=0;k<nv::kHintCount;++k)hw.hint[k]=L"hint";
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
};

void Opening() {
    Rig r;
    Check(r.h.screen.open && r.h.drawer<0,"opens on the hub");
    Check(r.h.section==nv::kWeaponCards && r.h.index[nv::kWeaponCards]==0,"the focus starts on the first weapon card");
    // the key that opened it, still held, does nothing
    Input in;in.held[kConfirm]=true;
    Rig r2;
    nv::Open(r2.h,in,r2.hub);
    r2.Frame(in);
    Check(r2.h.drawer<0,"the opening key held does not open a drawer");
    // opened at a page: its drawer
    Rig r3;
    nv::Open(r3.h,Input{},r3.hub,nv::kSquads);
    Check(r3.h.drawer==nv::kSquads && r3.h.screen.column==0,"opened at a page: that drawer, on its list");
    r3.Tap(kCancel);
    Check(r3.h.drawer<0 && r3.h.screen.open,"B from it: the hub");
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
    // empty rows are skipped
    r.squads.rows=0;
    r.Tap(kDown);
    Check(r.h.section==nv::kVehicleCards,"down skips the empty squad row");
    r.Tap(kTabPrev);
    Check(r.h.section==nv::kWeaponCards,"LB: the previous row with cards");
    // windowing: more cards than shown
    r.vehicles.rows=9;
    r.Tap(kTabNext);
    for(int i=0;i<8;++i)r.Tap(kRight);
    Check(r.h.index[nv::kVehicleCards]==8 && r.h.first[nv::kVehicleCards]==5,"the row scrolls to show the focused card");
    const int n=nv::CardCount(r.hub,nv::kVehicleCards);
    Check(n==9+1,"vehicle cards: the vehicles and the look card (no 对战 off the room)");
}

void Classes() {
    Rig r;
    r.Tap(kUp);
    r.Tap(kRight);r.Tap(kRight);
    const nv::HubEffects e=r.Tap(kConfirm);
    Check(r.classes.cur==2 && e.classChanged,"confirm on a class button writes it");
    r.Tap(kSubNext);
    Check(r.classes.cur==3,"RT: the next class");
    r.Tap(kSubNext);
    Check(r.classes.cur==0,"wrapping");
    r.classes.refuse=true;
    r.Tap(kSubPrev);
    Check(r.classes.cur==0 && r.h.screen.note[0],"refused: stays, says why");
    r.classes.refuse=false;
    // a click on a class button
    const skin::Rect b=nv::geo::ClassButton(1,4);
    r.Click(b.x0+5,b.y0+5);
    Check(r.classes.cur==1,"a click on a class button writes it");
}

void Drawers() {
    Rig r;
    r.Tap(kRight);
    Input in;in.held[kConfirm]=true;
    r.Frame(in);
    Check(r.h.drawer==nv::kWeapons && r.h.screen.pos.row==1 && r.h.screen.column==1,"a weapon card: its page on its slot's items");
    Check(r.h.screen.pos.sub==r.classes.cur,"the drawer's class is the player's");
    // the key that opened it, still held, does not fire again in it
    r.Frame(in);
    Check(r.h.screen.column==1,"the opening confirm held does nothing in the drawer");
    r.Frame(Input{});
    r.Tap(kTabNext);
    Check(r.weapons.alt==1,"RB in a drawer: the page's category");
    r.Tap(kSubNext);
    Check(r.classes.cur==1 && r.h.screen.pos.sub==1,"RT in a weapons drawer writes the class; the page follows");
    r.Tap(kConfirm);   // to the details
    Check(r.h.screen.column==2,"confirm: the details");
    r.Tap(kRight);
    Check(r.weapons.dirty,"an edit");
    r.Tap(kCancel);
    Check(r.h.drawer==nv::kWeapons && r.h.screen.column==1,"B in the details: back to the items");
    r.weapons.failCommit=true;
    r.Tap(kCancel);
    Check(r.h.drawer==nv::kWeapons && r.h.screen.note[0],"a failed commit keeps the drawer, says why");
    r.weapons.failCommit=false;
    r.Tap(kCancel);
    Check(r.h.drawer<0 && !r.weapons.dirty && r.h.screen.open,"B closes the drawer, its edits written (no prompt)");
    Check(r.h.section==nv::kWeaponCards && r.h.index[nv::kWeaponCards]==1,"back on the card it came from");
    // a sub tab clicked in a drawer writes the class
    r.Tap(kConfirm);
    const skin::Rect tab=crew::armory::detail::SubTab(r.weapons,3);
    r.Click(tab.x0+4,tab.y0+4);
    Check(r.classes.cur==3 && r.h.screen.pos.sub==3,"a sub tab: the class written, the page on it");
    r.classes.refuse=true;
    const skin::Rect tab0=crew::armory::detail::SubTab(r.weapons,0);
    r.Click(tab0.x0+4,tab0.y0+4);
    Check(r.classes.cur==3 && r.h.screen.pos.sub==3,"refused: the page stays on the player's class");
    r.classes.refuse=false;
    // a class written elsewhere (a preset switch): the page follows
    r.classes.cur=0;
    r.Frame(Input{});
    Check(r.h.screen.pos.sub==0,"the page follows the player's class");
    // squads: Z / C stay the page's (its camera)
    r.Tap(kCancel);
    r.Tap(kDown);
    r.Tap(kConfirm);
    Check(r.h.drawer==nv::kSquads,"a squad card: the squad page");
    r.Tap(kSubNext);
    Check(r.squads.cycles==1 && r.classes.cur==0,"RT in the squad drawer: its camera, not the class");
    // a right click on nothing closes it
    r.Click(1000,600,kMouseRight);
    Check(r.h.drawer<0,"a right click on nothing: back to the hub");
    // the look card opens the look page
    r.Tap(kDown);
    for(int i=0;i<3;++i)r.Tap(kRight);
    r.Tap(kConfirm);
    Check(r.h.drawer==nv::kLook,"the look card: the look page");
}

void Sortie() {
    Rig r;
    nv::HubEffects e=r.Tap(kSortie);
    Check(e.sortie && !r.h.screen.open,"Space: the mission select");
    Rig r2;
    r2.Tap(kConfirm);
    r2.Tap(kConfirm);r2.Tap(kRight);
    e=r2.Tap(kSortie);
    Check(e.sortie && r2.weapons.commits>0 && !r2.weapons.dirty && !r2.h.screen.open,"from a drawer: its edits written first");
    Rig r3;
    e=r3.Click((nv::geo::kSortie.x0+nv::geo::kSortie.x1)/2,(nv::geo::kSortie.y0+nv::geo::kSortie.y1)/2);
    Check(e.sortie,"the sortie button");
    Rig r4;
    e=r4.Tap(kCancel);
    Check(e.fx.close && e.fx.backToTasks && !r4.h.screen.open,"B on the hub closes the screen (the runtime picks where)");
    Rig r5;
    e=r5.Tap(kToggle);
    Check(e.fx.close && !e.fx.backToTasks,"the toggle closes");
}

void Presets_() {
    Rig r;
    nv::HubEffects e=r.Tap(kDigit1+1);
    Check(e.fx.op==Op::switchTo && e.fx.index==1,"2: switch to the second preset");
    e=r.Tap(kStore);
    Check(e.fx.op==Op::store && e.fx.index==0,"X: store into the current");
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
}

void Typing() {
    Rig r;
    Input in;
    in.typed[0]=L'k';in.ntyped=1;
    r.Frame(in);
    Check(r.h.drawer==nv::kWeapons && r.weapons.searches==1 && r.weapons.typed==1 && r.h.screen.column==1,
          "typing a character: the weapons drawer's search with it");
    Rig r2;
    Input bound;
    bound.typed[0]=L'q';bound.typed[1]=L' ';bound.ntyped=2;
    r2.Frame(bound);
    Check(r2.h.drawer<0,"a key's own character does not start a search");
    Rig r3;
    r3.Tap(kConfirm);   // in the weapons drawer
    Input more;more.typed[0]=L'x';more.ntyped=1;
    r3.Frame(more);
    Check(r3.weapons.searches==1 && r3.weapons.typed==1,"typing in the weapons drawer starts its search");
    r3.Frame(more);
    Check(r3.weapons.typed==2,"then the page takes the characters (once each)");
}

void Room() {
    Rig r;
    r.hub.pvp=true;
    Check(nv::CardCount(r.hub,nv::kVehicleCards)==3+1+1,"the room: a 对战 card");
    r.Tap(kDown);r.Tap(kDown);
    for(int i=0;i<4;++i)r.Tap(kRight);
    const nv::HubEffects e=r.Tap(kConfirm);
    Check(e.pvp && !r.h.screen.open,"the 对战 card asks the 对战 pages");
    Rig host;
    host.hub.pvp=true;
    const nv::HubEffects he=host.Tap(kSortie);
    Check(he.sortie && !he.arm && !host.h.screen.open,"the room's host: Space is still the mission select");
}

// The room's guest (阶段 5): ≡ / Space / the button toggle 准备 and the screen stays; a 「房主选的关」 card opens the
// mission select; the room's layout narrows the cards for the member column, which Build draws.
// A text of the screen's layer, or of its bars (View::chrome).
bool Said(const View& v,const wchar_t* s) {
    for(int i=0;i<v.layer[0].nt;++i)if(!std::wcscmp(v.layer[0].texts[i].s,s))return true;
    const Chrome& c=v.chrome;
    if(c.top && (!std::wcscmp(c.title,s) || !std::wcscmp(c.subtitle,s) || !std::wcscmp(c.right,s)))return true;
    for(int i=0;i<c.keys;++i)if(!std::wcscmp(c.key[i].label,s))return true;
    return false;
}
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
    View v;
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
    const int commits=r.weapons.commits;
    e=r.Tap(kSortie);
    Check(e.arm && r.h.drawer==nv::kWeapons && r.h.screen.open && r.weapons.commits==commits,"in a drawer: 准备, it stays open");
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
    Check(d.h.drawer==nv::kSquads,"a click on a room card opens it");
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
    View v;
    nv::Build(r.h,r.hub,r.ps,r.w,r.hw,nullptr,&v);
    Check(v.open && v.layer[0].hole.W()==nv::geo::kPreviewHole.W() && v.layer[0].holeQuads>0,"the hub leaves the preview's hole");
    r.hub.preview=false;
    nv::Build(r.h,r.hub,r.ps,r.w,r.hw,nullptr,&v);
    Check(v.layer[0].hole.W()==0,"no preview: no hole");
}

void Bars() {
    Rig r;
    int hints[nv::kHintsShown];
    int n=nv::HintsOf(r.h,r.hub,r.ps,hints);
    Check(n>=4 && n<=nv::kHintsShown && hints[n-1]==nv::kHintBack && hints[0]==nv::kHintChange,"a card: change ... back");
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
    View v;
    nv::Build(r.h,r.hub,r.ps,r.w,r.hw,&st,&v);
    Check(v.layer[0].droppedTexts==0 && v.layer[0].quads.dropped==0,"the hub fits its layer");
    r.Tap(kDown);r.Tap(kConfirm);
    nv::Build(r.h,r.hub,r.ps,r.w,r.hw,&st,&v);
    Check(v.open && v.layer[0].nt>0 && v.layer[0].droppedTexts==0,"a drawer: the page drawn");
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
        if(rng()%41==0){r.weapons.rows=static_cast<int>(rng()%7);r.squads.rows=static_cast<int>(rng()%5);
                        r.vehicles.rows=static_cast<int>(rng()%12);}
        if(rng()%97==0)r.classes.refuse=!r.classes.refuse;
        if(rng()%53==0)r.weapons.failCommit=!r.weapons.failCommit;
        const nv::HubEffects e=r.Frame(in);
        Check(!(e.sortie && e.pvp),"one request a frame");
        if(!r.h.screen.open){nv::Open(r.h,Input{},r.hub);continue;}
        for(int s=0;s<nv::kSections;++s){
            const int n=nv::CardCount(r.hub,s);
            Check(r.h.index[s]>=0 && (n==0 || r.h.index[s]<n),"every index on a card");
            Check(r.h.first[s]>=0 && r.h.first[s]<=r.h.index[s] && r.h.index[s]<r.h.first[s]+nv::kVisible[s],"the focused card shown");
        }
        Check(r.h.drawer>=-1 && r.h.drawer<nv::kKinds,"the drawer one of the pages");
        if(r.h.drawer==nv::kWeapons)Check(r.h.screen.pos.sub==r.classes.cur,"the weapons drawer on the player's class");
        if(frame%97==0){
            static View v;
            nv::Build(r.h,r.hub,r.ps,r.w,r.hw,nullptr,&v);
            Check(v.layer[0].droppedTexts==0 && v.layer[0].quads.dropped==0 && v.layer[1].quads.dropped==0,"every View fits");
        }
    }
}
}  // namespace

int main() {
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
    Bars();
    RandomWalk();
    std::printf("armory_nav: %d checks passed\n",checks);
    return 0;
}
