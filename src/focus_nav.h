#pragma once
// The pad's / arrow keys' focus among buttons as they lie on the screen. Pure (tests/worldmap_test.cpp).
namespace crew::focusnav {
enum class Dir : unsigned char { up, down, left, right };
// The button (R: x0,y0,x1,y1) next to `cur` in `dir`: past its edge that way, the nearest, one in line with it first;
// `cur` itself when there is none. `cur` not one of the n: 0 (-1 with no button).
template<class R> int Next(const R* r,int n,int cur,Dir dir) noexcept {
    if(n<=0)return -1;
    if(cur<0 || cur>=n)return 0;
    const R& c=r[cur];
    const bool across=dir==Dir::left || dir==Dir::right;
    int best=cur;
    float bestScore=0.f;
    for(int i=0;i<n;++i) {
        if(i==cur)continue;
        const R& b=r[i];
        const float ahead=dir==Dir::up ? c.y0-b.y1 : dir==Dir::down ? b.y0-c.y1 : dir==Dir::left ? c.x0-b.x1 : b.x0-c.x1;
        if(ahead<-1.f)continue;
        const float lo=across ? b.y0-c.y1 : b.x0-c.x1,hi=across ? c.y0-b.y1 : c.x0-b.x1;
        const float aside=lo>0.f ? lo : hi>0.f ? hi : 0.f;
        const float off=across ? (b.y0+b.y1-c.y0-c.y1)*0.5f : (b.x0+b.x1-c.x0-c.x1)*0.5f;
        const float score=ahead+3.f*aside+0.1f*(off<0.f ? -off : off);
        if(best==cur || score<bestScore){best=i;bestScore=score;}
    }
    return best;
}
// The button nearest to `at` (where the focus was, its button gone); -1 with none.
template<class R> int Nearest(const R* r,int n,const R& at) noexcept {
    int best=-1;
    float bestD=0.f;
    for(int i=0;i<n;++i) {
        const float dx=(r[i].x0+r[i].x1-at.x0-at.x1)*0.5f,dy=(r[i].y0+r[i].y1-at.y0-at.y1)*0.5f,d=dx*dx+dy*dy;
        if(best<0 || d<bestD){best=i;bestD=d;}
    }
    return best;
}
}  // namespace crew::focusnav
