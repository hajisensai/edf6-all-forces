#include "../src/sound_async.cpp"
#include "../src/step_ab.cpp"

namespace {
constexpr unsigned soundIndex=static_cast<unsigned>(crew::stepab::Item::sound);
constexpr unsigned soundBit=1u<<soundIndex;
bool SoundReady() { return (crew::stepab::ready.load()&soundBit)!=0; }
void Check(bool ok,const char* what);
bool failThread=false;
HANDLE WINAPI CreateWorker(LPSECURITY_ATTRIBUTES attrs,SIZE_T stack,LPTHREAD_START_ROUTINE entry,void* context,
                           DWORD flags,DWORD* id) {
    Check(!SoundReady(),"not ready before creating the sound thread");
    return failThread ? nullptr : CreateThread(attrs,stack,entry,context,flags,id);
}
unsigned measuredWaits=0;
DWORD WINAPI WaitWorker(DWORD count,const HANDLE* handles,BOOL all,DWORD timeout) {
    if (crew::stepab::Measuring()) {
        Check(crew::stepab::meter.depth==1,"worker wait inside one Blocked scope");
        ++measuredWaits;
    }
    return WaitForMultipleObjects(count,handles,all,timeout);
}
}
#define CreateThread CreateWorker
#define WaitForMultipleObjects WaitWorker
#include "../src/sound_async_core.cpp"
#undef WaitForMultipleObjects
#undef CreateThread
#include "edf/host.h"
#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <limits>
#include <set>

namespace crew {
unsigned char* image=nullptr;
Config testConfig=[]{Config c{};c.soundAsync=1;return c;}();   // shipped off
unsigned configReads=0;
const Config& Cfg() noexcept { ++configReads; return testConfig; }
void Log(const char* format,...) noexcept {
    va_list args;
    va_start(args,format);
    std::vprintf(format,args);
    va_end(args);
    std::puts("");
}
}  // namespace crew

namespace {
using namespace crew;
using namespace crew::soundasync;
using Byte=unsigned char;
using I64=std::int64_t;
std::atomic<unsigned> checks{0};
std::atomic<int> step{-1};

void Check(bool ok,const char* what) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr,"FAIL step=%d: %s checks=%u failures=1\n",step.load(),what,checks.load());
        std::_Exit(1);
    }
}

bool RuntimeImports(HMODULE module) {
    auto* base=reinterpret_cast<unsigned char*>(module);
    const auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
    const auto& dir=nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for(auto d=reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base+dir.VirtualAddress);d->Name;++d) {
        const char* dll=reinterpret_cast<const char*>(base+d->Name);
        if(_strnicmp(dll,"VCRUNTIME",9) && _strnicmp(dll,"api-ms-win-crt-",15))continue;
        HMODULE runtime=LoadLibraryA(dll);
        if(!runtime)return false;
        auto names=reinterpret_cast<const IMAGE_THUNK_DATA64*>(base+d->OriginalFirstThunk);
        auto slots=reinterpret_cast<std::uint64_t*>(base+d->FirstThunk);
        for(;names->u1.AddressOfData;++names,++slots) {
            if(IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal))continue;
            auto name=reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base+names->u1.AddressOfData);
            FARPROC proc=GetProcAddress(runtime,reinterpret_cast<const char*>(name->Name));
            if(!proc)continue;
            DWORD old=0;
            if(!VirtualProtect(slots,8,PAGE_READWRITE,&old))return false;
            *slots=reinterpret_cast<std::uint64_t>(proc);
            VirtualProtect(slots,8,old,&old);
        }
    }
    return true;
}

void Write(unsigned rva,const void* bytes,std::size_t size) {
    DWORD old=0;
    auto p=image+rva;
    Check(VirtualProtect(p,size,PAGE_EXECUTE_READWRITE,&old)!=0,"private copy writable");
    std::memcpy(p,bytes,size);
    Check(VirtualProtect(p,size,old,&old)!=0,"restore protection");
    Check(FlushInstructionCache(GetCurrentProcess(),p,size)!=0,"flush code");
}

template<class F> void Replace(unsigned rva,F fn) {
    Byte code[]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    Put(code,2,fn);
    Write(rva,code,sizeof code);
}

using Bytes=std::vector<Byte>;
Bytes Targets() {
    Bytes result;
    for (auto site:kSites) result.insert(result.end(),image+site.at,image+site.at+5);
    for (auto entry:kEntries) result.insert(result.end(),image+entry.at,image+entry.at+5);
    return result;
}

Bytes Protected() {
    Bytes result;
    for (unsigned at:{0x7A8A20,0x7A8CD0,0x7AF4BC,0x7AF4E6,0x705950,0x7ACEE0,0x7ACF98,0x7AEE60,0x7AD8B6}) {
        const int n=at==0x7A8A20 || at==0x7A8CD0 ? 12 : at==0x7AF4BC || at==0x7AF4E6 || at==0x705950 ? 7 : 5;
        result.insert(result.end(),image+at,image+at+n);
    }
    return result;
}

void Rejected() {
    const auto original=Targets();
    Put<void*>(image,kSystem,image);
    Check(!InstallSoundAsync() && Targets()==original,"late install leaves every target intact");
    Put<void*>(image,kSystem,nullptr);
    static_assert(std::size(kSites)==48);
    constexpr auto at=kSites[std::size(kSites)-1].at+1;
    const auto saved=At<std::int32_t>(image,at);
    const auto other=saved+1;
    Write(at,&other,sizeof other);
    const auto modified=Targets();
    Check(!InstallSoundAsync() && Targets()==modified,"wrong last destination leaves all targets intact");
    Write(at,&saved,sizeof saved);
    Check(!armed && !opened && !engine && Targets()==original,"no partial state");
}

