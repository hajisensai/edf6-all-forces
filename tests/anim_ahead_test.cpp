#include "../src/anim_ahead.cpp"
#include "../src/idle_slot.cpp"
#include <array>
#include <cstdarg>
#include <cstdlib>
#include <thread>
#include <vector>

namespace crew {
unsigned char* image=nullptr;
Config settings{};
const Config& Cfg() noexcept {return settings;}
bool window=true;
bool ObjectUpdateWorkersReady() noexcept {return window;}
char message[512]{};
void Log(const char* fmt,...) noexcept {
    va_list args;
    va_start(args,fmt);
    std::vsnprintf(message,sizeof message,fmt,args);
    va_end(args);
}
}

namespace crew::animahead {
namespace {
unsigned checks=0;
void Check(bool ok,const char* expr,int line) {
    ++checks;
    if(!ok) {
        std::printf("FAIL line %d: %s (%s)\n",line,expr,message);
        std::exit(1);
    }
}
#define CHECK(expr) Check((expr),#expr,__LINE__)

template<class Fn> Fn Target(unsigned site) {
    return reinterpret_cast<Fn>(image+site+5+At<std::int32_t>(image,site+1));
}
template<class T> void Replace(unsigned char* p,T value) {
    DWORD old=0,unused=0;
    CHECK(VirtualProtect(p,sizeof value,PAGE_EXECUTE_READWRITE,&old)!=0);
    Put(p,0,value);
    CHECK(VirtualProtect(p,sizeof value,old,&unused)!=0);
    CHECK(FlushInstructionCache(GetCurrentProcess(),p,sizeof value)!=0);
}
using Bytes=std::array<unsigned char,5>;
auto Snapshot() {
    std::array<Bytes,std::size(sites)> bytes{};
    for(unsigned i=0;i<bytes.size();++i)bytes[i]=At<Bytes>(image,sites[i].rva);
    return bytes;
}

HANDLE waiting=nullptr;
DWORD WINAPI WaitObserved(HANDLE event,DWORD timeout) {
    if(waiting)SetEvent(waiting);
    return WaitForSingleObject(event,timeout);
}
// The fixture supplies already decoded SGO headers. The loader's allocator is not initialized offline.
void __fastcall Decoded(void*,int) {}

void Hooks() {
    const auto untouched=Snapshot();
    for(unsigned rva:{0x9EAE60u,0xA0FC30u}) {
        auto* p=image+rva;
        const auto saved=*p;
        Replace(p,static_cast<unsigned char>(saved^1));
        CHECK(!idleslot::Install());
        CHECK(!Install() && Snapshot()==untouched);
        Replace(p,saved);
    }
    CHECK(idleslot::Install());
    window=false;
    CHECK(!Install() && Snapshot()==untouched);
    window=true;
    const auto corrupt=[](unsigned rva) {
        auto* p=image+rva;
        const auto saved=*p;
        Replace(p,static_cast<unsigned char>(saved^1));
        const auto before=Snapshot();
        CHECK(!Install() && std::strstr(message,"ANIMAHEAD REFUSED"));
        CHECK(Snapshot()==before);
        Replace(p,saved);
    };
    for(const auto& r:ranges)corrupt(r.begin);
    for(const auto& s:sites)for(unsigned i=0;i<5;++i)corrupt(s.rva+i);
    CHECK(Install());
    CHECK(!idleslot::Set({Begin,Item}));
    CHECK(stepab::ready.load()&(1u<<12));
    for(const auto& s:sites)CHECK(Target<EvalFn>(s.rva)!=reinterpret_cast<EvalFn>(image+kStock));

    // Resolve only the wait import needed by the native wrapper in this private image.
    auto* const tail=image+0x9EAE68;
    Replace(tail+7+At<std::int32_t>(tail,3),&WaitObserved);
    bool changed=false;
    CHECK(edf::RedirectCall(image+0x5273E,image+0x6D4A0,reinterpret_cast<void*>(&Decoded),changed));
}

struct Actor;
struct Listener {
    void** vt;
    Actor* actor;
};
struct Event {
    void* binding;
    int tick,layer;
};
struct Actor {
    unsigned char obj[0x1400]{},block[16]{},other[16]{};
    unsigned char layers[2][0x160]{},program[0x100]{},local[0x40]{},bone[0x40]{};
    unsigned char binding[0x20]{},metadata[0x30]{};
    unsigned char* destination=bone;
    Event queue[8]{};
    std::vector<int> delivered;
    unsigned evals=0;
    unsigned char* ctrl=nullptr;
    unsigned site=0;
    bool append=false;
    void* emitVt[2]{nullptr,reinterpret_cast<void*>(&Emit)};
    void* receiveVt[2]{nullptr,reinterpret_cast<void*>(&Receive)};
    Listener emit{emitVt,this},receive{receiveVt,this};

