// 整备 screen's shared pieces (src/armory_logic.h), offline: keys fire on the frame they go down (the opening key held
// does nothing), the preset popup's flows (store, undo, new / copy / rename with typed or suggested names, delete
// asking again, mouse and wheel, a book changed under it), the popup drawn on its own layer, the room beside a drawn
// text, the world map handoff and arrival, and a long random walk over the popup keeping every index in range and
// every effect well formed. The hub and its drawers are armory_nav_test / *_view_logic_test.
#include "../src/armory_logic.h"
#include "../src/armory_ui.h"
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
    w.confirmDelete=L"再按确认删除";
    w.renameTitle=L"名称";
    w.renameHint=L"rename keys";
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

// The popup driven one UI frame at a time the way the hub does (armory_nav.h): PopupStep, then the keys latched.
struct Rig {
    State s;
    Presets ps=MakePresets(3,1);
    Words w=MakeWords();
    Input in;
    Rig() { Open(s,in); }
    Effects Frame() {
        Effects fx;
        detail::PopupStep(s,in,ps,w,&fx);
        Latch(s,in);
        return fx;
    }
    // Press `k` for one frame then release it; the effects of the press.
    Effects Tap(int k) {
        in.held[k]=true;
        const Effects fx=Frame();
        in.held[k]=false;
        Frame();
        return fx;
    }
    Effects Click(float x,float y) {
        in.pointer=true;in.x=x;in.y=y;
        return Tap(kMouseLeft);
    }
    Effects Type(const wchar_t* t) {
        in.ntyped=0;
        for(;*t && in.ntyped<8;++t)in.typed[in.ntyped++]=*t;
        const Effects fx=Frame();
        in.ntyped=0;
        return fx;
    }
    void Ask(int target,int cursor=kActStore) {
        s.popup=Popup::actions;s.popupTarget=target;s.popupCursor=cursor;
    }
};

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
    // store, delete asks again, copy with a typed name, rename with a suggestion, new
    {
        Rig r;
        r.Ask(1);
        Effects fx=r.Tap(kConfirm);
        Check(fx.op==Op::store && fx.index==1 && r.s.popup==Popup::none,"popup store");
        r.Ask(1);
        r.Tap(kUp);
        Check(r.s.popupCursor==kActDelete,"popup cursor up wraps");
        fx=r.Tap(kConfirm);
        Check(fx.op==Op::none && r.s.popup==Popup::confirmDelete,"delete asks again");
        r.Tap(kCancel);
        Check(r.s.popup==Popup::actions,"cancel back to the actions");
        r.Tap(kConfirm);
        fx=r.Tap(kConfirm);
        Check(fx.op==Op::remove && fx.index==1 && r.s.popup==Popup::none,"delete confirmed");
        r.Ask(1,kActCopy);
        r.Tap(kConfirm);
        Check(r.s.popup==Popup::rename && r.s.renameAction==kActCopy && std::wcscmp(r.s.renameText,L"方案2")==0,
              "copy starts from the name");
        r.Type(L"x");
        r.Tap(kBackspace);r.Tap(kBackspace);
        r.Type(L"B");
        fx=r.Tap(kConfirm);
        Check(fx.op==Op::copy && fx.index==1 && std::wcscmp(fx.name,L"方案B")==0,"copy with a typed name");
        r.Ask(1,kActRename);
        r.Tap(kConfirm);
        r.Tap(kDown);
        Check(!std::wcscmp(r.s.renameText,L"空战"),"pad picks a suggested name");
        r.Tap(kDown);
        Check(!std::wcscmp(r.s.renameText,L"地面"),"the next suggestion");
        r.Tap(kDown);
        Check(!std::wcscmp(r.s.renameText,L"空战"),"suggestions wrap");
        fx=r.Tap(kConfirm);
        Check(fx.op==Op::rename && fx.index==1 && std::wcscmp(fx.name,L"空战")==0,"rename with a suggestion");
        r.Ask(1,kActNew);
        r.Tap(kConfirm);
        Check(r.s.popup==Popup::rename && r.s.renameAction==kActNew && !r.s.renameText[0],"new starts empty");
        fx=r.Tap(kConfirm);
        Check(fx.op==Op::none && r.s.popup==Popup::rename,"an empty name is not taken");
        r.Type(L"N\x01");
        fx=r.Tap(kConfirm);
        Check(fx.op==Op::add && std::wcscmp(fx.name,L"N")==0,"new preset, control characters dropped");
        r.Ask(1,kActRename);
        r.Tap(kConfirm);
        r.Tap(kCancel);
        Check(r.s.popup==Popup::none,"cancel the name");
        // full book: no new / copy
        r.ps=MakePresets(kPresetMost,0);
        r.Ask(0,kActNew);
        r.Tap(kConfirm);
        Check(r.s.popup==Popup::actions,"no new preset past the most");
        r.s.popupCursor=kActCopy;
        r.Tap(kConfirm);
        Check(r.s.popup==Popup::actions,"no copy past the most");
        r.Tap(kCancel);
        Check(r.s.popup==Popup::none,"cancel closes the popup");
        r.Ask(0);
        r.Tap(kPresetMenu);
        Check(r.s.popup==Popup::none,"the popup key closes it again");
    }
    // undo: dim and inert with nothing to undo
    {
        Rig r;
        r.Ask(1,kActUndo);
        Effects fx=r.Tap(kConfirm);
        Check(fx.op==Op::none && r.s.popup==Popup::actions,"撤销 with nothing to undo: inert");
        r.ps.canUndo=true;
        fx=r.Tap(kConfirm);
        Check(fx.op==Op::undo && r.s.popup==Popup::none,"the popup's 撤销");
    }
    // 分享 / 导入 / 收下 (src/preset_share.h): share acts on the target, import always asks the runtime (a full book is its
    // note), 收下 dim and inert without a room offer
    {
        Rig r;
        r.Ask(2,kActShare);
        Effects fx=r.Tap(kConfirm);
        Check(fx.op==Op::share && fx.index==2 && r.s.popup==Popup::none,"the popup's 分享 on its preset");
        r.Ask(-1,kActShare);
        fx=r.Tap(kConfirm);
        Check(fx.op==Op::none && r.s.popup==Popup::actions,"no target: nothing to share");
        r.s.popupCursor=kActImport;
        fx=r.Tap(kConfirm);
        Check(fx.op==Op::import && r.s.popup==Popup::none,"导入 with no target");
        r.ps=MakePresets(kPresetMost,0);
        r.Ask(0,kActImport);
        fx=r.Tap(kConfirm);
        Check(fx.op==Op::import,"导入 into a full book: the runtime refuses it with a note");
        r.Ask(0,kActTakeRoom);
        fx=r.Tap(kConfirm);
        Check(fx.op==Op::none && r.s.popup==Popup::actions,"收下 with no offer: inert");
        r.ps.roomOffer=true;
        fx=r.Tap(kConfirm);
        Check(fx.op==Op::takeRoom && r.s.popup==Popup::none,"the popup's 收下");
    }
    // no target (the hub's ＋ chip): only new and undo do something
    {
        Rig r;
        r.Ask(-1,kActStore);
        Effects fx=r.Tap(kConfirm);
        Check(fx.op==Op::none && r.s.popup==Popup::actions,"no target: no store");
        r.s.popupCursor=kActDelete;
        r.Tap(kConfirm);
        Check(r.s.popup==Popup::actions,"no target: no delete");
        r.s.popupCursor=kActNew;
        r.Tap(kConfirm);
        Check(r.s.popup==Popup::rename && r.s.renameAction==kActNew,"no target: new asks a name");
        r.Type(L"Z");
        fx=r.Tap(kConfirm);
        Check(fx.op==Op::add && !std::wcscmp(fx.name,L"Z"),"no target: new preset");
    }
    // the book changed under the popup: its target gone closes it; a new preset with the book full closes the name box
    {
        Rig r;
        r.Ask(2,kActRename);
        r.Tap(kConfirm);
        Check(r.s.popup==Popup::rename,"renaming 3");
        r.ps=MakePresets(2,0);
        r.Frame();
        Check(r.s.popup==Popup::none,"its preset gone: closed");
        r.Ask(2);
        r.Frame();
        Check(r.s.popup==Popup::actions && r.s.popupTarget==-1,"actions stay, their target dropped");
        r.Ask(0,kActNew);
        r.Tap(kConfirm);
        r.ps=MakePresets(kPresetMost,0);
        r.Frame();
        Check(r.s.popup==Popup::none,"the book filled under the name box: closed");
        r.ps=MakePresets(3,0);
        r.s.popup=Popup::confirmDelete;r.s.popupTarget=5;
        r.Frame();
        Check(r.s.popup==Popup::none,"deleting a preset gone: closed");
    }
    // mouse and wheel
    {
        Rig r;
        r.Ask(0);
        const skin::Rect line=detail::PopupLine(kActRename);
        r.Click(line.x0+5,line.y0+5);
        Check(r.s.popup==Popup::rename && r.s.renameAction==kActRename && r.s.popupCursor==kActRename,
              "click an action");
        r.Tap(kCancel);
        r.Ask(0);
        const skin::Rect box=detail::PopupBox();
        r.Click(box.x0+2,box.y0+2);
        Check(r.s.popup==Popup::actions,"a click in the box off the lines: nothing");
        r.Click(box.x0-20,box.y0-20);
        Check(r.s.popup==Popup::none,"a click outside the box closes it");
        r.Ask(0,kActStore);
        r.in.wheel=-1;
        r.Frame();
        r.in.wheel=0;
        Check(r.s.popupCursor==kActNew,"the wheel moves the cursor");
    }
}

