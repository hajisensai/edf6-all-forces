// 整备 screen's shared pieces (src/armory_logic.h), offline: keys fire on the frame they go down (the opening key held
// does nothing), the menus over a page (src/armory_popup.h: store, undo, new / copy / rename with typed or suggested
// names, delete asking first, a book changed under it), drawn on their own layer, the room beside a drawn
// text, the world map handoff and arrival, and a long random walk over the menus keeping every
// effect well formed. Their keys and mouse: armory_nav_test, armory_walk_test.
#include "../src/i18n_lang.h"
#include "../src/armory_logic.h"
#include "../src/armory_popup.h"
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <iterator>
#include <random>
#include <string>

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
using namespace crew::armory;

Words MakeWords() {
    Words w;
    w.actions[kActStore]=L"更新";w.actions[kActNew]=L"新建";w.actions[kActUndo]=L"撤销";
    w.actions[kActCopy]=L"复制";w.actions[kActRename]=L"改名";w.actions[kActDelete]=L"删除";
    w.actions[kActShare]=L"分享";w.actions[kActImport]=L"导入";w.actions[kActTakeRoom]=L"收下";
    w.renameTitle=L"名称";
    w.suggest[0]=L"空战";w.suggest[1]=L"地面";w.nsuggest=2;
    return w;
}
Presets MakePresets(int count,int current) {
    Presets p;
    p.count=count;p.current=current;
    for(int i=0;i<count;++i)std::swprintf(p.names[i],kTextMost,L"方案%d",i+1);
    return p;
}

// A layer emptied (a static blank: a Layer is too big for the stack).
void Reset(Layer& l) { static const Layer blank{}; l=blank; }

// A menu's rows used by what they are (nav's MenuFrame fires the same).
struct Rig {
    State s;
    Presets ps=MakePresets(3,1);
    Words w=MakeWords();
    popup::Result r;
    Rig() { Open(s,Input{}); }
    // One pressed (one that cannot be used, or is not there, does nothing).
    Effects Use(int id) {
        Effects fx;
        r=popup::Result{};
        popup::Check(s,ps);
        focus::Spots all;
        popup::Spots(s,ps,2,&all);
        if(all.Usable(id))popup::Use(s,id,ps,w,&fx,&r);
        return fx;
    }
    Effects Act(int act) { return Use(popup::kAct+act); }
    Effects Yes() { return Use(popup::kYes); }
    void Type(const wchar_t* t) {
        Input in;
        for(;*t && in.ntyped<crew::ime::kTypedMost;++t)in.typed[in.ntyped++]=*t;
        popup::Type(s,in,false);
    }
    void Erase() { popup::Type(s,Input{},true); }
    void Menu(int current) { ps.current=current;s.popup=Popup::actions;popup::Check(s,ps); }
};

// A text over several rows: where they end (src/armory_logic.h Layer::SayWrapped).
void Wrapping() {
    static Layer l;
    const auto rows=[](const wchar_t* s,float chars,int most) {
        Reset(l);
        const int n=l.SayWrapped(s,0,0,10,0,chars*10.f,10,most);
        Check(n==l.nt && n==Layer::WrappedRows(s,10,chars*10.f,most),"as many rows as WrappedRows says");
        std::wstring all;
        for(int i=0;i<l.nt;++i)all+=(i ? L"|" : L"")+std::wstring(l.texts[i].s);
        return all;
    };
    Check(rows(L"直连地址只写有没有设置，IP 地址换成代号",14,4)==L"直连地址只写有没有设置，|IP 地址换成代号","IP 地址 stays whole");
    Check(rows(L"可能有玩家名、Steam 编号、房间信息",11,4)==L"可能有玩家名、|Steam 编号、房间信息","Steam 编号 stays whole");
    Check(rows(L"部屋の設定でIPを記号に",7.5f,4)==L"部屋の設定で|IPを記号に","nor is IP from what follows it without a space");
    Check(rows(L"一二三四五六七八。九十",8,4)==L"一二三四五六七|八。九十","no row starts with a full stop");
    Check(rows(L"一二三四五六「七八九」",7,4)==L"一二三四五六|「七八九」","or ends with an opening quote");
    Check(rows(L"地、二三四五六七八九十",8,4)==L"地、二三四五六七|八九十","a mark at its start does not leave a row empty");
    Check(rows(L"alpha beta gamma delta",7,4)==L"alpha beta|gamma delta","Latin text at its spaces");
    Check(rows(L"困难 \x00B7 任务编号 \x00B7 联机房间",12,4)==L"困难 \x00B7 任务编号 \x00B7|联机房间","a list at its marks");
}

