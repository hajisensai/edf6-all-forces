#include "../src/bullet_blocks.cpp"
#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <thread>
#include <vector>

namespace crew {
unsigned char* image=nullptr;
Config testConfig;
const Config& Cfg() noexcept { return testConfig; }
std::atomic<unsigned> doubles{0},full{0};
char perf[256]{};
void Log(const char* format,...) noexcept {
    if(std::strstr(format,"BULLETBLOCKS double free"))++doubles;
    if(std::strstr(format,"BULLETBLOCKS arena full"))++full;
    if(std::strstr(format,"PERF BULLETBLOCKS")) {
        va_list args;
        va_start(args,format);
        std::vsnprintf(perf,sizeof(perf),format,args);
        va_end(args);
        std::puts(perf);
    }
}
}  // namespace crew

namespace {
using namespace crew;
using namespace crew::blocks;
using Byte=unsigned char;
using Allocate=void*(__fastcall*)(std::size_t);
using Delete=void(__fastcall*)(void*,std::size_t);

thread_local Count checks=0;
void Check(bool ok,const char* message) {
    ++checks;
    if(!ok) {
        std::fprintf(stderr,"FAIL: %s (last error %lu)\n",message,GetLastError());
        std::exit(1);
    }
}

Count allocations=0,releases=0,nulls=0;
void* __cdecl Malloc(std::size_t size) {
    ++allocations;
    return std::malloc(size);
}
void __cdecl Release(void* p) {
    if(!p)++nulls;
    else ++releases;
    std::free(p);
}
void Write(Byte* at,const void* src,std::size_t size) {
    DWORD old=0,ignored=0;
    Check(VirtualProtect(at,size,PAGE_EXECUTE_READWRITE,&old)!=0,"writable private mapping");
    std::memcpy(at,src,size);
    Check(VirtualProtect(at,size,old,&ignored)!=0,"restore mapping protection");
    FlushInstructionCache(GetCurrentProcess(),at,size);
}
Byte* View(HANDLE mapping) {
    auto* view=static_cast<Byte*>(MapViewOfFile(mapping,FILE_MAP_READ,0,0,0));
    Check(view!=nullptr,"map DLL");
    void* alloc=reinterpret_cast<void*>(&Malloc);
    void* release=reinterpret_cast<void*>(&Release);
    void* clear=reinterpret_cast<void*>(&std::memset);
    Write(view+0x1756300,&alloc,8);
    Write(view+0x17562D0,&release,8);
    Write(view+0x1756068,&clear,8);
    return view;
}
Byte* Target(unsigned rva) {
    std::int32_t delta=0;
    Check(image[rva]==0xE8,"call opcode");
    std::memcpy(&delta,image+rva+1,4);
    return image+rva+5+delta;
}

void Installation() {
    constexpr unsigned sites[]={0x2724AE,0x22FE46,0x108728,0x10874C,0x2823DA,0x1241EC,0x124214,
                                0x236C8C,0x236CB4,0x543F5C,0x543F84,0x115E6C5,0x115E6E9};
    static_assert(std::size(sites)==std::size(kSites));
    Check(Validate(),"supported build");
    std::vector<Byte> before(image,image+0x1756308);
    auto corrupt=[&](unsigned rva) {
        before[rva]^=1;
        Write(image+rva,&before[rva],1);
        Check(!InstallBulletBlocks(),"reject changed byte");
        Check(!std::memcmp(image,before.data(),before.size()),"validation has no writes");
        before[rva]^=1;
        Write(image+rva,&before[rva],1);
    };
    for(unsigned rva:{0x12D85B0u,0x12D85ECu,0x2724A0u,0x12DA7E6u})corrupt(rva);
    for(unsigned rva:sites) {
        corrupt(rva);
        corrupt(rva+1);
    }

    const auto destroy=reinterpret_cast<Delete>(image+0x12D85EC);
    void* outstanding=nullptr;
    unsigned redirects=0;
    auto fail=[&](Byte* site,void* stock,void* hook,bool& changed) noexcept {
        Check(*reinterpret_cast<void**>(image+0x17562D0)==reinterpret_cast<void*>(&Free),"free chained first");
        Check(edf::RedirectCall(site,stock,hook,changed) && changed,"real redirect before failure");
        if(++redirects==1)outstanding=reinterpret_cast<Allocate>(Target(sites[0]))(0xF70);
        return redirects!=7;
    };
    Check(!Install(fail) && redirects==7,"fail after writing seventh site");
    Check(!std::memcmp(image,before.data(),0x1755000),"all code restored");
    Check(Owns(outstanding),"allocation during install");
    destroy(outstanding,0xF70);
    BulletBlocksFrame();
    Check(sampled.takes==1 && sampled.gives==1 && !releases,"late return through retained slot");
    Check(InstallBulletBlocks(),"install");
    Check(!std::memcmp(image+0x12D85B0,before.data()+0x12D85B0,0x41),"original new/delete intact");
    for(unsigned rva:sites) {
        Byte* thunk=Target(rva);
        void* target=nullptr;
        std::memcpy(&target,thunk+2,8);
        Check(target==reinterpret_cast<void*>(&New),"redirect target");
        void* p=reinterpret_cast<Allocate>(thunk)(24);
        Check(Owns(p),"allocation from redirected site");
        destroy(p,24);
    }
}

void Routing() {
    const auto destroy=reinterpret_cast<Delete>(image+0x12D85EC);
    const auto create=reinterpret_cast<Allocate>(Target(0x2724AE));
    BulletBlocksFrame();
    Check(sampled.gives==14 && !releases,"native delete to Give");
    void* stock=reinterpret_cast<Allocate>(image+0x12D85B0)(0xF70);
    Check(stock && !Owns(stock) && allocations==1,"stock allocation");
    destroy(stock,0xF70);
    destroy(nullptr,0);
    Check(releases==1 && nulls==1 && !Owns(nullptr),"stock and null forwarded");
    void* old=create(0xF70);
    testConfig.bulletBlocks=false;
    BulletBlocksFrame();
    void* fresh=create(0xF70);
    Check(Owns(old) && fresh && !Owns(fresh) && allocations==2,"disable only affects new allocations");
    destroy(old,0xF70);
    destroy(fresh,0xF70);
    testConfig.bulletBlocks=true;
    BulletBlocksFrame();
    Check(releases==2 && sampled.takes==sampled.gives,"late free while disabled");
    void* p=create(8);
    Check(Owns(p),"pool re-enabled");
    destroy(p,8);
    destroy(p,8);
    Check(doubles==1,"one duplicate diagnosed");
    void* first=create(8);
    void* second=create(8);
    Check(first==p && second!=p,"no duplicate entry");
    destroy(first,8);
    destroy(second,8);
    Check(doubles==1,"reused mark cleared");
    void* big=create(8193);
    Check(big && !Owns(big) && !Take(8193),"oversize bypass");
    destroy(big,8193);
    BulletBlocksFrame();
    Check(sampled.fallbacks==1 && sampled.takes==sampled.gives,"bypass counted");
    ReportBulletBlocks(3);
    Check(std::strstr(perf,"PERF BULLETBLOCKS 3 frames: takes=18 gives=18 live=0 committed=") &&
          std::strstr(perf," KB fallbacks=1"),"frame totals");
}

struct Array { void* reserved; Byte* data; std::size_t capacity,size; };
using Grow=bool(__fastcall*)(Array*,std::size_t);
using Drop=void(__fastcall*)(Array*);

// The two queue moves skip padding. Compare every transferred field, with
// empty weak references and empty nested vectors so both runs own their data.
bool Equal(const Byte* a,const Byte* b,std::size_t stride) {
    if(stride==48)return !std::memcmp(a,b,48);
    if(stride==80)return !std::memcmp(a,b,73);
    return !std::memcmp(a,b,20) && !std::memcmp(a+32,b+32,24) &&
           !std::memcmp(a+64,b+64,50) && !std::memcmp(a+116,b+116,8) && !std::memcmp(a+136,b+136,24);
}
void Append(Array& a,std::size_t stride,unsigned seed) {
    auto* dst=a.data+a.size*stride;
    std::memset(dst,0,stride);
    const std::size_t offset=stride==160 ? 64 : 0;
    for(unsigned i=0;i<48;++i)dst[offset+i]=static_cast<Byte>(seed*31+i);
    if(stride==80)std::memset(dst+64,static_cast<Byte>(seed),9);
    if(stride==160)std::memset(dst+16,static_cast<Byte>(seed),4);
    ++a.size;
}
void Arrays(Byte* stock,unsigned grow,unsigned drop,std::size_t stride) {
    Array a{},b{};
    const auto release=[&](){
        reinterpret_cast<Drop>(stock+drop)(&a);
        reinterpret_cast<Drop>(image+drop)(&b);
        Check(!a.data && !b.data,"native release clears both arrays");
    };
    for(unsigned i=0;i<10000;++i) {
        if(a.capacity>=8192/stride+2)release();
        const auto cap=a.capacity+1;
        Check(reinterpret_cast<Grow>(stock+grow)(&a,cap),"stock growth");
        Check(reinterpret_cast<Grow>(image+grow)(&b,cap),"pooled growth");
        Check(a.capacity==cap && b.capacity==cap && a.size==cap-1 && b.size==a.size,"capacity and size");
        const auto bytes=cap*stride;
        Check(!Owns(a.data) && Owns(b.data)==(bytes+(bytes>=4096 ? 39 : 0)<=8192),"native size class boundary");
        if(bytes>=4096) {
            Check(reinterpret_cast<std::uintptr_t>(b.data)%32==0,"native large alignment");
            Check(Owns(*reinterpret_cast<void**>(b.data-8))==Owns(b.data),"hidden raw pointer");
        }
        for(std::size_t j=0;j<a.size;++j)Check(Equal(a.data+j*stride,b.data+j*stride,stride),"native move contents");
        Append(a,stride,i);
        Append(b,stride,i);
    }
    release();
    BulletBlocksFrame();
    Check(sampled.takes==sampled.gives && allocations==releases,"all native storage returned");
}

void Stress() {
    constexpr unsigned threads=8,batch=500,repeats=2000000/batch;
    static_assert(batch*repeats==2000000);
    struct Block { Count* ptr; std::size_t words; };
    std::array<std::array<Block,batch>,threads> handoff{};
    auto occupied=std::make_unique<std::atomic<bool>[]>(kArena/16);
    for(std::size_t i=0;i<kArena/16;++i)occupied[i].store(false,std::memory_order_relaxed);
    Count assertions[threads]{};
    SYNCHRONIZATION_BARRIER barrier{};
    Check(InitializeSynchronizationBarrier(&barrier,threads,0)!=FALSE,"worker barrier");
    std::thread workersTest[threads];
    const auto start=sampled;
    for(unsigned id=0;id<threads;++id)workersTest[id]=std::thread([&,id](){
        std::mt19937 random(id+101);
        const unsigned peer=(id+1)%threads;
        auto stamp=[](unsigned owner,unsigned round,unsigned index) {
            return (static_cast<Count>(owner+1)<<48) | (static_cast<Count>(round)<<16) | index;
        };
        for(unsigned round=0;round<repeats;++round) {
            for(unsigned i=0;i<batch;++i) {
                const std::size_t cls=random()%std::size(kClasses);
                const std::size_t lower=cls ? kClasses[cls-1] : 0;
                const auto size=lower+1+random()%(kClasses[cls]-lower);
                auto* p=static_cast<Count*>(Take(size));
                Check(p && Owns(p) && reinterpret_cast<std::uintptr_t>(p)%16==0,"aligned pool allocation");
                const auto offset=static_cast<std::size_t>(reinterpret_cast<Byte*>(p)-base);
                Check(pageClass[offset/kPage]==cls && offset%kClasses[cls]==0,"page and block boundary");
                Check(!occupied[offset/16].exchange(true),"unique live block");
                const auto words=kClasses[cls]/sizeof(Count);
                p[0]=p[words-1]=stamp(id,round,i);
                handoff[id][i]={p,words};
            }
            EnterSynchronizationBarrier(&barrier,0);
            if(id==0) {
                BulletBlocksFrame();
                const Count issued=static_cast<Count>(round+1)*threads*batch;
                Check(sampled.takes-start.takes==issued,"current batch counted during returns");
                Check(sampled.gives<=sampled.takes && sampled.takes-sampled.gives<=threads*batch,"live range during handoff");
            }
            for(unsigned i=0;i<batch;++i) {
                const auto block=handoff[peer][i];
                const auto expected=stamp(peer,round,i);
                Check(block.ptr[0]==expected && block.ptr[block.words-1]==expected,"other worker's stamp");
                const auto offset=static_cast<std::size_t>(reinterpret_cast<Byte*>(block.ptr)-base);
                Check(occupied[offset/16].exchange(false),"single release");
                Give(block.ptr);
            }
            EnterSynchronizationBarrier(&barrier,0);
        }
        assertions[id]=checks;
    });
    for(auto& t:workersTest)t.join();
    DeleteSynchronizationBarrier(&barrier);
    for(auto count:assertions)checks+=count;
    BulletBlocksFrame();
    Check(sampled.takes-start.takes==16000000 && sampled.gives-start.gives==16000000,"all worker counters survive exit");
    Check(sampled.takes==sampled.gives && doubles==1,"no live blocks or spurious diagnostics");
}

void Exhaustion() {
    const auto create=reinterpret_cast<Allocate>(Target(0x2724AE));
    const auto destroy=reinterpret_cast<Delete>(image+0x12D85EC);
    const auto start=sampled;
    std::vector<void*> held;
    while(void* p=Take(8192))held.push_back(p);
    Check(!held.empty() && pages.load()*kPage==kArena,"entire reservation committed");
    for(unsigned i=0;i<2;++i) {
        void* p=create(8192);
        Check(p && !Owns(p),"full arena routes to stock");
        destroy(p,8192);
    }
    Check(full==1,"one full notification");
    for(void* p:held)destroy(p,8192);
    void* reused=create(8192);
    Check(Owns(reused),"full arena can reuse returned blocks");
    destroy(reused,8192);
    BulletBlocksFrame();
    Check(sampled.fallbacks-start.fallbacks==2,"full fallbacks counted");
}
}  // namespace

