#pragma once
// 自己画的输入框的窗口那一半（整备 armory.cpp、任务选择 worldmap.cpp 各一个）。
// 游戏的窗口平时没有输入法：建窗时 0x1183470 摘掉上下文（ImmAssociateContext(hwnd,0)），它自己的文本框管理器建起来时
// （0x7D0910）才用消息 0x1000 接回去；那以后 WM_IME_*（0x10D..0x10F、0x281）由它的钩子 0x7D2C40 收走，不到
// DefWindowProc，也就没有上屏的 WM_CHAR。所以我们的框开着时：窗口线程接上默认的上下文，WM_IME_* 直接给 DefWindowProc
// （输入法的窗口它来画，上屏的字从 WM_CHAR 来）；关框还回原来的。
#include "ime_gate.h"
#include <Windows.h>
#include <imm.h>
#pragma comment(lib,"imm32.lib")

namespace crew::ime {

static_assert(kKillFocus==WM_KILLFOCUS && kActivateApp==WM_ACTIVATEAPP && kInputLangChange==WM_INPUTLANGCHANGE && kStart==WM_IME_STARTCOMPOSITION &&
              kEnd==WM_IME_ENDCOMPOSITION && kComposition==WM_IME_COMPOSITION && kCompStr==GCS_COMPSTR);

class TextInput {
public:
    // 界面线程，每帧：框开着没有；`at`：框在客户区的哪里（输入法的窗口放那儿）。
    void Open(HWND w,bool box,POINT at={}) noexcept {
        if(!box)state_.Clear();
        if(!w || open_.load()==box)return;
        if(box){x_.store(at.x);y_.store(at.y);}
        open_.store(box);
        PostMessageW(w,Switch(),reinterpret_cast<WPARAM>(this),0);
    }
    bool Opened() const noexcept { return open_.load(); }
    // 界面线程，每帧：键盘归输入法（armory_keys.h Masked）。
    bool Holds(bool box,bool down) noexcept { return hold_.Frame(box,state_,down); }
    // 窗口过程里先问它：true：*out 就是答案。
    bool Message(HWND w,UINT msg,WPARAM wp,LPARAM lp,LRESULT* out) noexcept {
        if(msg==Switch() && wp==reinterpret_cast<WPARAM>(this)){Associate(w,open_.load());*out=0;return true;}
        if(!open_.load() && !on_)return false;
        state_.Message(msg,wp,lp);
        const bool ours=(msg>=WM_IME_STARTCOMPOSITION && msg<=WM_IME_COMPOSITION) || (msg>=WM_IME_SETCONTEXT && msg<=WM_IME_REQUEST);
        if(!ours)return false;
        *out=IsWindowUnicode(w) ? DefWindowProcW(w,msg,wp,lp) : DefWindowProcA(w,msg,wp,lp);
        return true;
    }
    void Put(wchar_t c) noexcept { AcquireSRWLockExclusive(&lock_);queue_.Put(c);ReleaseSRWLockExclusive(&lock_); }
    int Take(wchar_t* out,bool box) noexcept { AcquireSRWLockExclusive(&lock_);const int n=queue_.Take(out,box);ReleaseSRWLockExclusive(&lock_);return n; }
    void Drop() noexcept { AcquireSRWLockExclusive(&lock_);queue_.Clear();ReleaseSRWLockExclusive(&lock_); }
private:
    static UINT Switch() noexcept { static const UINT m=RegisterWindowMessageW(L"EDF6VehicleCrew.TextInput");return m; }
    void Associate(HWND w,bool on) noexcept {   // 窗口线程
        if(on==on_)return;
        on_=on;
        if(on){
            const HIMC was=ImmAssociateContext(w,nullptr);   // 先摘再接：重新收一次 WM_IME_SETCONTEXT，输入法的窗口才显示
            if(boxes_++==0)was_=was;
            ImmAssociateContextEx(w,nullptr,IACE_DEFAULT);
            if(const HIMC c=ImmGetContext(w)){
                COMPOSITIONFORM f{};
                f.dwStyle=CFS_POINT;f.ptCurrentPos=POINT{x_.load(),y_.load()};
                ImmSetCompositionWindow(c,&f);
                ImmReleaseContext(w,c);
            }
            return;
        }
        if(const HIMC c=ImmGetContext(w)){
            ImmNotifyIME(c,NI_COMPOSITIONSTR,CPS_CANCEL,0);
            ImmReleaseContext(w,c);
        }
        if(--boxes_>0)return;   // 另一个框还开着：输入法留给它
        ImmAssociateContext(w,was_);
        was_=nullptr;
    }
    State state_;
    Hold hold_;                      // 界面线程
    std::atomic<bool> open_{false};
    std::atomic<long> x_{0},y_{0};
    bool on_=false;                  // 窗口线程：接上了
    // 窗口线程，两个框共用（同一个游戏窗口）：接上了几个；窗口原来的上下文，最后一个关的还回去。
    static inline int boxes_=0;
    static inline HIMC was_=nullptr;
    SRWLOCK lock_=SRWLOCK_INIT;
    Queue queue_;
};

}  // namespace crew::ime
