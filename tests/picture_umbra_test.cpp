#include "picture_umbra_logic.h"
#include <atomic>
#include <cstdio>
#include <vector>

namespace {
using namespace crew::picture;
using namespace crew::picture::umbra;
int failures=0;
#define CHECK(x) do { if(!(x)){std::printf("FAIL line %d: %s\n",__LINE__,#x);++failures;return;} } while(false)
struct Object {
    std::uint64_t generation=1;
    unsigned seq=0;
    bool released=false;
};
Handle Ref(Object& a) noexcept {return {&a,a.generation};}
Change Make(Object& object,Op op) noexcept {
    Change c{};c.object=Ref(object);c.op=op;
    return c;
}
struct Library {
    std::vector<Change> received;
    std::vector<unsigned> order;
    ring::Cell bytes[2]{};
    unsigned at=0;
    Window* journal=nullptr;
    Token token{};
    bool early=false;
    void* Reserve(std::uint32_t) noexcept {return bytes;}
    ring::Cursor Position() const noexcept {return {at,256};}
    void Commit(std::uint32_t n) noexcept {at+=n;order.push_back(1);}
    void Submit() noexcept {order.push_back(2);}
    bool Fence() noexcept {order.push_back(3);return true;}
    bool Live(Handle h) const noexcept {
        if(!h)return false;
        auto& object=*static_cast<Object*>(h.pointer);
        return object.generation==h.incarnation && !object.released;
    }
    void Apply(const Change& event) noexcept {
        // Imports can re-enter. Calling a user callback with the queue
        // lock held would deadlock here.
        if(journal && (journal->Write(token,event)!=Route::Refused || journal->Stats().refused))early=true;
        order.push_back(10+unsigned(event.op));
        auto& object=*static_cast<Object*>(event.object.pointer);
        if(event.op==Op::Release)object.released=true;
        ++object.seq;received.push_back(event);
    }
};

void JoinedWorkers() {
    constexpr unsigned jobs=8,each=1000,size=jobs*each;
    std::vector<Object> objects(size);
    std::vector<std::thread> threads;
    Object cell;
    int renderer=0;
    Window window;
    Library lib;
    const auto token=window.Begin(&renderer,1,true);CHECK(token);
    std::atomic<unsigned> lost{0};
    {
        Recording recording;
        CHECK(Recording::Here());
        for(unsigned lane=0;lane<jobs;++lane)threads.emplace_back([&,lane]() {
            if(Recording::Here()){++lost;return;}
            auto push=[&](Change change){
                if(window.Write(token,change)!=Route::Buffered)++lost;
            };
            for(unsigned j=0;j<each;++j) {
                const auto id=each*lane+j;
                Object& object=objects[id];
                float values[16]{};
                for(unsigned i=0;i<16;++i)values[i]=float(id*16+i);
                auto first=Change::Matrix(Ref(object),values);
                push(first);push(first); // equal samples must both survive
                for(auto& v:values)v=-1;
                Change a=Make(object,Op::Property);a.argument=-3;a.enabled=1;push(a);
                Change b=Make(object,Op::Bitmask);b.mask=id;push(b);
                Change c=Make(object,Op::Cell);c.cell=Ref(cell);push(c);
                Change d=Make(object,Op::CullDistance);d.values[0]=.25f;d.values[1]=400.f;push(d);
                Change e=Make(object,Op::RenderCost);e.argument=-int(id);push(e);
                push(Make(object,Op::Release));
            }
        });
        for(auto& worker:threads)worker.join();
        CHECK(lost.load()==0 && lib.received.empty());
        CHECK(!window.Flush(token,Boundary::End,lib));
    }
    CHECK(!Recording::Here());
    CHECK(window.Flush(token,Boundary::End,lib));
    CHECK(lib.received.size()==size*8);
    std::vector<unsigned> next(size);
    constexpr Op ops[]={Op::Matrix,Op::Matrix,Op::Property,Op::Bitmask,Op::Cell,
                        Op::CullDistance,Op::RenderCost,Op::Release};
    for(const auto& c:lib.received) {
        const auto id=static_cast<Object*>(c.object.pointer)-objects.data();
        CHECK(id>=0 && std::size_t(id)<objects.size());
        const auto i=static_cast<unsigned>(id);
        CHECK(next[i]<8 && ops[next[i]]==c.op);
        ++next[i];
        switch(c.op) {
        case Op::Matrix:for(unsigned n=0;n<16;++n)CHECK(c.values[n]==float(16*i+n));break;
        case Op::Property:CHECK(c.argument==-3 && c.enabled);break;
        case Op::Bitmask:CHECK(c.mask==i);break;
        case Op::Cell:CHECK(c.cell.pointer==&cell && c.cell.incarnation==1);break;
        case Op::CullDistance:CHECK(c.values[0]==.25f && c.values[1]==400.f);break;
        case Op::RenderCost:CHECK(c.argument==-id);break;
        case Op::Release:CHECK(objects[i].released && objects[i].seq==8);break;
        }
    }
    CHECK(window.Stats().ordered.markers==size*8 && !window.Stats().refused);
    std::printf("visibility workers=%u objects=%u ordered writes=%zu\n",jobs,size,lib.received.size());
}

void OrderAndReuse() {
    Window w;
    int ringId=0;
    Object obj,cell;
    Library lib;
    const auto mask=Make(obj,Op::Bitmask);
    {
        Recording outer;
        {Recording inner;CHECK(Recording::Here());}
        CHECK(Recording::Here() && w.Write({},mask)==Route::Original);
        CHECK(!w.Begin(&ringId,1,true));
    }
    const auto t=w.Begin(&ringId,1,true);CHECK(t);
    CHECK(w.Write(t,mask)==Route::Buffered);
    CHECK(w.Start(t,&ringId,0x111D360,{2,{1,1}})==Route::Buffered);
    for(unsigned i=0;i<2;++i) {
        auto* p=w.Reserve(t,1);CHECK(p);*p={};
        CHECK(w.Commit(t,1));
        if(!i)CHECK(w.Write(t,Make(obj,Op::Property))==Route::Buffered);
    }
    CHECK(w.FinishPacket(t) && w.Publish(t)==Route::Buffered);
    CHECK(w.Write(t,Make(cell,Op::Release))==Route::Buffered);
    auto attach=Make(obj,Op::Cell);attach.cell=Ref(cell);
    CHECK(w.Write(t,attach)==Route::Refused);
    CHECK(w.Write(t,Make(obj,Op::Release))==Route::Buffered);
    CHECK(w.Write(t,mask)==Route::Refused && !obj.released);
    lib.journal=&w;lib.token=t;
    CHECK(w.Flush(t,Boundary::Read,lib)); // before the actual result getter
    CHECK(!lib.early && obj.released && cell.released);
    CHECK(lib.order==std::vector<unsigned>({12,1,11,1,2,16,16,3}));
    CHECK(w.Flush(t,Boundary::End,lib));
    CHECK(w.Write(t,mask)==Route::Refused);
    obj.released=false;++obj.generation; // a new object at the same address
    const auto newer=w.Begin(&ringId,2,true);CHECK(newer);
    lib.token=newer;
    CHECK(w.Write(t,Make(obj,Op::Property))==Route::Refused);
    CHECK(w.Write(newer,Make(obj,Op::Property))==Route::Buffered);
    CHECK(w.Flush(newer,Boundary::End,lib) && lib.received.back().object.incarnation==2);
}

void RejectStale() {
    Window q;
    int renderer=0;
    Library lib;
    Object a,b;
    auto t=q.Begin(&renderer,1,true);CHECK(t);
    CHECK(q.Write(t,Make(a,Op::Release))==Route::Buffered);
    auto set=Make(b,Op::Bitmask);
    CHECK(q.Write(t,set)==Route::Buffered);
    ++b.generation;
    CHECK(!q.Flush(t,Boundary::Read,lib));
    CHECK(q.Stats().refused && a.released && a.seq==1 && !b.seq);
    CHECK(!q.Flush(t,Boundary::End,lib) && a.seq==1);
    CHECK(!q.Begin(&renderer,3,true));
    Window other;
    t=other.Begin(&renderer,1,true);CHECK(t);
    auto setCell=Make(b,Op::Cell);
    setCell.cell={&b,b.generation-1};
    CHECK(other.Write(t,setCell)==Route::Buffered);
    CHECK(!other.Flush(t,Boundary::Read,lib) && !b.seq);
}
void VisibilitySpill() {
    Window q(1,1);
    int renderer=0;
    Library lib;
    Object o;
    const auto t=q.Begin(&renderer,5,true);
    CHECK(q.Write(t,Make(o,Op::Property))==Route::Buffered);
    CHECK(q.Write(t,Make(o,Op::Release))==Route::NeedBoundary);
    CHECK(lib.received.empty() && !o.released);
    CHECK(q.Flush(t,Boundary::Original,lib) && o.seq==1);
    auto free=Make(o,Op::Release);
    CHECK(q.Write(t,free)==Route::Original);
    lib.Apply(free);
    CHECK(q.Flush(t,Boundary::End,lib));
    CHECK(lib.order==std::vector<unsigned>({11,3,16}) && q.Stats().spilled==1);
}
} // namespace

int main() {
    JoinedWorkers();OrderAndReuse();RejectStale();VisibilitySpill();
    std::printf("picture umbra failures=%d\n",failures);
    return failures?1:0;
}
