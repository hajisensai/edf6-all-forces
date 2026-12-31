#include "edf/memory.h"
#include "edf/patch.h"
#include <cstdlib>
namespace edf {
// Only intercept BulletStep's calls. Still install the real thunk and leave the page
// writable just as RedirectCall does when its final VirtualProtect fails.
enum class Failure { none, protection, rollback };
Failure failure=Failure::none;
void CheckBindings(void* expected);
bool StepRedirect(unsigned char* site,void* expected,void* hook,bool& changed) noexcept {
    CheckBindings(expected);
    const bool ok=RedirectCall(site,expected,hook,changed);
    if(!ok || failure==Failure::none)return ok;
    DWORD old=0;
    if(!VirtualProtect(site,5,PAGE_EXECUTE_READWRITE,&old))std::abort();
    return false;
}
bool StepRestore(unsigned char* site,const unsigned char* expected,const unsigned char* stock,std::size_t size) noexcept {
    return failure!=Failure::rollback && PatchCode(site,expected,stock,size);
}
}
#define RedirectCall StepRedirect
#define PatchCode StepRestore
#include "../src/bullet_step.cpp"
#undef PatchCode
#undef RedirectCall
#include "bullet_world_fixture.h"
#include <cstdarg>
#include <mutex>
#include <thread>

namespace {
using namespace bulletfixture;
using namespace crew::bulletstep;
std::atomic<unsigned> checks{0};
void Check(bool ok,const char* expression,int line) {
    ++checks;
    if(!ok) {
        std::fprintf(stderr,"line %d: %s\n",line,expression);
        std::exit(1);
    }
}
#define CHECK(x) Check(!!(x),#x,__LINE__)

crew::Config config;
std::mutex logMutex;
std::vector<std::string> lines;
const DWORD game=GetCurrentThreadId();
enum class Pool { full, absent, refused, partial };
Pool mode=Pool::full;
bool corrupt=false,hooked=false;
unsigned* changedId=nullptr;
unsigned expectedId=0;
unsigned flushes=0,inNode=0,dispatches=0,captures=0;
std::atomic<unsigned> calls{0};
using RowFn=void(*)(void*,unsigned) noexcept;

// A real pool reuses its threads. The cull cache lives as long as the thread.
class Worker {
    HANDLE ready=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    HANDLE done=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    RowFn fn=nullptr;
    void* context=nullptr;
    std::thread thread;
public:
    Worker() : thread([this] {
        for(;;) {
            CHECK(WaitForSingleObject(ready,INFINITE)==WAIT_OBJECT_0);
            if(!fn)return;
            CHECK(crew::bulletcandidates::Current() && inNode==1);
            fn(context,0);
            CHECK(SetEvent(done));
        }
    }) { CHECK(ready && done); }
    ~Worker() {
        fn=nullptr;
        CHECK(SetEvent(ready));
        thread.join();
        CloseHandle(ready);
        CloseHandle(done);
    }
    void Start(RowFn run,void* arg) {
        fn=run;
        context=arg;
        CHECK(SetEvent(ready));
    }
    void Join() { CHECK(WaitForSingleObject(done,INFINITE)==WAIT_OBJECT_0); }
};
Worker* worker=nullptr;
} // namespace

void edf::CheckBindings(void* expected) {
    CHECK(crew::sweep.step==reinterpret_cast<StepFn>(expected) && crew::checked.step==crew::sweep.step);
    CHECK(crew::sweep.clear && crew::sweep.split && crew::sweep.sources[0].collect==crew::Collect);
    CHECK(crew::checked.clear && crew::checked.split && crew::checked.sources[0].collect==crew::CollectChecked);
}