void Opening() {
    // the key that opened the screen (still held) does not fire; released and pressed again it does
    State s;
    Input in;
    in.held[kConfirm]=true;
    Open(s,in);
    Check(s.open && s.popup==Popup::none && !detail::Pressed(s,in,kConfirm),"held opening key ignored");
    in.held[kConfirm]=false;
    Latch(s,in);
    in.held[kConfirm]=true;
    Check(detail::Pressed(s,in,kConfirm),"pressed again: pressed");
    s.popup=Popup::actions;
    Close(s);
    Check(!s.open && s.popup==Popup::none,"close drops the popup");
    Note(s,L"saved");
    Check(!std::wcscmp(s.note,L"saved") && s.noteFrames==kNoteFrames,"a note shown for its frames");
}

void Popups() {
    {
        Rig r;
        r.Menu(1);
        Check(popup::Home(r.s,r.ps)==popup::kAct+kActStore,"opens on 更新");
        Effects fx=r.Act(kActStore);
        Check(fx.op==Op::store && fx.index==1 && r.s.popup==Popup::none,"store");
        r.Menu(1);
        fx=r.Act(kActDelete);
        Check(fx.op==Op::none && r.s.popup==Popup::ask && popup::Home(r.s,r.ps)==popup::kNo && std::wcsstr(r.s.askTitle,L"方案2"),
              "delete asks first, by its name, on 取消");
        r.Use(popup::kNo);
        Check(r.s.popup==Popup::actions,"no: back to the actions");
        r.Act(kActDelete);
        fx=r.Yes();
        Check(fx.op==Op::remove && fx.index==1 && r.s.popup==Popup::none && r.r.confirmed<0,"yes: deleted");
        r.Menu(1);
        r.Act(kActCopy);
        Check(r.s.popup==Popup::rename && r.s.renameAction==kActCopy && std::wcscmp(r.s.renameText,L"方案2")==0,"copy starts from the name");
        r.Type(L"x");
        r.Erase();r.Erase();
        r.Type(L"B");
        fx=r.Yes();
        Check(fx.op==Op::copy && fx.index==1 && std::wcscmp(fx.name,L"方案B")==0,"copy with a typed name");
        r.Menu(1);
        r.Act(kActRename);
        popup::Suggest(r.s,r.w,1);
        Check(!std::wcscmp(r.s.renameText,L"空战"),"a pad picks a suggested name");
        popup::Suggest(r.s,r.w,1);
        Check(!std::wcscmp(r.s.renameText,L"地面"),"the next suggestion");
        popup::Suggest(r.s,r.w,1);
        Check(!std::wcscmp(r.s.renameText,L"空战"),"suggestions wrap");
        fx=r.Use(popup::kName);
        Check(fx.op==Op::rename && fx.index==1 && std::wcscmp(fx.name,L"空战")==0,"Enter in the box: renamed");
        r.Menu(1);
        r.Act(kActNew);
        Check(r.s.popup==Popup::rename && r.s.renameAction==kActNew && !r.s.renameText[0],"new starts empty");
        Check(r.Yes().op==Op::none && r.Use(popup::kName).op==Op::none && r.s.popup==Popup::rename,"an empty name is not taken");
        r.Type(L"N\x01");
        fx=r.Yes();
        Check(fx.op==Op::add && std::wcscmp(fx.name,L"N")==0,"new preset, control characters dropped");
        r.Menu(1);
        r.Act(kActRename);
        popup::Back(r.s);
        Check(r.s.popup==Popup::actions,"back from the name: one level, to the actions");
        popup::Back(r.s);
        Check(r.s.popup==Popup::none,"and then the page");
        r.Menu(0);
        fx=r.Use(popup::kBook+2);
        Check(fx.op==Op::switchTo && fx.index==2 && r.s.popup==Popup::actions,"another preset: switched, the menu stays");
        Check(r.Use(popup::kBook).op==Op::none,"the one in force: nothing to press");
        r.ps=MakePresets(kPresetMost,0);
        r.Menu(0);
        r.Act(kActNew);r.Act(kActCopy);r.Act(kActImport);
        Check(r.s.popup==Popup::actions,"a full book: no new, copy or import");
    }
    {   // what there is nothing for
        Rig r;
        r.Menu(1);
        Check(r.Act(kActUndo).op==Op::none && r.Act(kActTakeRoom).op==Op::none && r.s.popup==Popup::actions,"nothing to undo, no offer: inert");
        r.ps.canUndo=r.ps.roomOffer=true;
        Check(r.Act(kActUndo).op==Op::undo && r.s.popup==Popup::none,"撤回");
        r.Menu(1);
        Check(r.Act(kActTakeRoom).op==Op::takeRoom && r.s.popup==Popup::none,"收下");
        r.Menu(2);
        const Effects fx=r.Act(kActShare);
        Check(fx.op==Op::share && fx.index==2 && r.s.popup==Popup::none,"分享");
        r.Menu(-1);
        Check(popup::Home(r.s,r.ps)==popup::kAct+kActNew,"no preset in force: opens on 新建");
        for(const int a:{kActStore,kActShare,kActDelete,kActRename,kActCopy})Check(r.Act(a).op==Op::none && r.s.popup==Popup::actions,"no preset in force: inert");
        Check(r.Act(kActImport).op==Op::import,"导入 all the same");
    }
    {   // the book changed under the menu
        Rig r;
        r.Menu(2);
        r.Act(kActRename);
        r.ps=MakePresets(2,0);
        popup::Check(r.s,r.ps);
        Check(r.s.popup==Popup::none,"its preset gone: closed");
        r.Menu(0);
        r.Act(kActNew);
        r.ps=MakePresets(kPresetMost,0);
        popup::Check(r.s,r.ps);
        Check(r.s.popup==Popup::none,"the book filled under the name box: closed");
        r.ps=MakePresets(3,2);
        r.Menu(2);
        r.Act(kActDelete);
        r.ps=MakePresets(1,0);
        popup::Check(r.s,r.ps);
        Check(r.s.popup==Popup::none,"deleting a preset gone: closed");
        popup::Ask(r.s,42,L"T",L"V");
        popup::Check(r.s,r.ps);
        r.Yes();
        Check(r.r.confirmed==42 && r.s.popup==Popup::none,"a page's question: its control said yes to");
        r.s.popup=Popup::system;
        r.Use(popup::kSystem+1);
        Check(r.r.system==1 && r.s.popup==Popup::none,"a system row");
    }
}

