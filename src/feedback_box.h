#pragma once
// 反馈框：布局、焦点、一帧的输入做什么、画什么（整备的控件和焦点引擎，armory_ui.h / armory_focus.h）。纯逻辑，
// 渲染线程上跑（src/feedback.cpp）；tests/feedback_box_test.cpp。
#include "armory_ui.h"
#include "feedback_core.h"
#include "feedback_send.h"

namespace crew::feedback::box {
namespace ar=crew::armory;
namespace ui=crew::armory::ui;
using ar::skin::Rect;

enum Id : int { kKind=1,kKindLast=6,kText=10,kShot,kRetake,kClear,kCancel,kSend,kList };
inline constexpr int kKinds=kKindLast-kKind+1;
// 框里的词（i18n）和发给服务端的词。
inline const wchar_t* KindText(int i) noexcept {
    switch(i) {
    case 0:return EDF_TR(L"画面问题");
    case 1:return EDF_TR(L"卡顿掉帧");
    case 2:return EDF_TR(L"联机问题");
    case 3:return EDF_TR(L"操作问题");
    case 4:return EDF_TR(L"声音问题");
    default:return EDF_TR(L"建议");
    }
}
inline const char* KindWord(int i) noexcept {
    constexpr const char* words[kKinds]={"graphics","performance","online","controls","sound","suggestion"};
    return i>=0 && i<kKinds ? words[i] : "";
}

inline constexpr Rect kPanel{210,96,1710,984},kArea{250,286,1130,822},kThumb{1170,172,1670,453};
inline constexpr float kPadIn=14.f,kStep=28.f,kSize=ui::kBody;
inline constexpr float kWidthEm=(kArea.x1-kArea.x0-2*kPadIn-10.f)/kSize;
inline constexpr int kRows=static_cast<int>((kArea.y1-kArea.y0-2*kPadIn)/kStep);
inline constexpr Rect kSendAt{880,912,1130,958},kCancelAt{620,912,864,958},kClearAt{250,912,450,958};
inline constexpr Rect kShotAt{1170,464,1414,506},kRetakeAt{1426,464,1670,506};
// 右边的清单：日志包里每一份的名字，放不下就滚。
inline constexpr float kRowStep=23.f,kRowsTop=578.f;
inline constexpr int kListRows=6;
inline constexpr Rect kListAt{1166,kRowsTop+kRowStep*1.5f,1676,kRowsTop+kRowStep*(1.5f+kListRows)};
inline Rect KindAt(int i) noexcept {
    const float w=(880.f-8.f*(kKinds-1))/kKinds,x=250.f+(w+8.f)*static_cast<float>(i);
    return Rect{x,230,x+w,272};
}

enum class Key : unsigned char { up,down,left,right,home,end,pageUp,pageDown,back,del,enter,tab,backTab,escape,send,confirm,cancel };
struct Event {
    enum class Kind : unsigned char { key,text,wheel,move,press,release } kind=Kind::key;
    Key key=Key::up;
    bool pad=false;          // 手柄来的：方向离开输入框，不移光标
    bool repeat=false;       // 按住不放的自动重复：移光标、删字、换行照办，发送、关框、按钮不理
    std::wstring text{};
    int wheel=0;
    float x=0,y=0;
};
struct Did { bool close=false,send=false,retake=false,again=false; };

struct Box {
    Editor editor;
    Draft draft;
    bool withShot=true,hasShot=false;
    bool shotLost=false;     // 截到了，但编不成图片
    int kind=-1,first=0;
    int files=0,listFirst=0; // 清单有几份、滚到第几份
    ar::focus::Focus focus;
    bool pad=false;

    bool Blank() const noexcept { return editor.Blank() && kind<0; }
    bool Typing() const noexcept { return focus.id==kText && draft.Editable(); }
    void Fresh() noexcept { editor.Clear();draft=Draft{};kind=-1;first=0;listFirst=0;withShot=true;shotLost=false; }
    void Files(int n) noexcept { files=n;listFirst=(std::max)(0,(std::min)(listFirst,n-kListRows)); }