struct Handle { void* ctrl; void* instance; };
struct Params {
    unsigned cue;
    float volume=1,pitch=1;
    int pad=0;
    I64 startMs=0;
    int priority=-1,mode=2;
};
struct Position {
    float x,y,z,w=1,inner=1,ref=10,cull=8;
    Byte first=0;
};
struct Music { Byte pad[0x20]; Handle current; Byte tail[0x10]; };
static_assert(sizeof(Music)==0x40 && offsetof(Params,startMs)==0x10 && offsetof(Position,first)==0x1C);

struct Fixture {
    alignas(16) Byte system[0x200],players[3][0x200],objects[3][16],listeners[8][0x50];
    alignas(16) Byte camera[0x400],packages[3][0x60],resources[3][16],waves[0x200];
    struct Control { void* vtable; int use,weak; } control;
    struct Listener { void* obj; Control* ctrl; } listener,empty;
    Music music;
    Handle handles[64];

    void Init() {
        std::memset(this,0,sizeof *this);
        for (int i=0;i<3;++i) {
            Put<void*>(system,0x28+i*8,players[i]);
            Put<void*>(players[i],0x140,objects[i]);
            packages[i][8]=1;
            Put<void*>(packages[i],i==1 ? 0x20 : 0x10,resources[i]);
        }
        for (int offset:{0x40,0xA8}) {
            auto node=Native<void*(*)(std::size_t)>(0x12D85B0)(0x20);
            Put(node,0,node);
            Put(node,8,node);
            Put(system,offset,node);
        }
        Put<void*>(system,0x58,listeners);
        Put<std::size_t>(system,0x60,8);
        Put(system,0xB8,-1);
        Put(system,8,-1);
        Put(system,0xF0,1.0f);
        Put<void*>(image,kSystem,system);
        for (int i=0;i<4;++i) Put(camera,0x220+i*20,1.0f);
        control={nullptr,100,100};
        listener={camera,&control};
        Put<void*>(packages[1],0x28,waves);
        Put(waves,0x10,0x20);
        for (int i=0;i<200;++i) Put(waves,0x20+2*i,static_cast<std::uint16_t>(i+500));
        Put(packages[1],0x40,3);
        Put(packages[1],0x44,5);
        Put(packages[1],0x48,2);
        Put(packages[2],0,2);
    }
    std::size_t Size() const { return At<std::size_t>(system,0x48); }
    std::uint32_t NewCategory(const Handle& h) const {
        const auto head=At<void*>(system,0x40);
        const auto node=At<void*>(head,0);
        Check(node!=head && h.instance && At<void*>(node,0x18)==h.instance,"new instance at list front");
        return At<std::uint32_t>(h.instance,0x20);
    }
    bool Contains(void* instance) const {
        auto head=At<void*>(system,0x40);
        auto node=At<void*>(head,0);
        for (std::size_t i=0;i<Size();++i) {
            Check(node!=head,"instance list not shorter than its size");
            if (At<void*>(node,0x18)==instance) return true;
            node=At<void*>(node,0);
        }
        Check(node==head,"instance list not longer than its size");
        return false;
    }
    void Free() {
        const auto head=At<void*>(system,0x40);
        Check(!Size() && At<void*>(head,0)==head && At<void*>(head,8)==head,"empty instance list");
        for (int offset:{0x40,0xA8}) Native<void(*)(void*,std::size_t)>(0x12D85EC)(At<void*>(system,offset),0x20);
        Put<void*>(image,kSystem,nullptr);
    }
} f{};

int Player(void* p) {
    for (int i=0;i<3;++i) if (p==f.players[i] || p==f.objects[i]) return i;
    Check(false,"unknown player");
    return -1;
}
int Bank(void* p) {
    for (int i=0;i<3;++i) if (p==f.resources[i]) return i;
    Check(false,"unknown bank");
    return -1;
}

struct Row {
    unsigned rva;
    int player=-1;
    I64 a=0,b=0,c=0;
    bool operator==(const Row& r) const {
        return rva==r.rva && player==r.player && a==r.a && b==r.b && c==r.c;
    }
};
using Rows=std::vector<Row>;
struct Trace { Rows playback,sync,time; };
const auto mainThread=GetCurrentThreadId();
DWORD worker=0;
std::mutex mutex;
using Lock=std::lock_guard<std::mutex>;
HANDLE entered=nullptr,resume=nullptr;
struct Recorder {
    Trace trace;
    std::set<unsigned> ended;
    unsigned next=1000,failed=0;
    unsigned cueQueries=0,statusQueries=0,statusLocks=0,statusUnlocks=0;
    DWORD lockOwner=0;
    int categoryMod=7,failCue=-1;
    bool async=false,fail=false,block=false,destroyed=false;
    std::size_t total=0;
    bool LiveId(unsigned id) const { return id>=1000 && id<next && !ended.count(id); }
    void Thread(bool playback) {
        ++total;
        const auto tid=GetCurrentThreadId();
        if (async && playback && !(tid==mainThread && engine->Inline())) {
            if (!worker) worker=tid;
            Check(!destroyed && tid==worker && tid!=mainThread,"all playback calls on the same sound thread before destruction");
        } else Check(tid==mainThread,"caller thread");
    }
    void Play(Row r) {
        Thread(true);
        trace.playback.push_back(r);
    }
    void Sync(Row r) {
        Thread(false);
        trace.sync.push_back(r);
    }
} rec;

