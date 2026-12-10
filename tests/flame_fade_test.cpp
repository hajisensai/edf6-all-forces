// Offline check of a dead round's flame fade (src/flame_fade.h): a strip's nodes rewritten once and then aged the stock
// way (0x2F6110: drop spent nodes from the head, colour += step clamped at 0, width += step clamped at 0, frames left
// -1) fade as one, linearly, to 0 in kFadeFrames steps and are all dropped together; spent nodes are left; the ring is
// walked from its head across the wrap; a ring that is not a strip's is not touched; the table fades a round once.
#include "flame_fade.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace ff=crew::flame_fade;

static int failures=0;
#define CHECK(c) do { if(!(c)) { std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)
static bool Near(float a,float b,float e=1e-5f) { return std::fabs(a-b)<=e; }

struct Node { float color[4];float width;float widthStep;float step[4];int life; };

struct Strip {
    unsigned char head[0x200]{};
    std::vector<unsigned char> ring;
    Strip(std::uint64_t capacity,std::uint64_t first) : ring(capacity*ff::kNodeBytes) {
        unsigned char* p=ring.data();
        std::memcpy(head+ff::kRing,&p,sizeof p);
        std::memcpy(head+ff::kCapacity,&capacity,sizeof capacity);
        std::memcpy(head+ff::kHead,&first,sizeof first);
        Set(ff::kCount,0);
    }
    std::uint64_t Get(std::size_t at) const { std::uint64_t v;std::memcpy(&v,head+at,sizeof v);return v; }
    void Set(std::size_t at,std::uint64_t v) { std::memcpy(head+at,&v,sizeof v); }
    unsigned char* At(std::uint64_t i) { return ring.data()+((Get(ff::kHead)+i)%Get(ff::kCapacity))*ff::kNodeBytes; }
    void Push(const Node& n) {
        const auto count=Get(ff::kCount);
        unsigned char* p=At(count);
        std::memcpy(p+ff::kColor,n.color,sizeof n.color);
        std::memcpy(p+0x24,&n.width,sizeof n.width);
        std::memcpy(p+ff::kWidthStep,&n.widthStep,sizeof n.widthStep);
        std::memcpy(p+ff::kColorStep,n.step,sizeof n.step);
        std::memcpy(p+ff::kLife,&n.life,sizeof n.life);
        Set(ff::kCount,count+1);
    }
    Node Read(std::uint64_t i) {
        Node n{};
        const unsigned char* p=At(i);
        std::memcpy(n.color,p+ff::kColor,sizeof n.color);
        std::memcpy(&n.width,p+0x24,sizeof n.width);
        std::memcpy(&n.widthStep,p+ff::kWidthStep,sizeof n.widthStep);
        std::memcpy(n.step,p+ff::kColorStep,sizeof n.step);
        std::memcpy(&n.life,p+ff::kLife,sizeof n.life);
        return n;
    }
    void Write(std::uint64_t i,const Node& n) {
        unsigned char* p=At(i);
        std::memcpy(p+ff::kColor,n.color,sizeof n.color);
        std::memcpy(p+0x24,&n.width,sizeof n.width);
        std::memcpy(p+ff::kLife,&n.life,sizeof n.life);
    }
    // The stock age step (no emission: the round is dead).
    void Age() {
        const auto capacity=Get(ff::kCapacity);
        while(Get(ff::kCount)!=0 && Read(0).life<=0){
            Set(ff::kCount,Get(ff::kCount)-1);
            auto h=Get(ff::kHead)+1;
            if(h==capacity)h=0;
            Set(ff::kHead,h);
        }
        for(std::uint64_t i=0;i<Get(ff::kCount);++i){
            Node n=Read(i);
            n.width=std::fmax(n.width+n.widthStep,0.0f);
            for(int k=0;k<4;++k)n.color[k]=std::fmax(n.color[k]+n.step[k],0.0f);
            --n.life;
            Write(i,n);
        }
    }
};

