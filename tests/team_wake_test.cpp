// Real team sets and stock broadcasts in a private, non-initialized EDF.dll mapping.
#include "../src/team_wake.cpp"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <random>
#include <thread>

namespace crew {
unsigned char* image=nullptr;
Config testConfig;
const Config& Cfg() noexcept { return testConfig; }
bool ProteusSearchTransparent(const void*,const void*) noexcept { return false; }
unsigned refusals=0,clashes=0,misses=0,bounds=0;
void Log(const char* format,...) noexcept {
    char line[512];
    va_list args;
    va_start(args,format);
    vsnprintf(line,sizeof(line),format,args);
    va_end(args);
    if(std::strstr(line,"TEAMWAKE REFUSED"))++refusals;
    if(std::strstr(line,"TEAMWAKE message id clash"))++clashes;
    if(std::strstr(line,"TEAMWAKE MISMATCH"))++misses;
    if(std::strstr(line,"TEAMWAKE team out of range"))++bounds;
    if(std::strstr(line,"PERF TEAMWAKE"))std::puts(line);
}
}

namespace {
using namespace crew;
using namespace crew::teamwake;
std::uint64_t checks=0;
void Check(bool ok,const char* expr,int line) {
    ++checks;
    if(!ok) {
        std::fprintf(stderr,"FAIL line %d: %s (check %llu)\n",line,expr,checks);
        std::exit(1);
    }
}
#define CHECK(expr) Check((expr),#expr,__LINE__)
template<class T> void Write(void* p,std::size_t offset,T value) {
    std::memcpy(static_cast<unsigned char*>(p)+offset,&value,sizeof(value));
}
template<class T> void Patch(void* p,T value) {
    DWORD old=0,ignored=0;
    CHECK(VirtualProtect(p,sizeof(T),PAGE_EXECUTE_READWRITE,&old)!=0);
    Write(p,0,value);
    CHECK(VirtualProtect(p,sizeof(T),old,&ignored)!=0);
    FlushInstructionCache(GetCurrentProcess(),p,sizeof(T));
}

struct alignas(16) Object {
    unsigned char data[0x600]{};
    unsigned char& Active() { return data[0x4A0]; }
    void Table(const void* table) { Write(data,0,table); }
    int Id() const { return Rd<int>(data,0x580); }
};
struct alignas(16) Message {
    void* source=nullptr;
    void* reserved=nullptr;
    float pos[4]{};
    float radius=1;
    float padding[3]{};
};
static_assert(offsetof(Message,pos)==0x10 && offsetof(Message,radius)==0x20);
using Table=std::array<void*,12>;
Table inert{},exceptional{};
Class TestClass(const void* table) noexcept {
    if(table==inert.data())return Class::inert;
    return table==exceptional.data() ? Class::always : Class::unknown;
}
Rosters testRosters(TestClass,[]() noexcept {return false;});
std::vector<int> effects,visits;
std::function<void(int)> action;
void Activate(void* p) {
    auto& obj=*static_cast<Object*>(p);
    obj.Active()=1;
    effects.push_back(obj.Id());
}
void Before(void*,unsigned*,void**) {}
void After(void*,unsigned,void*) {}
void Receive(void* p,unsigned msg,void* payload) {
    auto& obj=*static_cast<Object*>(p);
    const auto id=obj.Id();
    visits.push_back(id);
    const bool special=Rd<const void*>(p,0)==exceptional.data();
    if(special)effects.push_back(id);
    if(msg==kWake && !obj.Active()) {
        const auto& m=*static_cast<Message*>(payload);
        float d2=0;
        for(unsigned j=0;j<3;++j) {
            const float d=Rd<float>(p,0x90+j*4)-m.pos[j];
            d2+=d*d;
        }
        if(d2<m.radius*m.radius) {
            obj.Active()=1;
            if(!special)effects.push_back(id);
        }
    }
    if(action)action(id);
}
enum class Mode { stock, fast, plugin };
struct World {
    alignas(16) unsigned char mgr[0x100]{};
    std::vector<unsigned char> rows;
    std::vector<Object> objects;
    Mode mode;
    explicit World(Mode which,int count,int teams=1) : rows(0x38ull*teams),objects(static_cast<std::size_t>(count)),mode(which) {
        InitializeCriticalSection(Lock());
        Write(mgr,0x38,rows.data());
        Write(mgr,0x40,rows.data()+rows.size());
        Write(mgr,0x48,static_cast<std::uint64_t>(teams));
        for(int i=0;i<teams;++i) {
            auto* head=static_cast<unsigned char*>(std::calloc(1,0x28));
            for(unsigned off:{0u,8u,16u})Write(head,off,head);
            head[0x18]=head[0x19]=1;
            Write(Row(i),0,head);
        }
        for(int i=0;i<count;++i) {
            Obj(i).Table(inert.data());
            Write(&Obj(i),0x580,i);
        }
    }
    CRITICAL_SECTION* Lock() { return reinterpret_cast<CRITICAL_SECTION*>(mgr+8); }
    unsigned char* Row(int i=0) { return rows.data()+0x38ull*i; }
    Object& Obj(int i) { return objects[static_cast<std::size_t>(i)]; }
    using Change=void(*)(void*,void*);
    void Add(int i,int team=0) {
        Write(&Obj(i),0x314,team);
        reinterpret_cast<Change>(image+0x5E0B70)(mgr,&Obj(i));
    }
    void Remove(int i) { reinterpret_cast<Change>(image+0x5E1C60)(mgr,&Obj(i)); }
    void Send(Message& m,int team=0,unsigned msg=kWake) {
        if(mode==Mode::fast) {
            ManagerLock guard(mgr);
            testRosters.Broadcast(mgr,team,msg,&m);
        } else {
            auto fn=mode==Mode::stock ? reinterpret_cast<BroadcastFn>(stockNext) : reinterpret_cast<BroadcastFn>(image+0x5E1D00);
            fn(mgr,team,msg,&m);
        }
    }
    ~World() {
        using namespace target_grid;
        for(std::size_t i=0;i<rows.size();i+=kRowBytes) {
            auto* head=Rd<void*>(rows.data(),i);
            while(Rd<void*>(head,0)!=head) {
                void* o=Rd<void*>(Rd<void*>(head,0),kNodeValue);
                reinterpret_cast<Change>(image+0x5E1C60)(mgr,o);
            }
            std::free(head);
        }
        DeleteCriticalSection(Lock());
    }
};

// Stock computes the successor even after a nested clear removes the current node. Keep its storage
// alive until both walks return, without changing any of the tree links written by the game.
bool deferFree=false;
std::vector<void*> retired;
void TestFree(void* p) {
    if(deferFree)retired.push_back(p);
    else std::free(p);
}

void Differential(int rounds,const void* nativeTable=nullptr) {
    std::uint64_t effectCount=0;
    std::mt19937 random(0x5E1D00);
    constexpr int sizes[]{0,1,7,1500};
    constexpr unsigned rates[]{0,50,99,100};
    std::uniform_real_distribution<float> coord(-50,50);
    for(int round=0;round<rounds;++round) {
        const int n=sizes[round%4];
        const unsigned rate=rates[(round/4)%4];
        testRosters.Reset();
        rosters.Reset();
        World a(Mode::stock,n),b(nativeTable ? Mode::plugin : Mode::fast,n);
        for(int i=0;i<n;++i) {
            Object& o=a.Obj(i);
            if(nativeTable)o.Table(nativeTable);
            else if(random()%100<5)o.Table(exceptional.data());
            o.Active()=random()%100<rate ? 1 : 0;
            for(unsigned k=0;k<3;++k)Write(&o,0x90+4*k,coord(random));
            b.Obj(i)=o;
            a.Add(i);
            b.Add(i);
        }
        for(int j=0;j<60;++j) {
            Message m;
            for(unsigned k=0;k<3;++k)m.pos[k]=coord(random);
            m.radius=static_cast<float>(random()%50+1);
            visits.clear();
            effects.clear();
            a.Send(m);
            const auto expected=effects;
            effects.clear();
            b.Send(m);
            CHECK(expected==effects);
            effectCount+=effects.size();
            for(int i=0;i<n;++i)CHECK(a.Obj(i).Active()==b.Obj(i).Active());
        }
    }
    CHECK(effectCount>0);
    std::printf("%s: %d x 60 broadcasts, %llu checks so far\n",nativeTable ? "native slots" : "differential",rounds,checks);
}

enum class Op { self, previous, next, smaller, larger, nested, compress, clear, other, reset, sleep, activate };
void Script(Op op,std::vector<int> expected,bool compareStock=true) {
    for(Mode mode:{Mode::fast,Mode::stock}) {
        if(mode==Mode::stock && !compareStock)continue;
        testRosters.Reset();
        World w(mode,8,2),other(mode,8);
        Message m;
        m.radius=0;
        for(int id:{1,3,5})w.Add(id);
        w.Add(6,1);
        other.Add(7);
        if(op==Op::sleep)w.Obj(5).Active()=1;
        visits.clear();
        int depth=0;
        deferFree=mode==Mode::stock && op==Op::clear;
        action=[&](int id){
            if(op==Op::clear && id==1) {
                if(!depth) {
                    ++depth;
                    w.Send(m);
                    --depth;
                } else for(int i:{5,3,1})w.Remove(i);
                return;
            }
            if(id!=3 || depth)return;
            ++depth;
            switch(op) {
                case Op::self:w.Remove(3);break;
                case Op::previous:w.Remove(1);break;
                case Op::next:w.Remove(5);break;
                case Op::smaller:w.Add(2);break;
                case Op::larger:w.Add(4);break;
                case Op::nested:w.Send(m);break;
                case Op::compress:
                    w.Obj(1).Active()=w.Obj(3).Active()=1;
                    w.Send(m);
                    break;
                case Op::other:w.Send(m,1);break;
                case Op::reset:other.Send(m);break;
                case Op::sleep:w.Obj(5).Active()=0;testRosters.ResleptAll();break;
                case Op::activate:w.Obj(5).Active()=1;break;
                case Op::clear:break;
            }
            --depth;
        };
        w.Send(m);
        action={};
        deferFree=false;
        for(void* p:retired)std::free(p);
        retired.clear();
        CHECK(visits==expected);
    }
}
void Mutations() {
    Script(Op::self,{1,3,5},false);
    Script(Op::previous,{1,3,5});
    Script(Op::next,{1,3});
    Script(Op::smaller,{1,3,5});
    Script(Op::larger,{1,3,4,5});
    Script(Op::nested,{1,3,1,3,5,5});
    Script(Op::compress,{1,3,5,5},false);
    Script(Op::clear,{1,1});
    Script(Op::other,{1,3,6,5});
    Script(Op::reset,{1,3,7},false);
    Script(Op::sleep,{1,3,5});
    Script(Op::activate,{1,3,5});
    for(auto msg:{0x10000000u,0x15u,kWake}) {
        std::vector<int> reference;
        for(Mode mode:{Mode::stock,Mode::fast}) {
            World w(mode,5,65);
            Message m;
            const int team=msg==kWake ? 64 : 0;
            for(int i:{4,0,2}) {
                w.Obj(i).Active()=1;
                w.Add(i,team);
            }
            visits.clear();
            action=[&](int i){if(i==2)w.Add(3,team);};
            w.Send(m,team,msg);
            action={};
            if(mode==Mode::stock)reference=visits;
            CHECK(visits==reference && visits==std::vector<int>({0,2,3,4}));
        }
    }
}

void Resleep() {
    World w(Mode::fast,2);
    Message m;
    testRosters.Reset();
    w.Add(0);
    w.Send(m);
    w.Send(m);
    CHECK(w.Obj(0).Active()==1);
    w.Obj(0).Active()=0;
    visits.clear();
    testRosters.mismatch=Mismatch;
    for(int i=0;i<256;++i)w.Send(m);
    CHECK(visits.empty() && misses==1 && testRosters.stats.mismatched==1 && testRosters.stats.checked==1);
    testRosters.mismatch=nullptr;
    testRosters.ResleptAll();
    w.Send(m);
    CHECK(visits==std::vector<int>{0} && w.Obj(0).Active()==1);
    w.Send(m);
    testRosters.Inserted(w.Row(),&w.Obj(0));
    testRosters.Inserted(w.Row(),&w.Obj(0));
    w.Obj(0).Active()=0;
    visits.clear();
    w.Send(m);
    CHECK(visits==std::vector<int>{0});
    testRosters.Erased(w.Row(),&w.Obj(1));
}

// A manager rebuilt at the old addresses: same row, sentinel and node, but the node holds another object.
void RecycledNode() {
    World w(Mode::fast,2);
    Message m;
    testRosters.Reset();
    for(int i:{0,1})w.Obj(i).Table(exceptional.data());
    w.Add(0);
    w.Send(m);
    auto* node=Rd<unsigned char*>(Rd<void*>(w.Row(),0),0);
    CHECK(Rd<void*>(node,target_grid::kNodeValue)==&w.Obj(0));
    Write(node,target_grid::kNodeValue,&w.Obj(1));
    testRosters.Inserted(w.Row(),&w.Obj(1));
    visits.clear();
    w.Send(m);
    CHECK(visits==std::vector<int>{1});
}

// Rebind leaves and the root so even a copy retaining its original sentinel is exercised.
void SwapRoots(World& a,World& b) {
    auto* x=Rd<unsigned char*>(a.Row(),0);
    auto* y=Rd<unsigned char*>(b.Row(),0);
    auto collect=[](void* head){
        std::vector<void*> nodes;
        for(auto* n=Rd<void*>(head,0);n!=head;n=const_cast<void*>(target_grid::NextNode(n)))nodes.push_back(n);
        return nodes;
    };
    const auto left=collect(x),right=collect(y);
    for(int i=0;i<24;++i)std::swap(x[i],y[i]);
    for(int i=8;i<16;++i)std::swap(a.Row()[i],b.Row()[i]);
    auto rebind=[](void* from,void* to,const std::vector<void*>& nodes) {
        for(unsigned off:{0u,8u,16u}) {
            if(Rd<void*>(to,off)==from)Write(to,off,to);
            for(auto* p:nodes)if(Rd<void*>(p,off)==from)Write(p,off,to);
        }
    };
    rebind(x,y,left);
    rebind(y,x,right);
}
void ReplaceTrees() {
    for(int kind=0;kind<7;++kind) {
        testRosters.Reset();
        World w(Mode::fast,0),replacement(Mode::stock,0);
        auto* pages=static_cast<unsigned char*>(VirtualAlloc(nullptr,16384,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
        CHECK(pages!=nullptr);
        auto add=[&](World& world,int id) {
            auto* o=new(pages+id*4096) Object{};
            o->Table(inert.data());
            Write(o,0x580,id);
            reinterpret_cast<World::Change>(image+0x5E0B70)(world.mgr,o);
        };
        add(w,3);
        if(kind==3 || kind==6)add(w,0);
        if(kind!=0)add(replacement,1);
        if(kind==1 || kind==3 || kind==6)add(replacement,2);
        Message m;
        m.radius=0;
        w.Send(m);
        visits.clear();
        replacement.Send(m);
        auto expected=visits;
        visits.clear();
        DWORD previous=0;
        auto swap=[&](){
            if(kind==4) {
                for(int i=0;i<16;++i)std::swap(w.Row()[i],replacement.Row()[i]);
            } else SwapRoots(w,replacement);
            CHECK(VirtualProtect(pages+12288,4096,PAGE_NOACCESS,&previous)!=0);
        };
        if(kind!=3)swap();
        else {
            expected.insert(expected.begin(),0);
            action=[&](int id){if(id==0)swap();};
        }
        if(kind==5) {
            add(w,2);
            expected.push_back(2);
        }
        if(kind==6) {
            reinterpret_cast<World::Change>(image+0x5E1C60)(w.mgr,pages+4096);
            expected.erase(expected.begin());
        }
        w.Send(m);
        action={};
        CHECK(visits==expected);
        DWORD ignored=0;
        CHECK(VirtualProtect(pages+12288,4096,PAGE_READWRITE,&ignored)!=0);
        for(auto* world:{&w,&replacement}) {
            auto* head=Rd<void*>(world->Row(),0);
            while(Rd<void*>(head,0)!=head) {
                auto* o=Rd<void*>(Rd<void*>(head,0),0x20);
                reinterpret_cast<World::Change>(image+0x5E1C60)(world->mgr,o);
            }
        }
        CHECK(VirtualFree(pages,0,MEM_RELEASE)!=0);
    }
}

// Use an actual table in .rdata, with its default slots restored before executing native callbacks.
unsigned char* DefaultTable(const IMAGE_NT_HEADERS64* nt) {
    auto* sections=IMAGE_FIRST_SECTION(nt);
    for(unsigned i=0;i<nt->FileHeader.NumberOfSections;++i) {
        const auto& section=sections[i];
        if(std::memcmp(section.Name,".rdata",6))continue;
        auto* begin=image+section.VirtualAddress;
        for(std::size_t j=72;j+24<=section.Misc.VirtualSize;j+=8)
            if(Rd<void*>(begin,j)==image+0x54A530 && Rd<void*>(begin,j+8)==image+0x54AA50 &&
               Rd<void*>(begin,j+16)==image+0x54A970)return begin+j-72;
    }
    return nullptr;
}
void Classes(unsigned char* table) {
    CHECK(ClassifyTable(inert.data())==Class::always && !used);
    CHECK(!ChangedClasses());
    for(unsigned rva:{0x46FE80u,0x444C10u,0x30E0F0u,0x412CF0u}) {
        Patch(table+72,image+rva);
        CHECK(ChangedClasses() || used==0);
        CHECK(ClassifyTable(table)==Class::always);
    }
    static_assert(std::size(kSlot9)==55);
    for(const auto& f:kSlot9) {
        Patch(table+72,image+f.begin);
        CHECK(ChangedClasses());
        CHECK(ClassifyTable(table)==Class::inert);
    }
    Patch(table+72,image+0x54A530);
    Patch(table+80,image+0x54A970);
    CHECK(ChangedClasses() && ClassifyTable(table)==Class::always);
    Patch(table+80,image+0x54AA50);
    CHECK(ChangedClasses() && ClassifyTable(table)==Class::inert);
    Patch(table+88,image+0x54AA50);
    CHECK(ChangedClasses() && ClassifyTable(table)==Class::always);
    Patch(table+88,image+0x54A970);
    CHECK(ChangedClasses() && ClassifyTable(table)==Class::inert);

    rosters.Reset();
    World w(Mode::plugin,6,2);
    Message m;
    m.radius=0;
    for(int i=0;i<6;++i) {
        w.Obj(i).Table(table);
        w.Obj(i).Active()=i%3==0 ? 0 : 1;
        w.Add(i,i/3);
    }
    w.Send(m);
    w.Send(m,1);
    w.Obj(0).Active()=1;
    w.Send(m);
    auto before=rosters.stats.visited;
    w.Send(m);
    CHECK(rosters.stats.visited==before);
    Patch(table+72,reinterpret_cast<void*>(&Receive));
    visits.clear();
    w.Send(m);
    w.Send(m,1);
    CHECK(visits==std::vector<int>({0,1,2,3,4,5}));
    Patch(table+72,image+0x54A530);
    w.Send(m);
    const auto id=Rd<unsigned>(image,0x20B33C8);
    Write(image,0x20B33C8,kWake);
    before=rosters.stats.visited;
    w.Send(m);
    w.Send(m,1);
    CHECK(rosters.stats.visited==before+6 && clashes==1);
    Write(image,0x20B33C8,id);
    before=rosters.stats.visited;
    w.Send(m);
    CHECK(rosters.stats.visited==before);
    testConfig.teamWakeFast=false;
    w.Send(m);
    w.Obj(0).Active()=0;
    testConfig.teamWakeFast=true;
    before=rosters.stats.visited;
    w.Send(m);
    CHECK(rosters.stats.visited==before+1);
    w.Obj(0).Active()=1;
    w.Send(m);
    w.Obj(0).Active()=0;
    Write(image,0x20B2978,w.mgr);
    Write(&w.Obj(0),0x380,1u<<21);
    const auto rel=Rd<int>(image,0x54B6AD);
    reinterpret_cast<void(*)(void*)>(image+0x54B6B1+rel)(&w.Obj(0));
    Write<void*>(image,0x20B2978,nullptr);
    before=rosters.stats.visited;
    w.Send(m);
    CHECK(!w.Obj(0).Active() && rosters.stats.visited==before+1);
}

struct ThrowTag {};
void Exceptions() {
    rosters.Reset();
    World w(Mode::plugin,1);
    w.Add(0);
    Message m;
    action=[](int){throw ThrowTag{};};
    bool caught=false;
    try { w.Send(m); }
    catch(const ThrowTag&) { caught=true; }
    action={};
    CHECK(caught);
    bool unlocked=false;
    std::thread observer([&]{
        if(TryEnterCriticalSection(w.Lock())) {
            unlocked=true;
            LeaveCriticalSection(w.Lock());
        }
    });
    observer.join();
    CHECK(unlocked);
    visits.clear();
    w.Send(m);
    CHECK(visits==std::vector<int>{0});
    w.Send(m,-1);
    w.Send(m,1);
    CHECK(bounds==1 && visits.size()==1);
}

Message alternate;
std::vector<unsigned> stages;
void Modify(void*,unsigned* msg,void** payload) {
    CHECK(*msg==kWake && *payload!=&alternate);
    stages.push_back(10);
    *msg=7;
    *payload=&alternate;
}
void Middle(void*,unsigned msg,void* payload) {
    CHECK(msg==7 && payload==&alternate);
    stages.push_back(9);
}
void Last(void*,unsigned msg,void* payload) {
    CHECK(msg==7 && payload==&alternate);
    stages.push_back(11);
}
void Arguments() {
    Table t{};
    t[10]=reinterpret_cast<void*>(&Modify);
    t[9]=reinterpret_cast<void*>(&Middle);
    t[11]=reinterpret_cast<void*>(&Last);
    for(Mode mode:{Mode::stock,Mode::fast}) {
        testRosters.Reset();
        World w(mode,2);
        for(int i:{0,1}) {
            w.Obj(i).Table(t.data());
            w.Obj(i).Active()=1;
            w.Add(i);
        }
        Message m;
        stages.clear();
        w.Send(m);
        CHECK(stages==std::vector<unsigned>({10,9,11,10,9,11}));
    }
}

// EDF6Coop's thunk is known byte for byte, and only from EDF6Coop: the same hook of another module is refused.
// (The accepted hook, with a real EDF6Coop.dll beside the plugin, is plugin_install_order_test's.)
const char* neighbour=nullptr;   // the stand-in EDF6Coop.dll
void Prefilter() {
    using namespace coop_prefilter;
    auto* const head=image+kPrefilter.begin;
    const unsigned char* const resume=head+sizeof kHead;
    const void* const handler=reinterpret_cast<const void*>(&Prefilter);
    unsigned char thunk[sizeof kThunk];
    std::memcpy(thunk,kThunk,sizeof thunk);
    std::memcpy(thunk+kFirstResume,&resume,8);
    std::memcpy(thunk+kLastResume,&resume,8);
    std::memcpy(thunk+kHandler,&handler,8);
    CHECK(Handler(thunk,resume)==handler);
    CHECK(!Handler(thunk,resume+1));
    for(unsigned i=0;i<sizeof thunk;++i) {
        if(i>=kHandler && i<kHandler+8)continue;
        thunk[i]^=1;
        CHECK(!Handler(thunk,resume));
        thunk[i]^=1;
    }
    unsigned char* page=nullptr;
    for(auto at=(reinterpret_cast<std::uintptr_t>(image)&~0xFFFFull)-0x10000;!page && at>0x10000;at-=0x10000)
        page=static_cast<unsigned char*>(VirtualAlloc(reinterpret_cast<void*>(at),0x1000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    CHECK(page!=nullptr);
    std::memcpy(page,thunk,sizeof thunk);
    const auto delta=static_cast<std::int32_t>(page-resume);
    unsigned char jump[5]{0xE9};
    std::memcpy(jump+1,&delta,4);
    CHECK(Jump(jump)==jump+5+delta && !Jump(kHead));
    for(unsigned i=0;i<5;++i)Patch(head+i,jump[i]);
    const auto before=refusals;
    CHECK(!InstallTeamWake() && refusals==before+1);
    // EDF6Coop there, the handler still not its own: another's hook of the same shape says nothing about wakes.
    const HMODULE coop=LoadLibraryA(neighbour);
    CHECK(coop!=nullptr && GetModuleHandleW(L"EDF6Coop.dll")==coop);
    CHECK(!InstallTeamWake() && refusals==before+2);
    FreeLibrary(coop);
    for(unsigned i=0;i<5;++i)Patch(head+i,kHead[i]);
    VirtualFree(page,0,MEM_RELEASE);
}

void Fingerprints(const IMAGE_NT_HEADERS64* nt) {
    CHECK(!InstallTeamWake() && refusals==1);
    CHECK(InstallTargetGrid() && TargetGridInstalled());
    const unsigned base=nt->OptionalHeader.BaseOfCode;
    const unsigned bytes=nt->OptionalHeader.SizeOfCode;
    std::vector<unsigned char> code(image+base,image+base+bytes);
    auto corrupt=[&](const Fingerprint& f){
        const unsigned rva=f.end-1;
        CHECK(rva>=base && rva<base+bytes);
        const auto original=image[rva];
        code[rva-base]^=1;
        Patch(image+rva,code[rva-base]);
        CHECK(!InstallTeamWake());
        CHECK(std::memcmp(code.data(),image+base,bytes)==0);
        Patch(image+rva,original);
        code[rva-base]=original;
    };
    for(const auto& f:kRequired)corrupt(f);
    corrupt(kPrefilter);
    for(const auto& f:kSlot9)corrupt(f);
    CHECK(refusals==62);
    Prefilter();
    for(const auto& f:kRequired)CHECK(NativeCodeMatches(f));
    for(const auto& f:kSlot9)CHECK(NativeCodeMatches(f));
    CHECK(InstallTeamWake());
}
}  // namespace

int main(int argc,char** argv) {
    if(argc>2)neighbour=argv[2];
    if(argc<2 || !argv[1][0] || GetFileAttributesA(argv[1])==INVALID_FILE_ATTRIBUTES)return 77;
    image=edf::IdentifyImage(LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES));
    CHECK(image!=nullptr);
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+reinterpret_cast<IMAGE_DOS_HEADER*>(image)->e_lfanew);
    Patch(image+0x1756300,reinterpret_cast<void*>(&std::malloc));
    Patch(image+0x17562D0,reinterpret_cast<void*>(&TestFree));
    Patch(image+0x1755870,reinterpret_cast<void*>(&EnterCriticalSection));
    Patch(image+0x17555D0,reinterpret_cast<void*>(&LeaveCriticalSection));
    unsigned char status[0x100]{};
    Write(status,0x38,-1);
    Write(image,0x20B2890,status);
    inert[9]=reinterpret_cast<void*>(&Receive);
    inert[10]=reinterpret_cast<void*>(&Before);
    inert[11]=reinterpret_cast<void*>(&After);
    exceptional=inert;
    testConfig.teamWakeFast=true;
    testConfig.perfProbe=true;
    Fingerprints(nt);
    auto* table=DefaultTable(nt);
    CHECK(table!=nullptr);
    Classes(table);
    Exceptions();
    SetTeamSetListener({
        [](void* row,void* o) noexcept { Inserted(row,o);testRosters.Inserted(row,o); },
        [](void* row,void* o) noexcept { Erased(row,o);testRosters.Erased(row,o); }
    });
    Arguments();
    Mutations();
    ReplaceTrees();
    Resleep();
    RecycledNode();
    Differential(500);
    std::array<unsigned char,14> jump{0xFF,0x25};
    Write(jump.data(),6,&Activate);
    Patch(image+0x548D50,jump);
    testConfig.debug=true;
    Differential(32,table);
    CHECK(rosters.stats.checked>0 && !rosters.stats.mismatched && misses==1);
    ReportTeamWake(1);
    CHECK(rosters.stats.checked>0);
    World w(Mode::plugin,0);
    Write(image,0x20B2978,w.mgr);
    ReportTeamWake(1);
    Write<void*>(image,0x20B2978,nullptr);
    CHECK(!rosters.stats.broadcasts && !rosters.stats.checked && w.Lock()->RecursionCount==0);
    std::printf("team wake: %llu checks passed, one intentional shadow mismatch\n",checks);
    return 0;
}
