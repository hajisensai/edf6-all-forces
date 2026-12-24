// The map model renderer's arrays grown while a draw is in them (src/render_arrays_logic.h), played with the game's own linking
// (0x171C70) and walk (0x170CE0) on made-up groups. The game's growth is played too: it leaves the walk in a freed block, as the dump of
// 2026-12-24 has it (the list's head outside the renderer's array of 16382 = 2*8190+2 groups).
// Exit code 1 when one fails. cmake --build build --target render_arrays_check && build\render_arrays_check.exe
#include "../src/render_arrays_logic.h"
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <vector>
using namespace crew::renderarrays;

namespace {
int checks=0,failures=0;
void Check(bool ok,const char* what) { ++checks;if(!ok){++failures;std::printf("FAIL %s\n",what);} }
struct Group { void* vtable; std::uint32_t view,instances; struct Instance* first; Group* next; std::uint64_t part,extra; };
static_assert(sizeof(Group)==kGroup && offsetof(Group,view)==kGroupView && offsetof(Group,instances)==kGroupInstances &&
              offsetof(Group,first)==kGroupFirst && offsetof(Group,next)==kGroupNext && offsetof(Group,part)==kGroupPart && offsetof(Group,extra)==kGroupExtra);
struct Instance { std::uint32_t group; Instance* next; };
// The blocks handed out, freed ones remembered: a walk into one is a use after free.
struct Heap {
    std::vector<std::unique_ptr<unsigned char[]>> all;
    std::map<const unsigned char*,std::size_t> live;
    unsigned char* Make(std::size_t bytes) {
        all.push_back(std::make_unique<unsigned char[]>(bytes));
        live[all.back().get()]=bytes;
        return all.back().get();
    }
    bool Holds(const void* p) const {
        const auto* at=static_cast<const unsigned char*>(p);
        for(const auto& [data,bytes]:live)if(at>=data && at<data+bytes)return true;
        return false;
    }
};
struct Renderer {
    Heap heap;
    Array groups{};
    std::uint32_t view=1;
    Group* head=nullptr;
    Group* Data() { return reinterpret_cast<Group*>(groups.data); }
    void Append(std::uint64_t part) { Data()[groups.count++]=Group{&heap,0,0,nullptr,nullptr,part,0}; }
    void Link(Instance& i) {   // 0x171C70
        Group& g=Data()[i.group];
        if(g.view!=view){g.instances=0;g.first=nullptr;g.next=head;head=&g;g.view=view;}
        i.next=g.first;++g.instances;g.first=&i;
    }
    // 0x170CE0: how many times each instance is drawn; false: a group in a freed block.
    bool Walk(std::map<const Instance*,int>& drawn) const {
        for(const Group* g=head;g;g=g->next) {
            if(!heap.Holds(g))return false;
            std::uint32_t n=0;
            for(const Instance* i=g->first;i;i=i->next){++drawn[i];++n;}
            if(n!=g->instances)return false;
        }
        return true;
    }
};
// A view whose array fills up half way through it, grown the game's way or ours.
void Play(bool ours) {
    Renderer r;
    r.groups.room=6;r.groups.data=r.heap.Make(6*kGroup);
    for(std::uint64_t p=0;p<6;++p)r.Append(100+p);
    Instance in[12];
    for(std::uint32_t k=0;k<12;++k)in[k]={k%6,nullptr};
    for(int k=0;k<7;++k)r.Link(in[k]);
    std::vector<unsigned char*> kept;
    const auto make=[&](std::size_t n) { return r.heap.Make(n); };
    const bool grew=MakeRoom(r.groups,kGroup,make,[&](unsigned char* data,std::uint64_t) { if(ours)kept.push_back(data);else r.heap.live.erase(data); });
    r.Append(106);
    for(int k=7;k<12;++k)r.Link(in[k]);
    std::map<const Instance*,int> drawn;
    const bool safe=r.Walk(drawn);
    Check(grew && r.groups.room==14 && r.groups.count==7,"the game's own step: 6 -> 14");
    if(!ours){Check(!safe,"freed at once, the running view's list is in freed memory (the crash)");return;}
    Check(safe && kept.size()==1,"kept, the running view's list is whole");
    bool once=drawn.size()==12;
    for(const auto& [i,n]:drawn)once=once && n==1;
    Check(once,"every instance of the view drawn once, linked before the growth or after");
    bool same=true;
    for(std::uint64_t p=0;p<7;++p)same=same && r.Data()[p].part==100+p && r.Data()[p].vtable==&r.heap;
    Check(same,"every index names its part still");
    // the next view: nothing of the old block, which can go
    ++r.view;r.head=nullptr;
    for(unsigned char* d:kept)r.heap.live.erase(d);
    for(Instance& i:in)r.Link(i);
    drawn.clear();
    Check(r.Walk(drawn) && drawn.size()==12,"the next view is in the new block alone");
    Check(!MakeRoom(r.groups,kGroup,make,[](unsigned char*,std::uint64_t) {}),"with room left nothing moves");
}
void Vectors() {
    Heap heap;
    Array a{};
    int keeps=0;
    const auto make=[&](std::size_t n) { return heap.Make(n); };
    const auto keep=[&](unsigned char*,std::uint64_t) { ++keeps; };
    for(int i=0;i<300;++i) {
        MakeRoom(a,kVec,make,keep);
        const float v[4]={static_cast<float>(i),1,2,3};
        std::memcpy(a.data+a.count++*kVec,v,sizeof v);
    }
    bool same=true;
    for(int i=0;i<300;++i){float v[4];std::memcpy(v,a.data+i*kVec,sizeof v);same=same && v[0]==static_cast<float>(i) && v[3]==3.0f;}
    Check(same && a.room==510 && keeps==7,"the vectors go over as they are; an empty array has no old block");   // 2 6 14 30 62 126 254 510
}
// The scene's end: what a draw may still be in waits for its fences, then all of it goes.
void OldOnes() {
    OldBlocks old;
    unsigned char a[1],b[1],c[1];
    std::vector<unsigned char*> freed;
    const auto due=[](std::uint64_t at,std::uint64_t now){return now>=at+2;};
    const auto drop=[&](const Old& o){freed.push_back(o.data);};
    old.Push({a,1,10,kGroup});old.Push({b,1,11,kVec});old.Push({c,1,12,kVec});
    Check(old.Release(12,due,drop)==1 && freed.size()==1 && freed[0]==a && old.Size()==2,"only what no draw can be in");
    old.Release(13,due,drop);old.Release(14,due,drop);
    Check(!old.Size() && freed.size()==3 && freed[1]==b && freed[2]==c,"two fences later none is left, each freed once");
}
}  // namespace

int main() {
    Play(false);
    Play(true);
    Vectors();
    OldOnes();
    std::printf("render_arrays_check: %d checks, %d failed\n",checks,failures);
    return failures ? 1 : 0;
}