void Begin(bool async) {
    f.Init();
    Lock lock(mutex);
    rec=Recorder{};
    rec.async=async;
}
void Record(Row row) {
    Lock lock(mutex);
    rec.Play(row);
}
unsigned Bits(float v) { return At<unsigned>(&v,0); }
template<unsigned R> void __fastcall Simple(void* p) { Record({R,Player(p)}); }
template<unsigned R> void __fastcall Integer(void* p,int v) { Record({R,Player(p),v}); }
template<unsigned R> void __fastcall Bus(void* p,int i,float v) { Record({R,Player(p),i,Bits(v)}); }
template<unsigned R> void __fastcall Source(void* p,void* bank,int i) { Record({R,Player(p),Bank(bank),i}); }
void __fastcall Pitch(void* p,float v) { Record({0xFE7884,Player(p),Bits(v)}); }
void __fastcall Parameter(void* p,int i,float v) { Record({0x102151C,Player(p),i,Bits(v)}); }
void __fastcall Send(void* p,int c,int s,float v) { Record({0xFE7C6C,Player(p),c,s,Bits(v)}); }
void __fastcall StartTime(void* p,I64 ms) { Record({0xFE7DFC,Player(p),ms}); }
void __fastcall Update(void* p,unsigned id) { Record({0xFE8C44,Player(p),id}); }
void __fastcall Pause(unsigned id,int paused) { Record({0xFE2964,-1,id,paused}); }
void __fastcall Category(unsigned id,float volume) { Record({0x1005A3C,-1,id,Bits(volume)}); }
template<unsigned R> void __fastcall Stop(unsigned id) {
    Lock lock(mutex);
    rec.Play({R,-1,id});
    rec.ended.insert(id);
}

unsigned __fastcall Start(void* p) {
    bool block;
    unsigned id;
    {
        Lock lock(mutex);
        id=rec.fail ? kNoPlayback : rec.next++;
        if (rec.fail) ++rec.failed;
        rec.fail=false;
        block=rec.block;
        rec.block=false;
        rec.Play({0xFE81AC,Player(p),id});
    }
    if (block) {
        Check(SetEvent(entered)!=0,"signal blocked start");
        Check(WaitForSingleObject(resume,INFINITE)==WAIT_OBJECT_0,"release blocked start");
    }
    return id;
}
void __fastcall PollLock() {
    Lock lock(mutex);
    rec.Thread(true);
    Check(!rec.lockOwner,"no nested CRI status lock");
    rec.lockOwner=GetCurrentThreadId();
    ++rec.statusLocks;
}
void __fastcall PollUnlock() {
    Lock lock(mutex);
    rec.Thread(true);
    Check(rec.lockOwner==GetCurrentThreadId(),"matching CRI status unlock");
    rec.lockOwner=0;
    ++rec.statusUnlocks;
}
int __fastcall Status(unsigned id) {
    Lock lock(mutex);
    rec.Thread(true);
    if (rec.async) {
        Check(rec.lockOwner==GetCurrentThreadId(),"real status inside CRI lock");
        ++rec.statusQueries;
    }
    return rec.LiveId(id) ? 2 : 3;
}
I64 __fastcall Time(unsigned id) {
    Lock lock(mutex);
    rec.Thread(false);
    if (!rec.LiveId(id)) return -1;
    const I64 ms=(id%977)*10+10;
    rec.trace.time.push_back({0xFE257C,-1,id,ms});
    return ms;
}
int __fastcall CueInfo(void* bank,int i,void* out) {
    Lock lock(mutex);
    rec.Thread(false);
    Check(Bank(bank)!=1,"cue lookup on an ACB");
    ++rec.cueQueries;
    Put(out,0x20,static_cast<std::uint16_t>(i%rec.categoryMod));
    return i!=rec.failCue;
}
void __fastcall WaveInfo(void* bank,int i,int* a,int* b) {
    Lock lock(mutex);
    rec.Sync({0xFECDE0,-1,Bank(bank),i});
    *a=*b=0;
}
void __fastcall SyncFrame() {
    Lock lock(mutex);
    rec.Sync({0xFF5034});
}
void* __fastcall Listener(void*,int i) {
    Lock lock(mutex);
    rec.Thread(false);
    if (rec.async) Check(engine->Inline()==(!testConfig.soundAsync || !stepab::On(stepab::Item::sound)),
                         "mode selected before native frame");
    return i==0 ? &f.listener : &f.empty;
}
void Boundary(Row row) {
    Lock lock(mutex);
    rec.Thread(false);
    if (row.rva==0xFE4384) rec.destroyed=true;
    rec.trace.playback.push_back(row);
}
template<unsigned R> void __fastcall ReleaseBank(void* p) { Boundary({R,-1,Bank(p)}); }
template<unsigned R> void __fastcall Lifecycle() { Boundary({R}); }
void __fastcall Destroy(void* p) { Boundary({0xFE4384,Player(p)}); }
int __fastcall Dump(unsigned id,void*) { Boundary({0xFE243C,-1,id}); return 0; }
void __fastcall Mixer(int i,const char*,float v) { Boundary({0xFFA8F0,-1,i,Bits(v)}); }

void GuardedRecorders() {
    Replace(0xFE24DC,Status);
    Replace(0x102151C,Parameter);
}