namespace crew {
unsigned char* image=nullptr;
const Config& Cfg() noexcept { return config; }
void Log(const char* format,...) noexcept {
    char line[4096];
    va_list args;
    va_start(args,format);
    std::vsnprintf(line,sizeof line,format,args);
    va_end(args);
    std::lock_guard<std::mutex> lock(logMutex);
    lines.emplace_back(line);
}
bool InSession() noexcept { return false; }
void TakeShieldRules(ShieldRules& rules) noexcept {
    CHECK(GetCurrentThreadId()==game && inNode==1);
    rules={};
}
void FlushObjectUpdates() noexcept {
    CHECK(GetCurrentThreadId()==game && !bulletcandidates::Current());
    ++flushes;
    ++inNode;
}
unsigned HavokRowWorkers() noexcept { return mode==Pool::absent ? 0u : 1u; }
bool RunHavokRows(RowFn fn,void* context,unsigned rows,unsigned* workerRows) noexcept {
    CHECK(GetCurrentThreadId()==game && rows==2 && workerRows);
    CHECK(bulletcandidates::Current() && inNode==1);
    ++dispatches;
    *workerRows=0;
    if(mode==Pool::refused)return false;
    worker->Start(fn,context);
    if(mode==Pool::full)fn(context,1);
    worker->Join();
    *workerRows=1;
    if(corrupt) {
        auto* core=static_cast<Batch*>(context)->jobs[0].core;
        CHECK(Read<unsigned>(core,0x820)>0);
        changedId=Read<unsigned*>(core,0x818);
        expectedId=*changedId;
        *changedId^=1;
    }
    return mode==Pool::full;
}
} // namespace crew

