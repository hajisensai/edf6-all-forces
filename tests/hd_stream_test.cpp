#include "hd_stream_logic.h"
#include "hd_stream_layout.h"
#include <Windows.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <vector>

using namespace crew::hdstream;
namespace {
int tests=0;
void Check(bool condition,const char* message) {
    if(!condition) {std::fprintf(stderr,"FAIL: %s\n",message);std::exit(1);}
    ++tests;
}
void Names() {
    Check(!PollDelay(false,1,0) && !PollDelay(true,0,1) && !PollDelay(true,16,1),"ordinary waits and paused worker untouched");
    Check(PollDelay(true,1,0)==2000 && PollDelay(true,1,4)==10000,"bounded active poll with slow storage backoff");
    Check(Priority(L"APP:\\OBJECT\\EDF41_P_WINGDIVER.MRAB",L"head-df.dds")==Class::actor,"battle outfit");
    Check(Priority(L"app:/OBJECT/P605_RANGER.MRAB",L"")==Class::actor,"base ranger");
    Check(Priority(L"app:/object/P508_AIRRADER.MRAB",L"")==Class::actor,"EDF5 air raider");
    Check(Priority(L"app:/weapon/ABC/WING_GUN.rab",L"")==Class::weapon,"equipped weapon");
    Check(Priority(L"app:/Map/STREAM/FIELD.RAB",L"afswtex_normal.dds")==Class::ground,"private terrain");
    Check(Priority(L"MAP/IG_HEIGEN601.RAB",L"ig_heigen601_color.dds")==Class::ground,"native terrain");
    Check(Priority(L"MAP/IG_HEIGEN601.RAB",L"prop_normal.dds")==Class::other,"normal not part of the terrain array");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"nw_fld_SyadouHakusenMK03_NT.dds")==Class::ground,"native road marking mask");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"nw_fld_SyadouAsphaltNM03_NT.dds")==Class::ground,"native street normal");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"nw_hou_WallNM04.dds")==Class::front,"residential facade normal");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"ym_NDanchi_Panel02_DF.dds")==Class::front,"residential panel");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"sk_Win005-df.dds")==Class::front,"window detail");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"dan_nw_koujinfo_df01.dds")==Class::front,"near apartment");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"com_nw_dirtconcdf01.dds")==Class::front,"concrete");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"ig_farcity_wall_df.dds")==Class::other,"distant skyline");
    Check(Priority(L"MAP/NW_DANTI01.RAB",L"dan_nw_olddanti_lod_df01.dds")==Class::other,"building lod");
    Check(Priority(L"app:/OBJECT/EDF6VC_AIRCRAFT.MRAB",L"bomber501_df.dds")==Class::other,"unoccupied aircraft");
    Check(Priority(L"",L"")==Class::other,"zero length");
}
void Trial(const std::vector<Class>& tags,Workspace& w) {
    std::vector<Node> cells(tags.size());
    Node head{};
    head.prev=head.next=&head;
    Queue q{&head,tags.size()};
    std::vector<Node*> expected;
    for(auto& p:cells) {
        p={&head,head.prev,&p,&p};
        head.prev->next=&p;head.prev=&p;
        expected.push_back(&p);
    }
    const auto rank=[&](const Node& n){return tags[&n-cells.data()];};
    for(auto it=expected.begin();it!=expected.end();) {
        auto barrier=std::find_if(it,expected.end(),[&](auto* p){return rank(*p)==Class::barrier;});
        std::stable_sort(it,barrier,[&](auto* a,auto* b){return rank(*a)<rank(*b);});
        if(barrier==expected.end())break;
        it=barrier+1;
    }
    const auto before=cells;
    Report r{};
    Check(Prepare(q,w,r,rank),"complete run");
    Check(std::memcmp(cells.data(),before.data(),before.size()*sizeof(Node))==0,"inspection is read-only");
    Apply(q,w);
    Node* prev=q.head;
    for(auto* got:expected) {
        Check(prev->next==got && got->prev==prev && got->control==got && got->request==got,"stable order, both links and identity");
        prev=got;
    }
    Check(prev->next==q.head && q.head->prev==prev && q.count==tags.size(),"full cycle");
    Report next{};
    Check(Prepare(q,w,next,rank) && !next.changed,"repeat is a no-op");
}
void QueueChecks() {
    auto w=std::make_unique<Workspace>();
    std::mt19937 rng{203};
    for(unsigned n=1;n<=311;n+=3) {
        std::vector<Class> ranks(n);
        for(auto& r:ranks)r=static_cast<Class>(rng()%6);
        Trial(ranks,*w);
    }
    Trial(std::vector<Class>(kMax,Class::other),*w);
    Node head{},one{},two{};
    head={&one,&two};one={&two,&head};two={&head,&one};
    Queue q{&head,2};
    Report r;
    const auto actor=[](const Node&){return Class::actor;};
    q.count=kMax+1;Check(!Prepare(q,*w,r,actor),"skip oversized batches without mutation");
    q.count=3;Check(!Prepare(q,*w,r,actor),"premature sentinel");
    q.count=2;two.prev=&head;Check(!Prepare(q,*w,r,actor),"inconsistent reverse link");
    two.prev=&one;head.prev=&one;Check(!Prepare(q,*w,r,actor),"inconsistent tail");
    Gate gate;
    q.count=4;
    Check(gate.Begin(q,1),"start a cohort");
    for(unsigned n=1;n<=3;++n) {
        ++q.count;Check(!gate.Begin(q,1),"inflight arrivals cannot starve existing jobs");
    }
    Check(gate.Begin(q,1),"admit the appended suffix");
    Check(gate.Begin(q,2),"new mission after cancellation");
    q.count=0;Check(!gate.Begin(q,2),"empty queue");
    q.count=1;Check(gate.Begin(q,2),"new work after drain");
}
void Game(const char* path) {
    using namespace crew::hdstream::layout;
    HMODULE lib=LoadLibraryExA(path,nullptr,DONT_RESOLVE_DLL_REFERENCES);
    Check(lib!=nullptr,"map the supplied game image for reading");
    const auto* image=reinterpret_cast<const unsigned char*>(lib);
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    Check(Supported([&](unsigned at,const unsigned char* expected,std::size_t n){
        if(at+n<=nt->OptionalHeader.SizeOfImage && !std::memcmp(image+at,expected,n))return true;
        std::printf("native mismatch %#x\n",at);return false;
    }),"owned worker queue and post-replacement callbacks");
    Check(PollSupported([&](unsigned at,const unsigned char* expected,std::size_t n){
        return at+n<=nt->OptionalHeader.SizeOfImage && !std::memcmp(image+at,expected,n);
    }),"DDS-local file status wait only");
    const auto* slots=reinterpret_cast<const std::uint64_t*>(image+kDDS);
    Check(slots[1]-nt->OptionalHeader.ImageBase==kRead && slots[2]-nt->OptionalHeader.ImageBase==kReplace,
          "supported DDS vtable");
    FreeLibrary(lib);
}
} // namespace

int main(int argc,char** argv) {
    Names();QueueChecks();
    if(argc>1 && argv[1][0])Game(argv[1]);
    std::printf("hd stream: %d checks passed\n",tests);
}