void Recorders() {
    Replace(0xFE5A84,Simple<0xFE5A84>);
    Replace(0xFE8BB8,Simple<0xFE8BB8>);
    Replace(0xFE7F9C,Integer<0xFE7F9C>);
    Replace(0xFE7784,Integer<0xFE7784>);
    Replace(0xFE6388,Integer<0xFE6388>);
    Replace(0xFE7FC8,Integer<0xFE7FC8>);
    Replace(0xFE7F74,Integer<0xFE7F74>);
    Replace(0xFE7354,Integer<0xFE7354>);
    Replace(0xFE75F4,Integer<0xFE75F4>);
    Replace(0xFE7B50,Integer<0xFE7B50>);
    Replace(0xFE60E0,Bus<0xFE60E0>);
    Replace(0xFE6234,Bus<0xFE6234>);
    Replace(0xFE693C,Source<0xFE693C>);
    Replace(0xFE8030,Source<0xFE8030>);
    Replace(0xFE35AC,Stop<0xFE35AC>);
    Replace(0xFE36AC,Stop<0xFE36AC>);
    Replace(0xFF024C,ReleaseBank<0xFF024C>);
    Replace(0xFED32C,ReleaseBank<0xFED32C>);
    Replace(0x7AF300,Lifecycle<0x7AF300>);
    Replace(0x7AEA00,Lifecycle<0x7AEA00>);
    Replace(0x7AEF60,Lifecycle<0x7AEF60>);
    Replace(0x1007394,Lifecycle<0x1007394>);
    Replace(0xFF7858,Lifecycle<0xFF7858>);
    Replace(0x1002220,Lifecycle<0x1002220>);
    Replace(0xFF31D8,Lifecycle<0xFF31D8>);
    Replace(0x100B9CC,Lifecycle<0x100B9CC>);
    Replace(0xFE7884,Pitch);
    Replace(0xFE7C6C,Send);
    Replace(0xFE7DFC,StartTime);
    Replace(0xFE81AC,Start);
    Replace(0xFE8C44,Update);
    Replace(0xFE2964,Pause);
    Replace(0x1005A3C,Category);
    Replace(0xFF5908,PollLock);
    Replace(0xFF5D1C,PollUnlock);
    Replace(0xFE24B8,Status);
    Replace(0xFE257C,Time);
    Replace(0xFEE4A4,CueInfo);
    Replace(0xFECDE0,WaveInfo);
    Replace(0xFE243C,Dump);
    Replace(0xFFA8F0,Mixer);
    Replace(0xFF5034,SyncFrame);
    Replace(0x1195BE0,Listener);
    Replace(0xFE4384,Destroy);
    GuardedRecorders();
}

bool Playing(Handle& h) { return Native<bool(*)(Handle*)>(0x7A8A20)(&h); }
void Release(Handle& h) { Native<void(*)(Handle*)>(0x7A8730)(&h); }
void Fade(Handle& h,int frames) { Native<void(*)(Handle*,int)>(0x7A8CD0)(&h,frames); }
bool Play(int bank,Handle& h,Params& p,Position* pos=nullptr) {
    if (pos) return Native<bool(*)(void*,Handle*,Params*,Position*,void*)>(0x7ABE30)(f.packages[bank],&h,&p,pos,nullptr);
    return Native<bool(*)(void*,Handle*,Params*,void*)>(0x7ABBF0)(f.packages[bank],&h,&p,nullptr);
}
void Frame(bool async) {
    constexpr float dt=1.0f/60;
    if (async) {
        FrameHook(f.system,dt);
        engine->Drain();
    } else Native<void(*)(void*,float)>(0x7AF3E0)(f.system,dt);
}
void Finish(bool async) {
    {
        Lock lock(mutex);
        for (unsigned i=1000;i<rec.next;++i) rec.ended.insert(i);
    }
    if (async) {
        engine->Tick();
        engine->Drain();
    }
    Frame(async);
    for (auto& h:f.handles) Release(h);
    Release(f.music.current);
    if (async) engine->Drain();
    f.Free();
    Lock lock(mutex);
    rec.ended.clear();
    rec.next=1000;
}

struct Random {
    unsigned value;
    unsigned Pick(unsigned limit) {
        value=value*1664525u+1013904223u;
        return (value>>8)%limit;
    }
};
struct State {
    std::array<bool,64> playing{};
    std::size_t before=0,after=0;
    bool result=false,failed=false;
};
struct Run {
    Trace trace;
    std::vector<State> states;
    std::vector<std::uint32_t> categories;
    std::set<std::pair<int,unsigned>> cues;
    unsigned cueQueries=0;
    unsigned failures=0,resumed=0;
};

void EndOne(unsigned choice,bool async) {
    {
        Lock lock(mutex);
        std::vector<unsigned> live;
        for (unsigned id=1000;id<rec.next;++id) if (rec.LiveId(id)) live.push_back(id);
        if (live.empty()) return;
        rec.ended.insert(live[choice%live.size()]);
    }
    if (async) {
        engine->Tick();
        engine->Drain();
    }
}

void Compare(const Rows& original,const Rows& actual,const char* stream) {
    for (std::size_t i=0;i<original.size() || i<actual.size();++i) {
        const Row a=i<original.size() ? original[i] : Row{};
        const Row b=i<actual.size() ? actual[i] : Row{};
        if (!(a==b)) {
            std::fprintf(stderr,"%s first difference row %zu: stock=(%X,%d,%lld,%lld,%lld) async=(%X,%d,%lld,%lld,%lld)\n",
                         stream,i+1,a.rva,a.player,a.a,a.b,a.c,b.rva,b.player,b.a,b.b,b.c);
        }
        Check(a==b,"ordered CRI row");
    }
}

void Compare(const Run& original,const Run& actual) {
    Compare(original.trace.playback,actual.trace.playback,"playback");
    Compare(original.trace.sync,actual.trace.sync,"sync");
    Compare(original.trace.time,actual.trace.time,"time");
    Check(original.failures==actual.failures,"same failures");
    if (!original.failures) {
        Check(!original.categories.empty() && original.categories.size()==actual.categories.size(),"same cue count");
        for (std::size_t i=0;i<original.categories.size();++i)
            Check(original.categories[i]==actual.categories[i],"same instance category");
    }
    Check(actual.cueQueries>0 && actual.cueQueries<=original.cueQueries,"bounded cue queries");
    Check(actual.cueQueries>=actual.cues.size(),"cold lookup for every distinct bank and cue");
    Check(original.resumed==actual.resumed,"same nonzero music offsets");
    Check(original.states.size()==actual.states.size(),"same step count");
    for (std::size_t i=0;i<actual.states.size();++i) {
        step=static_cast<int>(i);
        const auto& a=original.states[i];
        const auto& b=actual.states[i];
        Check(a.failed==b.failed,"same failure step");
        Check(b.failed ? !a.result && b.result : a.result==b.result,"only failed starts return differently");
        Check(b.before==a.before+(b.failed ? 1u : 0u),"one extra failed instance before frame");
        Check(a.after==b.after,"same instance count after frame");
        for (int h=0;h<64;++h) Check(a.playing[h]==b.playing[h],"same handle state");
    }
}