    void Spots(ar::focus::Spots* out) const noexcept {
        const bool edit=draft.Editable(),sent=draft.phase==Phase::sent;
        for(int i=0;i<kKinds;++i)out->Add(kKind+i,KindAt(i),0,edit);
        out->Add(kText,kArea,0,edit);
        out->Add(kShot,kShotAt,1,edit && hasShot);
        out->Add(kRetake,kRetakeAt,1,edit);
        out->Add(kList,kListAt,1,files>kListRows);
        out->Add(kClear,kClearAt,0,edit && !editor.Text().empty());
        out->Add(kCancel,kCancelAt,0);
        out->Add(kSend,kSendAt,0,sent || draft.CanSend(Blank()));
    }
    Did Step(const std::vector<Event>& events) {
        Did did;
        auto all=std::make_unique<ar::focus::Spots>();
        for(const Event& e:events) {
            *all=ar::focus::Spots{};
            Spots(all.get());
            ar::focus::Settle(focus,*all,kText);
            switch(e.kind) {
            case Event::Kind::text:
                if(Typing()){editor.Insert(e.text);Follow();}
                break;
            case Event::Kind::wheel:
                if(kListAt.Contains(e.x,e.y)){listFirst-=e.wheel*3;Files(files);break;}
                first=(std::max)(0,first-e.wheel*3);
                Keep();
                break;
            case Event::Kind::move:
                focus.over=focus.pressed!=ar::focus::kNone && all->At(e.x,e.y)==all->Find(focus.pressed);
                break;
            case Event::Kind::press: {
                pad=false;
                const ar::focus::Spot* const s=all->At(e.x,e.y);
                if(!s || !focus.To(s))break;
                focus.pressed=s->id;focus.over=true;
                if(s->id==kText) {
                    editor.Click(kWidthEm,static_cast<std::size_t>((std::max)(0.f,(e.y-kArea.y0-kPadIn)/kStep))+static_cast<std::size_t>(first),
                                 (std::max)(0.f,(e.x-kArea.x0-kPadIn)/kSize));
                    Follow();
                }
                break;
            }
            case Event::Kind::release: {
                const ar::focus::Spot* const s=all->At(e.x,e.y);
                const int was=focus.pressed;
                focus.Let();
                if(s && s->usable && s->id==was && was!=kText && was!=kList)Press(was,&did);
                break;
            }
            case Event::Kind::key:OnKey(e,*all,&did);break;
            }
        }
        *all=ar::focus::Spots{};
        Spots(all.get());
        ar::focus::Settle(focus,*all,kText);
        return did;
    }
private:
    void Follow() { first=ui::Scrolled(first,static_cast<int>(LineOf(Lines(editor.Text(),kWidthEm),editor.Caret())),kRows,Rows()); }
    void Keep() { first=(std::min)(first,(std::max)(0,Rows()-kRows)); }
    int Rows() const { return static_cast<int>(Lines(editor.Text(),kWidthEm).size()); }
    void Press(int id,Did* did) {
        if(id>=kKind && id<=kKindLast){kind=kind==id-kKind ? -1 : id-kKind;return;}
        if(id==kShot)withShot=!withShot;
        else if(id==kRetake)did->retake=true;
        else if(id==kClear){editor.Clear();first=0;}
        else if(id==kCancel)did->close=true;
        else if(id==kSend){if(draft.phase==Phase::sent)did->again=true;else did->send=true;}
    }
    void Go(const ar::focus::Spots& all,int dx,int dy) noexcept { focus.To(ar::focus::Beside(all,focus.id,dx,dy)); }
    void OnKey(const Event& e,const ar::focus::Spots& all,Did* did) {
        pad=e.pad;
        const bool typing=Typing() && !e.pad;
        if(e.repeat && (e.key==Key::escape || e.key==Key::cancel || e.key==Key::send || e.key==Key::confirm || (e.key==Key::enter && !typing)))return;
        if(focus.id==kList && (e.key==Key::up || e.key==Key::down || e.key==Key::pageUp || e.key==Key::pageDown)) {   // 滚到头了才离开
            const int was=listFirst,by=e.key==Key::up ? -1 : e.key==Key::down ? 1 : e.key==Key::pageUp ? -kListRows : kListRows;
            listFirst+=by;
            Files(files);
            if(listFirst!=was)return;
        }
        switch(e.key) {
        case Key::escape:case Key::cancel:did->close=true;return;
        case Key::send:if(draft.phase!=Phase::sent && all.Usable(kSend))Press(kSend,did);return;   // 发成后这个组合不算「再写一条」
        case Key::tab:case Key::backTab: {   // 按表的次序一个个走
            int at=0;
            for(int i=0;i<all.n;++i)if(all.s[i].id==focus.id)at=i;
            for(int k=1;k<=all.n;++k) {
                const int i=((e.key==Key::tab ? at+k : at-k)%all.n+all.n)%all.n;
                if(focus.To(&all.s[i]))break;
            }
            return;
        }
        case Key::confirm:if(all.Usable(focus.id) && focus.id!=kText && focus.id!=kList)Press(focus.id,did);return;
        case Key::enter:if(typing)editor.Insert(L"\n");else if(all.Usable(focus.id) && focus.id!=kList)Press(focus.id,did);break;
        case Key::back:if(typing)editor.Backspace();break;
        case Key::del:if(typing)editor.Delete();break;
        case Key::home:if(typing)editor.Home(kWidthEm);break;
        case Key::end:if(typing)editor.End(kWidthEm);break;
        case Key::left:if(typing)editor.Left();else Go(all,-1,0);break;
        case Key::right:if(typing)editor.Right();else Go(all,1,0);break;
        case Key::up:if(!typing || !editor.Vertical(-1,kWidthEm)){Go(all,0,-1);return;}break;
        case Key::down:if(!typing || !editor.Vertical(1,kWidthEm)){Go(all,0,1);return;}break;
        case Key::pageUp:case Key::pageDown:
            if(typing)for(int i=0;i<kRows-1;++i)if(!editor.Vertical(e.key==Key::pageUp ? -1 : 1,kWidthEm))break;
            break;
        }
        if(typing)Follow();
    }
};

inline void SizeText(wchar_t* out,std::size_t cap,std::size_t bytes) noexcept {
    if(bytes>=(1u<<20))_snwprintf_s(out,cap,_TRUNCATE,L"%.1f MB",static_cast<double>(bytes)/(1<<20));
    else _snwprintf_s(out,cap,_TRUNCATE,L"%zu KB",(bytes+1023)>>10);
}
// 一次发送的结果，给玩家看的话。
inline void Say(const Outcome& o,wchar_t* out,std::size_t cap) noexcept {
    const wchar_t* s=L"";
    switch(o.result) {
    case Result::sent:_snwprintf_s(out,cap,_TRUNCATE,EDF_TR(L"已提交 #%ld，谢谢！"),o.id);return;
    case Result::offline:s=EDF_TR(L"没发出去：连不上测试站，检查网络后再点「发送」。");break;
    case Result::timeout:s=EDF_TR(L"没发出去：测试站太久没有回应，稍后再点「发送」。");break;
    case Result::secure:s=EDF_TR(L"没发出去：测试站的安全证书验证不通过，检查系统时间、代理或杀毒软件。");break;
    case Result::busy:s=EDF_TR(L"没发出去：这一小时发得太多了（最多 20 条），过一会儿再点「发送」。");break;
    case Result::tooLarge:s=EDF_TR(L"没发出去：内容太大，取消「附上截图」后再点「发送」。");break;
    case Result::refused:_snwprintf_s(out,cap,_TRUNCATE,EDF_TR(L"没发出去：测试站不接受这条反馈（%d）。"),o.status);return;
    case Result::server:_snwprintf_s(out,cap,_TRUNCATE,EDF_TR(L"没发出去：测试站出错了（%d），稍后再点「发送」。"),o.status);return;
    case Result::badReply:s=EDF_TR(L"没发出去：收到的不是测试站的答复，网络可能要先登录。");break;
    case Result::packFailed:s=EDF_TR(L"没发出去：日志没能打包，关掉这个框再打开后重试。");break;
    case Result::noTestServer:s=L"test run without a local server: nothing was sent";break;
    default:break;
    }
    ar::CopyText(out,cap,s);
}

struct About { const wchar_t* where=L""; const wchar_t* version=L""; const wchar_t* windows=L""; int percent=0; bool caret=true; };
inline void Draw(const Box& b,const Ready& r,const About& about,ar::Layer* l) {
    using ar::Align;
    l->quads.Box(Rect{-2000.f,-2000.f,ar::skin::kWidth+2000.f,ar::skin::kHeight+2000.f},0x90000000u);
    l->quads.Box(kPanel,ui::Alpha(ui::Base(),0xFA));
    ui::Frame(*l,kPanel,0x4CFFFFFFu);
    ui::Say(*l,EDF_TR(L"反馈问题"),250,142,ui::kTitle);
    ui::Say(*l,EDF_TR(L"写几句发生了什么。点「发送」才会上传，关掉这个框文字还在。"),250,186,ui::kSmall,ar::skin::kTextDim,Align::left,880);
    const bool edit=b.draft.Editable();
    for(int i=0;i<kKinds;++i)ui::Chip(*l,KindAt(i),KindText(i),b.kind==i,b.focus.Of(kKind+i),ui::kLabel,edit);
    // 输入框
    const bool typing=b.Typing();
    l->quads.Box(kArea,typing ? 0x30FFFFFFu : 0x16FFFFFFu);
    ui::Frame(*l,kArea,typing ? ar::skin::kText : 0x4CFFFFFFu);
    if(b.focus.id==kText)ui::Frame(*l,kArea,ar::skin::kCursor,2.f);
    const std::wstring& text=b.editor.Text();
    const auto lines=Lines(text,kWidthEm);
    const std::size_t at=LineOf(lines,b.editor.Caret());
    for(int i=0;i<kRows && static_cast<std::size_t>(i+b.first)<lines.size();++i) {
        const Span s=lines[static_cast<std::size_t>(i+b.first)];
        const float y=kArea.y0+kPadIn+kStep*(static_cast<float>(i)+0.5f);
        // 光标：把这一行分成前后两段画，后一段接着前一段量出来的右边（GiveWay 只管宽度，所以光标作为字画在前段末尾）
        wchar_t line[ar::kTextMost]{};
        std::size_t n=0;
        const bool here=typing && about.caret && static_cast<std::size_t>(i+b.first)==at;
        for(std::size_t k=s.begin;k<=s.end && n+2<ar::kTextMost;++k) {
            if(here && k==b.editor.Caret())line[n++]=L'|';
            if(k<s.end)line[n++]=text[k];
        }
        if(n)ui::Say(*l,line,kArea.x0+kPadIn,y,kSize,edit ? ar::skin::kText : ar::skin::kTextDim,Align::left,kArea.W()-2*kPadIn);
    }
    if(text.empty() && !typing)
        ui::Say(*l,EDF_TR(L"在这里输入文字"),kArea.x0+kPadIn,kArea.y0+kPadIn+kStep*0.5f,kSize,ar::skin::kTextDim);
    ui::ScrollBar(*l,Rect{kArea.x1-8,kArea.y0+4,kArea.x1-4,kArea.y1-4},b.first,kRows,static_cast<int>(lines.size()));
    wchar_t s[ar::kTextMost]{},size[32]{};
    _snwprintf_s(s,_TRUNCATE,L"%zu / %d",text.size(),kNoteMost);
    ui::Say(*l,s,1130,842,ui::kSmall,text.size()>=static_cast<std::size_t>(kNoteMost) ? ui::kAmber : ar::skin::kTextDim,Align::right);
    // 现在怎么样了
    std::uint32_t ink=ar::skin::kTextDim;
    s[0]=0;
    switch(b.draft.phase) {
    case Phase::sending:
        _snwprintf_s(s,_TRUNCATE,EDF_TR(L"正在发送…… %d%%"),about.percent);
        ink=ar::skin::kText;
        break;
    case Phase::failed:
        if(b.draft.packing){ar::CopyText(s,std::size(s),EDF_TR(L"正在准备截图和日志……"));break;}
        Say(b.draft.last,s,std::size(s));ink=ui::kBad;
        break;
    case Phase::sent:Say(b.draft.last,s,std::size(s));ink=ui::kGood;break;
    default:if(b.draft.packing)ar::CopyText(s,std::size(s),EDF_TR(L"正在准备截图和日志……"));
        else if(b.Blank())ar::CopyText(s,std::size(s),EDF_TR(L"先写点什么，或选一个类别，才能发送。"));break;
    }
    l->SayWrapped(s,250,836,ui::kLabel,ink,760,26,2);
    const bool sent=b.draft.phase==Phase::sent;
    ui::Button(*l,kClearAt,EDF_TR(L"清空文字"),ui::Kind::ghost,b.focus.Of(kClear),edit && !text.empty());
    ui::Button(*l,kCancelAt,sent || b.draft.phase==Phase::sending ? EDF_TR(L"关闭") : EDF_TR(L"取消"),ui::Kind::ghost,b.focus.Of(kCancel));
    ui::Button(*l,kSendAt,sent ? EDF_TR(L"再写一条") : EDF_TR(L"发送"),ui::Kind::primary,b.focus.Of(kSend),sent || b.draft.CanSend(b.Blank()));
    // 右边：截图、将发送的内容
    ui::Section(*l,1170,1670,124,EDF_TR(L"按键那一刻的画面"));
    l->quads.Box(kThumb,0x80000000u);
    if(!b.hasShot || !r.thumb)
        ui::Say(*l,b.shotLost ? EDF_TR(L"截图没能保存，这次不附图") : !b.hasShot ? EDF_TR(L"没有截到画面") : EDF_TR(L"准备中"),
                ui::MidX(kThumb),ui::MidY(kThumb),ui::kLabel,b.shotLost ? ui::kAmber : ar::skin::kTextDim,Align::centre,kThumb.W()-20);
    if(b.hasShot)ui::Toggle(*l,kShotAt,EDF_TR(L"附上截图"),b.withShot,b.focus.Of(kShot));
    else ui::Button(*l,kShotAt,EDF_TR(L"附上截图"),ui::Kind::ghost,{},false);
    ui::Button(*l,kRetakeAt,EDF_TR(L"换成现在的画面"),ui::Kind::ghost,b.focus.Of(kRetake),edit,ui::kSmall);
    ui::Section(*l,1170,1670,520,EDF_TR(L"将发送的内容"));
    float y=kRowsTop;
    const auto row=[&](const wchar_t* label,const wchar_t* value) {
        ui::Pair(*l,Rect{1170,y-12,1670,y+12},label,value,ui::kSmall);
        y+=kRowStep;
    };
    if(b.withShot && b.hasShot) {
        if(r.shotSize)SizeText(size,std::size(size),r.shotSize);
        row(EDF_TR(L"截图"),r.shotSize && !b.draft.packing ? size : EDF_TR(L"准备中"));
    }else row(EDF_TR(L"截图"),EDF_TR(L"不发送"));
    if(r.zipSize)SizeText(size,std::size(size),r.zipSize);
    const int n=static_cast<int>(r.items.size());
    _snwprintf_s(s,_TRUNCATE,EDF_TR(L"日志包（压缩后，%d 份）"),n);
    row(s,r.zipSize ? size : EDF_TR(L"准备中"));
    // 包里每一份，放不下的往下滚
    const int top=(std::max)(0,(std::min)(b.listFirst,n-kListRows));
    if(b.focus.id==kList && n>kListRows)ui::Frame(*l,kListAt,ar::skin::kCursor,2.f);
    for(int i=top;i<n && i<top+kListRows;++i) {
        const std::string& name=r.items[static_cast<std::size_t>(i)].name;
        wchar_t wide[128]{};
        MultiByteToWideChar(CP_UTF8,0,name.c_str(),-1,wide,static_cast<int>(std::size(wide))-1);
        SizeText(size,std::size(size),r.items[static_cast<std::size_t>(i)].size);
        _snwprintf_s(s,_TRUNCATE,L"    %ls",wide);
        row(s,size);
    }
    ui::ScrollBar(*l,Rect{1672,kListAt.y0+2,1675,kListAt.y1-2},top,kListRows,n);
    y=kRowsTop+kRowStep*(2+kListRows);
    row(EDF_TR(L"版本"),about.version);
    row(EDF_TR(L"系统"),about.windows);
    row(EDF_TR(L"所在位置"),about.where);
    wchar_t machine[24]{};
    for(std::size_t i=0;i<12 && i<r.machine.size();++i)machine[i]=static_cast<wchar_t>(r.machine[i]);
    if(machine[0])wcscat_s(machine,L"\x2026");
    row(EDF_TR(L"匿名机器号（限制次数用）"),machine);
    l->SayWrapped(EDF_TR(L"直连暗号和直连地址只写有没有设置，IP 地址换成代号。其余日志和设置原样发送，可能有玩家名、Steam 编号、房间信息和文件夹路径。只有开发者看得到。"),
                  1170,860,ui::kSmall,ar::skin::kTextDim,500,22,5);
}
}  // namespace crew::feedback::box