bool Has(const Layer& l,const wchar_t* s) {
    for(int i=0;i<l.nt;++i)if(!std::wcscmp(l.texts[i].s,s))return true;
    return false;
}
void Drawing() {
    Rig r;
    static Layer layer;
    const focus::Focus f;
    const wchar_t* const system[2]={L"SYS0",L"SYS1"};
    const auto draw=[&]{ Reset(layer);popup::Build(r.s,f,r.ps,r.w,system,2,&layer);Check(!layer.quads.dropped && !layer.droppedTexts,"within capacity"); };
    draw();
    Check(layer.quads.n==0 && layer.nt==0,"no menu: nothing");
    r.Menu(1);
    draw();
    Check(Has(layer,L"方案2"),"the menu's preset");
    for(int i=0;i<kActCount;++i)Check(Has(layer,r.w.actions[i]),"its actions");
    for(int i=0;i<r.ps.count;++i)Check(Has(layer,r.ps.names[i]),"every preset listed beside them");
    r.Act(kActDelete);
    draw();
    Check(Has(layer,r.w.actions[kActDelete]) && Has(layer,L"删除方案「方案2」？"),"the delete question");
    popup::Back(r.s);
    r.Act(kActRename);
    CopyText(r.s.renameText,kTextMost,L"ab");
    draw();
    bool typed=false;
    for(int i=0;i<layer.nt;++i)typed=typed || !std::wcsncmp(layer.texts[i].s,L"ab",2);
    Check(Has(layer,r.w.renameTitle) && typed,"the name box");
    r.s.popup=Popup::system;
    draw();
    Check(Has(layer,L"SYS0") && Has(layer,L"SYS1"),"the system rows");
    layer.nt=Layer::kTextMost-1;
    wchar_t longHint[128];
    for(auto& ch:longHint)ch=L'x';
    longHint[127]=0;
    layer.Say(longHint,0,0,24,0);
    Check(layer.nt==Layer::kTextMost && layer.droppedTexts==0 && layer.texts[layer.nt-1].s[kTextMost-1]==0,
          "a long final text stays within its buffer");
}