// A flame as the stock leaves it: older nodes (from the head) dimmer and nearer their end.
static Node Stock(int i) {
    const float a=0.1f+0.05f*static_cast<float>(i);
    return Node{{1.0f*a,0.8f*a,0.5f*a,a},2.0f,-0.1f,{-0.02f,-0.016f,-0.01f,-0.02f},1+i*2};
}

static void FadesAsOne() {
    Strip s(64,60);   // the head near the end: the live nodes wrap
    for(int i=0;i<16;++i)s.Push(Stock(i));
    Node spent=Stock(0);spent.life=0;spent.color[0]=spent.color[1]=spent.color[2]=spent.color[3]=0.0f;
    s.Write(3,spent);   // a spent node behind a live one (the stock drops from the head only)
    Node before[16];
    for(int i=0;i<16;++i)before[i]=s.Read(i);
    CHECK(ff::FadeStrip(s.head));
    for(int i=0;i<16;++i){
        const Node n=s.Read(i);
        if(i==3){CHECK(n.life==0);continue;}
        CHECK(n.life==ff::kFadeFrames);
        CHECK(n.widthStep==0.0f);
        for(int k=0;k<4;++k)CHECK(Near(n.step[k],-before[i].color[k]/ff::kFadeFrames));
    }
    // Linear and together: after t steps every live node is at (1 - t/36) of its colour, its width held.
    for(int t=1;t<=ff::kFadeFrames;++t){
        s.Age();
        CHECK(s.Get(ff::kCount)==16);   // nothing dropped early: the head's node is live (the spent one waits behind)
        for(int i=0;i<16;++i){
            if(i==3)continue;
            const Node n=s.Read(i);
            const float left=1.0f-static_cast<float>(t)/ff::kFadeFrames;
            CHECK(n.life==ff::kFadeFrames-t);
            CHECK(Near(n.width,before[i].width));
            for(int k=0;k<4;++k)CHECK(Near(n.color[k],before[i].color[k]*left,1e-5f));
        }
    }
    s.Age();   // the next step drops them all
    CHECK(s.Get(ff::kCount)==0);
}

static void LeavesWhatIsNotAStrip() {
    Strip empty(8,0);
    CHECK(ff::FadeStrip(empty.head));
    Strip s(8,0);
    for(int i=0;i<4;++i)s.Push(Stock(i));
    s.Set(ff::kCount,9);   // more live than room
    CHECK(!ff::FadeStrip(s.head));
    CHECK(s.Read(0).life==Stock(0).life);
    s.Set(ff::kCount,4);s.Set(ff::kHead,8);   // the head out of the ring
    CHECK(!ff::FadeStrip(s.head));
    s.Set(ff::kHead,0);
    unsigned char* none=nullptr;
    std::memcpy(s.head+ff::kRing,&none,sizeof none);
    CHECK(!ff::FadeStrip(s.head));
}

static void OncePerRound() {
    ff::Faded<2> t;
    const std::uintptr_t a=0x1000,b=0x2000,c=0x3000;
    CHECK(!t.Due(a,false,false));         // alive
    CHECK(t.Due(a,true,false));           // its first dead update
    CHECK(!t.Due(a,true,false));          // not again
    CHECK(!t.Due(a,true,true));           // both rings empty: deleted by this update, forgotten
    CHECK(t.held==0);
    CHECK(t.Due(a,true,false));           // the address taken again by a round dead at once: faded
    CHECK(!t.Due(a,false,false) && t.held==0);   // the address taken by a live round: forgotten
    CHECK(t.Due(a,true,false) && t.Due(b,true,false));
    CHECK(!t.Due(c,true,false));          // full: left to the stock for now
    CHECK(!t.Due(c,true,false));
    CHECK(!t.Due(b,true,true));
    CHECK(t.Due(c,true,false));           // room again
    t.Reset();
    CHECK(t.held==0 && t.Due(a,true,false));
}

int main() {
    FadesAsOne();
    LeavesWhatIsNotAStrip();
    OncePerRound();
    if(failures==0)std::printf("flame_fade: ok\n");
    return failures==0 ? 0 : 1;
}
