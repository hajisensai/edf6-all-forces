#pragma once
// 反馈框开着时的鼠标（src/feedback.cpp 接到 EDF.dll 的三个函数上；tests/feedback_core_test.cpp）。纯逻辑。
// 游戏用两个字节管鼠标：自由（0x1FEEE1D，0 是锁在窗口中间、位移算进视角）和显示光标（0x21361E0），只由三个函数写：
//   0x11845B0(true)  锁：窗口在前面时先把光标放到中间，再把两个字节清零（任务里每帧都调）
//   0x11845F0(v)     两个字节都写 v
//   0x11846C0(v)     只写显示
// 框开着时它们只记下游戏想要什么；关框按最后想要的恢复：要锁就照原版的次序先居中再清，光标离中间的距离才不会被当成一次转动。
// 期间换了场景、游戏改了主意，记下的就是新的。
#include <Windows.h>

namespace crew::feedback {

class MouseHold {
public:
    struct Game { volatile unsigned char* free; volatile unsigned char* show; const volatile unsigned char* focus; void (*centre)() noexcept; };
    void Use(const Game& game) noexcept { game_=game; }
    bool Held() const noexcept { return held_; }
    bool WantFree() const noexcept { return wantFree_; }
    bool WantShow() const noexcept { return wantShow_; }

    // 原版的三个函数
    void Lock(bool on) noexcept {
        const Guard guard(lock_);
        if(!on || !*game_.focus)return;
        if(held_)wantFree_=wantShow_=false;
        else {game_.centre();*game_.free=0;*game_.show=0;}
    }
    void Set(bool free) noexcept {
        const Guard guard(lock_);
        if(held_){wantFree_=wantShow_=free;return;}
        *game_.free=free;*game_.show=free;
    }
    void Show(bool show) noexcept {
        const Guard guard(lock_);
        if(held_)wantShow_=show;
        else *game_.show=show;
    }
    // 每帧一次：框开着没有。
    void Frame(bool open) noexcept {
        if(!game_.free || (!open && !held_))return;
        const Guard guard(lock_);
        if(open) {
            if(!held_){wantFree_=*game_.free!=0;wantShow_=*game_.show!=0;held_=true;}
            *game_.free=1;*game_.show=1;
            return;
        }
        if(!wantFree_ && *game_.focus)game_.centre();   // 窗口不在前面就不抢光标：和原版锁着鼠标时切出去一样
        *game_.free=wantFree_;
        *game_.show=wantShow_;
        held_=false;
    }
private:
    struct Guard {
        SRWLOCK& l;
        explicit Guard(SRWLOCK& lock) noexcept : l(lock) { AcquireSRWLockExclusive(&l); }
        ~Guard() { ReleaseSRWLockExclusive(&l); }
        Guard(const Guard&)=delete;
        Guard& operator=(const Guard&)=delete;
    };
    Game game_{};
    SRWLOCK lock_=SRWLOCK_INIT;      // 游戏线程和渲染线程都来
    bool held_=false,wantFree_=false,wantShow_=false;
};

// 框占着键鼠手柄：从打开起，到关框那一刻按着的键都松开（最多再等五秒）为止。鼠标和输入一起还：先还了鼠标，
// 等松键的这段时间里游戏锁着光标却收不到位移，攒下来的会在还回输入时变成一次猛转。
struct Hold {
    bool open=false,draining=false;
    ULONGLONG drainSince=0;
    bool Mine() const noexcept { return open || draining; }
    void Take() noexcept { open=true;draining=false; }
    void Shut(ULONGLONG now) noexcept { open=false;draining=true;drainSince=now; }
    // 该还了（只说一次）。keys：关框时按着的还有没松的。
    bool Over(bool keys,ULONGLONG now) noexcept {
        if(!draining || (keys && now-drainSince<5000))return false;
        draining=false;
        return true;
    }
};

}  // namespace crew::feedback
