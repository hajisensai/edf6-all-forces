#pragma once
// 整备的焦点（docs/plans/design-2026-12-22-armory-ui.md「操作」）：一帧里能点的东西是一张表（Spots），键盘、手柄、鼠标共用
// 一个焦点。画面、命中和按键读同一张表，所以画出来的就是能点的，三种输入触发同一个编号。纯逻辑。
//   - 鼠标移到能用的东西上，焦点就到它；按下只记住按的是谁，在同一个东西上松开才触发，移开再松开什么都不发生。
//   - 方向键 / 左摇杆按位置走到最近的能用的东西；长按连发不越出所在的一栏。
//   - 焦点所在的东西没了或不能用了，落到离它最近的能用的东西，先找同一栏。
#include "armory_skin.h"
#include "focus_nav.h"

namespace crew::armory::focus {

inline constexpr int kNone=-1;
struct Spot {
    int id=kNone;
    skin::Rect r{};
    bool usable=true;       // false：画成不能用，焦点不落、按不动
    bool danger=false;      // 先问一句
    unsigned char zone=0;   // 哪一栏
};
struct Spots {
    static constexpr int kMost=256;
    Spot s[kMost];
    int n=0,dropped=0;
    void Add(int id,const skin::Rect& r,unsigned char zone,bool usable=true,bool danger=false) noexcept {
        if(n>=kMost){++dropped;return;}
        s[n++]=Spot{id,r,usable,danger,zone};
    }
    const Spot* Find(int id) const noexcept {
        for(int i=0;i<n;++i)if(s[i].id==id)return &s[i];
        return nullptr;
    }
    const Spot* At(float x,float y) const noexcept {   // 后加的在上面
        for(int i=n-1;i>=0;--i)if(s[i].r.Contains(x,y))return &s[i];
        return nullptr;
    }
    bool Usable(int id) const noexcept { const Spot* p=Find(id);return p && p->usable; }
};

struct Look { bool focus=false,pressed=false; };
struct Focus {
    int id=kNone;          // 焦点
    skin::Rect at{};       // 它最近一次在哪
    unsigned char zone=0;
    int pressed=kNone;     // 鼠标按着的
    bool over=false;       // 指针还在按着的东西上
    bool key=false;        // 确认键按着
    Look Of(int which) const noexcept { return Look{which==id,(which==pressed && over) || (which==id && key)}; }
    // 按下的不算了：开了弹窗、换了页，在那边松开手不是点了这里的东西。
    void Let() noexcept { pressed=kNone;over=key=false; }
    bool To(const Spot* s) noexcept {
        if(!s || !s->usable)return false;
        id=s->id;at=s->r;zone=s->zone;
        return true;
    }
};

// 离 `at` 最近的能用的东西（zone 不小于 0：只在这一栏里找）。
inline const Spot* Nearest(const Spots& all,const skin::Rect& at,int zone) noexcept {
    skin::Rect r[Spots::kMost];
    int idx[Spots::kMost],n=0;
    for(int i=0;i<all.n;++i)if(all.s[i].usable && (zone<0 || all.s[i].zone==zone)){r[n]=all.s[i].r;idx[n++]=i;}
    const int k=focusnav::Nearest(r,n,at);
    return k>=0 ? &all.s[idx[k]] : nullptr;
}
// 从 `from` 往一个方向的下一个能用的东西；没有：空。同一栏里正对着的先算：下面隔得远的按钮也先于旁边一栏的。
inline const Spot* Beside(const Spots& all,int from,int dx,int dy) noexcept {
    skin::Rect r[Spots::kMost];
    int idx[Spots::kMost];
    const Spot* const me=all.Find(from);
    if(!me || !me->usable)return nullptr;
    using focusnav::Dir;
    const Dir dir=dx<0 ? Dir::left : dx>0 ? Dir::right : dy<0 ? Dir::up : Dir::down;
    for(int pass=0;pass<2;++pass){
        int n=0,cur=-1;
        for(int i=0;i<all.n;++i){
            const Spot& s=all.s[i];
            const bool facing=dx ? s.r.y0<me->r.y1 && s.r.y1>me->r.y0 : s.r.x0<me->r.x1 && s.r.x1>me->r.x0;
            if(!s.usable || (pass==0 && (s.zone!=me->zone || !facing)))continue;
            if(&s==me)cur=n;
            r[n]=s.r;idx[n++]=i;
        }
        const int k=focusnav::Next(r,n,cur,dir);
        if(k>=0 && k!=cur)return &all.s[idx[k]];
    }
    return nullptr;
}
// 每帧、画之前：焦点总在一个能用的东西上。
inline void Settle(Focus& f,const Spots& all,int home) noexcept {
    if(f.To(all.Find(f.id)))return;
    if(f.id==kNone && f.To(all.Find(home)))return;
    const Spot* s=f.id==kNone ? nullptr : Nearest(all,f.at,f.zone);
    if(!s)s=Nearest(all,f.at,-1);
    if(!f.To(s))f.id=kNone;
}

}  // namespace crew::armory::focus