int main(int argc,char** argv) {
    if(argc<2 || !*argv[1])return 77;
    HANDLE file=CreateFileA(argv[1],GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE && (GetLastError()==ERROR_FILE_NOT_FOUND || GetLastError()==ERROR_PATH_NOT_FOUND))return 77;
    Check(file!=INVALID_HANDLE_VALUE,"open EDF.dll read-only");
    HANDLE mapping=CreateFileMappingW(file,nullptr,PAGE_READONLY|SEC_IMAGE,0,0,nullptr);
    Check(mapping!=nullptr,"image mapping");
    Byte* stock=View(mapping);
    image=View(mapping);
    CloseHandle(mapping);
    CloseHandle(file);
    testConfig.debug=true;
    Check(!testConfig.bulletBlocks,"default off (measured: no gain)");
    testConfig.bulletBlocks=true;
    Installation();
    Routing();
    Arrays(stock,0x124190,0x11E9D0,48);
    Arrays(stock,0x236C30,0x234D50,80);
    Arrays(stock,0x543F00,0x234E10,160);
    Stress();
    Exhaustion();
    ReportBulletBlocks(1);
    Check(allocations==releases && sampled.takes==sampled.gives && doubles==1,"balanced heaps");
    UnmapViewOfFile(image);
    UnmapViewOfFile(stock);
    std::printf("bullet_blocks: %llu assertions, 3 x 10000 growths, 8 x 2000000 cross-thread returns\n",checks);
    return 0;
}