Run Scenario(unsigned seed,bool inject,bool async,bool switching=false) {
    Begin(async);
    Run run;
    Random rng{seed};
    const auto prior=async ? engine->Read().startFailed : 0;
    std::array<unsigned,64> issued{};
    for (step=0;step<1500;++step) {
        Put(f.system,0xBC,step/500);
        State state;
        void* failedInstance=nullptr;
        const auto action=rng.Pick(100);
        const auto slot=rng.Pick(64);
        auto& h=f.handles[slot];
        Position pos{float(rng.Pick(40)+1),3,float(rng.Pick(15))};
        pos.first=static_cast<Byte>(rng.Pick(2));
        if (!rng.Pick(10)) pos.x=1000;
        const float volume=float(rng.Pick(100)+1)/100;
        const float pitch=float(rng.Pick(150)+50)/100;
        if (action<35 || action>=90) {
            const bool music=action>=90;
            const int bank=music ? 0 : static_cast<int>(rng.Pick(3));
            Params p{rng.Pick(200)+(bank==1 ? 0x10000u : 0u),volume,pitch};
            auto& target=music ? f.music.current : h;
            if (music) {
                const float sec=Native<float(*)(Music*)>(0x7B16C0)(&f.music);
                p.startMs=sec>=0 && sec<=3600 ? static_cast<I64>(sec*1000.0f) : 0;
                Fade(target,60);
            } else {
                p.mode=static_cast<int>(rng.Pick(3));
                p.priority=static_cast<int>(rng.Pick(10))-1;
            }
            std::size_t begin;
            unsigned next;
            {
                Lock lock(mutex);
                begin=rec.trace.playback.size();
                next=rec.next;
                rec.fail=inject && rng.Pick(100)<5;
            }
            state.result=Play(bank,target,p,action<18 ? &pos : nullptr);
            if (state.result && bank!=1) {
                run.categories.push_back(f.NewCategory(target));
                run.cues.emplace(bank,p.cue);
            }
            if (async) engine->Drain();
            {
                Lock lock(mutex);
                rec.fail=false;
                if (!music) issued[slot]=rec.next!=next ? next : 0;
                state.failed=rec.failed!=run.failures;
                if (state.failed) ++run.failures;
                if (music && p.startMs>0) {
                    ++run.resumed;
                    const auto& rows=rec.trace.playback;
                    bool offset=false,started=false;
                    for (auto i=begin;i<rows.size();++i) {
                        if (rows[i].rva==0xFE7DFC) offset=rows[i].a==p.startMs;
                        if (rows[i].rva==0xFE81AC) { started=offset; break; }
                    }
                    Check(started,"music starts at the first time query's offset");
                }
            }
            if (state.failed && async) {
                failedInstance=target.instance;
                Check(failedInstance && !Playing(target),"failed token silent at drain");
                Check(f.Contains(failedInstance),"failed instance still linked before frame");
            }
        } else if (action<43) Fade(h,rng.Pick(2) ? 10 : 0);
        else if (action<50) Release(h);
        else if (action<58) {
            // Choose a live id from the recorder, independently of the game's optimistic start result.
            unsigned index=slot;
            {
                Lock lock(mutex);
                for (unsigned n=0;n<64 && !rec.LiveId(issued[index]);++n) index=(index+1)%64;
            }
            Native<void(*)(Handle*,bool)>(0x7A8AD0)(&f.handles[index],rng.Pick(2)!=0);
        } else if (action<65) Native<void(*)(Handle*,Position*)>(0x7A8C20)(&h,&pos);
        else if (action<72) Native<void(*)(Handle*,float)>(0x7A8BF0)(&h,pitch);
        else if (action<79) Native<void(*)(Handle*,float)>(0x7A8C70)(&h,volume);
        else if (action<84) Native<void(*)(void*,unsigned,float)>(0x7AED10)(f.system,rng.Pick(8),volume);
        else EndOne(rng.Pick(100000),async);
        for (int i=0;i<64;++i) state.playing[i]=Playing(f.handles[i]);
        state.before=f.Size();
        if (switching && (step==450 || step==1050)) {
            Check(state.before>0,"switch with live native instances");
            testConfig.soundAsync=step==450 ? 0 : 1;
        }
        Frame(async);
        if (switching) Check(engine->Inline()==(step>=450 && step<1050),"native frame follows live config");
        state.after=f.Size();
        if (failedInstance) Check(!f.Contains(failedInstance),"this frame unlinked the failed instance");
        run.states.push_back(state);
    }
    Finish(async);
    Check(inject ? run.failures>0 : run.failures==0,"failure injection exercised");
    if (!inject) Check(run.resumed>=50,"at least fifty nonzero music restarts");
    if (async) Check(engine->Read().startFailed-prior==run.failures,"every failed start accounted for");
    Lock lock(mutex);
    run.trace=std::move(rec.trace);
    run.cueQueries=rec.cueQueries;
    std::printf("%s seed=%u steps=%zu playback=%zu sync=%zu time=%zu resumed=%u failedStarts=%u categories=%zu distinct=%zu queries=%u\n",
                switching ? "switch" : async ? "async" : "stock",seed,run.states.size(),run.trace.playback.size(),
                run.trace.sync.size(),run.trace.time.size(),run.resumed,run.failures,
                run.categories.size(),run.cues.size(),run.cueQueries);
    return run;
}