bool Has(const Layer& l,const wchar_t* s) {
    for(int i=0;i<l.nt;++i)if(!std::wcscmp(l.texts[i].s,s))return true;
    return false;
}
// The popup on its own layer: the target, the actions, a dead action grey; the question; the name box with its caret.
void Drawing() {
    Rig r;
    static Layer layer;
    BuildPopup(r.s,r.ps,r.w,&layer);
    Check(layer.quads.n==0 && layer.nt==0,"no popup: nothing");
    r.Ask(1);
    BuildPopup(r.s,r.ps,r.w,&layer);
    Check(layer.quads.n>0 && layer.nt==1+kActCount+1+2*r.ps.count && !std::wcscmp(layer.texts[0].s,L"方案2"),"the popup's preset and its actions");
    Check(layer.texts[1+kActUndo].argb!=layer.texts[1+kActStore].argb,"nothing to undo: that line is off");
    for(int i=0;i<kActCount;++i)Check(detail::PopupBox().Contains(layer.texts[1+i].x,layer.texts[1+i].y),"every line inside the box");
    for(int i=0;i<r.ps.count;++i)Check(Has(layer,r.ps.names[i]) && detail::BookBox().Contains(detail::BookLine(i).x0+1,detail::BookLine(i).y1-1),
                                       "every preset listed beside them");
    Check(layer.quads.dropped==0 && layer.droppedTexts==0,"within capacity");
    Reset(layer);
    r.s.popup=Popup::confirmDelete;
    BuildPopup(r.s,r.ps,r.w,&layer);
    Check(Has(layer,L"方案2") && Has(layer,r.w.confirmDelete),"the delete question");
    Reset(layer);
    r.s.popup=Popup::rename;
    CopyText(r.s.renameText,kTextMost,L"ab");
    BuildPopup(r.s,r.ps,r.w,&layer);
    Check(Has(layer,r.w.renameTitle) && Has(layer,r.w.renameHint) && Has(layer,L"ab_"),"the name box with its caret");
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

// A long random walk over the popup: indexes in range, every effect well formed.
void RandomWalk() {
    std::mt19937 rng(1234);
    const int keys[]={kUp,kDown,kConfirm,kCancel,kBackspace,kPresetMenu,kMouseLeft};
    for(int round=0;round<20;++round){
        Rig r;
        r.ps=MakePresets(1+static_cast<int>(rng()%kPresetMost),0);
        r.ps.canUndo=rng()%2!=0;
        r.ps.roomOffer=rng()%2!=0;
        for(int step=0;step<3000;++step){
            if(r.s.popup==Popup::none)r.Ask(static_cast<int>(rng()%(r.ps.count+1))-1,static_cast<int>(rng()%kActCount));
            const int k=keys[rng()%std::size(keys)];
            r.in.pointer=true;r.in.x=static_cast<float>(rng()%1920);r.in.y=static_cast<float>(rng()%1080);
            Effects fx;
            if(rng()%5==0){
                const wchar_t c=static_cast<wchar_t>(rng()%2 ? L'a'+rng()%26 : rng()%32);
                fx=r.Type(std::wstring(1,c).c_str());
            }else{
                fx=r.Tap(k);
            }
            Check(r.s.popupCursor>=0 && r.s.popupCursor<kActCount,"cursor in range");
            Check(std::wcslen(r.s.renameText)<kTextMost,"name within its buffer");
            if(fx.op==Op::store || fx.op==Op::remove || fx.op==Op::copy || fx.op==Op::rename)
                Check(fx.index>=0 && fx.index<r.ps.count,"an operation on a preset there");
            if(fx.op==Op::add || fx.op==Op::copy || fx.op==Op::rename)Check(fx.name[0]!=0,"a named operation has a name");
            if(fx.op==Op::add || fx.op==Op::copy)Check(r.ps.count<kPresetMost,"adds only with room");
            if(fx.op==Op::undo)Check(r.ps.canUndo,"undo only with something to undo");
            if(fx.op==Op::share)Check(fx.index>=0 && fx.index<r.ps.count,"a share of a preset there");
            if(fx.op==Op::takeRoom)Check(r.ps.roomOffer,"收下 only with an offer");
            static Layer layer;
            Reset(layer);
            BuildPopup(r.s,r.ps,r.w,&layer);
            Check(layer.quads.dropped==0 && layer.droppedTexts==0,"popup within capacity");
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
}  // namespace

int main() {
    Opening();
    Popups();
    Drawing();
    Fitting();
    RandomWalk();
    Handing();
    Arriving();
    std::printf("armory_logic: %d checks passed\n",checks);
    return 0;
}