    static void __fastcall Receive(Listener* self,const void*,const int* payload) {
        self->actor->delivered.push_back(payload[0]);
    }
    void Add(int tick,int layer) {
        const int n=At<int>(ctrl,kEvents);
        CHECK(n>=0 && n<8);
        queue[n]={binding,tick,layer};
        Put(ctrl,kEvents,n+1);
    }
    // Two synthetic motion operations run through the stock interpreter. One key per crossed tick,
    // including both keys when a switch back to stock consumes two pending ticks.
    static void __fastcall Emit(Listener* self,int op) {
        auto& a=*self->actor;
        if(op==2) {
            if(a.append)a.Add(-1,0);
            return;
        }
        ++a.evals;
        const auto* layer=a.layers[op];
        const int tick=static_cast<int>(At<float>(layer,0xE8));
        Put(a.local,0,tick+10000*op);
        for(int i=static_cast<int>(At<float>(layer,0xEC));i<tick;++i)a.Add(i+1,op);
    }
    void Operation(unsigned offset,int arg) {
        Put(program,offset,1);
        Put(program,offset+4,8);
        Put(program,offset+8,33);
        Put(program,offset+16,arg);
    }
    void Init(unsigned index=0) {
        site=sites[index].rva;
        ctrl=obj+(index==7 ? 0x940 : 0x1170);
        Put(obj,kSelfCtrl,block);
        Put(block,edf::kCtrlUses,1);
        Put(other,edf::kCtrlUses,1);
        Put(ctrl,0x10,program);
        Put(ctrl,0x60,layers);
        Put(ctrl,0x70,2ull);
        Put(ctrl,0xC0,&destination);
        Put(ctrl,0xD0,1ull);
        Put(ctrl,0x100,queue);
        Put(ctrl,0x120,&emit);
        Put(binding,0,&receive);
        Put(binding,0x18,metadata);
        Put(metadata,0xC,0x10);
        Put(metadata,0x10,0x4F4753);
        Put(metadata,0x14,0x102);
        local[0x30]=1;
        Put(program,8,0x30);
        Put(program,0x2C,0xE0);
        Operation(0xE0,2);
        for(int i=0;i<2;++i) {
            auto* l=layers[i];
            Put(l,8,local);
            Put(l,0xE0,program);
            Put(l,0x100,1.0f);
            Put(l,0x104,i);
            Put(l,0x108,-1);
            const int start=0x30+i*0x24;
            const int code=0x80+i*0x30;
            Put(program,start+0x14,code-start);
            Operation(code,i);
        }
    }
    void Advance(float dt=1.0f) {
        reinterpret_cast<void(__fastcall*)(void*,float)>(image+0x116DFB0)(ctrl,dt);
    }
    void Site(int layer=0) {Target<EvalFn>(site)(ctrl,layer);}
    void Stock() {reinterpret_cast<EvalFn>(image+kStock)(ctrl,0);}
    float Pending() const {return At<float>(layers[0],0xF4);}
    int Pose() const {return At<int>(bone,0x30);}
};

using Fleet=std::array<Actor,8>;
void Setup(Fleet& fleet) {
    Reset();
    settings.enabled=settings.idleAnim=true;
    stepab::meter.held.store(0);
    for(unsigned i=0;i<fleet.size();++i)fleet[i].Init(i);
}
unsigned Early(unsigned limit=kMax) {
    idleslot::Open();
    const unsigned n=idleslot::count;
    for(unsigned i=0;i<n && i<limit;++i)idleslot::Run(i);
    idleslot::Close();
    return n;
}
void Comparison() {
    Fleet fleet;
    Setup(fleet);
    Actor stock;
    stock.Init();
    for(int n=1;n<=300;++n) {
        const int previous=stock.Pose();
        const auto events=stock.delivered;
        stock.Advance();
        stock.Stock();
        CHECK(stock.Pose()==n && stock.delivered.back()==n);
        CHECK(Early()==(n==1 ? 0u : 8u));
        for(auto& a:fleet) {
            a.Advance();
            a.Site();
            CHECK(a.Pose()==(n==1 ? 1 : previous));
            CHECK(a.delivered==(n==1 ? stock.delivered : events));
            CHECK(a.evals==static_cast<unsigned>(n));
        }
    }
    for(auto& a:fleet) {
        a.Advance(0);
        a.Site();
        CHECK(a.delivered==stock.delivered);
    }
    char text[160];
    Note(text,sizeof text);
    CHECK(!std::strcmp(text,"idle rows=2392 early=2392 used=2392 stock=16 stale=0"));
    Note(text,sizeof text);
    CHECK(!std::strcmp(text,"idle rows=0 early=0 used=0 stock=0 stale=0"));
}

void Truncate() {
    Fleet fleet;
    Setup(fleet);
    for(int n=1;n<=3;++n) {
        Early();
        for(auto& a:fleet) {
            a.append=n==3;
            a.Advance();
            if(a.append)CHECK(At<int>(a.ctrl,kEvents)==2);
            a.Site();
            if(a.append)CHECK(a.delivered==std::vector<int>({1,2}));
        }
    }
}

void Fallbacks() {
    Fleet fleet;
    Setup(fleet);
    CHECK(Early()==0);
    for(auto& a:fleet){a.Advance();a.Site();}
    fleet[1].obj[kDead]=1;
    Put(fleet[2].obj,kSelfCtrl,fleet[2].other);
    unsigned char seats[16*kSeatStride]{},human[0x500]{},control[16]{};
    Put(control,edf::kCtrlUses,1);
    human[kHumanPlayer]=1;
    Put(human,kHumanPad,control);
    Put(seats+15*kSeatStride,kSeatRider,human);
    Put(seats+15*kSeatStride,kSeatRiderCtrl,control);
    for(unsigned i:{3u,7u}) {
        Put(fleet[i].obj,kSeats,seats);
        Put(fleet[i].obj,kSeatCount,16ull);
    }
    idleslot::Open();
    CHECK(idleslot::count==5);
    Put(fleet[4].obj,kSelfCtrl,fleet[4].other);
    for(unsigned i=0;i<idleslot::count;++i)idleslot::Run(i);
    idleslot::Close();
    Put(fleet[5].obj,kSelfCtrl,fleet[5].other);
    for(unsigned i=0;i<fleet.size();++i) {
        auto& a=fleet[i];
        const bool evaluated=i==0 || i>=5;
        CHECK(a.evals==(evaluated ? 2u : 1u));
        a.Advance();
        a.Site(i==0 ? 1 : 0);
        CHECK(a.Pending()==(i>=6 ? 1.0f : 0.0f));
        CHECK(a.Pose()==(i==0 ? 10002 : i>=6 ? 1 : 2));
        CHECK(a.evals==(evaluated && i<6 ? 3u : 2u));
    }
    CHECK(stats.stale==1 && stats.stock==14 && stats.used==2);
}

void Rotation() {
    Fleet fleet;
    Setup(fleet);
    std::array<unsigned,8> ticks{};
    for(unsigned n=0;n<2000;++n) {
        const bool on=(n/37)%2==0;
        stepab::meter.held.store(on ? 0 : 4096);
        const bool missed=n%17==1;
        const unsigned picked=Early(n%17==0 ? 7u : 8u);
        CHECK(picked==(!n || !on ? 0u : missed ? 7u : 8u));
        for(unsigned i=0;i<fleet.size();++i) {
            auto& a=fleet[i];
            if(i==7 && n%17==0)continue;
            ++ticks[i];
            a.Advance();
            a.Site();
            CHECK(a.evals==ticks[i]);
            CHECK(a.delivered.size()+static_cast<unsigned>(a.Pending())==ticks[i]);
            CHECK(a.delivered.back()==a.Pose());
        }
    }
    settings.idleAnim=false;
    CHECK(!Early());
    for(unsigned i=0;i<fleet.size();++i) {
        auto& a=fleet[i];
        a.Advance(0);
        a.Site();
        CHECK(a.delivered.size()==ticks[i]);
        for(unsigned j=0;j<ticks[i];++j)CHECK(a.delivered[j]==static_cast<int>(j+1));
    }
}

void Capacity() {
    Table t;
    t.Begin();
    unsigned char keys[(kMax+1)*16]{};
    const auto key=[&](unsigned i){return keys+i*16;};
    const auto allow=[](const Row&){return true;};
    for(unsigned i=0;i<3;++i)CHECK(t.Note({keys,key(i)},key(i),0,true));
    CHECK(t.Note({keys,key(4)},keys,0,true));
    t.Begin();
    CHECK(t.Pick(allow)==0);
    for(unsigned i=4;i<kMax;++i)CHECK(t.Note({keys,key(i)},key(i),0,false));
    CHECK(!t.Note({keys,keys},key(3),0,false));
    t.Begin();
    CHECK(!t.Note({keys,keys},key(3),0,false));
    CHECK(t.Pick(allow)==kMax-4);
    t.Begin();
    CHECK(t.Note({keys,keys},key(3),0,false));
    CHECK(!t.Find({keys,keys},keys));
    for(unsigned i=4;i<kMax;++i)CHECK(t.Find({keys,key(i)},key(i)));
    t.Clear();
    CHECK(!t.Find({keys,keys},key(3)));
}

HANDLE signal=nullptr;
unsigned ran=0,begins=0,trigger=0,fault=0,mode=0;
unsigned Start() noexcept {++begins;ran=0;return 5;}
void Task(unsigned i) noexcept {
    mode=_mm_getcsr();
    _mm_setcsr(0x5F80);
    ran=i+1;
    if(ran==trigger)SetEvent(signal);
    if(ran==fault)RaiseException(0xE1234567,0,0,nullptr);
}

void WaitTests() {
    const auto sleep=Target<idleslot::SleepFn>(0xA0FC48);
    signal=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    waiting=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    CHECK(signal && waiting);
    idleslot::work={&Start,&Task};
    const unsigned old=_mm_getcsr();
    _mm_setcsr(0x1F80);
    idleslot::Open();
    CHECK(SetEvent(signal));
    CHECK(sleep(&signal)==WAIT_OBJECT_0 && ran==0);
    CHECK(WaitForSingleObject(signal,0)==WAIT_TIMEOUT);
    trigger=3;
    _mm_setcsr(0x3F80);
    CHECK(sleep(&signal)==WAIT_OBJECT_0 && ran==3);
    CHECK(_mm_getcsr()==0x3F80 && mode==0x1F80);
    CHECK(WaitForSingleObject(signal,0)==WAIT_TIMEOUT);
    trigger=0;
    const auto release=[] {
        WaitForSingleObject(waiting,INFINITE);
        SetEvent(signal);
    };
    const auto wait=[&] {
        std::thread other(release);
        const auto result=sleep(&signal);
        other.join();
        CHECK(result==WAIT_OBJECT_0);
    };
    idleslot::Open();
    wait();
    CHECK(ran==5);
    idleslot::Open();
    DWORD result=WAIT_FAILED;
    std::thread worker([&]{result=sleep(&signal);});
    release();
    worker.join();
    CHECK(result==WAIT_OBJECT_0 && ran==0);
    idleslot::Close();
    wait();
    CHECK(ran==0);
    idleslot::Open();
    fault=2;
    wait();
    CHECK(ran==2 && _mm_getcsr()==0x3F80);
    CHECK(std::strstr(message,"IDLESLOT FAULT item=1 code=E1234567 at="));
    const auto opened=begins;
    idleslot::Reset();
    idleslot::Open();
    wait();
    CHECK(begins==opened && ran==2);
    _mm_setcsr(old);
    CloseHandle(signal);
    CloseHandle(waiting);
}
}
int Run() {
    Hooks();
    std::puts("anim_ahead: native event truncation");
    Truncate();
    std::puts("anim_ahead: native 300 steps and fallbacks");
    Comparison();
    Fallbacks();
    std::puts("anim_ahead: 2000 steps with rotation");
    Rotation();
    Capacity();
    std::puts("anim_ahead: idle waits");
    WaitTests();
    std::printf("anim_ahead: %u assertions\n",checks);
    return 0;
}
}

int main(int argc,char** argv) {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    if(argc<2 || !argv[1][0] || GetFileAttributesA(argv[1])==INVALID_FILE_ATTRIBUTES)return 77;
    crew::image=reinterpret_cast<unsigned char*>(LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES));
    if(!crew::image)return 1;
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(crew::image);
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(crew::image+dos->e_lfanew);
    if(nt->FileHeader.TimeDateStamp!=0x678CCB46)return 77;
    return crew::animahead::Run();
}