void RepeatedCues(bool async) {
    Begin(async);
    // The random scenarios only use cue numbers below 200 on ACBs.
    const auto round=[] {
        for (unsigned i=0;i<16;++i) {
            Params p{200+i};
            Check(Play(0,f.handles[i],p),"repeated cue start");
        }
    };
    const auto before=rec.cueQueries;
    round();
    const auto warm=rec.cueQueries;
    Check(warm-before==16,"sixteen cold cue queries");
    for (int i=0;i<20;++i) round();
    Check(rec.cueQueries-warm==(async ? 0u : 16u*20),"only stock repeats the cue queries");
    std::printf("%s repeated cues cold=%u repeats=%u\n",async ? "async" : "stock",warm-before,rec.cueQueries-warm);
    // Finish marks only the playback IDs already issued by the recorder as ended.
    if (async) engine->Drain();
    Finish(async);
}

void CueLookups() {
    Begin(true);
    Params p{216};
    const auto before=rec.cueQueries;
    for (int i=0;i<2;++i) {
        Check(Play(0,f.handles[i],p),"same cue start");
        Check(f.NewCategory(f.handles[i])==p.cue%7,"same category on both instances");
    }
    Check(rec.cueQueries-before<=1,"consecutive starts reuse the category");
    p.cue=217;
    rec.failCue=217;
    const auto warm=rec.cueQueries;
    for (int i=2;i<4;++i) Check(Play(0,f.handles[i],p),"start despite failed cue query");
    Check(rec.cueQueries-warm==2,"failed cue queries are never cached");
    engine->Drain();
    Finish(true);
}

void SwitchCues() {
    Begin(true);
    Params p{218};
    Check(Play(0,f.handles[0],p) && rec.cueQueries==1,"seed threaded cache");
    testConfig.soundAsync=0;
    Frame(true);
    Check(engine->Inline(),"frame parked the sound worker");
    const auto locks=rec.statusLocks,queries=rec.statusQueries,unlocks=rec.statusUnlocks;
    Check(Playing(f.handles[0]),"carried token resolves to a live CRI id");
    const auto instance=f.handles[0].instance;
    const auto token=At<std::uint32_t>(instance,0x10);
    Check(engine->Playing(token) && engine->Real(token)==1000,"carried instance owns the first playback");
    rec.ended.insert(1000);
    Check(!Playing(f.handles[0]),"inline sees natural end before tick");
    Check(!engine->Playing(token),"inline publishes natural end before switching back");
    Check(StatusHook(kNoPlayback)==3 && rec.statusQueries==queries+2 &&
          rec.statusLocks==locks+2 && rec.statusUnlocks==unlocks+2,"one lock pair per real status only");
    rec.categoryMod=5;
    for (int i=1;i<=8;++i) {
        Check(Play(0,f.handles[i],p),"inline repeated cue");
        Check(f.NewCategory(f.handles[i])==p.cue%5 && rec.cueQueries==1u+i,"inline always queries the bank");
    }
    Params cold{219};
    Check(Play(0,f.handles[9],cold) && rec.cueQueries==10,"inline cold cue");
    rec.categoryMod=7;
    Check(f.Contains(instance),"ended instance awaits native cleanup");
    const auto drains=engine->Read().drains;
    testConfig.soundAsync=1;
    FrameHook(f.system,1.0f/60);
    Check(!engine->Inline(),"frame resumed the sound worker");
    Check(!f.Contains(instance) && engine->Read().drains==drains,
          "first threaded native update removes the ended instance without a drain");
    Check(Play(0,f.handles[10],p) && rec.cueQueries==10 && f.NewCategory(f.handles[10])==p.cue%7,
          "old cache entry survived inline unchanged");
    Check(Play(0,f.handles[11],cold) && rec.cueQueries==11 && f.NewCategory(f.handles[11])==cold.cue%7,
          "inline did not populate a cold cache entry");
    engine->Drain();
    Finish(true);
}

void Rotation() {
    Begin(true);
    Check(SoundReady() && stepab::switches[soundIndex].number==&Config::soundAsync,"running worker registered");
    auto& meter=stepab::meter;
    LARGE_INTEGER hz;
    QueryPerformanceFrequency(&hz);
    meter.scale={static_cast<double>(hz.QuadPart)/1000,3000000.0};
    testConfig.stepAb=soundBit;
    constexpr unsigned settle=stepab::kKinds[soundIndex].settle;
    constexpr unsigned half=settle+stepab::kCountedSteps;
    alignas(16) Byte world[gameframe::kSystemRunTime+4]{};
    Put(world,0,image+gameframe::kSystemVtable);
    Put<void*>(world,gameframe::kSystemScene,f.system);
    Put<void*>(image,gameframe::kSystem,world);
    for (unsigned i=0;i<=2*half;++i) {
        Put(world,gameframe::kSystemStep,i+1);
        stepab::Begin(i,1000);
        stepab::Mark(stepab::Window::physics);
        stepab::End();
        const bool counted=i%half>=settle;
        const auto before=meter.frames,reads=configReads;
        { const stepab::FrameWork volume(false); }
        Frame(true);
        Check(engine->Inline()==(i/half!=1),"mode switched in first settling step");
        Check(configReads==reads+1 && meter.frames==before+counted && !stepab::Measuring(),"one sound frame");
        Frame(true);
        Check(configReads==reads+1 && meter.frames==before+2*counted,"render-only frame counted without a second selection");
    }
    stepab::Reset();
    testConfig.stepAb=0;
    Put<void*>(image,gameframe::kSystem,nullptr);
    Finish(true);
}

void Blocked(bool park) {
    Begin(true);
    entered=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    resume=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    Check(entered && resume,"start gates");
    {
        Lock lock(mutex);
        rec.block=true;
    }
    Handle handles[1000]{};
    Params p{1};
    for (auto& h:handles) Check(Play(0,h,p),"start while worker blocked");
    Check(WaitForSingleObject(entered,INFINITE)==WAIT_OBJECT_0,"worker inside CRI start");
    for (auto& h:handles) Check(Playing(h),"pending start query completed");
    auto& meter=stepab::meter;
    meter.framing=true;
    measuredWaits=0;
    {
        const stepab::FrameWork frame(true);
        const auto start=stepab::Ticks();
        Check(SetEvent(resume)!=0,"resume sound thread");
        if (park) engine->SetInline(true);
        else engine->Drain();
        const auto ms=meter.scale.Wall(stepab::Ticks()-start);
        std::printf("1000 queued starts: %s %.4f ms, settle=%u steps\n",park ? "SetInline" : "Drain",ms,
                    stepab::kKinds[soundIndex].settle);
        Check(measuredWaits==1 && !meter.depth && engine->Inline()==park,"single measured wait, handoff complete");
    }
    meter.framing=false;
    if (park) engine->SetInline(false);
    CloseHandle(entered);
    CloseHandle(resume);
    Finish(true);
    for (auto& h:handles) Release(h);
}

