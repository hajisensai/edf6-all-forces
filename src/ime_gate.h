#pragma once
// 自己画的输入框和中文输入法（纯逻辑；窗口那一半在 ime_window.h）：
//   - 组字期间 Enter / Esc / 退格 / 方向键是输入法的，不是界面的；组字结束的那一下（Enter 上屏、Esc 取消）也不是，
//     到全部松开为止。
//   - 一次上屏可以很长：字先进队，一帧收 kTypedMost 个，剩下的留到下一帧。
#include <atomic>

namespace crew::ime {

inline constexpr int kTypedMost=32;    // 一帧收的字
inline constexpr int kQueueMost=512;   // 排着的字

// WM_* 和 GCS_*（这里不含 Windows.h；ime_window.h 核对）
inline constexpr unsigned kKillFocus=0x0008,kActivateApp=0x001C,kInputLangChange=0x0051,kStart=0x010D,kEnd=0x010E,kComposition=0x010F;
inline constexpr long long kCompStr=0x0008;

// 输入法在不在组字：窗口线程写，界面线程读。
class State {
public:
    void Message(unsigned msg,unsigned long long wp,long long lp) noexcept {
        if(msg==kStart || (msg==kComposition && (lp&kCompStr)))composing_.store(true);
        else if(msg==kEnd)End();
        else if(msg==kKillFocus || msg==kInputLangChange || (msg==kActivateApp && !wp))Clear();
    }
    void Clear() noexcept { if(composing_.load())End(); }   // 失焦、换输入法、关框、换页
    bool Composing() const noexcept { return composing_.load(); }
    unsigned Ends() const noexcept { return ends_.load(); }
private:
    void End() noexcept { ends_.fetch_add(1);composing_.store(false); }
    std::atomic<bool> composing_{false};
    std::atomic<unsigned> ends_{0};     // 组字结束过几次：开始和结束都落在两帧之间也看得出
};

// 这一帧的按键是不是输入法的。`box`：输入框开着；`down`：键盘上有键按着。
class Hold {
public:
    bool Frame(bool box,const State& s,bool down) noexcept {
        const unsigned ends=s.Ends();
        const bool ended=ends!=seen_;
        seen_=ends;
        const bool composing=s.Composing();
        if(box && (composing || ended))on_=true;
        if(!composing && !down)on_=false;
        return on_;
    }
private:
    bool on_=false;
    unsigned seen_=0;
};

// 打进来的字（调用方加锁）。
class Queue {
public:
    void Put(wchar_t c) noexcept { if(n_<kQueueMost)c_[(at_+n_++)%kQueueMost]=c; }
    // 取这一帧的到 `out`（kTypedMost 个）；没有框开着（`box`）时剩下的不留。
    int Take(wchar_t* out,bool box) noexcept {
        int n=0;
        for(;n<kTypedMost && n_>0;++n,--n_){out[n]=c_[at_];at_=(at_+1)%kQueueMost;}
        if(!box)n_=0;
        return n;
    }
    void Clear() noexcept { n_=0; }
private:
    wchar_t c_[kQueueMost]{};
    int at_=0,n_=0;
};

}  // namespace crew::ime
