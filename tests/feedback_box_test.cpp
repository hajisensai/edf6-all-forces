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
    CHECK(!b.Step({K(Key::send)}).send && b.Typing());                 // 空的发不出去，焦点在输入框
    CHECK(!Click(b,bx::kSendAt).send);
    b.Step({T(L"abc"),K(Key::enter),T(L"中"),K(Key::left),K(Key::back),K(Key::up)});
    CHECK(b.editor.Text()==L"abc中");
    CHECK(b.Step({K(Key::send)}).send);
    CHECK(Click(b,bx::kSendAt).send);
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
    CHECK(Click(b,bx::kSendAt).again);
    // 各种状态画得下：字和块都没有被丢掉，不出面板
    auto view=std::make_unique<crew::armory::View>();
    fb::Ready r;
    r.ok=r.shot=true;r.shotSize=5<<20;r.zipSize=3<<20;r.machine=std::string(64,'a');
    for(int i=0;i<30;++i)r.items.push_back({"Plugins/EDF6VehicleCrew.log",123456});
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
            bx::Draw(full,r,bx::About{L"任务 12 · 联机",L"5.1 (abcdef)",50,true},&view->layer[0]);
            const auto& l=view->layer[0];
            CHECK(!l.droppedTexts && !l.quads.dropped && l.nt>20);
            for(int i=0;i<l.nt;++i)CHECK(l.texts[i].x>=bx::kPanel.x0 && l.texts[i].x<=bx::kPanel.x1 && l.texts[i].y>=bx::kPanel.y0 && l.texts[i].y<=bx::kPanel.y1-8);
        }
    }
    std::printf(bad ? "%d FAILED\n" : "feedback box ok\n",bad);
    return bad ? 1 : 0;
}
