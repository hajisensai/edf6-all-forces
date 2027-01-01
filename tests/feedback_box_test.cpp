// 反馈框（src/feedback_box.h）：键盘、手柄、鼠标都能写、能附图、能发、能关；草稿留着；画得下。
#include "../src/feedback_box.h"
#include <cstdio>
#include <initializer_list>
#include <memory>

namespace fb=crew::feedback;
namespace bx=crew::feedback::box;
static int bad=0;
#define CHECK(c) do{ if(!(c)){std::printf("FAIL %d: %s\n",__LINE__,#c);++bad;} }while(0)
static bx::Event K(bx::Key k,bool pad=false) { bx::Event e;e.key=k;e.pad=pad;return e; }
static bx::Event T(const wchar_t* s) { bx::Event e;e.kind=bx::Event::Kind::text;e.text=s;return e; }
static bx::Event M(bx::Event::Kind k,const bx::Rect& r) { bx::Event e;e.kind=k;e.x=(r.x0+r.x1)/2;e.y=(r.y0+r.y1)/2;return e; }
static bx::Did Click(bx::Box& b,const bx::Rect& r) { return b.Step({M(bx::Event::Kind::press,r),M(bx::Event::Kind::release,r)}); }
int main() {
    using Key=bx::Key;
    bx::Box b;
    b.hasShot=true;
    b.draft.packed=true;
    CHECK(!b.Step({K(Key::send)}).send && b.Typing());                 // 空的发不出去，焦点在输入框
    CHECK(!Click(b,bx::kSendAt).send);
    b.Step({T(L"abc"),K(Key::enter),T(L"中"),K(Key::left),K(Key::back),K(Key::up)});
    CHECK(b.editor.Text()==L"abc中");
    b.draft.packed=false;
    CHECK(!b.Step({K(Key::send)}).send && !Click(b,bx::kSendAt).send);   // 清单还没列出来
    b.draft.packed=true;
    Click(b,bx::kArea);
    CHECK(b.Step({K(Key::send)}).send);
    CHECK(Click(b,bx::kSendAt).send);
    {   // 按住不放的自动重复：不发、不关、不按按钮；移光标照办
        const auto held=[](Key k){bx::Event e=K(k);e.repeat=true;return e;};
        CHECK(!b.Step({held(Key::send)}).send && !b.Step({held(Key::escape)}).close && b.focus.id==bx::kSend);
        CHECK(!b.Step({held(Key::enter)}).send && b.Step({K(Key::enter)}).send);
    }
    b.focus.To(nullptr);
    Click(b,bx::kArea);
    CHECK(b.Typing());
    CHECK(Click(b,bx::kShotAt).send==false && !b.withShot);
    CHECK(Click(b,bx::kRetakeAt).retake);
    {   // 按下后移开再松开：什么都不发生
        const bx::Did d=b.Step({M(bx::Event::Kind::press,bx::kSendAt),M(bx::Event::Kind::move,bx::kArea),M(bx::Event::Kind::release,bx::kArea)});
        CHECK(!d.send && !d.close);
    }
    CHECK(b.Step({K(Key::escape)}).close && b.editor.Text()==L"abc中");   // 关框不丢
    // 手柄：只用方向和 A 选类别、发送
    bx::Box p;
    p.hasShot=true;
    p.draft.packed=true;
    p.Step({});
    CHECK(p.focus.id==bx::kText);
    p.Step({K(Key::up,true)});
    CHECK(p.focus.id>=bx::kKind && p.focus.id<=bx::kKindLast);
    p.Step({K(Key::confirm,true)});
    CHECK(p.kind>=0 && !p.Blank());
    bool sent=false;
    for(int i=0;i<12 && !sent;++i) {
        if(p.focus.id==bx::kSend)sent=p.Step({K(Key::confirm,true)}).send;
        else p.Step({K(p.focus.id==bx::kCancel ? Key::right : Key::down,true)});
    }
    CHECK(sent);
    // 每个能用的东西，键盘 Tab 都走得到
    int seen=0;
    p.focus.To(nullptr);p.focus.id=bx::kText;
    for(int i=0;i<14;++i){p.Step({K(Key::tab)});if(p.focus.id==bx::kShot || p.focus.id==bx::kRetake || p.focus.id==bx::kCancel || p.focus.id==bx::kSend)++seen;}
    CHECK(seen>=4);
    // 发送中不能改、能关；发成后能再写一条
    b.Step({K(Key::send)});
    b.draft.Send(false);
    b.Step({T(L"x")});
    CHECK(b.editor.Text()==L"abc中" && Click(b,bx::kCancelAt).close && !Click(b,bx::kSendAt).send);
    b.draft.Done(fb::Reply(201,"{\"id\":9}"));
    CHECK(!b.Step({K(Key::send)}).again && !b.Step({K(Key::send)}).send);   // Ctrl+Enter 不跳到下一条
    CHECK(Click(b,bx::kSendAt).again);
    // 各种状态画得下：字和块都没有被丢掉，不出面板
    auto view=std::make_unique<crew::armory::View>();
    fb::Ready r;
    r.ok=r.shot=true;r.shotSize=5<<20;r.zipSize=3<<20;r.machine=std::string(64,'a');
    for(int i=0;i<30;++i)r.items.push_back({"Plugins/EDF6VehicleCrew."+std::to_string(i)+".log",123456});
    {   // 每一份的名字都看得到：滚轮、方向键都能滚到底
        bx::Box w;
        w.draft.packed=true;
        w.Files(30);
        std::string seenNames;
        const auto look=[&]{
            view->Clear();
            bx::Draw(w,r,bx::About{L"",L"5.1",L"Windows 10.0.1",0,true},&view->layer[0]);
            for(int i=0;i<view->layer[0].nt;++i)seenNames+=fb::Utf8(view->layer[0].texts[i].s)+"\n";
        };
        look();
        CHECK(seenNames.find("Windows 10.0.1")!=std::string::npos && seenNames.find("Crew.29.log")==std::string::npos);
        for(int i=0;i<12;++i){bx::Event e=M(bx::Event::Kind::wheel,bx::kListAt);e.wheel=-1;w.Step({e});look();}
        for(int i=0;i<30;++i)CHECK(seenNames.find("Crew."+std::to_string(i)+".log")!=std::string::npos);
        CHECK(w.listFirst==30-bx::kListRows && w.first==0);
        w.focus.id=bx::kList;
        w.Step({K(Key::up)});CHECK(w.listFirst==29-bx::kListRows && w.focus.id==bx::kList);
        w.Files(3);CHECK(w.listFirst==0);
    }
    bx::Box full;
    full.hasShot=true;
    for(int i=0;i<60;++i)full.editor.Insert(L"很长的一行文字很长的一行文字很长的一行文字很长的一行文字很长的一行文字\n");
    full.Step({T(L"end")});
    CHECK(full.first>0);
    for(const fb::Phase phase:{fb::Phase::writing,fb::Phase::sending,fb::Phase::failed,fb::Phase::sent}) {
        for(int k=static_cast<int>(fb::Result::sent);k<=static_cast<int>(fb::Result::packFailed);++k) {
            full.draft.phase=phase;
            full.draft.last.result=static_cast<fb::Result>(k);
            view->Clear();
            bx::Draw(full,r,bx::About{L"任务 12 · 联机",L"5.1 (abcdef)",L"Windows 10.0.26200",50,true},&view->layer[0]);
            const auto& l=view->layer[0];
            CHECK(!l.droppedTexts && !l.quads.dropped && l.nt>20);
            for(int i=0;i<l.nt;++i)CHECK(l.texts[i].x>=bx::kPanel.x0 && l.texts[i].x<=bx::kPanel.x1 && l.texts[i].y>=bx::kPanel.y0 && l.texts[i].y<=bx::kPanel.y1-8);
        }
    }
    std::printf(bad ? "%d FAILED\n" : "feedback box ok\n",bad);
    return bad ? 1 : 0;
}