// The room beside a drawn text (a row's label yielding to its value, the hint keys to the note).
void Fitting() {
    Text label;
    label.x=110;label.maxW=560;label.gap=12;label.align=Align::left;
    Text value;
    value.x=690;value.align=Align::right;
    const Edge drawn=EdgeOf(value,120);
    Check(drawn.on && drawn.x1==value.x && drawn.x0==value.x-120,"a right text's edge");
    Check(!EdgeOf(value,0).on,"nothing drawn: no edge");
    Check(RoomBeside(label,drawn)==drawn.x0-12-label.x,"the label up to the value, a gap before it");
    Check(RoomBeside(label,Edge{})==label.maxW,"no value drawn: the label's own width");
    Check(RoomBeside(label,EdgeOf(value,10))>RoomBeside(label,drawn),"a shorter value: more room for the label");
    Text keys;
    keys.x=160;keys.align=Align::left;keys.maxW=0;keys.gap=20;
    Check(RoomBeside(keys,Edge{true,900,1000})==900-20-160,"no width of its own: up to the other");
}

// A long random walk over the menus: every effect well formed.
void RandomWalk() {
    std::mt19937 rng(1234);
    for(int round=0;round<20;++round){
        Rig r;
        r.ps=MakePresets(1+static_cast<int>(rng()%kPresetMost),0);
        r.ps.canUndo=rng()%2!=0;
        r.ps.roomOffer=rng()%2!=0;
        for(int step=0;step<3000;++step){
            if(r.s.popup==Popup::none)r.Menu(static_cast<int>(rng()%(r.ps.count+1))-1);
            Effects fx;
            if(rng()%5==0){
                const wchar_t c=static_cast<wchar_t>(rng()%2 ? L'a'+rng()%26 : rng()%32);
                if(r.s.popup==Popup::rename)r.Type(std::wstring(1,c).c_str());
            }else if(rng()%6==0)popup::Back(r.s);
            else{
                focus::Spots all;
                popup::Spots(r.s,r.ps,2,&all);
                fx=r.Use(all.s[rng()%static_cast<unsigned>(all.n)].id);
            }
            Check(std::wcslen(r.s.renameText)<kTextMost,"name within its buffer");
            if(fx.op==Op::store || fx.op==Op::remove || fx.op==Op::copy || fx.op==Op::rename || fx.op==Op::share || fx.op==Op::switchTo)
                Check(fx.index>=0 && fx.index<r.ps.count,"an operation on a preset there");
            if(fx.op==Op::add || fx.op==Op::copy || fx.op==Op::rename)Check(fx.name[0]!=0,"a named operation has a name");
            if(fx.op==Op::add || fx.op==Op::copy)Check(r.ps.count<kPresetMost,"adds only with room");
            if(fx.op==Op::undo)Check(r.ps.canUndo,"undo only with something to undo");
            if(fx.op==Op::takeRoom)Check(r.ps.roomOffer,"收下 only with an offer");
        }
    }
}

