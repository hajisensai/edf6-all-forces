// Offline check of a dead round's flame stretch (src/trail_shrink.h): a strip's live nodes rewritten once (frames left
// times the scale, colour and width steps divided by it) and then aged the stock way (0x2F6110: drop spent nodes from
// the head, colour += step clamped at 0, width += step clamped at 0, frames left -1) shrink from the tail exactly as the
// stock does, the scale times slower: after scale*k steps the same nodes are left as after k stock steps, each at the
// colour and width it had then, spent nodes too; scale 1 changes nothing; the ring is walked from its head across
// the wrap; a ring that is not a strip's is not touched; the table stretches a round once.
#include "trail_shrink.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace ts=crew::trail_shrink;

static int failures=0;
#define CHECK(c) do { if(!(c)) { std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)
static bool Near(float a,float b,float e=1e-4f) { return std::fabs(a-b)<=e; }

struct Node { float color[4];float width;float widthStep;float step[4];int life; };

struct Strip {
    unsigned char head[0x200]{};
    std::vector<unsigned char> ring;
    Strip(std::uint64_t capacity,std::uint64_t first) : ring(capacity*ts::kNodeBytes) {
        unsigned char* p=ring.data();
        std::memcpy(head+ts::kRing,&p,sizeof p);
        std::memcpy(head+ts::kCapacity,&capacity,sizeof capacity);
        std::memcpy(head+ts::kHead,&first,sizeof first);
        Set(ts::kCount,0);
    }
    std::uint64_t Get(std::size_t at) const { std::uint64_t v;std::memcpy(&v,head+at,sizeof v);return v; }
    void Set(std::size_t at,std::uint64_t v) { std::memcpy(head+at,&v,sizeof v); }
    unsigned char* At(std::uint64_t i) { return ring.data()+((Get(ts::kHead)+i)%Get(ts::kCapacity))*ts::kNodeBytes; }
    void Push(const Node& n) {
        const auto count=Get(ts::kCount);
        unsigned char* p=At(count);
        std::memcpy(p+ts::kColor,n.color,sizeof n.color);
        std::memcpy(p+0x24,&n.width,sizeof n.width);
        std::memcpy(p+ts::kWidthStep,&n.widthStep,sizeof n.widthStep);
        std::memcpy(p+ts::kColorStep,n.step,sizeof n.step);
        std::memcpy(p+ts::kLife,&n.life,sizeof n.life);
        Set(ts::kCount,count+1);
    }
    Node Read(std::uint64_t i) {
        Node n{};
        const unsigned char* p=At(i);
        std::memcpy(n.color,p+ts::kColor,sizeof n.color);
        std::memcpy(&n.width,p+0x24,sizeof n.width);
        std::memcpy(&n.widthStep,p+ts::kWidthStep,sizeof n.widthStep);
        std::memcpy(n.step,p+ts::kColorStep,sizeof n.step);
        std::memcpy(&n.life,p+ts::kLife,sizeof n.life);
        return n;
    }
    void Write(std::uint64_t i,const Node& n) {
        unsigned char* p=At(i);
        std::memcpy(p+ts::kColor,n.color,sizeof n.color);
        std::memcpy(p+0x24,&n.width,sizeof n.width);
        std::memcpy(p+ts::kLife,&n.life,sizeof n.life);
    }
    // The stock age step (no emission: the round is dead).
    void Age() {
        const auto capacity=Get(ts::kCapacity);
        while(Get(ts::kCount)!=0 && Read(0).life<=0){
            Set(ts::kCount,Get(ts::kCount)-1);
            auto h=Get(ts::kHead)+1;
            if(h==capacity)h=0;
            Set(ts::kHead,h);
        }
        for(std::uint64_t i=0;i<Get(ts::kCount);++i){
            Node n=Read(i);
            n.width=std::fmax(n.width+n.widthStep,0.0f);
            for(int k=0;k<4;++k)n.color[k]=std::fmax(n.color[k]+n.step[k],0.0f);
            --n.life;
            Write(i,n);
        }
    }
};

// A flame as the stock leaves it: older nodes (from the head) dimmer, thinner and nearer their end.
static Node Stock(int i) {
    const float a=0.1f+0.05f*static_cast<float>(i);
    return Node{{1.0f*a,0.8f*a,0.5f*a,a},2.0f,-0.1f,{-0.02f,-0.016f,-0.01f,-0.02f},1+i*2};
}

