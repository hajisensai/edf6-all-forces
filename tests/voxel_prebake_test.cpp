// The buildings made before they are hit (src/voxel_prebake.h): the order, one asked for first, the limit, a map's end, and that no
// call of the game thread's waits for a building.
#include "voxel_prebake.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>
#include <thread>

using namespace crew::voxel;
namespace {
int failed=0,checks=0;
void Check(bool ok,const char* what) { ++checks;if(!ok){++failed;std::printf("FAIL %s\n",what);} }
// Made when it is let: no clock in it but the wait for the other threads to come so far.
struct Oven {
    std::mutex lock;std::condition_variable moved;
    std::vector<std::uint32_t> begun;
    std::map<std::uint32_t,std::thread::id> by;
    std::set<std::uint32_t> let,never,throws;
    bool all=false;
    std::size_t bytes=100;
    Prebake::Make Make() {
        return [this](std::uint32_t b,std::string* why)->Prebake::Made {
            std::unique_lock<std::mutex> own(lock);
            begun.push_back(b);by[b]=std::this_thread::get_id();
            moved.notify_all();
            moved.wait(own,[&] { return all || let.count(b)!=0; });
            if(throws.count(b))throw std::runtime_error("no memory for it");
            if(never.count(b)){*why="no voxels of it";return nullptr;}
            auto m=std::make_shared<Prebaked>();m->bytes=bytes;m->grid.origin.x=static_cast<std::int32_t>(b);
            return m;
        };
    }
    void Let(std::uint32_t b) { const std::lock_guard<std::mutex> own(lock);let.insert(b);moved.notify_all(); }
    void LetAll() { const std::lock_guard<std::mutex> own(lock);all=true;moved.notify_all(); }
    bool Begun(std::size_t n) { std::unique_lock<std::mutex> own(lock);return moved.wait_for(own,std::chrono::seconds(60),[&] { return begun.size()>=n; }); }
    std::vector<std::uint32_t> Order() { const std::lock_guard<std::mutex> own(lock);return begun; }
};
bool Until(const std::function<bool()>& is) {
    for(int i=0;i<60000;++i){if(is())return true;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    return false;
}
using List=std::vector<std::uint32_t>;

void Order() {
    Oven o;Prebake p(100000);
    Prebake::Made m;std::string why;
    Check(p.Ask(1,&m,&why)==Readback::refused && !why.empty(),"no map, no buildings");
    p.Begin(o.Make());
    p.Want({7,8,7,9});
    Check(o.Begun(1) && o.Order()==List{7},"the nearest first, and one at a time");
    // Hit: the farthest of them is next, beside the one that is being made, and the answer is there at once.
    Check(p.Ask(9,&m,&why)==Readback::waiting && !m,"asked for: not yet");
    Check(o.Begun(2) && o.Order()==List({7,9}) && o.by[7]!=o.by[9],"on a thread of its own, while the other is still at the first");
    unsigned long at[3]{};
    Check(p.Busy(at,3)==2 && at[0]!=0 && at[1]!=0 && at[0]!=at[1] && p.Busy(at,1)==1,"both said to be at work, for whoever asks what a frame owes them");
    Check(p.Ask(7,&m,&why)==Readback::waiting && p.Ask(9,&m,&why)==Readback::waiting && o.Order().size()==2,"one that is being made is waited for, not made twice");
    o.Let(9);
    Check(Until([&] { return p.Ask(9,&m,&why)==Readback::ready; }) && m && m->grid.origin.x==9,"there it is");
    p.Want({8,7});
    o.LetAll();
    Check(Until([&] { return p.Count().kept==3; }) && o.Order()==List({7,9,8}),"the list goes on, nothing in it twice");
    Check(Until([&] { return p.Busy(at,3)==0; }),"and none once they are done");
    Check(p.Count().asked==2 && p.Count().made==3 && p.Count().bytes==300,"counted");
    // Again: it is kept, for the next building of the same.
    m.reset();
    Check(p.Ask(9,&m,&why)==Readback::ready && m && o.Order().size()==3,"kept for the next");
}
// Several hit at once: as many are made side by side as it is told, and the rest one after another, none twice and none forgotten.
void Several() {
    Oven o;Prebake p(100000,{},3);
    p.Begin(o.Make());
    Prebake::Made m;std::string why;
    unsigned long at[8]{};
    Check(p.Ask(1,&m,&why)==Readback::waiting && o.Begun(1) && p.Busy(at,8)==1,"one asked for, one thread");
    for(std::uint32_t b=2;b<=6;++b)p.Ask(b,&m,&why);
    Check(o.Begun(3) && Until([&] { return p.Busy(at,8)==3; }) && at[0]!=at[1] && at[1]!=at[2] && at[0]!=at[2],"three side by side");
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    Check(o.Order().size()==3,"and no more than that");
    o.LetAll();
    for(std::uint32_t b=1;b<=6;++b)Check(Until([&] { return p.Ask(b,&m,&why)==Readback::ready; }) && m->grid.origin.x==static_cast<std::int32_t>(b),"each of them is there");
    Check(o.Order().size()==6 && p.Count().made==6,"once each");
}
void Refused() {
    Oven o;o.all=true;o.never={3};o.throws={4};
    Prebake p(100000);
    p.Begin(o.Make());
    Prebake::Made m;std::string why;
    Check(Until([&] { return p.Ask(3,&m,&why)==Readback::refused; }) && why=="no voxels of it" && !m,"none of it, and why");
    Check(Until([&] { return p.Ask(4,&m,&why)==Readback::refused; }) && why=="no memory for it","what is thrown is a refusal");
    p.Want({3,4,5});
    Check(Until([&] { return p.Count().kept==1; }) && p.Ask(3,&m,&why)==Readback::refused && o.Order().size()==3,"and not tried again");
}
void Limit() {
    Oven o;o.all=true;
    Prebake p(300);
    p.Begin(o.Make());
    p.Want({1,2,3,4,5,6});
    Check(Until([&] { return p.Count().kept==3; }),"as many as there is room for");
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    Check(o.Order()==List({1,2,3}) && p.Count().bytes==300,"the nearest, and no more is made");
    // The player went on: what is near now takes the place of what is far.
    p.Want({6,5,1,2,3});
    Check(Until([&] { return o.Order().size()==5; }) && Until([&] { return p.Count().bytes==300; }),"the two that are near now");
    Prebake::Made m;std::string why;
    Check(p.Ask(6,&m,&why)==Readback::ready && p.Ask(5,&m,&why)==Readback::ready && p.Ask(1,&m,&why)==Readback::ready && o.Order()==List({1,2,3,6,5}),"for the two that are farthest");
    // One asked for has room whatever there is, and stays till it is given out.
    Check(p.Ask(9,&m,&why)==Readback::waiting && Until([&] { return p.Count().made==6; }) && p.Count().bytes<=400,"asked for: made though it is full");
    p.Want({1,2,3,4,5,6});
    Check(p.Ask(9,&m,&why)==Readback::ready && m->grid.origin.x==9,"and there when it is called for");
    Check(p.Count().bytes<=300,"then the limit holds again");
}
void Maps() {
    Oven o,n;n.all=true;
    std::weak_ptr<const Prebaked> old;
    int level=0;
    {
        Prebake p(100000,[&] { static std::mutex l;const std::lock_guard<std::mutex> own(l);++level; });
        p.Begin(o.Make());
        p.Want({1,2});
        Prebake::Made m;std::string why;
        Check(o.Begun(1) && p.Ask(2,&m,&why)==Readback::waiting && o.Begun(2),"two on their way");
        p.End();                                // at once, both still in the oven
        Check(p.Ask(1,&m,&why)==Readback::refused && p.Count().bytes==0,"the mission's over");
        p.Begin(n.Make());
        p.Want({2});
        o.LetAll();
        Check(Until([&] { return p.Ask(2,&m,&why)==Readback::ready; }) && n.Order()==List{2} && Until([&] { return p.Count().made==1; }),"another map's 2 is made, not the last one's taken");
        old=m;m.reset();
        Check(!old.expired(),"kept");
        p.End();
        Check(old.expired(),"and let go of with its map");
    }
    Check(level==2,"each thread is raised once, and joined");
}
}  // namespace
int main() {
    Order();Several();Refused();Limit();Maps();
    std::printf("voxel_prebake: %d checks, %d failed\n",checks,failed);
    return failed ? 1 : 0;
}
