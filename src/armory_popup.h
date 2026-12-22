#pragma once
// 整备：盖在页面上的菜单（方案菜单、改名框、系统菜单、危险动作前的一问），纯逻辑。和页面同一套规矩：能点的是一张
// focus::Spots，编号触发；背后的页面在它打开时收不到任何输入（armory_nav.h Step）。Enter 在一问里默认停在「取消」。
#include "armory_ui.h"

namespace crew::armory::popup {
using namespace armory::detail;   // the boxes: MenuBox, MenuLine, BookLine, AskButton

enum Id : int { kAct=0,kBook=100,kSystem=200,kName=300,kNo=301,kYes=302 };

// The shell's part of what a menu row did.
struct Result { int system=-1,confirmed=-1; };   // a system row; the page's control the question said yes to

inline bool Have(const State& s,const Presets& ps) noexcept { return s.popupTarget>=0 && s.popupTarget<ps.count; }
inline bool ActUsable(const State& s,const Presets& ps,int i) noexcept {
    const bool have=Have(s,ps),full=ps.count>=kPresetMost;
    switch(i){
    case kActUndo:return ps.canUndo;
    case kActTakeRoom:return ps.roomOffer && !full;
    case kActNew:case kActImport:return !full;
    case kActCopy:return have && !full;
    default:return have;
    }
}
inline bool Danger(int act) noexcept { return act==kActDelete; }
inline skin::Rect NameField() noexcept { const skin::Rect r=MenuLine(kAskRows,0);return skin::Rect{r.x0,r.y0+2.f,r.x1,r.y1-2.f}; }
inline bool Inside(const State& s,int systems,float x,float y) noexcept {
    if(s.popup==Popup::actions)return PopupBox().Contains(x,y) || BookBox().Contains(x,y);
    return MenuBox(s.popup==Popup::system ? systems : kAskRows).Contains(x,y);
}
inline void Spots(const State& s,const Presets& ps,int systems,focus::Spots* out) noexcept {
    switch(s.popup){
    case Popup::none:break;
    case Popup::actions:
        for(int i=0;i<ps.count && i<kPresetMost;++i)if(i!=ps.current)out->Add(kBook+i,BookLine(i),1);
        for(int i=0;i<kActCount;++i)out->Add(kAct+i,PopupLine(i),0,ActUsable(s,ps,i));
        break;
    case Popup::system:for(int i=0;i<systems;++i)out->Add(kSystem+i,MenuLine(systems,i),0);break;
    case Popup::rename:
        out->Add(kName,NameField(),0);
        out->Add(kNo,AskButton(false),1);out->Add(kYes,AskButton(true),1,s.renameText[0]!=0);
        break;
    case Popup::ask:out->Add(kNo,AskButton(false),0);out->Add(kYes,AskButton(true),0);break;
    }
}
inline int Home(const State& s,const Presets& ps) noexcept {
    switch(s.popup){
    case Popup::actions:return kAct+(ps.count>0 && ps.current>=0 ? kActStore : kActNew);
    case Popup::system:return kSystem;
    case Popup::rename:return kName;
    default:return kNo;
    }
}
inline void Ask(State& s,int id,const wchar_t* title,const wchar_t* verb) noexcept {
    s.popup=Popup::ask;s.ask=id;
    CopyText(s.askTitle,kTextMost,title);CopyText(s.askVerb,kTextMost,verb);
}
// One level back.
inline void Back(State& s) noexcept {
    s.popup=s.popup==Popup::rename || (s.popup==Popup::ask && s.ask<0) ? Popup::actions : Popup::none;
}
// The book may have changed under the menu (an operation of the last frame): its preset must still be there, a new one
// must still have room.
inline void Check(State& s,const Presets& ps) noexcept {
    const bool adds=s.popup==Popup::rename && s.renameAction!=kActRename;
    if(s.popup==Popup::actions)s.popupTarget=ps.current;   // the menu acts on the preset in force, switched in it or not
    else if((s.popup==Popup::rename && s.renameAction!=kActNew && !Have(s,ps)) || (s.popup==Popup::ask && s.ask<0 && !Have(s,ps)) ||
            (adds && ps.count>=kPresetMost))s.popup=Popup::none;
}
inline void Use(State& s,int id,const Presets& ps,const Words& w,Effects* fx,Result* out) noexcept {
    const auto op=[&](Op o) noexcept { fx->op=o;fx->index=s.popupTarget; };
    if(id>=kBook && id<kBook+kPresetMost){op(Op::switchTo);fx->index=id-kBook;return;}   // the menu stays, on the preset now in force
    if(s.popup==Popup::system){out->system=id-kSystem;s.popup=Popup::none;return;}
    if(s.popup==Popup::ask){
        if(id==kNo){Back(s);return;}
        s.popup=Popup::none;
        if(s.ask>=0)out->confirmed=s.ask;
        else op(Op::remove);
        return;
    }
    if(s.popup==Popup::rename){
        if(id==kNo){Back(s);return;}
        if(!s.renameText[0])return;
        op(s.renameAction==kActNew ? Op::add : s.renameAction==kActCopy ? Op::copy : Op::rename);
        CopyText(fx->name,kTextMost,s.renameText);
        s.popup=Popup::none;
        return;
    }
    switch(id-kAct){
    case kActNew:StartRename(s,ps,kActNew,-1);return;
    case kActCopy:StartRename(s,ps,kActCopy,s.popupTarget);return;
    case kActRename:StartRename(s,ps,kActRename,s.popupTarget);return;
    case kActDelete:{
        wchar_t title[kTextMost]{};
        _snwprintf_s(title,kTextMost,_TRUNCATE,EDF_TR(L"删除方案「%ls」？"),ps.names[s.popupTarget]);
        Ask(s,-1,title,w.actions[kActDelete]);
        return;
    }
    case kActStore:op(Op::store);break;
    case kActUndo:op(Op::undo);break;
    case kActShare:op(Op::share);break;
    case kActImport:op(Op::import);break;
    case kActTakeRoom:op(Op::takeRoom);break;
    default:return;
    }
    s.popup=Popup::none;
}
// The name box's text: always typed into, whatever has the focus.
inline void Type(State& s,const Input& in,bool erase) noexcept {
    for(int i=0;i<in.ntyped && i<ime::kTypedMost;++i)AppendChar(s.renameText,in.typed[i]);
    if(erase)PopChar(s.renameText);
}
// Left / right on the name: a suggested one.
inline bool Suggest(State& s,const Words& w,int d) noexcept {
    if(w.nsuggest<=0)return false;
    s.suggestCursor=s.suggestCursor<0 ? (d>0 ? 0 : w.nsuggest-1) : Wrap(s.suggestCursor+d,w.nsuggest);
    CopyText(s.renameText,kTextMost,w.suggest[s.suggestCursor]);
    return true;
}

// --- the picture ---
inline skin::Rect Box(Layer& b,const wchar_t* title,int rows) noexcept {
    // the page dimmed down to the key bar (which names the menu's keys)
    b.quads.Box(skin::Rect{-2000.f,-2000.f,skin::kWidth+2000.f,uichrome::kFootTop},0xB0000000u);
    const skin::Rect box=MenuBox(rows);
    b.quads.Box(box,0xFF12181Eu);
    ui::Frame(b,box,0x40FFFFFFu);
    b.quads.Box(skin::Rect{box.x0,box.y0,box.x1,box.y0+4.f},ui::Accent());
    ui::Say(b,title,box.x0+kMenuPad+ui::kPad,box.y0+42.f,ui::kHead,skin::kText,Align::left,box.W()-2*(kMenuPad+ui::kPad));
    return box;
}
inline void Row(Layer& b,const skin::Rect& r,const wchar_t* text,focus::Look k,bool usable,bool danger=false) noexcept {
    ui::RowFill(b,r,k);
    ui::Say(b,text,r.x0+ui::kPad,ui::MidY(r),ui::kBody,!usable ? ui::kOff : danger ? ui::kBad : skin::kText,Align::left,r.W()-2*ui::kPad);
}
inline void Build(const State& s,const focus::Focus& f,const Presets& ps,const Words& w,const wchar_t* const* system,int systems,Layer* layer) noexcept {
    Layer& b=*layer;
    if(s.popup==Popup::none)return;
    if(s.popup==Popup::system){
        Box(b,EDF_TR(L"系统菜单"),systems);
        for(int i=0;i<systems;++i)Row(b,MenuLine(systems,i),system[i],f.Of(kSystem+i),true);
        return;
    }
    if(s.popup==Popup::actions){
        Box(b,Have(s,ps) ? ps.names[s.popupTarget] : EDF_TR(L"未存为方案"),kActCount);
        for(int i=0;i<kActCount;++i)Row(b,PopupLine(i),w.actions[i],f.Of(kAct+i),ActUsable(s,ps,i),Danger(i));
        const skin::Rect book=BookBox();
        b.quads.Box(book,0xFF0C1116u);
        ui::Frame(b,book,0x40FFFFFFu);
        b.quads.Box(skin::Rect{book.x0,book.y0,book.x1,book.y0+4.f},ui::Accent());
        ui::Say(b,EDF_TR(L"换方案"),book.x0+kMenuPad+ui::kPad,book.y0+42.f,ui::kHead,skin::kText,Align::left,book.W()-2*kMenuPad);
        for(int i=0;i<ps.count && i<kPresetMost;++i){
            const skin::Rect r=BookLine(i);
            ui::RowFill(b,r,f.Of(kBook+i),i==ps.current);
            wchar_t n[2]{static_cast<wchar_t>(L'1'+i),0};
            ui::Say(b,n,r.x0+ui::kPad,ui::MidY(r),ui::kLabel,skin::kTextDim);
            ui::Say(b,ps.names[i],r.x0+ui::kPad+26.f,ui::MidY(r),ui::kBody,skin::kText,Align::left,r.W()-ui::kPad-40.f);
        }
        return;
    }
    const bool ask=s.popup==Popup::ask;
    if(ask){
        const skin::Rect box=Box(b,L"",kAskRows);
        b.SayWrapped(s.askTitle,box.x0+kMenuPad+ui::kPad,box.y0+36.f,ui::kHead,skin::kText,box.W()-2*(kMenuPad+ui::kPad),32.f,3);
    }else{
        Box(b,w.renameTitle,kAskRows);
        ui::Field(b,NameField(),s.renameText,L"",true);
        if(f.id==kName)ui::Frame(b,NameField(),skin::kCursor,3.f);
    }
    ui::Button(b,AskButton(false),EDF_TR(L"取消"),ui::Kind::ghost,f.Of(kNo));
    ui::Button(b,AskButton(true),ask ? s.askVerb : EDF_TR(L"确定"),ask ? ui::Kind::danger : ui::Kind::primary,f.Of(kYes),ask || s.renameText[0]!=0);
}

}  // namespace crew::armory::popup