namespace {
using crew::image;
using Event=std::array<unsigned,3>;
std::vector<Event> events;
Arena* arena=nullptr;
void __fastcall Destroy(Byte* ctrl) { events.push_back({0,Read<unsigned>(ctrl,16),Read<unsigned>(ctrl,20)}); }
void __fastcall DeleteControl(Byte* ctrl) { events.push_back({1,Read<unsigned>(ctrl,16),Read<unsigned>(ctrl,20)}); }
constexpr Arena::DestroyFn destroy[]{Destroy,DeleteControl};
void __fastcall One(Byte* core,const Byte*) { events.push_back({2,arena->Index(core),1}); }
void __fastcall Two(Byte* core,const Byte*) { events.push_back({2,arena->Index(core),2}); }

using CastFn=void*(__fastcall*)(void*,void*,void*,void*,void*);
CastFn cast=nullptr;
void* __fastcall ObserveCast(void* reader,void* query,void* transform,void* collector,void* context) {
    if(hooked) {
        CHECK(inNode==1 && crew::bulletcandidates::Current());
        ++calls;
    }
    return cast(reader,query,transform,collector,context);
}

Byte* Target(unsigned site) {
    CHECK(image[site]==0xE8);
    return image+site+5+Read<int>(image,site+1);
}
std::uintptr_t __fastcall Loop(void* container,void* dt);
void Refusals() {
    auto* site=image+0x237FF7;
    Byte stock[5];
    std::memcpy(stock,site,sizeof stock);
    CHECK(Target(0x237FF7)==image+0x233BD0);
    {
        // Break only the group walk. All 14 BulletStep signatures still match.
        auto* walk=image+0x109F6F;
        const auto old=Protect(walk,1,PAGE_EXECUTE_READWRITE);
        *walk^=1;
        CHECK(!crew::InstallBulletExpandCull());
        *walk^=1;
        Protect(walk,1,old);
        CHECK(!crew::BulletBatchInstalled() && Target(0x704ED4)==image+0x237CF0);
        CHECK(!crew::InstallBulletStep());
        CHECK(lines.back().find("BULLETSTEP REFUSED: ExpandCull")==0);
        CHECK(!std::memcmp(site,stock,sizeof stock));
    }
    CHECK(crew::InstallBulletExpandCull() && crew::BulletBatchInstalled());
    const auto protection=[&] {
        MEMORY_BASIC_INFORMATION page{};
        CHECK(VirtualQuery(site,&page,sizeof page));
        return page.Protect;
    };
    const DWORD old=protection();
    World world(image);
    for(auto failure:{edf::Failure::rollback,edf::Failure::protection}) {
        edf::failure=failure;
        CHECK(!crew::InstallBulletStep());
        CHECK(lines.back().find("BULLETSTEP REFUSED: redirect failed after write")==0);
        CHECK(protection()==old);
        if(failure==edf::Failure::rollback) {
            auto* thunk=Target(0x237FF7);
            CHECK(thunk!=image+0x233BD0 && Read<StepFn>(thunk,2)==&crew::AdvanceHook);
            // Enter both real call sites. Without a subscription the residual hook
            // must produce the same arena as invoking stock 0x233BD0 directly.
            Patches patches(image);
            patches.Jump(0x237CF0,Loop);
            Arena reference(16),actual(16);
            reference.Reset(7,Arena::Mode::plain,destroy);
            actual.Reset(7,Arena::Mode::plain,destroy);
            Byte dt[16]{};
            Loop(reference.Container(),dt);
            hooked=true;
            using BatchFn=std::uintptr_t(__fastcall*)(void*,void*);
            CHECK(reinterpret_cast<BatchFn>(Target(0x704ED4))(actual.Container(),dt)==1);
            hooked=false;
            CHECK(!crew::stats.steps && !flushes && !dispatches && actual.Same(reference));
            CHECK(Read<unsigned>(actual.Object(0),0x2C)==1 && World::Live()==0);
            Byte now[sizeof stock];
            std::memcpy(now,site,sizeof now);
            CHECK(edf::PatchCode(site,now,stock,sizeof stock));
            CHECK(VirtualFree(thunk,0,MEM_RELEASE));
        }
        CHECK(!std::memcmp(site,stock,sizeof stock));
    }
    edf::failure=edf::Failure::none;
}
void Install() {
    config.debug=true;
    config.perfProbe=1;
    config.expandCull=true;
    const auto nt=image+Read<unsigned>(image,0x3C);
    const auto size=reinterpret_cast<IMAGE_NT_HEADERS64*>(nt)->OptionalHeader.SizeOfImage;
    struct Region { Byte* start; std::vector<Byte> bytes; };
    std::vector<Region> regions;
    for(auto* p=image;p<image+size;) {
        MEMORY_BASIC_INFORMATION info{};
        CHECK(VirtualQuery(p,&info,sizeof info)!=0);
        auto* end=(std::min)(image+size,static_cast<Byte*>(info.BaseAddress)+info.RegionSize);
        if(info.State==MEM_COMMIT && !(info.Protect & (PAGE_NOACCESS|PAGE_GUARD)))
            regions.push_back({p,std::vector<Byte>(p,end)});
        p=end;
    }
    CHECK(std::size(crew::signatures)==14);
    for(const auto& s:crew::signatures) {
        auto* p=image+s.begin;
        const auto old=Protect(p,1,PAGE_EXECUTE_READWRITE);
        const Byte value=*p;
        *p^=1;
        CHECK(!crew::InstallBulletStep());
        CHECK(*p==(value^1));
        char message[128];
        std::snprintf(message,sizeof message,"BULLETSTEP REFUSED: %X..%X not the stock code",s.begin,s.end);
        CHECK(!lines.empty() && lines.back().find(message)==0);
        *p=value;
        Protect(p,1,old);
        for(const auto& region:regions)
            CHECK(!std::memcmp(region.start,region.bytes.data(),region.bytes.size()));
    }
    Refusals();
    CHECK(crew::InstallBulletStep());
    CHECK(crew::InstallBulletExpandCullSettle());
    auto* thunk=Target(0x237FF7);
    CHECK(thunk!=image+0x233BD0 && Read<StepFn>(thunk,2)==&crew::AdvanceHook);
    CHECK(Target(0x234B98)==image+0x11A70B0);
    CHECK(Target(0x234334)!=image+0x11A70B0 && Target(0x234982)!=image+0x11A70B0);
}

std::uintptr_t __fastcall Loop(void* container,void* dt) {
    auto* head=Read<Byte*>(container,8);
    const auto advance=reinterpret_cast<StepFn>(hooked ? Target(0x237FF7) : image+0x233BD0);
    for(auto* node=Read<Byte*>(head,0);node!=head;node=Read<Byte*>(node,0)) {
        inNode=0;
        advance(Read<Byte*>(node,0x10),static_cast<Byte*>(dt));
        CHECK(!crew::bulletcandidates::Current());
    }
    return 1;
}
void Drive(Arena& a,bool installed=true) {
    arena=&a;
    events.clear();
    hooked=installed;
    Byte dt[16]{};
    Write(dt,8,3u);
    const auto before=crew::stats.steps;
    if(installed) {
        // Enter through the cull hook to exercise the registered begin/end pair.
        using BatchFn=std::uintptr_t(__fastcall*)(void*,void*);
        CHECK(reinterpret_cast<BatchFn>(Target(0x704ED4))(a.Container(),dt)==1);
        CHECK(crew::stats.steps==before+1 && !crew::walk.segments && !crew::stats.resyncs);
    } else Loop(a.Container(),dt);
    CHECK(a.WithinCapacity() && World::Live()==0);
}
void Mixed() {
    Arena reference(3000),actual(3000);
    reference.Reset(31,Arena::Mode::mixed,destroy);
    Drive(reference,false);
    const auto expected=events;
    for(bool mt:{true,false}) {
        config.bulletStepMT=mt;
        actual.Reset(31,Arena::Mode::mixed,destroy);
        const auto before=dispatches;
        flushes=0;
        unsigned segments=0;
        bool pending=false;
        for(unsigned i=0;i<actual.Count();++i) {
            auto* c=actual.Core(i);
            if(Classify(c)==Kind::barrier)pending=false;
            else if(Classify(c)==Kind::cast && !(c[0xAF4]&1) && !c[0xC00] && !pending) {
                pending=true;
                ++segments;
            }
        }
        Drive(actual);
        CHECK((dispatches>before)==mt);
        CHECK(flushes==segments && segments>1);
        CHECK(events==expected && actual.Same(reference));
    }
}

void Edges() {
    config.bulletStepMT=true;
    for(unsigned n:{15u,16u,17u,64u}) {
        Arena original(n),actual(n);
        original.Reset(n,Arena::Mode::plain,destroy);
        Drive(original,false);
        for(auto pool:{Pool::full,Pool::absent,Pool::refused,Pool::partial}) {
            mode=pool;
            actual.Reset(n,Arena::Mode::plain,destroy);
            calls=flushes=dispatches=0;
            const auto before=crew::stats.checks;
            Drive(actual);
            CHECK(dispatches==unsigned(n>=16 && pool!=Pool::absent));
            CHECK(flushes==1 && calls==n+crew::stats.checks-before);
            CHECK(actual.Same(original));
            for(unsigned i=0;i<n;++i)CHECK(Read<unsigned>(actual.Object(i),0x2C)==1);
        }
    }
    mode=Pool::full;
    Arena skip(20);
    for(unsigned type:{0u,1u,2u,7u}) {
        skip.Reset(4,Arena::Mode::plain,destroy);
        for(unsigned i=0;i<skip.Count();++i) {
            Write(skip.Core(i),0xAF0,type);
            if(!type)skip.Core(i)[0xC00]=1;
        }
        flushes=dispatches=0;
        Drive(skip);
        CHECK(!flushes && !dispatches);
    }
    Arena empty(0);
    empty.Reset(1,Arena::Mode::plain,destroy);
    Drive(empty);
    CHECK(!flushes && !dispatches);
}

unsigned Metric(const char* prefix,const char* suffix) {
    for(auto it=lines.rbegin();it!=lines.rend();++it) {
        if(it->find(prefix)!=0)continue;
        const auto end=it->find(suffix);
        CHECK(end!=std::string::npos);
        const auto begin=it->find_last_not_of("0123456789",end-1)+1;
        CHECK(begin<end);
        return static_cast<unsigned>(std::stoul(it->substr(begin,end-begin)));
    }
    CHECK(false);
    return 0;
}
void Samples() {
    CHECK(!crew::stats.mismatches);
    crew::ReportBulletExpandCull(1);
    crew::ReportBulletStep(1);
    // Start a fresh comparison window so the cast total includes a repeat.
    crew::sequence=0;
    Arena a(2560);
    for(bool mt:{true,false}) {
        lines.clear();
        config.bulletStepMT=mt;
        config.debug=mt; // Hot reload must not turn off installation-time sampling.
        a.Reset(7,Arena::Mode::plain,destroy);
        calls=flushes=0;
        for(unsigned i=0;i<4;++i)Drive(a);
        crew::ReportBulletExpandCull(4);
        crew::ReportBulletStep(4);
        const auto checked=Metric("PERF BULLETSTEP"," checked");
        const auto casts=Metric("PERF EXPANDCULL"," casts");
        CHECK(checked==(mt ? 1u : 0u));
        CHECK(Metric("PERF EXPANDCULL"," shadow samples")==40);
        CHECK(Metric("PERF BULLETSTEP"," parallel segments")== (mt ? 4u : 0u));
        CHECK(!Metric("PERF BULLETSTEP"," mismatched"));
        CHECK(flushes==4 && casts==10240+checked && calls==casts);
        std::printf("MT=%d: %u casts, 40 shadow samples, %u checked\n",mt,casts,checked);
    }
    config.bulletStepMT=true;
    config.debug=true;
    crew::islandprobe::Observer observer{};
    observer.begin=[](const void*,const void*,unsigned) noexcept {};
    observer.complete=[](unsigned) noexcept {};
    observer.capture=[](const Byte* core,const void*,const float*,const float*,unsigned) noexcept {
        CHECK(GetCurrentThreadId()==game && core==arena->Core(captures));
        ++captures;
    };
    crew::islandprobe::observer.store(&observer);
    dispatches=calls=0;
    Drive(a);
    crew::islandprobe::observer.store(nullptr);
    CHECK(captures==a.Count() && calls==a.Count() && !dispatches);
    crew::ReportBulletExpandCull(1);
    CHECK(Metric("PERF EXPANDCULL"," casts")==a.Count());
}

void PositiveControl(const World& world) {
    Arena a(64);
    const auto box=world.Bounds(0);
    lines.clear();
    for(unsigned i=0;i<64;++i) {
        a.Reset(5,Arena::Mode::plain,destroy);
        for(unsigned j=0;j<2;++j) {
            auto* c=a.Core(j);
            for(unsigned axis=0;axis<3;++axis) {
                const auto p=(box.lo[axis]+box.hi[axis])*0.5f;
                Write(c,0xB80+4*axis,p);
                Write(c,0xBB0+4*axis,p);
            }
            Write(c,0xBE0,3.0f);
        }
        corrupt=(crew::sequence&63)==0;
        changedId=nullptr;
        Drive(a);
        if(corrupt)CHECK(changedId && *changedId==expectedId);
    }
    corrupt=false;
    crew::ReportBulletStep(1);
    CHECK(Metric("PERF BULLETSTEP"," checked")==1);
    CHECK(Metric("PERF BULLETSTEP"," mismatched")==1);
    CHECK(std::count_if(lines.begin(),lines.end(),[](const auto& s){return s.find("BULLETSTEP MISMATCH")==0;})==1);
}

void Suite(const std::filesystem::path& path) {
    Mapping mapping(path);
    image=mapping.Base();
    Install();
    World world(image);
    Patches patches(image);
    patches.Jump(0x234420,One);
    patches.Jump(0x233CB0,Two);
    patches.Jump(0x237CF0,Loop);
    auto* reader=Read<Byte*>(Read<Byte*>(image,0x20B2958),0x68)+0x20;
    auto* table=Read<Byte*>(reader,0);
    cast=Read<CastFn>(table,0x1B8);
    Write(table,0x1B8,&ObserveCast);
    Worker pool;
    worker=&pool;
    Edges();
    Mixed();
    Samples();
    PositiveControl(world);
}
} // namespace

int wmain(int argc,wchar_t** argv) {
    try {
        if(argc<2 || !std::filesystem::exists(argv[1]))return 77;
        Suite(argv[1]);
    } catch(const std::exception& e) {
        std::fprintf(stderr,"%s\n",e.what());
        return 1;
    }
    std::printf("bullet step install: %u checks passed\n",checks.load());
    return 0;
}