static Strip Flame() {
    Strip s(64,60);   // the head near the end: the live nodes wrap
    for(int i=0;i<16;++i)s.Push(Stock(i));
    Node spent=Stock(0);spent.life=0;spent.color[0]=spent.color[1]=spent.color[2]=spent.color[3]=0.0f;
    s.Write(3,spent);   // a spent node behind a live one (the stock drops from the head only)
    return s;
}

static void ShrinksAsStockOnlySlower(int scale) {
    Strip stock=Flame(),slow=Flame();
    CHECK(ts::StretchStrip(slow.head,scale));
    for(int i=0;i<16;++i){
        const Node a=stock.Read(i),b=slow.Read(i);
        CHECK(b.life==a.life*scale);   // the spent one (3) stays spent
        CHECK(Near(b.widthStep,a.widthStep/static_cast<float>(scale),1e-7f));
        for(int k=0;k<4;++k)CHECK(Near(b.step[k],a.step[k]/static_cast<float>(scale),1e-7f));
    }
    // Every scale steps of the stretched flame: the stock's after one step. The same count (so the tail went first,
    // as in stock) and, node for node from the head, the same colour and width.
    bool shrank=false;
    for(int k=1;k<=40;++k){
        stock.Age();
        for(int j=0;j<scale;++j)slow.Age();
        CHECK(slow.Get(ts::kCount)==stock.Get(ts::kCount));
        CHECK(slow.Get(ts::kHead)==stock.Get(ts::kHead));
        shrank=shrank || (stock.Get(ts::kCount)>0 && stock.Get(ts::kCount)<16);
        for(std::uint64_t i=0;i<stock.Get(ts::kCount) && i<slow.Get(ts::kCount);++i){
            const Node a=stock.Read(i),b=slow.Read(i);
            CHECK(b.life==a.life*scale);
            CHECK(Near(b.width,a.width));
            for(int c=0;c<4;++c)CHECK(Near(b.color[c],a.color[c]));
        }
    }
    CHECK(shrank);
    CHECK(stock.Get(ts::kCount)==0 && slow.Get(ts::kCount)==0);
}

static void ScaleOneIsStock() {
    Strip stock=Flame(),same=Flame();
    CHECK(ts::StretchStrip(same.head,1));
    CHECK(std::memcmp(stock.ring.data(),same.ring.data(),stock.ring.size())==0);
}

static void LeavesWhatIsNotAStrip() {
    Strip empty(8,0);
    CHECK(ts::StretchStrip(empty.head,4));
    Strip s(8,0);
    for(int i=0;i<4;++i)s.Push(Stock(i));
    s.Set(ts::kCount,9);   // more live than room
    CHECK(!ts::StretchStrip(s.head,4));
    CHECK(s.Read(0).life==Stock(0).life);
    s.Set(ts::kCount,4);s.Set(ts::kHead,8);   // the head out of the ring
    CHECK(!ts::StretchStrip(s.head,4));
    s.Set(ts::kHead,0);
    CHECK(!ts::StretchStrip(s.head,ts::kMostScale+1));   // a scale the config would not give
    CHECK(s.Read(0).life==Stock(0).life);
    unsigned char* none=nullptr;
    std::memcpy(s.head+ts::kRing,&none,sizeof none);
    CHECK(!ts::StretchStrip(s.head,4));
}

static void OncePerRound() {
    ts::Stretched<2> t;
    const std::uintptr_t a=0x1000,b=0x2000,c=0x3000;
    CHECK(!t.Due(a,false,false));         // alive
    CHECK(t.Due(a,true,false));           // its first dead update
    CHECK(!t.Due(a,true,false));          // not again
    CHECK(!t.Due(a,true,true));           // rings empty: deleted by this update, forgotten
    CHECK(t.held==0);
    CHECK(t.Due(a,true,false));           // the address taken again by a round dead at once: stretched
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
    ShrinksAsStockOnlySlower(4);
    ShrinksAsStockOnlySlower(3);
    ShrinksAsStockOnlySlower(ts::kMostScale);
    ScaleOneIsStock();
    LeavesWhatIsNotAStrip();
    OncePerRound();
    if(failures==0)std::printf("trail_shrink: ok\n");
    return failures==0 ? 0 : 1;
}