Rows vrExpected;
void __fastcall VRVolume(void* player,float value) {
    vrExpected.push_back({0x102151C,Player(player),0,Bits(value*0.5f)});
    Native<void(*)(void*,float)>(0xFE8008)(player,value*0.5f);
}
// Let the actual game choose the nearest listener and transform the
// emitter. The recorder stops the raw NaN before CRI can consume it.
void SpatialInputs(bool guarded,bool async) {
    Begin(async);
    const auto parameter=Native<void(*)(void*,float)>(0xFE765C);
    const auto interior=Native<void(*)(void*,float)>(0xFE7688);
    const auto spatial=Native<void(*)(void*,void*,const Position*,float)>(0x7ACD20);
    auto* const player=f.players[0];
    Put(f.system,0x68,std::size_t{1});
    for (unsigned i=0;i<4;++i) Put(f.listeners[0],0x10+20*i,1.f);
    const auto drain=[&]() {
        if (async) engine->Drain();
        Rows result;
        Lock lock(mutex);
        result.swap(rec.trace.playback);
        return result;
    };
    const float nan=std::numeric_limits<float>::quiet_NaN(),inf=std::numeric_limits<float>::infinity();
    constexpr float gain=0.75f;
    Position src{3,0,4};
    spatial(f.system,player,&src,gain);
    const auto valid=drain();
    Check(valid.size()==3 && valid[0]==Row{0x102151C,0,0,Bits(gain)} &&
          valid[1]==Row{0x102151C,0,6,Bits(1.f)} && valid[2].a==5,
          "normal volume, interior and angle");
    static Rows baseline;
    if (!guarded) baseline=valid;
    else Compare(baseline,valid,"identical 3D input");

    Position invalid{nan,0,4};
    spatial(f.system,player,&invalid,gain);
    Compare(Rows{{0x102151C,0,5,0},{0x102151C,0,6,0},{0x102151C,0,0,0}},drain(),
            "non-finite emitter is not selected by the stock nearest-listener test");

    Put(f.listeners[0],0x10,nan);
    spatial(f.system,player,&src,gain);
    const auto bad=drain();
    if (!guarded) {
        Check(bad.size()==3 && bad[2].a==5 && (unsigned(bad[2].b)&0x7FFFFFFFu)>0x7F800000u,
              "non-finite listener transform reaches the original angle setter");
    } else {
        Check(bad.size()==4 && bad[0]==valid[0] && bad[1]==valid[1] &&
              bad[2]==Row{0x102151C,0,6,0} && bad[3]==Row{0x102151C,0,5,0},
              "no direction for invalid transform, valid gain preserved");
        for (float value:{nan,inf,-inf}) {
            parameter(player,value);
            Compare(Rows{{0x102151C,0,6,0},{0x102151C,0,5,0}},drain(),"invalid direction");
            interior(player,value);
            Compare(Rows{{0x102151C,0,6,0}},drain(),"invalid pan radius");
        }
        for (float value:{-180.f,-90.5f,-0.f,0.f,45.375f,180.f}) {
            parameter(player,value);
            Compare(Rows{{0x102151C,0,5,Bits(value)}},drain(),"finite angle forwarded unchanged");
        }
        // Exercise the original mode-0 wrap and stereo gain matrix on the
        // resolved, finite values only. Never run the unguarded bad case.
        alignas(16) Byte matrix[0x108]{},pan[0x30]{};
        Put(matrix,0,1);Put(matrix,4,2);
        Put(pan,0,unsigned(bad[3].b));Put(pan,4,unsigned(bad[2].b));Put(pan,8,unsigned(bad[0].b));
        Put(pan,0x2C,1.f);
        alignas(16) Byte neutral[sizeof matrix]{};
        std::memcpy(neutral,matrix,sizeof matrix);
        const auto mix=Native<void(*)(void*,const void*)>(0x101F1EC);
        mix(matrix,pan);
        Put(pan,0,-90.f);Put(pan,4,0.f);Put(pan,8,gain);
        mix(neutral,pan);
        const auto left=At<float>(matrix,8),right=At<float>(matrix,12);
        Check(left==gain && right==gain && !std::memcmp(matrix,neutral,sizeof matrix),
              "stock stereo matrix matches a nondirectional emitter at the same volume");
    }
    f.Free();
}
void VR() {
    Begin(true);
    bool changed=false;
    Check(edf::RedirectCall(image+0x7ACEE0,image+0xFE8008,reinterpret_cast<void*>(VRVolume),changed) && changed,
          "VR caller can still chain the stock volume entry");
    Frame(true);
    Random rng{7531};
    for (step=0;step<200;++step) {
        Put(f.system,0xBC,step%3);
        Position pos{float(rng.Pick(35)+1),4,7};
        Params p{rng.Pick(200),float(rng.Pick(80)+20)/100};
        Check(Play(0,f.handles[rng.Pick(64)],p,&pos),"positioned VR start");
        engine->Drain();
        Frame(true);
    }
    Finish(true);
    Lock lock(mutex);
    Rows volumes;
    for (auto row:rec.trace.playback) if (row.rva==0x102151C && row.a==0) volumes.push_back(row);
    Check(vrExpected.size()>=200,"VR volume reached on every start");
    Compare(vrExpected,volumes,"VR half volume");
}