// 整备 held drawn for the world map: through the key release and the press, the select coming over the screen; ended
// when nothing came (not pressed, nothing drawn by the second frame) or the screen has its input back.
void Handing() {
    HandoffState h;
    Check(!HandoffFrame(h,true,false),"none: nothing held");
    HandoffAsk(h);
    Check(HandoffFrame(h,true,false) && HandoffFrame(h,true,false),"asked: held while the key is released");
    HandoffPressed(h,true);
    Check(h.phase==Handoff::pressed,"pressed");
    Check(HandoffFrame(h,false,false) && h.phase==Handoff::away,"the screen lost its input: the select over it");
    Check(HandoffFrame(h,false,true) && HandoffFrame(h,false,false),"held while the select comes");
    Check(!HandoffFrame(h,true,false),"the screen has its input again: ended");
    HandoffAsk(h);HandoffPressed(h,true);
    Check(HandoffFrame(h,true,true) && h.phase==Handoff::away,"the select drew first: away too");
    HandoffAsk(h);HandoffPressed(h,true);
    Check(HandoffFrame(h,true,false),"one frame with input after the press: still waiting");
    Check(!HandoffFrame(h,true,false),"the second: nothing opened, ended");
    HandoffAsk(h);HandoffPressed(h,false);
    Check(h.phase==Handoff::none,"not pressed: ended");
    HandoffAsk(h);
    Check(!HandoffFrame(h,false,false),"input lost before the press: ended");
    HandoffPressed(h,true);
    Check(h.phase==Handoff::none,"a press with nothing held: nothing");
}

// 整备 opened from the map's title bar under the closing select: waits (drawn, nothing read) until its screen has its
// input, then the keys held at that frame are latched (the click / Q that asked it does not fire inside).
void Arriving() {
    Arrival a=Arrival::waiting;
    Check(ArrivalFrame(a,false)==ArrivalStep::waiting && ArrivalFrame(a,false)==ArrivalStep::waiting,"no input: waiting");
    Check(ArrivalFrame(a,true)==ArrivalStep::arrived && a==Arrival::none,"the input: arrived");
    Check(ArrivalFrame(a,true)==ArrivalStep::open && ArrivalFrame(a,false)==ArrivalStep::open,"then open (the usual contract)");
    State s;
    Input in;
    Open(s,in);
    in.held[kConfirm]=true;in.held[kTabPrev]=true;
    Check(detail::Pressed(s,in,kConfirm),"a key down since the open reads pressed");
    Latch(s,in);
    Check(!detail::Pressed(s,in,kConfirm) && !detail::Pressed(s,in,kTabPrev),"latched at the arrival: not pressed");
    in.held[kConfirm]=false;
    Latch(s,in);
    in.held[kConfirm]=true;
    Check(detail::Pressed(s,in,kConfirm),"released and pressed again: pressed");
}
// The stock soldier panel (a window of its own) is drawn with the stock picture only.
void StockPictures() {
    for(bool was:{false,true})for(bool painted:{false,true})
        Check(!StockPicture(true,true,was,painted),"整备's screen: never, painted this frame or not");
    Check(!StockPicture(true,false,false,false),"a screen not shown yet: nothing stock before 整备");
    Check(StockPicture(true,false,true,false),"a stock sub-screen over it: as stock");
    Check(StockPicture(false,true,false,false) && !StockPicture(false,true,false,true),"not taken over: stock unless 整备 painted");
}
}  // namespace

int main() {
    i18n::Use(i18n::kSource);   // the tests assert the source (zh-CN) texts
    Wrapping();
    Opening();
    Popups();
    Drawing();
    Fitting();
    RandomWalk();
    Handing();
    Arriving();
    StockPictures();
    std::printf("armory_logic: %d checks passed\n",checks);
    return 0;
}