void Burst(int bank) {
    Begin(true);
    for (unsigned i=0;i<20;++i) {
        Params p{i+(bank==1 ? 0x10000u : 0u)};
        Check(Play(bank,f.handles[i],p),"burst start");
    }
}
void CheckBoundary(unsigned boundary,int bank) {
    Lock lock(mutex);
    std::set<I64> starts,stops;
    unsigned barriers=0,sources=0;
    for (const auto& row:rec.trace.playback) {
        if (row.rva==boundary) {
            Check(starts.size()==20 && stops==starts && sources==20,"all starts and stops before release");
            if (boundary!=0xFE4384) Check(row.a==bank,"released the expected bank");
            ++barriers;
        }
        if (row.rva==0xFE693C || row.rva==0xFE8030) {
            Check(!barriers && row.a==bank,"bank references precede release");
            ++sources;
        }
        if (row.rva==0xFE81AC) Check(!barriers && starts.insert(row.a).second,"unique start before release");
        if (row.rva==0xFE35AC || row.rva==0xFE36AC)
            Check(!barriers && starts.count(row.a) && stops.insert(row.a).second,"one stop per started id");
    }
    Check(barriers==(boundary==0xFE4384 ? 3u : 1u),"expected destruction count");
}
void Unload(int bank,bool inlined=false) {
    Burst(bank);
    if (inlined) {
        testConfig.soundAsync=0;
        Frame(true);
        Check(engine->Inline(),"unload while inline");
    }
    Native<void(*)(void*)>(0x7AABC0)(f.packages[bank]);
    if (inlined) {
        testConfig.soundAsync=1;
        Frame(true);
        Check(!engine->Inline(),"resume after inline unload");
    }
    engine->Drain();
    Finish(true);
    CheckBoundary(bank==0 ? 0xFF024C : 0xFED32C,bank);
}
void ReloadACB(int modulus) {
    Begin(true);
    rec.categoryMod=modulus;
    Params p{5};
    const auto before=rec.cueQueries;
    Check(Play(0,f.handles[0],p),"start after ACB address reuse");
    Check(rec.cueQueries-before==1,"reused ACB address needs a fresh query");
    Check(f.NewCategory(f.handles[0])==p.cue%modulus,"category from the new ACB");
    engine->Drain();
    Finish(true);
}
void Shutdown() {
    Burst(0);
    Native<void(*)(void*)>(0x7ADD80)(f.system);
    CheckBoundary(0xFE4384,0);
    std::size_t count;
    {
        Lock lock(mutex);
        count=rec.total;
    }
    for (auto& h:f.handles) Release(h);
    Check(armed.load() && opened.load(),"late releases keep token semantics");
    Lock lock(mutex);
    Check(rec.total==count,"no CRI calls after shutdown during late releases");
    f.Free();
}
}  // namespace

int wmain(int argc,wchar_t** argv) {
    if (argc<2 || GetFileAttributesW(argv[1])==INVALID_FILE_ATTRIBUTES) {
        std::puts("SKIP: pass the supported EDF.dll path");
        return 77;
    }
    std::setvbuf(stdout,nullptr,_IONBF,0);
    const auto mapped=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);
    Check(mapped!=nullptr,"private EDF.dll mapping");
    crew::image=edf::IdentifyImage(mapped);
    static_assert(edf::kImageTimeDateStamp==0x678CCB46);
    Check(crew::image!=nullptr,"supported timestamp and size");
    Check(RuntimeImports(mapped),"CRT imports");
    Rejected();
    const auto untouched=Protected();
    // The installer's two extra signature checks must see the real functions, even in the private image.
    const auto status=At<std::array<Byte,12>>(image,0xFE24DC);
    const auto parameter=At<std::array<Byte,12>>(image,0x102151C);
    Recorders();
    SpatialInputs(false,false);
    constexpr unsigned seeds[]={1729,9031};
    const auto first=Scenario(seeds[0],false,false);
    const auto second=Scenario(seeds[1],true,false);
    RepeatedCues(false);
    Write(0xFE24DC,status.data(),status.size());
    Write(0x102151C,parameter.data(),parameter.size());
    Check(InstallSoundAsync() && !opened,"install without starting the thread");
    Check(Protected()==untouched,"vehicle, jet and VR code intact");
    GuardedRecorders();
    Check(StatusHook(1000)==3 && TimeHook(1000)==-1 && DumpHook(1000,nullptr)==0,"no voices before first producer");
    StopHook<false>(1000);
    StopHook<true>(1000);
    PauseHook(1000,1);
    Check(!opened && !SoundReady(),"queries and controls do not start a thread");
    failThread=true;
    Check(!Active() && !armed && !opened && !SoundReady(),"creation failure leaves sound out of the rotation");
    failThread=false;
    SpatialInputs(true,false);
    armed=true;  // restore the installation for the successful launch
    Compare(first,Scenario(seeds[0],false,true));
    // Both fixtures reuse the same addresses, but each scenario measures cold misses.
    ClearCueCategories(nullptr);
    Compare(second,Scenario(seeds[1],true,true));
    ClearCueCategories(nullptr);
    Compare(first,Scenario(seeds[0],false,true,true));
    ClearCueCategories(nullptr);
    Compare(second,Scenario(seeds[1],true,true,true));
    RepeatedCues(true);
    CueLookups();
    SwitchCues();
    Rotation();
    Blocked(false);
    Blocked(true);
    SpatialInputs(true,true);
    engine->SetInline(true);
    SpatialInputs(true,true);
    engine->SetInline(false);
    VR();
    Unload(0);
    ReloadACB(5);
    Unload(0,true);
    ReloadACB(7);
    Unload(1);
    Shutdown();
    Check(!SoundReady(),"worker unregistered before shutdown returns");
    std::printf("sound_async_native checks=%u failures=0\n",checks.load());
    return 0;
}
