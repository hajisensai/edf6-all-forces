// 对象更新多线程（src/object_update_mt_logic.h）对私有映射的 EDF.dll 逐位核对原版 0x6ED800：
//  ① 纯计算：工作线程算出的 T / M / 节点包围盒 / 并集 与原版 0x6E9130 和原版跑完后的内存逐位相同；
//  ② 登记 + 提交：同一假世界跑原版与引擎，整块内存与所有 Havok 调用（假 vtable 记录）逐位相同；
//  ③ 0 / 1 / 8 个工作线程、两种 MXCSR 结果相同；工作线程异常交回原版（guard page）、part 过多交回原版；
//  ④ flush 触发：窗口外 / 非游戏线程现算、重复登记、容量、窗口结束、过滤层判断、闸门 cave 实跑；
// 再给一组串行原版 vs 登记 + 并行的耗时（中位数）。没有 EDF.dll 时 SKIP（77）。
#define OBJMT_TEST
#include "object_update_mt_logic.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <limits>
#include <cstdio>
#include <random>
#include <vector>
#include <thread>

namespace {
using namespace crew::objmt;
unsigned char* image=nullptr;
int failures=0;
unsigned checks=0;
#define CHECK(cond,...) do{++checks;if(!(cond)){std::printf("FAIL %s:%d: ",__FILE__,__LINE__);std::printf(__VA_ARGS__);std::puts("");++failures;}}while(0)

// ---- 假 Havok 世界：H+0x18 世界（激活 / 停用 / 设姿态），H+0x20 运动（是否已加入 / 运动记录 / 运动状态）----
std::vector<unsigned char> calls;   // 记录（只在游戏线程上写：提交与原版都在游戏线程）
template<class T> void Put(const T& v) {const auto* p=reinterpret_cast<const unsigned char*>(&v);calls.insert(calls.end(),p,p+sizeof(T));}
void PutBytes(const void* p,std::size_t n) {const auto* b=static_cast<const unsigned char*>(p);calls.insert(calls.end(),b,b+n);}

struct World;
World* world=nullptr;
constexpr unsigned kIds=512;
#pragma warning(push)
#pragma warning(disable:4324)
struct alignas(16) Record { float transform[16]; unsigned char pad[0x40]; unsigned motion; unsigned char tail[0x7C]; };
struct alignas(16) State { unsigned char bytes[0x100]; };
struct alignas(16) Havok {
    unsigned char head[0x18];
    void** worldVt;    // +0x18
    void** motionVt;   // +0x20
    unsigned char preBodies[0x38-0x28];
    unsigned char* packedBodies;
    unsigned bodyCount;
    unsigned char mid[0x128-0x44];
    int* table128;     // +0x128
    unsigned char gap[8];
    int* table138;     // +0x138
    unsigned char tail[0x178-0x140];
    unsigned char* packedMotions;
    unsigned motionCount;
};
#pragma warning(pop)
static_assert(offsetof(Havok,worldVt)==0x18 && offsetof(Havok,motionVt)==0x20 && offsetof(Havok,table128)==0x128 && offsetof(Havok,table138)==0x138);
static_assert(offsetof(Record,motion)==0x80);
static_assert(offsetof(Havok,packedBodies)==0x38 && offsetof(Havok,bodyCount)==0x40);
static_assert(offsetof(Havok,packedMotions)==0x178 && offsetof(Havok,motionCount)==0x180);

struct World {
    unsigned char* base;
    std::size_t size,used;
    Havok* h;
    Record* records;
    State* states;
    void* Take(std::size_t n,std::size_t align=16) {used=(used+align-1)&~(align-1);void* p=base+used;used+=n;return used<=size ? p : nullptr;}
};
// 世界刚体（容器 K+0x68）用 0x10000 起的 ID，奇数的算「已加入」：0x11B0940 不激活、0x11B1710 停用。
// part / 节点刚体一律未加入（0x11B0B20 走 0x98F400 + vt+0x88 那条）。
constexpr unsigned kWorldIds=0x10000;
std::uint64_t WorldIsAdded(void*,unsigned id) noexcept {return id>=kWorldIds && (id&1);}
void* WorldRecord(void*,unsigned id) noexcept {return &world->records[id%kIds];}
void* WorldState(void*,unsigned motion) noexcept {return &world->states[motion%kIds];}
void WorldActivate(void*,unsigned id,int a,int b) noexcept {Put('A');Put(id);Put(a);Put(b);}
void WorldDeactivate(void*,const unsigned* ids,int n,int b) noexcept {Put('D');Put(n);Put(b);for(int i=0;i<n;++i)Put(ids[i]);}
void WorldSetPose(void*,unsigned id,const float* m,const double* pos,int flag) noexcept {Put('P');Put(id);PutBytes(m,48);PutBytes(pos,32);Put(flag);}
unsigned velocityCalls=0;
float* nextBind=nullptr;
void WorldOther(void*,unsigned id,const void* linear,const void* angular,int flag) noexcept {
    Put('X');Put(id);PutBytes(linear,16);PutBytes(angular,16);Put(flag);
    ++velocityCalls;
    if(nextBind){nextBind[12]+=512.f;nextBind=nullptr;}
    // mimic a writer changing a shared motion. A later body using the
    // same motion must observe this write during its own rest check.
    if(world->h->packedBodies) {
        const auto* record=world->h->packedBodies+(id&0xFFFFFF)*std::size_t{0xB0};
        const auto motion=At<unsigned>(record,0x80);
        auto* state=world->h->packedMotions+motion*std::size_t{0x80};
        std::memcpy(state+0x60,linear,16);
    }
}
void* worldVtable[64]{};
void* motionVtable[64]{};

struct Shape { unsigned char bytes[0x80]; };

// 一组容器（确定性：同一个 seed 在同一块内存里建出逐字节相同的世界）。
struct Layout { std::vector<unsigned char*> containers; unsigned char* faultBind=nullptr; };
float Uniform(std::mt19937& rng,float lo,float hi) {return std::uniform_real_distribution<float>(lo,hi)(rng);}
Layout Build(World& w,unsigned seed,unsigned count,unsigned maxParts,bool faultPage) {
    std::memset(w.base,0,w.size);
    w.used=0;
    Layout out;
    std::mt19937 rng(seed);
    if(faultPage) {   // 第一个容器的第一个 bind 单独占一页（guard page 测试）
        out.faultBind=static_cast<unsigned char*>(w.Take(4096,4096));
    }
    w.h=static_cast<Havok*>(w.Take(sizeof(Havok)));
    w.h->worldVt=worldVtable;w.h->motionVt=motionVtable;
    w.h->table128=static_cast<int*>(w.Take(kIds*12));
    w.h->table138=static_cast<int*>(w.Take(std::size_t{kWorldIds}*8));
    for(unsigned i=0;i<kWorldIds*2;++i)w.h->table138[i]=-1;
    w.records=static_cast<Record*>(w.Take(sizeof(Record)*kIds));
    w.states=static_cast<State*>(w.Take(sizeof(State)*kIds));
    for(unsigned i=0;i<kIds;++i) {
        w.records[i].motion=(i*7)%kIds;
        for(auto& f:w.records[i].transform)f=Uniform(rng,-1,1);
        // 一半的状态全零（静止），一半带小速度
        if(i%2)for(unsigned j=0;j<0x100/4;++j){const float f=Uniform(rng,-0.5f,0.5f);std::memcpy(w.states[i].bytes+4*j,&f,4);}
    }
    auto* const holder=static_cast<unsigned char*>(w.Take(0x60));
    std::memcpy(holder+kHolderWorld,&w.h,8);
    unsigned nextId=1;
    const auto newBody=[&]() {
        auto* const b=static_cast<unsigned char*>(w.Take(0x110));
        const unsigned id=nextId++%kIds;
        std::memcpy(b+kBodyId,&id,4);std::memcpy(b+kBodyHolder,&holder,8);
        return b;
    };
    const auto put=[](unsigned char* at,const void* v,std::size_t n){std::memcpy(at,v,n);};
    for(unsigned c=0;c<count;++c) {
        auto* const C=static_cast<unsigned char*>(w.Take(0x200));
        out.containers.push_back(C);
        auto* const owner=static_cast<unsigned char*>(w.Take(0x60));
        put(C+kCOwner,&owner,8);
        auto* const k=C+kCCompound;
        const bool compound=rng()%6!=0;
        auto* const sentinel=static_cast<unsigned char*>(w.Take(0x20));
        put(k+kKNodes,&sentinel,8);
        if(compound) {
            auto* const wb=newBody();put(k+kKWorldBody,&wb,8);
            const unsigned wid=kWorldIds+c;put(wb+kBodyId,&wid,4);
            auto* const shape=static_cast<unsigned char*>(w.Take(sizeof(Shape)));put(k+kKShape,&shape,8);
            for(unsigned j=0;j<8;++j){const float f=Uniform(rng,-3,3);put(shape+0x40+4*j,&f,4);}
        }
        // 节点（环形链表，sentinel 自己是头）
        const unsigned nodeCount=compound ? rng()%12 : 0;
        std::vector<unsigned char*> nodes;
        unsigned char* prev=sentinel;
        for(unsigned i=0;i<nodeCount;++i) {
            auto* const n=static_cast<unsigned char*>(w.Take(0xB0));
            put(prev,&n,8);prev=n;
            auto* const nb=newBody();put(n+kNodeBody,&nb,8);
            for(unsigned j=0;j<4;++j){const float f=Uniform(rng,-1,1);put(n+kNodeLocal+4*j,&f,4);}
            for(unsigned j=4;j<8;++j){const float f=Uniform(rng,0,1);put(n+kNodeLocal+4*j,&f,4);}
            if(rng()%40==0){const float nan=std::numeric_limits<float>::quiet_NaN();put(n+kNodeLocal,&nan,4);}
            for(unsigned j=0;j<16;++j){const float f=Uniform(rng,-1,1);put(n+kNodeMatrix+4*j,&f,4);}
            n[kNodeActive]=rng()%5!=0;
            nodes.push_back(n);
        }
        put(prev,&sentinel,8);
        // parts
        const unsigned partCount=rng()%(maxParts+1);
        auto* const parts=static_cast<unsigned char*>(w.Take(std::size_t{partCount}*kPartStride+16));
        put(C+kCParts,&parts,8);
        const std::uint64_t pc=partCount;put(C+kCPartCount,&pc,8);
        for(unsigned i=0;i<partCount;++i) {
            auto* const p=parts+i*kPartStride;
            p[kPartActive]=rng()%6!=0;
            const unsigned r=rng()%10;
            unsigned mode=r<5 ? 2u : r<9 ? 1u : r%2 ? 0u : 3u;
            if(mode==1 && nodes.empty())mode=2;
            put(p+kPartMode,&mode,4);
            unsigned char* bind=(faultPage && c==0 && i==0) ? out.faultBind : static_cast<unsigned char*>(w.Take(0x50));
            for(unsigned j=0;j<16;++j){const float f=Uniform(rng,-1,1);put(bind+4*j,&f,4);}
            auto* const slot=static_cast<unsigned char*>(w.Take(8));
            auto* const bone=static_cast<unsigned char*>(w.Take(0x100));
            for(unsigned j=0;j<16;++j){const float f=Uniform(rng,-2,2);put(bone+0xB0+4*j,&f,4);}
            put(slot,&bone,8);put(bind+0x40,&slot,8);put(p+kPartBind,&bind,8);
            auto* const body=newBody();put(p+kPartBody,&body,8);
            auto* const node=nodes.empty() ? nullptr : nodes[rng()%nodes.size()];
            put(p+kPartNode,&node,8);
            put(p+0xB8,&k,8);
        }
    }
    // 静止且姿态相同（0x11BAD40 为真，跳过）的情况：让一部分运动记录等于该 part 的原版 T
    const auto partTransform=reinterpret_cast<void(*)(void*,void*)>(image+kPartTransform);
    for(auto* C:out.containers) {
        auto* const parts=At<unsigned char*>(C,kCParts);
        for(std::uint64_t i=0;i<At<std::uint64_t>(C,kCPartCount);++i) {
            auto* const p=parts+i*kPartStride;
            if(At<unsigned>(p,kPartMode)!=2 || rng()%3)continue;
            if(faultPage && At<unsigned char*>(p,kPartBind)==out.faultBind)continue;
            alignas(16) float t[16];
            partTransform(p,t);
            const unsigned id=At<unsigned>(At<unsigned char*>(p,kPartBody),kBodyId);
            std::memcpy(w.records[id%kIds].transform,t,sizeof(t));
            std::memset(w.states[w.records[id%kIds].motion].bytes,0,sizeof(State));
        }
    }
    return out;
}

// Keep the actual stock hknpWorld reader and its +70/+80/+F8 slots.
// Use a private world writer to capture both detached transforms and
// live linear/angular velocity updates without entering a game world.
Layout WithNativeReader(World& w,unsigned count=160,unsigned maxParts=40) {
    const auto l=Build(w,53,count,maxParts,false);
    auto& h=*w.h;
    h.motionVt=reinterpret_cast<void**>(image+kReader);
    h.packedBodies=static_cast<unsigned char*>(w.Take(kIds*0xB0));
    h.packedMotions=static_cast<unsigned char*>(w.Take(kIds*0x80));
    h.bodyCount=kIds;h.motionCount=kIds;
    for(unsigned i=0;i<kIds;++i) {
        auto* record=h.packedBodies+i*0xB0;
        std::memcpy(record,&w.records[i],0xB0);
        std::memcpy(record+0x50,&i,sizeof(i));
        record[0x54]=2;
        record[0x88]=static_cast<unsigned char>(i%3!=0);
        std::memcpy(h.packedMotions+i*0x80,&w.states[i],0x80);
    }
    velocityCalls=0;
    return l;
}

struct Snapshot { std::vector<unsigned char> memory,log; };
Snapshot Take(const World& w) {return {std::vector<unsigned char>(w.base,w.base+w.size),calls};}
bool Same(const Snapshot& a,const Snapshot& b,const char* what) {
    if(a.log!=b.log){std::printf("  %s: Havok call log differs (%zu vs %zu bytes)\n",what,a.log.size(),b.log.size());return false;}
    if(a.memory!=b.memory) {
        std::size_t i=0;while(a.memory[i]==b.memory[i])++i;
        std::printf("  %s: memory differs first at +0x%zX\n",what,i);return false;
    }
    return true;
}

void RunStock(const Layout& l) {
    const auto stock=reinterpret_cast<void(*)(void*)>(image+kBonesToProxies);
    for(auto* c:l.containers)stock(c);
}
void RunEngine(Engine& e,const Layout& l,unsigned mode=0) {
    e.Open();
    unsigned index=0;
    for(auto* c:l.containers)e.Register(c,mode==1 || (mode==2 && (++index&1)));
    e.Close();
}

// ① 纯计算 vs 原版
void PureCompute(World& w) {
    const Layout l=Build(w,11,300,24,false);
    const Stock s=ResolveStock(image);
    Arena arena;
    std::vector<unsigned char> buf(std::size_t{32}<<20);
    arena.base=reinterpret_cast<unsigned char*>((reinterpret_cast<std::uintptr_t>(buf.data())+15)&~std::uintptr_t{15});
    arena.size=buf.size()-16;
    std::vector<Result> results(l.containers.size());
    unsigned parts2=0,parts1=0,nodesSeen=0;
    for(std::size_t i=0;i<l.containers.size();++i) {
        results[i].status=Compute(s,l.containers[i],results[i],arena);
        CHECK(results[i].status==kOk,"compute status %u",results[i].status);
        for(unsigned j=0;j<results[i].actionCount;++j) {
            const Action& a=results[i].actions[j];
            alignas(16) float t[16],mine[16];
            s.partTransform(a.part,t);
            if(a.mode==2){std::memcpy(mine,a.m,64);++parts2;}
            else {s.matrixToTransform(mine,a.m);++parts1;}
            CHECK(!std::memcmp(t,mine,64),"part transform differs from 0x6E9130");
        }
    }
    calls.clear();
    RunStock(l);   // 原版跑完后的节点 / 并集，与计算结果对比
    for(std::size_t i=0;i<l.containers.size();++i) {
        const Result& r=results[i];
        auto* const k=l.containers[i]+kCCompound;
        for(unsigned j=0;j<r.actionCount;++j)
            if(r.actions[j].mode==1)   // 原版 0x109B50 写进节点的矩阵（同一节点多个 part 时最后一个）
                for(unsigned q=r.actionCount;q-->0;)
                    if(r.actions[q].mode==1 && r.actions[q].target==r.actions[j].target) {
                        CHECK(!std::memcmp(static_cast<unsigned char*>(r.actions[q].target)+kNodeMatrix,r.actions[q].m,64),"node matrix differs");
                        break;
                    }
        for(unsigned j=0;j<r.nodeCount;++j) {
            ++nodesSeen;
            const auto* const node=static_cast<const unsigned char*>(r.nodes[j].node);
            for(unsigned axis=0;axis<4;++axis)
                CHECK(r.nodes[j].position[axis]==static_cast<double>(At<float>(node,kNodePos+4*axis)),"prepared position differs");
            CHECK(!std::memcmp(static_cast<unsigned char*>(r.nodes[j].node)+kNodeBox,r.nodes[j].box,32),"node box differs");
        }
        if(r.compound && r.any)CHECK(!std::memcmp(k+kKAabb,r.aabb,32),"union differs");
    }
    std::printf("pure compute: %zu containers, %u mode-2 parts, %u mode-1 parts, %u nodes bit-identical\n",l.containers.size(),parts2,parts1,nodesSeen);
}

// ② ③ 登记 + 提交 == 原版；0 / 1 / 8 线程、两种 MXCSR
void Equivalence(World& w) {
    for(const unsigned csr:{0x1F80u,0x9FC0u}) {
        const unsigned saved=_mm_getcsr();
        _mm_setcsr(csr);
        calls.clear();
        RunStock(Build(w,23,400,24,false));
        const Snapshot ref=Take(w);
        _mm_setcsr(saved);
        if(csr==0x1F80u) {   // 覆盖面：原版走过的各条路径都要有
            unsigned bodies=0,nodes=0,activates=0,deactivates=0;
            for(std::size_t i=0;i<ref.log.size();) {
                const unsigned char tag=ref.log[i];
                if(tag=='A'){++activates;i+=13;}
                else if(tag=='D'){int n;std::memcpy(&n,&ref.log[i+1],4);++deactivates;i+=9+4*static_cast<std::size_t>(n);}
                else if(tag=='P'){int flag;std::memcpy(&flag,&ref.log[i+85],4);(flag ? nodes : bodies)++;i+=89;}
                else {CHECK(false,"unexpected Havok call %c (0x11B0B20's added-body path)",tag);break;}
            }
            const Layout l=Build(w,23,400,24,false);
            unsigned active2=0,nan=0;
            for(auto* c:l.containers) {
                auto* const parts=At<unsigned char*>(c,kCParts);
                for(std::uint64_t i=0;i<At<std::uint64_t>(c,kCPartCount);++i)active2+=parts[i*kPartStride+kPartActive] && At<unsigned>(parts+i*kPartStride,kPartMode)==2;
            }
            RunStock(l);
            for(auto* c:l.containers)nan+=At<float>(c+kCCompound,kKAabb)==-1.0f && At<float>(c+kCCompound,kKAabb+16)==1.0f;
            std::printf("coverage: %u body poses set, %u skipped (at rest and unchanged), %u node poses, %u activations, %u deactivations, %u NaN unions\n",
                        bodies,active2-bodies,nodes,activates,deactivates,nan);
            CHECK(bodies && active2>bodies && nodes && activates && deactivates && nan,"a stock path is not covered");
            // 反向对照：少跑一个容器必须被 Same 判为不同
            calls.clear();
            const Layout m=Build(w,23,400,24,false);
            const auto stock=reinterpret_cast<void(*)(void*)>(image+kBonesToProxies);
            for(std::size_t i=0;i+1<m.containers.size();++i)stock(m.containers[i]);
            CHECK(!Same(ref,Take(w),"negative control (expected)"),"comparison cannot tell a skipped container");
        }
        for(const unsigned threads:{0u,1u,8u}) {
            for(unsigned mode:{0u,1u,2u})for(const bool shadow:{false,true}) {
                auto* const e=new Engine();
                CHECK(e->Init(image,threads),"engine init");
                unsigned mismatches=0;
                static unsigned* counter;counter=&mismatches;
                if(shadow){e->shadowEvery=1;e->onMismatch=[](void*,const char* what,const char* when){std::printf("  mismatch %s (%s)\n",what,when);++*counter;};}
                const Layout l=Build(w,23,400,24,false);
                calls.clear();
                _mm_setcsr(csr);
                RunEngine(*e,l,mode);
                _mm_setcsr(saved);
                CHECK(Same(ref,Take(w),"engine"),"engine with %u threads (MXCSR %X, shadow %d) differs from stock",threads,csr,shadow);
                CHECK(e->stats.captures==(mode==1 ? 400u : mode==2 ? 200u : 0u) && !e->stats.captureFallback,
                      "capture count %u, mode %u",e->stats.captures,mode);
                CHECK(e->stats.committed==l.containers.size() && e->stats.handedBack==0,"committed %u of %zu",e->stats.committed,l.containers.size());
                CHECK(!shadow || (e->stats.shadowed>0 && mismatches==0 && e->stats.mismatches==0),"shadow %u checked %u mismatched",e->stats.shadowed,mismatches);
                e->Shutdown();
                delete e;
            }
        }
    }
    std::puts("register + commit: 400 containers identical to stock (memory and Havok calls), 0/1/8 threads, 2 MXCSR modes, shadow clean");
}

void NativeReader(World& w) {
    const unsigned saved=_mm_getcsr();
    for(const unsigned controls:{0x1F80u,0x9FC0u,0x3F80u}) {
        _mm_setcsr(controls);
        const auto stock=WithNativeReader(w);
        calls.clear();
        RunStock(stock);
        const auto ref=Take(w);
        const auto expected=velocityCalls;
        CHECK(expected>0,"active bodies reached the native velocity solve");
        for(const unsigned method:{0u,1u,2u,3u}) {
            Engine e;
            CHECK(e.Init(image,method ? 4u : 0u),"engine for stock reader paths");
            CHECK(e.stock.bodyQuaternion && e.stock.bodyMove && e.stock.reader,"optional signatures present");
            e.shadowEvery=4;
            if(method==2)e.stock.bodyQuaternion=nullptr;
            if(method==3)e.stock.reader=nullptr;
            const auto l=WithNativeReader(w);
            calls.clear();
            RunEngine(e,l,method==0 ? 0u : 1u);
            CHECK(velocityCalls==expected && Same(ref,Take(w),"active bodies"),
                  "stock reader differs, path %u, MXCSR %#x",method,controls);
            const auto& b=e.stats.bodies;
            CHECK(b.unchanged && (method==3 ? b.direct==0 : b.direct==b.unchanged+b.prepared+b.native),
                  "unexpected direct read count for stock reader path %u",method);
            CHECK(method==2 ? !b.prepared && b.native>expected : b.prepared>expected && !b.native,
                  "active and detached calls on the selected rotation path %u",method);
            CHECK(!e.disabled && !e.stats.mismatches && e.stats.committed==l.containers.size(),
                  "native reader did not preserve signed callback order");
            e.Shutdown();
        }
    }
    _mm_setcsr(0x1F80);
    {
        const auto l=WithNativeReader(w);
        Engine e;
        CHECK(e.Init(image,0),"late MXCSR fixture");
        // A different rounding mode at commit must re-enter the full
        // setter. Unmasked exceptions must disable speculative work.
        e.Open();
        for(auto* c:l.containers)e.Register(c,true);
        _mm_setcsr(0x3F80);
        e.Close();
        CHECK(e.stats.bodies.native && !e.stats.bodies.prepared,"wrong control word reused a quaternion");
        _mm_setcsr(0x1F00);
        const auto disabled=RotationControls(e.stock);
        _mm_setcsr(0x1F80);
        CHECK(!disabled,"unmasked invalid-operation exception still speculates");
        e.Shutdown();
    }
    {
        Engine e;
        CHECK(e.Init(image,0),"changed reader slots");
        const auto l=WithNativeReader(w);
        e.stock.readMotion=nullptr;
        RunEngine(e,l,1);
        CHECK(!e.stats.bodies.direct && e.stats.bodies.prepared,"changed slot ignored by stock reader guard");
        e.Shutdown();
    }
    _mm_setcsr(saved);
    std::puts("native reader: active velocities and detached transforms identical, 3 MXCSR controls, 4 paths");
}

unsigned nodeCalls=0;
void ForwardNode(void* compound,void* node,const void* matrix) {
    ++nodeCalls;
    reinterpret_cast<NodeWrite>(image+kSetNodeMatrix)(compound,node,matrix);
}

void SpanWrites(World& w) {
    const auto stock=ResolveStock(image);
    for(unsigned n:{2u,3u,0u}){
        const auto steps=[n](unsigned i){return n?n:1+i%3;};
        const auto reference=WithNativeReader(w);
        BodyStats stats{};
        calls.clear();
        unsigned index=0;
        for(auto* c:reference.containers){
            auto route=stock;
            route.stepDt*=static_cast<float>(steps(index++));
            Immediate(route,c,route.setNodeMatrix,stats,route.stepDt);
        }
        CHECK(velocityCalls>0,"span reference must exercise velocity writes");
        const auto ref=Take(w);
        for(bool capture:{false,true})for(unsigned workers:{0u,8u}){
            Engine e;
            CHECK(e.Init(image,workers),"span init");
            const auto l=WithNativeReader(w);
            calls.clear();
            e.Open();
            index=0;
            for(auto* c:l.containers){
                e.span=steps(index++);
                e.Register(c,capture);
            }
            e.Close();
            CHECK(Same(ref,Take(w),"proxy velocity"),
                  "span %s workers=%u capture=%d",n==0?"mixed":n==2?"2":"3",workers,capture);
            CHECK(e.span==1 && e.stats.committed==index && !e.stats.spanDirect && !e.stats.handedBack,
                  "span close and commit");
            e.Shutdown();
        }
    }
    enum class Route { duplicate,capacity,outside,foreign,freeze };
    for(auto path:{Route::duplicate,Route::capacity,Route::outside,Route::foreign,Route::freeze}){
        const bool drain=path==Route::duplicate || path==Route::capacity;
        const auto reference=WithNativeReader(w);
        BodyStats stats{};
        calls.clear();
        if(path==Route::foreign)stock.bonesToProxies(reference.containers[0]);
        else{
            Immediate(stock,reference.containers[0],stock.setNodeMatrix,stats,stock.stepDt*3.f);
            if(drain)Immediate(stock,reference.containers[path==Route::capacity?1:0],stock.setNodeMatrix,stats,stock.stepDt*3.f);
        }
        const auto ref=Take(w);
        const auto l=WithNativeReader(w);
        Engine e;
        CHECK(e.Init(image,0),"direct init");
        calls.clear();
        e.Open();
        if(path==Route::outside)e.Close();
        e.span=3;
        if(drain){
            // Force hand-back while Register drains the previous batch.
            e.Register(l.containers[0]);
            unsigned claimed=0;
            CHECK(e.TryClaim(claimed) && claimed==0,"span drain claim");
            e.Run(claimed);
            e.tasks[0].shadowFailed=true;
            if(path==Route::capacity)e.arena.used.store(Engine::kArenaBytes);
            e.Register(l.containers[path==Route::capacity?1:0]);
            const auto why=path==Route::capacity?Reason::kCapacity:Reason::kDuplicate;
            CHECK(e.stats.flushes[static_cast<unsigned>(why)]==1 && e.stats.handedBack==1,"span drain");
        }else if(path==Route::foreign){
            struct Context {Engine* e;unsigned char* c;} ctx{&e,l.containers[0]};
            HANDLE thread=CreateThread(nullptr,0,[](void* p)->DWORD{
                auto& x=*static_cast<Context*>(p);
                x.e->Register(x.c);
                return 0;
            },&ctx,0,nullptr);
            WaitForSingleObject(thread,INFINITE);
            CloseHandle(thread);
        }else if(path==Route::freeze){
            e.arena.size=0;
            e.Register(l.containers[0],true);
            CHECK(e.stats.captureFallback==1,"freeze fallback");
        }else e.Register(l.containers[0]);
        e.Close();
        CHECK(e.stats.spanDirect==(drain?2u:path==Route::foreign?0u:1u) && e.span==1,
              "span direct count %u route %u",e.stats.spanDirect,static_cast<unsigned>(path));
        CHECK(Same(ref,Take(w),"span direct"),"direct route %u",static_cast<unsigned>(path));
        e.Shutdown();
    }
}

void ImmediateBodies(World& w) {
    const auto stock=ResolveStock(image);
    const auto saved=_mm_getcsr();
    for(unsigned controls:{0x1F80u,0x9FC0u,0x3F80u})for(bool native:{false,true}) {
        const auto setup=[&]() {return native ? WithNativeReader(w) : Build(w,53,160,40,false);};
        _mm_setcsr(controls);
        const auto initial=setup();
        calls.clear();
        RunStock(initial);
        const auto ref=Take(w);
        const auto same=setup();
        calls.clear();nodeCalls=0;
        BodyStats stats{};
        for(auto* c:same.containers)Immediate(stock,c,&ForwardNode,stats,stock.stepDt);
        CHECK(nodeCalls && Same(ref,Take(w),"synchronous body stream"),"synchronous stream changed at MXCSR %x",controls);
        CHECK(native ? stats.direct!=0 : stats.direct==0,"foreign motion reader not preserved");
    }
    _mm_setcsr(saved);
    const auto prepare=[&]() -> unsigned char* {
        const auto l=WithNativeReader(w,8,24);
        for(auto* c:l.containers) {
            const auto n=At<std::uint64_t>(c,kCPartCount);
            if(n<2)continue;
            auto* const parts=At<unsigned char*>(c,kCParts);
            for(std::uint64_t i=0;i<n;++i) {
                auto* const p=parts+i*kPartStride;
                p[kPartActive]=static_cast<unsigned char>(i<2);
                if(i>=2)continue;
                const unsigned mode=2,id=static_cast<unsigned>(i)+1;
                std::memcpy(p+kPartMode,&mode,4);
                std::memcpy(At<unsigned char*>(p,kPartBody)+kBodyId,&id,4);
                const float moving=1.0f;
                std::memcpy(w.h->packedMotions+((id*7)%kIds)*0x80+0x60,&moving,4);
            }
            nextBind=At<float*>(parts+kPartStride,kPartBind);
            return c;
        }
        return nullptr;
    };
    auto* c=prepare();
    CHECK(c,"two active bodies available");
    if(!c)return;
    calls.clear();stock.bonesToProxies(c);
    CHECK(!nextBind && velocityCalls==2,"first callback changed the later bind");
    const auto ref=Take(w);
    c=prepare();
    BodyStats stats{};
    calls.clear();Immediate(stock,c,stock.setNodeMatrix,stats,stock.stepDt);
    CHECK(!nextBind && velocityCalls==2 && Same(ref,Take(w),"write before next bind"),
          "next body must see a binding changed by the preceding callback");
    std::puts("synchronous vehicle/fortress: live bindings, original velocity and node writes, 3 MXCSR controls");
}

void SmallPoseWake(World& w) {
    // A real semaphore with the worker deliberately held outside the
    // whole window. This makes both the signal count and the in-order
    // game-thread rescue deterministic, even on a single-core runner.
    Engine e;
    if(!e.Init(image,0)){CHECK(false,"sleeping worker fixture");return;}
    const auto l=Build(w,51,5,8,false);
    calls.clear();RunStock(l);
    const auto ref=Take(w);
    Build(w,51,5,8,false);
    calls.clear();
    e.threadCount=1;
    e.sleepers.store(1);
    e.Open();
    e.Register(l.containers[0],true);
    CHECK(e.Backlog() && e.pending==1 && e.stats.heldSignals==1 && !e.stats.wakeCalls &&
          WaitForSingleObject(e.nap,0)==WAIT_TIMEOUT,"single frozen task is published without a wake");
    e.Flush(Reason::kBoxQuery);
    CHECK(!e.pending && !e.Backlog() && e.stats.committed==1 && e.stats.ranByGame==1,
          "same original query boundary even with sleeping workers");
    e.Register(l.containers[1],true);
    e.Register(l.containers[2],true);
    CHECK(e.pending==2 && e.stats.wakeCalls==1 && !e.sleepers.load() &&
          WaitForSingleObject(e.nap,0)==WAIT_OBJECT_0,"second pending pose signals the sleeper exactly once");
    e.Flush(Reason::kDelete);
    e.sleepers.store(1);
    e.Register(l.containers[3],false);
    CHECK(e.stats.wakeCalls==2 && WaitForSingleObject(e.nap,0)==WAIT_OBJECT_0,"live input always wakes immediately");
    e.Flush(Reason::kPlugin);
    e.sleepers.store(1);
    e.Register(l.containers[4],true);
    e.Close();
    CHECK(e.stats.committed==5 && e.stats.ranByGame==5 && e.stats.heldSignals==3 &&
          Same(ref,Take(w),"wake policy"),"all work and original callback order retained");
    const auto large=Build(w,41,32,96,false);
    unsigned char* big=nullptr;
    for(auto* c:large.containers)if(At<std::uint64_t>(c,kCPartCount)>80){big=c;break;}
    CHECK(big,"large body fixture");
    if(big) {
        e.Open();
        e.Register(big,true);
        CHECK(e.tasks[0].r.actionCount>Engine::kSmallPose && e.stats.wakeCalls==3 &&
              WaitForSingleObject(e.nap,0)==WAIT_OBJECT_0,"large captured pose always wakes immediately");
        e.Close();
    }
    e.threadCount=0;
    e.sleepers.store(0);
    e.Shutdown();
    std::puts("small poses: first job claimable, second wakes, live and large jobs wake immediately");
}

// The single worker cannot pass the selected point until the test publishes work or starts shutdown.
struct PausedWorker : Engine {
    HANDLE arrived=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    HANDLE proceed=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    Point target;
    explicit PausedWorker(Point point):target(point) {
        pauseAt=[](Engine& engine,Point here) {
            auto& self=static_cast<PausedWorker&>(engine);
            if(here!=self.target)return;
            SetEvent(self.arrived);
            WaitForSingleObject(self.proceed,INFINITE);
        };
    }
    ~PausedWorker() {
        if(arrived)CloseHandle(arrived);
        if(proceed)CloseHandle(proceed);
    }
    bool Start() {
        if(!arrived || !proceed || !Init(image,1) || threadCount!=1) {
            CHECK(false,"paused worker init");
            Shutdown();
            return false;
        }
        WaitForSingleObject(arrived,INFINITE);
        return true;
    }
    void ResumeAt(Point next) {
        target=next;
        SetEvent(proceed);
    }
    void Advance(Point next) {
        ResumeAt(next);
        WaitForSingleObject(arrived,INFINITE);
    }
    void Completed(unsigned count) {
        CHECK(pending==count && stats.ranByGame==0 && stats.committed==0,"tasks still pending before Flush");
        for(unsigned i=0;i<count;++i) {
            const auto& task=tasks[i];
            CHECK(task.done.load(std::memory_order_acquire) && task.r.status==kOk &&
                  task.ranOn==GetThreadId(threads[0]) && task.ranOn!=gameThread,
                  "worker must finish task %u before Flush",i);
        }
    }
};

void SleepInterleavings(World& w) {
    using Point=Engine::Point;
    for(Point point:{Point::beforeRegister,Point::registered}) {
        PausedWorker e(point);
        if(!e.Start())return;
        const auto l=Build(w,51,2,8,false);
        calls.clear();
        e.Open();
        e.Register(l.containers[0]); // live input always calls WakeFor
        const bool signalled=point==Point::registered;
        CHECK(e.stats.wakeCalls==(signalled ? 1u : 0u) && !e.sleepers.load(),"wake only after registration");
        // Without a signal, the next wait must be AFTER the task. With a signal, the first wait consumes it.
        e.Advance(signalled ? Point::beforeRegister : Point::beforeWait);
        e.Completed(1);
        CHECK(e.sleepers.load()==(signalled ? 0 : 1) && WaitForSingleObject(e.nap,0)==WAIT_TIMEOUT,
              "no extra sleeper or semaphore permit");
        e.Close();
        SetEvent(e.proceed);
        e.Shutdown();
    }
    {
        PausedWorker e(Point::beforeWait);
        if(!e.Start())return;
        const auto l=Build(w,51,3,8,false);
        calls.clear();
        e.watchOn.store(true);
        e.Open();
        e.Register(l.containers[0]);
        e.ResumeAt(Point::leavingWatch);
        while(!e.watch.load())_mm_pause();
        e.Completed(1);
        e.Close();
        WaitForSingleObject(e.arrived,INFINITE);
        e.watchOn.store(false);
        e.stats.Reset();
        e.Open();
        e.Register(l.containers[1],true);
        e.Register(l.containers[2],true);
        CHECK(e.watch.load() && !e.stats.watched,"previous watcher cannot suppress wakes in the off window");
        e.Advance(Point::beforeWait);
        e.Completed(2);
        CHECK(!e.watch.load(),"departing watcher rechecked the new queue");
        e.Close();
        SetEvent(e.proceed);
        e.Shutdown();
    }
    for(Point point:{Point::beforeRegister,Point::registered,Point::beforeWait}) {
        PausedWorker e(point);
        if(!e.Start())return;
        HANDLE worker=nullptr;
        CHECK(DuplicateHandle(GetCurrentProcess(),e.threads[0],GetCurrentProcess(),&worker,SYNCHRONIZE,FALSE,0),
              "keep a wait handle across Shutdown");
        std::thread release([&] {
            while(!e.stop.load() || e.sleepers.load())_mm_pause();
            SetEvent(e.proceed);
        });
        e.Shutdown();
        release.join();
        CHECK(!e.threadCount && !e.sleepers.load() && !e.waiting.load() && WaitForSingleObject(worker,0)==WAIT_OBJECT_0,
              "shutdown joined the paused worker");
        if(worker)CloseHandle(worker);
    }
    std::puts("sleep interleavings: publish before/after registration, departing watcher, shutdown");
}

void WatchedPoses(World& w) {
    {
        Engine e;
        if(!e.Init(image,0)){CHECK(false,"watch semaphore fixture");return;}
        e.threadCount=1;
        for(bool enabled:{true,false})for(bool watching:{true,false}) {
            e.watchOn.store(enabled);
            e.watch.store(watching);
            e.stats.Reset();
            e.sleepers.store(1);
            const auto l=Build(w,51,18,8,false);
            calls.clear();
            e.Open();
            const unsigned held=enabled && watching ? 16u : 1u;
            for(unsigned i=0;i<held;++i)e.Register(l.containers[i],true);
            CHECK(e.pending==held && !e.stats.wakeCalls && e.stats.watched==(enabled && watching ? 16u : 0u) &&
                  e.stats.heldSignals==(enabled && watching ? 0u : 1u) && WaitForSingleObject(e.nap,0)==WAIT_TIMEOUT,
                  "unexpected signal or count for %u frozen poses",held);
            e.Register(l.containers[held],true);
            CHECK(e.stats.wakeCalls==1 && !e.sleepers.load() && WaitForSingleObject(e.nap,0)==WAIT_OBJECT_0,
                  "pose %u must wake the sleeper",held+1);
            e.Flush(Reason::kBoxQuery);
            // Keep the backlog at one so the upper bound cannot mask a missing small-pose check.
            e.sleepers.store(1);
            e.Register(l.containers[17],false);
            CHECK(e.stats.wakeCalls==2 && WaitForSingleObject(e.nap,0)==WAIT_OBJECT_0,
                  "live input must wake immediately (watch=%d)",watching);
            e.Close();
            const auto large=Build(w,41,32,96,false);
            unsigned char* big=nullptr;
            for(auto* c:large.containers)if(At<std::uint64_t>(c,kCPartCount)>80){big=c;break;}
            CHECK(big,"large watched pose fixture");
            if(big) {
                e.sleepers.store(1);
                e.Open();
                e.Register(big,true);
                CHECK(e.tasks[0].r.actionCount>Engine::kSmallPose && e.stats.wakeCalls==3 &&
                      WaitForSingleObject(e.nap,0)==WAIT_OBJECT_0,"large pose must wake immediately (watch=%d)",watching);
                e.Close();
            }
        }
        e.threadCount=0;
        e.sleepers.store(0);
        e.Shutdown();
    }

    // Even 200 containers with 24 parts and 11 nodes fit in 8 MiB. Compare the entire fixture on every window.
    const auto savedSize=w.size;
    w.size=std::size_t{8}<<20;
    for(unsigned workers:{1u,2u,8u}) {
        Engine e;
        if(!e.Init(image,workers)){CHECK(false,"watch pool init");continue;}
        CHECK(e.threadCount==workers,"watch pool expected %u workers",workers);
        if(e.threadCount!=workers){e.Shutdown();continue;}
        e.watchOn.store(true);
        // Nobody has a wake permit AND everyone has passed the backlog recheck. The second pose must wake one.
        const auto parked=[&] {
            while(e.sleepers.load()!=static_cast<int>(workers) || e.waiting.load()!=workers)_mm_pause();
        };
        parked();
        std::mt19937 rng(53);
        for(unsigned window=0;window<500;++window) {
            const unsigned count=window ? 1+rng()%200 : 2+rng()%199;
            const unsigned seed=rng();
            calls.clear();
            RunStock(Build(w,seed,count,24,false));
            const auto ref=Take(w);
            const auto l=Build(w,seed,count,24,false);
            calls.clear();
            e.stats.Reset();
            e.Open();
            for(unsigned i=0;i<count;++i) {
                e.Register(l.containers[i],true);
                // Force one actual watch before testing its release, even if the caller usually wins every claim.
                if(!window && i==0)continue;
                if(!window && i==1)while(!e.watch.load())_mm_pause();
                if(rng()%13==0)e.Flush(Reason::kBoxQuery);
            }
            e.Close();
            parked();
            CHECK(!e.watch.load(),"watch still set after Close: workers=%u window=%u",workers,window);
            CHECK(e.stats.registered==count && e.stats.committed==e.stats.registered,
                  "watch commit count: workers=%u window=%u",workers,window);
            CHECK(Same(ref,Take(w),"watched poses"),"watch mismatch: workers=%u window=%u",workers,window);
        }
        e.Shutdown();
    }
    w.size=savedSize;
    std::puts("watched poses: wake boundaries, stock memory and calls, idle pool after 500 windows each with 1/2/8 workers");
}

void SparseArena() {
    Engine e;
    if(!e.Init(image,0)){CHECK(false,"sparse arena init");return;}
    MEMORY_BASIC_INFORMATION info{};
    CHECK(e.arena.size==Engine::kArenaBytes && e.shadowArena.size==Engine::kShadowArenaBytes,
          "full size reserved for both arenas");
    CHECK(e.arena.committed.load()==4*Arena::kBlock && !e.shadowArena.committed.load(),
          "only the 256 KiB hot prefix is committed");
    CHECK(VirtualQuery(e.arena.base,&info,sizeof(info)) && info.State==MEM_COMMIT &&
          info.RegionSize>=4*Arena::kBlock,"initial prefix is writable storage");
    CHECK(VirtualQuery(e.arena.base+4*Arena::kBlock,&info,sizeof(info)) && info.State==MEM_RESERVE,
          "unreached main arena has no commit charge");
    CHECK(VirtualQuery(e.shadowArena.base,&info,sizeof(info)) && info.State==MEM_RESERVE,
          "disabled reference checks cost no committed data pages");
    constexpr unsigned threads=8;
    constexpr std::size_t bytes=2*Arena::kBlock-16;
    std::array<unsigned char*,threads> results{};
    std::thread workers[threads];
    std::atomic<bool> go{false};
    for(unsigned i=0;i<threads;++i)workers[i]=std::thread([&,i]{
        while(!go.load(std::memory_order_acquire))_mm_pause();
        results[i]=static_cast<unsigned char*>(e.arena.Take(bytes));
        if(results[i])std::memset(results[i],static_cast<int>(i+1),bytes);
    });
    go.store(true,std::memory_order_release);
    for(auto& worker:workers)worker.join();
    for(unsigned i=0;i<threads;++i) {
        const auto* p=results[i];
        CHECK(p && p[0]==i+1 && p[bytes-1]==i+1 &&
              std::all_of(p,p+bytes,[i](unsigned char b){return b==i+1;}),
              "separate committed chunk %u",i);
    }
    CHECK(e.arena.committed.load()==threads*2*Arena::kBlock,"worker growth commits just the required blocks");
    CHECK(!e.arena.Take(Engine::kArenaBytes) && !e.arena.Take(~std::size_t{0}),"arena exhaustion hands back");
    e.arena.used.store(0);
    CHECK(e.arena.Take(bytes)==e.arena.base && e.arena.committed.load()==threads*2*Arena::kBlock,
          "next batch reuses existing pages at the same address");
    CHECK(e.shadowArena.Take(sizeof(Result)) && e.shadowArena.committed.load()==Arena::kBlock,
          "first reference lazily commits one block");
    CHECK(!e.shadowArena.Grow(e.shadowArena.size+1),"cannot grow beyond reserved shadow space");
    e.Shutdown();
    CHECK(!e.arena.committed.load() && !e.shadowArena.committed.load(),"both arenas released");
    std::puts("sparse arena: 256 KiB initial commit, full 18 MiB capacity, parallel extensions and reuse");
}

void DetachedPose(World& w) {
    Engine e;
    CHECK(e.Init(image,0),"capture fixture init");
    const auto l=Build(w,97,300,40,false);
    std::vector<Result> reference(l.containers.size());
    e.Open();
    for(std::size_t i=0;i<l.containers.size();++i) {
        e.Register(l.containers[i],true);
        auto& result=reference[i];
        result.status=Compute(e.stock,l.containers[i],result,e.shadowArena);
    }
    // Poison every live pose, node, body and container. The worker must
    // finish using only its frozen input, even when no worker ran yet.
    DWORD was=0;
    const auto bytes=(w.used+4095)&~std::size_t{4095};
    CHECK(VirtualProtect(w.base,bytes,PAGE_NOACCESS,&was),"hide native input");
    unsigned index=0,finished=0;
    while(e.TryClaim(index)) {
        e.Run(index);
        const auto& result=e.tasks[index].r;
        CHECK(result.status==kOk && SameResult(result,reference[index],nullptr),
              "captured result changed for inaccessible game data, task %u",index);
        ++finished;
    }
    DWORD ignored;
    CHECK(VirtualProtect(w.base,bytes,was,&ignored),"restore native input");
    CHECK(finished==l.containers.size(),"finished %u captured tasks",finished);
    e.Close();
    CHECK(e.stats.committed==finished && !e.stats.handedBack,"all captured tasks committed");
    e.Shutdown();
    CHECK(!e.tasks && !e.pendingSet && !e.arena.base,"fixture releases task storage");
    std::puts("captured compute: 300 frozen inputs bit-identical with all native memory inaccessible");
}

// HumanBase can advance a pose during the async window. The worker and
// Havok must see the registration pose. A corrupt snapshot must still
// fail the reference check and go back to the native path.
void FrozenRepose(World& w) {
    enum class Change { kAnimation,kCorrupt,kRebind };
    for(const auto change:{Change::kAnimation,Change::kCorrupt,Change::kRebind}) {
        Engine e;
        CHECK(e.Init(image,0),"repose engine init");
        e.shadowEvery=1;
        const auto l=Build(w,97,40,24,false);
        unsigned char* c=nullptr;
        float* bone=nullptr;
        float* binding=nullptr;
        for(auto* current:l.containers) {
            const auto count=At<std::uint64_t>(current,kCPartCount);
            auto* const parts=At<unsigned char*>(current,kCParts);
            for(std::uint64_t i=0;i<count;++i) {
                auto* p=parts+i*kPartStride;
                if(!p[kPartActive])continue;
                const auto mode=At<unsigned>(p,kPartMode);
                if(mode!=1 && mode!=2)continue;
                if(mode==2) {
                    binding=At<float*>(p,kPartBind);
                    bone=reinterpret_cast<float*>(At<unsigned char*>(At<const void*>(binding,0x40),0)+0xB0);
                    c=current;
                }
                break;
            }
            if(c)break;
        }
        CHECK(c && bone,"repose fixture has a body target");
        if(!c || !bone){e.Shutdown();return;}
        calls.clear();
        if(change==Change::kRebind){bone[12]+=1000.0f;binding[12]+=100.0f;}
        e.stock.bonesToProxies(c);
        if(change==Change::kAnimation)bone[12]+=1000.0f;
        const auto ref=Take(w);
        Build(w,97,40,24,false);
        calls.clear();
        e.Open();
        e.Register(c,true);
        if(change==Change::kCorrupt)e.tasks[0].inputs.bones[0].matrix[12]+=1000.0f;
        else bone[12]+=1000.0f;
        if(change==Change::kRebind)binding[12]+=100.0f;
        e.Close();
        CHECK(Same(ref,Take(w),"repose"),"registration pose or native fallback lost");
        if(change!=Change::kAnimation) {
            CHECK(e.stats.mismatches==1 && e.stats.handedBack==1 && e.disabled && !e.stats.committed &&
                  !e.stats.poseAdvanced,"corrupt snapshot or changed bind was accepted");
        } else {
            CHECK(e.stats.captureChecked==1 && e.stats.poseAdvanced==1 && !e.stats.mismatches &&
                  !e.stats.handedBack && !e.disabled,"advance misidentified as mismatch");
        }
        e.Shutdown();
    }
    std::puts("repose: animation preserved, corruption and simultaneous binding changes rejected");
}

void AuditChanges(World& w) {
    static const unsigned char* owners[kIds];
    static bool retired=false;
    const auto lookup=[](unsigned id)->const void* {return retired ? nullptr : &owners[id%kIds];};
    const auto boneOf=[](const void* p) {
        const auto* bind=At<const void*>(p,kPartBind);
        return At<unsigned char*>(At<const void*>(bind,0x40),0)+0xB0;
    };
    for(unsigned workers:{0u,2u}) {
        Engine e;
        CHECK(e.Init(image,workers) && e.threadCount==workers,"audit workers %u",workers);
        e.audit.imageBase=image;
        e.audit.imageSize=0x2000;
        e.audit.bodyOwner=lookup;
        const auto l=Build(w,97,40,24,false);
        std::vector<unsigned char*> containers;
        std::vector<unsigned char*> matrices;
        for(auto* c:l.containers) {
            const auto* parts=At<const unsigned char*>(c,kCParts);
            for(unsigned i=0;i<At<std::uint64_t>(c,kCPartCount);++i) {
                const auto* p=parts+i*kPartStride;
                const auto mode=At<unsigned>(p,kPartMode);
                if(!p[kPartActive] || (mode!=1 && mode!=2))continue;
                const auto id=At<unsigned>(At<const void*>(p,kPartBody),kBodyId);
                owners[id%kIds]=image+0x1000+containers.size()*8;
                containers.push_back(c);
                matrices.push_back(boneOf(p));
                break;
            }
            if(containers.size()==12)break;
        }
        CHECK(containers.size()==12,"audit needs twelve active poses");
        if(containers.size()!=12){e.Shutdown();return;}
        const auto run=[&](bool enabled) {
            e.stats.Reset();
            calls.clear();
            e.audit.enabled=enabled;
            e.Open();
            for(unsigned i=0;i<10;++i) {
                e.Register(containers[i],true);
                if(i==0 || i==9)matrices[i][63]^=1;
                if(i==4)e.Flush(Reason::kRayQuery);
            }
            e.Register(containers[10],false);
            CHECK(e.stats.changedOwn==(enabled ? 2u : 0u),"live registration ends the previous pose");
            for(unsigned i=0;i<10;++i)matrices[i][0]^=1;
            e.Register(containers[11],true);
            matrices[11][5]^=1;
            e.Close();
            CHECK(e.stats.committed==12 && !e.stats.handedBack && !e.stats.auditLost,"audit changed commit");
            CHECK(e.audit.samples.empty() && e.audit.bones.empty() && !e.audit.awaiting,"audit outlived close");
        };
        run(false);
        CHECK(!e.stats.changedOwn && !e.stats.changedLate && !e.stats.audited,"audit off");
        const auto ref=Take(w);
        Build(w,97,40,24,false);
        run(true);
        CHECK(Same(ref,Take(w),"audit"),"audit changed registered transforms or Havok calls");
        CHECK(e.stats.changedOwn==3 && e.stats.changedLate==10 && e.stats.audited==11,
              "audit own=%u late=%u total=%u",e.stats.changedOwn,e.stats.changedLate,e.stats.audited);
        for(unsigned i=0;i<Stats::kLateSamples;++i)
            CHECK(e.stats.lateOwners[i]==0x1000+i*8,"owner %u out of order",i);
        e.stats.Reset();
        e.Open();
        e.Register(containers[0],true);
        matrices[0][3]^=1;
        e.Flush(Reason::kPlugin);
        CHECK(e.stats.changedOwn==1 && !e.stats.changedLate,"explicit flush closes the own interval");
        matrices[0][3]^=1;
        e.Close();
        CHECK(e.stats.changedLate==1 && e.stats.audited==1 && !e.stats.lateOwners[1],
              "return to registration value after flush must count as late");
        e.Open();
        e.Register(containers[1],true);
        e.Flush(Reason::kDelete);
        retired=true;
        e.Close();
        retired=false;
        CHECK(e.stats.auditLost==1 && e.stats.audited==1 && e.stats.changedLate==1,
              "retired body counted as observed");
        e.Open();
        e.Register(containers[2],true);
        e.Flush(Reason::kBoxQuery);
        const auto count=At<std::uint64_t>(containers[2],kCPartCount);
        std::memset(containers[2]+kCPartCount,0,sizeof(count));
        e.Close();
        std::memcpy(containers[2]+kCPartCount,&count,sizeof(count));
        CHECK(e.stats.auditLost==2 && e.stats.audited==1 && e.stats.changedLate==1,
              "removed part counted as a bone write");
        e.Shutdown();
    }
    std::puts("PoseCommitAudit: own and late changes, query and explicit flush, retirement, first eight owners, 0/2 workers");
}

// 交回原版：工作线程异常（guard page，只触发一次）、part 过多。
void HandBack(World& w) {
    {
        // A corruption detected while Register flushes a duplicate must
        // immediately stop that very registration from publishing work.
        Engine e;
        CHECK(e.Init(image,0),"duplicate hand-back init");
        const auto l=Build(w,31,40,24,true);
        DWORD old=0;
        CHECK(VirtualProtect(l.faultBind,4096,PAGE_READWRITE|PAGE_GUARD,&old),"duplicate guard");
        e.Open();
        e.Register(l.containers[0]);
        e.Register(l.containers[0]);
        CHECK(e.disabled && !e.open && !e.pending && e.stats.faults==1 &&
              e.stats.registered==1 && e.stats.inlineCalls==1 && e.stats.handedBack==1,
              "fault during duplicate flush immediately disables publication");
        e.Close();e.Shutdown();
    }
    {
        calls.clear();
        RunStock(Build(w,31,40,24,false));
        const auto ref=Take(w);
        Engine e;
        CHECK(e.Init(image,0),"storage fallback init");
        // No arena storage at all is equivalent to a request that the
        // OS cannot satisfy. The original call must still run in order.
        e.arena.size=0;
        const auto l=Build(w,31,40,24,false);
        calls.clear();
        RunEngine(e,l,1);
        CHECK(e.stats.captureFallback && e.stats.overflows==e.stats.captureFallback &&
              e.stats.captureFallback+e.stats.committed==l.containers.size() &&
              Same(ref,Take(w),"storage pressure"),"preserve native output without scratch storage");
        e.Shutdown();
    }
    {
        calls.clear();
        RunStock(Build(w,31,40,24,true));
        const Snapshot ref=Take(w);
        auto* const e=new Engine();
        CHECK(e->Init(image,2),"engine init");
        static unsigned faults;faults=0;
        e->onFault=[](EXCEPTION_POINTERS*,void*){++faults;};
        const Layout l=Build(w,31,40,24,true);
        DWORD old;
        CHECK(VirtualProtect(l.faultBind,4096,PAGE_READWRITE|PAGE_GUARD,&old),"guard");
        calls.clear();
        RunEngine(*e,l);
        CHECK(Same(ref,Take(w),"fault"),"fault hand-back differs from stock");
        CHECK(faults==1 && e->stats.faults==1 && e->stats.handedBack==1 && e->disabled,"faults %u handed back %u",e->stats.faults,e->stats.handedBack);
        e->Open();CHECK(!e->open,"engine stays off after a fault");e->Close();
        e->Shutdown();delete e;
    }
    {
        calls.clear();
        RunStock(Build(w,37,3,1200,false));
        const Snapshot ref=Take(w);
        auto* const e=new Engine();
        CHECK(e->Init(image,2),"engine init");
        for(const bool capture:{false,true}) {
            const Layout l=Build(w,37,3,1200,false);
            calls.clear();
            e->stats.Reset();
            RunEngine(*e,l,capture ? 1u : 0u);
            CHECK(Same(ref,Take(w),"overflow"),"overflow hand-back differs from stock");
            unsigned big=0;for(auto* c:l.containers)big+=At<std::uint64_t>(c,kCPartCount)>kMaxParts;
            CHECK(e->stats.overflows==big,"overflows %u, containers over the limit %u",e->stats.overflows,big);
            CHECK(e->stats.captureFallback==(capture ? big : 0u),"overflow fallback captured exactly once");
        }
        e->Shutdown();delete e;
    }
    std::puts("hand-back: worker fault (guard page) and part overflow run the stock code, results identical");
}

// ④ flush 触发与过滤
std::uint64_t gateCalls=0;
void* gateSrc=nullptr;
unsigned gateArg=0;
void GateProbe(void* src,unsigned arg) noexcept {++gateCalls;gateSrc=src;gateArg=arg;}
void Triggers(World& w) {
    auto* const e=new Engine();
    CHECK(e->Init(image,2),"engine init");
    Layout l=Build(w,41,20,8,false);
    // 窗口外：现算
    e->Register(l.containers[0]);
    CHECK(e->stats.inlineCalls==1 && !e->pending,"outside the window runs inline");
    // 窗口内重复登记：先 flush（dup）
    e->Open();
    e->Register(l.containers[0]);
    e->Register(l.containers[1]);
    CHECK(e->pending==2 && e->IsPending(l.containers[0]) && e->IsPending(l.containers[1]) && !e->IsPending(l.containers[2]),"pending set");
    e->Register(l.containers[0]);
    CHECK(e->stats.flushes[static_cast<unsigned>(Reason::kDuplicate)]==1 && e->pending==1,"duplicate flush");
    // 别的线程登记：现算
    struct Ctx { Engine* e; unsigned char* c; } ctx{e,l.containers[3]};
    const HANDLE t=CreateThread(nullptr,0,[](void* p)->DWORD{auto* x=static_cast<Ctx*>(p);x->e->Register(x->c);return 0;},&ctx,0,nullptr);
    WaitForSingleObject(t,INFINITE);CloseHandle(t);
    CHECK(e->stats.inlineCalls==2 && e->pending==1,"other thread runs inline");
    // 插件 / 闸门 flush
    e->Flush(Reason::kRayQuery);
    CHECK(e->stats.flushes[static_cast<unsigned>(Reason::kRayQuery)]==1 && !e->pending && !e->IsPending(l.containers[0]),"explicit flush");
    e->Flush(Reason::kRayQuery);
    CHECK(e->stats.flushes[static_cast<unsigned>(Reason::kRayQuery)]==1,"flush with nothing pending is not counted");
    e->Close();
    e->Open();
    for(unsigned i=0;i<20;++i)e->Register(l.containers[i]);
    CHECK(e->pending==20,"20 pending");
    e->Flush(Reason::kPlugin);
    CHECK(e->stats.flushes[static_cast<unsigned>(Reason::kPlugin)]==1 && !e->pending,"plugin flush");
    e->Close();
    // 窗口结束
    e->Open();e->Register(l.containers[5]);e->Close();
    CHECK(e->stats.flushes[static_cast<unsigned>(Reason::kWindowEnd)]>=1 && !e->pending,"window end flush");
    CHECK(!e->stats.computeTicks.load() && !e->stats.commitTicks && !e->stats.waitTicks,
          "normal mode skips diagnostic timers");
    const unsigned original=e->stats.committed;
    unsigned expected=0;
    for(unsigned n=0;n<512;++n) {
        e->measure=(n&1)!=0;
        e->Open();
        const unsigned count=n%4==0 ? 20u : n%4;
        for(unsigned i=0;i<count;++i)e->Register(l.containers[i]);
        if(n%3==0)e->Flush(Reason::kPlugin);
        e->Close();
        expected+=count;
    }
    CHECK(e->stats.committed==original+expected && !e->pending && !e->stats.handedBack,
          "alternating single, short and multi-worker bursts commit once across windows");
    CHECK(e->stats.computeTicks.load()>0 && e->stats.commitTicks>0,"diagnostic timing survives toggles");
    e->Shutdown();delete e;

    // 容量：引擎任务表满
    {
        auto* const big=new Engine();
        CHECK(big->Init(image,0),"engine init");
        Layout lots=Build(w,43,Engine::kMaxTasks+5,0,false);
        calls.clear();
        RunEngine(*big,lots);
        CHECK(big->stats.flushes[static_cast<unsigned>(Reason::kCapacity)]==1 && big->stats.committed==Engine::kMaxTasks+5,"capacity flush %u",big->stats.flushes[static_cast<unsigned>(Reason::kCapacity)]);
        big->Shutdown();delete big;
    }

    // 过滤：层 5 / 6 互相碰；组号一律当会碰；与代理层都不碰的层不 flush
    std::uint32_t layers[32]{};
    layers[5]=(1u<<1)|(1u<<5);layers[6]=1u<<2;layers[1]=1u<<5;layers[2]=1u<<6;layers[9]=1u<<9;
    CHECK(FilterMayHitProxies(1,layers) && FilterMayHitProxies(2,layers) && FilterMayHitProxies(5,layers),"proxy layers");
    CHECK(!FilterMayHitProxies(9,layers) && !FilterMayHitProxies(3,layers),"unrelated layers");
    CHECK(FilterMayHitProxies(9|(1u<<16),layers),"group bits");
    layers[9]|=1u<<6;
    CHECK(FilterMayHitProxies(9,layers),"layer that collides with 6");

    // 闸门 cave 实跑：sub rsp,8; jmp cave ... cave 末尾回到 add rsp,8; ret。挪走的原字节 = mov rax,rcx（或 r8）。
    auto* const code=static_cast<unsigned char*>(VirtualAlloc(nullptr,4096,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    for(const Src src:{Src::kRcx,Src::kR8}) {
        std::memset(code,0xCC,4096);
        unsigned char* const entry=code;
        unsigned char* const back=code+64;
        unsigned char* const cave=code+128;
        const unsigned char movRaxRcx[]{0x48,0x89,0xC8},movRaxR8[]{0x4C,0x89,0xC0};
        const unsigned char* const displaced=src==Src::kRcx ? movRaxRcx : movRaxR8;
        static volatile std::uint32_t pending=0;
        const std::size_t n=BuildGateCave(cave,kCaveMax,&pending,src,0x1234,reinterpret_cast<const void*>(&GateProbe),displaced,3,back);
        CHECK(n>0,"cave built");
        const unsigned char head[]{0x48,0x83,0xEC,0x08,0xE9};
        std::memcpy(entry,head,5);
        const std::int32_t rel=static_cast<std::int32_t>(cave-(entry+9));
        std::memcpy(entry+5,&rel,4);
        const unsigned char tail[]{0x48,0x83,0xC4,0x08,0xC3};
        std::memcpy(back,tail,5);
        FlushInstructionCache(GetCurrentProcess(),code,4096);
        using Fn=void*(*)(void*,void*,void*);
        const auto fn=reinterpret_cast<Fn>(entry);
        void* const a=reinterpret_cast<void*>(0x1111);void* const c=reinterpret_cast<void*>(0x3333);
        gateCalls=0;
        void* r=fn(a,nullptr,c);
        CHECK(r==(src==Src::kRcx ? a : c) && gateCalls==0,"cave fast path");
        pending=1;
        r=fn(a,nullptr,c);
        CHECK(r==(src==Src::kRcx ? a : c) && gateCalls==1 && gateSrc==(src==Src::kRcx ? a : c) && gateArg==0x1234,"cave slow path");
        pending=0;
    }
    VirtualFree(code,0,MEM_RELEASE);
    std::puts("flush triggers: outside window / other thread inline, duplicate, explicit, capacity, window end, filter layers, gate cave ok");
}

// 真 EDF.dll 上的指纹与站点字节（安装前核对的同一份表）
void Signatures() {
    for(const auto& r:kCodeRanges)CHECK(Fnv1a64(image+r.begin,r.end-r.begin)==r.fnv,"fingerprint EDF+0x%X",r.begin);
    CHECK(!std::memcmp(image+kWindowOpen,kCallLock,5) && !std::memcmp(image+kWindowClose,kCallUnlock,5),"window calls");
    CHECK(!std::memcmp(image+kRegisterInsect,kCallInsect,5) && !std::memcmp(image+kRegisterHuman,kCallHuman,5),"register calls");
    for(const auto& r:kHumanoidPath)CHECK(Fnv1a64(image+r.begin,r.end-r.begin)==r.fnv,"humanoid path EDF+%X",r.begin);
    CHECK(Fnv1a64(image+kMonsterPath.begin,kMonsterPath.end-kMonsterPath.begin)==kMonsterPath.fnv,"monster path");
    const CodeRange hordePaths[]{
        kBasicAnimPath,kUfo507Path,kUfo515Path,kNephilaPath,
        kDeiroiFootPath,kMissilePath,kDeiroiPath,kUfoCarrierPath,kUfoMother511Path,
    };
    CHECK(OriginalSequence(image,hordePaths),"horde enemy slot5 paths");
    for(const unsigned site:{kRegisterBasicAnim,kRegisterUfo507,kRegisterUfo515,kRegisterNephila,
                             kRegisterDeiroiFoot,kRegisterMissile,kRegisterDeiroi,kRegisterUfoCarrier,kRegisterUfoMother511})
        CHECK(image[site]==0xE8 && site+5+static_cast<unsigned>(At<std::int32_t>(image,site+1))==kBonesToProxies,
              "horde register call EDF+0x%X",site);
    for(const auto& g:kGateSites)CHECK(!std::memcmp(image+g.site,g.bytes,g.size),"gate site EDF+0x%X",g.site);
    CHECK(OriginalSequence(image,kRotationCode) && OriginalSequence(image,kMotionCode) &&
          OriginalSequence(image,kParallelCommitCode) && OriginalSequence(image,kDeleteNoopCode),
          "ordered body, motion, parallel commit and delete-noop signatures");
    const CodeRange syncPaths[]{kVehiclePath,kFortressPath};
    CHECK(OriginalSequence(image,syncPaths) && !std::memcmp(image+kImmediateVehicle,kVehicleTail,sizeof(kVehicleTail)) &&
          image[kImmediateFortress]==0xE8 && image[kNodeWrite]==0xE8,"vehicle tail and synchronous fortress calls");
    const CodeRange changed[]{{kBodyQuaternion,0x98BF22,kRotationCode[1].fnv^1ull}};
    CHECK(!OriginalSequence(image,changed),"modified conversion refused");
    CHECK(At<unsigned char*>(image+kReader,0x70)==image+kIsAdded &&
          At<unsigned char*>(image+kReader,0x80)==image+kReadBody &&
          At<unsigned char*>(image+kReader,0xF8)==image+kReadMotion,"native reader slots");
    std::printf("signatures: %zu code ranges, all proxy calls and %u gate sites match\n",
                std::size(kCodeRanges)+std::size(kHumanoidPath)+1+std::size(hordePaths)+std::size(kRotationCode)+std::size(kMotionCode)+std::size(syncPaths),kGateCount);
}

double Median(std::array<double,5> v) {std::sort(v.begin(),v.end());return v[2];}
// Keep the same published actions for both commit routes. The
// benchmark includes live velocity writes, detached-body transforms,
// rest checks and node callbacks, but no new registration or worker time.
void CommitTiming(World& w) {
    const auto l=WithNativeReader(w,600,40);
    Engine e;
    if(!e.Init(image,0)){CHECK(false,"commit timing init");return;}
    e.Open();
    for(auto* c:l.containers)e.Register(c,true);
    unsigned index=0;
    while(e.TryClaim(index))e.Run(index);
    CHECK(e.pending==l.containers.size(),"commit timing keeps every body");
    Stock wrappers=e.stock;
    wrappers.reader=nullptr;wrappers.bodyQuaternion=nullptr;
    auto run=[&](const Stock& route) {
        BodyStats report{};
        calls.clear();
        for(unsigned i=0;i<e.pending;++i)Commit(route,e.tasks[i].c,e.tasks[i].r,report,false,false,route.stepDt);
        return report;
    };
    run(wrappers);
    const auto native=run(wrappers);
    const auto ref=calls;
    const auto prepared=run(e.stock);
    CHECK(calls==ref && native.native==prepared.prepared && native.unchanged==prepared.unchanged &&
          prepared.direct==prepared.prepared+prepared.unchanged,"same exact body calls in timing fixture");
    std::array<double,5> a{},b{};
    for(unsigned round=0;round<5;++round)for(unsigned pass=0;pass<2;++pass) {
        const auto fast=(round^pass)&1;
        const auto t0=std::chrono::steady_clock::now();
        for(unsigned rep=0;rep<8;++rep)run(fast ? e.stock : wrappers);
        (fast ? b : a)[round]=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-t0).count()/8;
    }
    std::printf("body commit: %u reads, %u rotated, %u unchanged; wrappers %.1f us -> prepared %.1f us (median of five)\n",
                prepared.direct,prepared.prepared,prepared.unchanged,Median(a),Median(b));
    e.Close();e.Shutdown();
}

// Test shape computeAabb callback matching real hknpShapeFunctions[type].computeAabb(shape, transform, outAabb[8]).
void FakeShapeComputeAabb(const void* shape,const void* body,float* out) noexcept {
    const auto* const s=static_cast<const float*>(shape);
    const auto* const m=static_cast<const float*>(body);
    const float hx=s[8],hy=s[9],hz=s[10];   // half extents stored at shape+0x20..0x28
    const float ex=std::fabs(m[0])*hx+std::fabs(m[4])*hy+std::fabs(m[8])*hz;
    const float ey=std::fabs(m[1])*hx+std::fabs(m[5])*hy+std::fabs(m[9])*hz;
    const float ez=std::fabs(m[2])*hx+std::fabs(m[6])*hy+std::fabs(m[10])*hz;
    out[0]=m[12]-ex;out[1]=m[13]-ey;out[2]=m[14]-ez;out[3]=0.0f;
    out[4]=m[12]+ex;out[5]=m[13]+ey;out[6]=m[14]+ez;out[7]=0.0f;
}

// Bit-exact differential test against REAL EDF.dll 0xE51570 + 0xDB0660 for detached static proxy commits,
// including tolerance early-outs, aliased bodies/nodes, linked/non-empty-listener fallbacks, and timing.
void ParallelDetachedCommit(World& w) {
    // Wire up the real shape-functions global in the private-mapped EDF.dll image.
    alignas(64) static unsigned char fakeShapeTable[32*0x100]{};
    using ComputeFn=void(*)(const void*,const void*,float*);
    const ComputeFn fn=&FakeShapeComputeAabb;
    for(unsigned t=0;t<32;++t)std::memcpy(fakeShapeTable+t*0x100+0x18,&fn,sizeof(fn));
    auto* const shapeGlobal=reinterpret_cast<unsigned char**>(image+kShapeFunctions);
    DWORD oldProt=0;
    CHECK(VirtualProtect(shapeGlobal,sizeof(void*),PAGE_READWRITE,&oldProt)!=0,"shape global writable");
    unsigned char* const savedShapeTable=*shapeGlobal;
    *shapeGlobal=fakeShapeTable;

    void* realWorldVtable[64]{};
    realWorldVtable[0x68/8]=reinterpret_cast<void*>(&WorldActivate);
    realWorldVtable[0x80/8]=reinterpret_cast<void*>(&WorldDeactivate);
    realWorldVtable[0x88/8]=image+kWorldSetPose;   // real EDF.dll 0xE51570!
    realWorldVtable[0xA0/8]=reinterpret_cast<void*>(&WorldOther);

    const auto buildReal=[&](unsigned seed,unsigned count,unsigned nodesPer,bool addAliases,bool linkPair,bool nonEmptyListener) {
        std::memset(w.base,0,w.size);
        w.used=0;
        Layout out;
        std::mt19937 rng(seed);
        // Allocate full 0x900-byte hknpWorld including table128 / table138 used by 0x11B0940 (bodyActivate).
        auto* const rawWorld=static_cast<unsigned char*>(w.Take(0x900,64));
        auto* const p4B8=static_cast<unsigned char*>(w.Take(0x60,16));
        std::memcpy(rawWorld+0x4B8,&p4B8,8);
        auto* const table128=static_cast<int*>(w.Take(kIds*12,16));
        auto* const table138=static_cast<int*>(w.Take(std::size_t{kWorldIds}*8,16));
        for(unsigned i=0;i<kWorldIds*2;++i)table138[i]=-1;
        std::memcpy(rawWorld+0x128,&table128,8);
        std::memcpy(rawWorld+0x138,&table138,8);
        const float invScale[4]{100.0f,100.0f,100.0f,0.0f};
        const float margin[4]{0.04f,0.04f,0.04f,0.0f};
        std::memcpy(rawWorld+0x5D0,invScale,16);
        std::memcpy(rawWorld+0x5F0,margin,16);
        void** vtPtr=realWorldVtable;
        std::memcpy(rawWorld+0x18,&vtPtr,8);
        void** motPtr=motionVtable;
        std::memcpy(rawWorld+0x20,&motPtr,8);
        if(nonEmptyListener) {
            // Set flag bit 1 only (0xE51683 checks [r13+0x760] & -4 == 0, while our gate checks == 0).
            const std::uint64_t flagOnly=2ull;
            std::memcpy(rawWorld+0x18+0x760,&flagOnly,8);
        }
        const unsigned totalBodies=count*(nodesPer+1)+16;
        auto* const bodyArr=static_cast<unsigned char*>(w.Take(std::size_t{totalBodies}*0xB0,4096));
        std::memcpy(rawWorld+0x38,&bodyArr,8);
        std::memcpy(rawWorld+0x40,&totalBodies,4);
        auto* const shapeObj=static_cast<unsigned char*>(w.Take(0x60,16));
        shapeObj[0x18]=3;
        const float halfExt[3]{0.45f,0.75f,0.35f};
        std::memcpy(shapeObj+0x20,halfExt,12);
        for(unsigned i=0;i<totalBodies;++i) {
            auto* const b=bodyArr+static_cast<std::size_t>(i)*0xB0;
            const unsigned id=0x01000000u|i;
            std::memcpy(b+0x50,&id,4);
            std::memcpy(b+0x84,&id,4);   // unlinked (linked == id)
            const unsigned flags=1u;     // static
            std::memcpy(b+0x54,&flags,4);
            b[0x88]=0;                   // detached
            std::memcpy(b+0x78,&shapeObj,8);
            // Seed an initial orthonormal pose in body+0x00..0x4B.
            const float eye[16]{1,0,0,0, 0,1,0,0, 0,0,1,0, Uniform(rng,-50,50),Uniform(rng,-10,50),Uniform(rng,-50,50),0};
            std::memcpy(b,eye,64);
        }
        if(linkPair && totalBodies>4) {
            // Link bodies 1 and 2 into a 2-body detached ring: must fall back cleanly to stock 0xE51570!
            const unsigned id1=0x01000001u,id2=0x01000002u;
            std::memcpy(bodyArr+1*0xB0+0x84,&id2,4);
            std::memcpy(bodyArr+2*0xB0+0x84,&id1,4);
        }
        auto* const holder=static_cast<unsigned char*>(w.Take(0x60,16));
        std::memcpy(holder+kHolderWorld,&rawWorld,8);
        unsigned nextBody=1;
        const auto put=[](unsigned char* at,const void* v,std::size_t n){std::memcpy(at,v,n);};
        unsigned char* sharedBodyWrap=nullptr;
        unsigned char* sharedNode=nullptr;
        for(unsigned c=0;c<count;++c) {
            auto* const C=static_cast<unsigned char*>(w.Take(0x200,16));
            out.containers.push_back(C);
            auto* const owner=static_cast<unsigned char*>(w.Take(0x60,16));
            put(C+kCOwner,&owner,8);
            auto* const k=C+kCCompound;
            auto* const sentinel=static_cast<unsigned char*>(w.Take(0x20,16));
            put(k+kKNodes,&sentinel,8);
            auto* const wb=static_cast<unsigned char*>(w.Take(0x110,16));
            const unsigned wid=kWorldIds+c;
            put(wb+kBodyId,&wid,4);put(wb+kBodyHolder,&holder,8);
            put(k+kKWorldBody,&wb,8);
            auto* const cshape=static_cast<unsigned char*>(w.Take(sizeof(Shape),16));
            put(k+kKShape,&cshape,8);
            std::vector<unsigned char*> nodes;
            unsigned char* prev=sentinel;
            for(unsigned i=0;i<nodesPer;++i) {
                auto* const n=static_cast<unsigned char*>(w.Take(0xB0,16));
                put(prev,&n,8);prev=n;
                auto* nb=static_cast<unsigned char*>(w.Take(0x110,16));
                const unsigned bid=0x01000000u|(nextBody++);
                put(nb+kBodyId,&bid,4);put(nb+kBodyHolder,&holder,8);
                if(addAliases && c==10 && i==0)sharedBodyWrap=nb;
                if(addAliases && c==20 && i==0 && sharedBodyWrap)nb=sharedBodyWrap;   // cross-task body alias!
                if(addAliases && c==12 && i==0)sharedNode=n;
                put(n+kNodeBody,&nb,8);
                for(unsigned j=0;j<4;++j){const float f=Uniform(rng,-1,1);put(n+kNodeLocal+4*j,&f,4);}
                for(unsigned j=4;j<8;++j){const float f=Uniform(rng,0.1f,1);put(n+kNodeLocal+4*j,&f,4);}
                const float ident[16]{1,0,0,0, 0,1,0,0, 0,0,1,0, Uniform(rng,-50,50),Uniform(rng,0,20),Uniform(rng,-50,50),1};
                put(n+kNodeMatrix,ident,64);
                n[kNodeActive]=1;
                nodes.push_back(n);
            }
            put(prev,&sentinel,8);
            auto* const parts=static_cast<unsigned char*>(w.Take(std::size_t{nodesPer}*kPartStride+16,16));
            put(C+kCParts,&parts,8);
            const std::uint64_t pc=nodesPer;
            put(C+kCPartCount,&pc,8);
            for(unsigned i=0;i<nodesPer;++i) {
                auto* const p=parts+i*kPartStride;
                p[kPartActive]=1;
                const unsigned mode=1u;
                put(p+kPartMode,&mode,4);
                auto* const bind=static_cast<unsigned char*>(w.Take(0x50,16));
                auto* const slot=static_cast<unsigned char*>(w.Take(8,16));
                auto* const bone=static_cast<unsigned char*>(w.Take(0x100,16));
                // Make every 5th part unchanged (identical to initial body pose) to exercise the tolerance early-out!
                const float ident[16]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
                if(i%5==0) {
                    put(bind,ident,64);
                    const unsigned bid=At<unsigned>(At<void*>(nodes[i],kNodeBody),kBodyId)&0xFFFFFFu;
                    put(bone+0xB0,bodyArr+static_cast<std::size_t>(bid)*0xB0,64);
                } else {
                    for(unsigned j=0;j<16;++j){const float f=Uniform(rng,-1,1);put(bind+4*j,&f,4);}
                    for(unsigned j=0;j<16;++j){const float f=Uniform(rng,-2,2);put(bone+0xB0+4*j,&f,4);}
                }
                put(slot,&bone,8);put(bind+0x40,&slot,8);put(p+kPartBind,&bind,8);
                auto* targetNode=(addAliases && c==22 && i==0 && sharedNode) ? sharedNode : nodes[i];
                put(p+kPartNode,&targetNode,8);
                put(p+0xB8,&k,8);
            }
        }
        return out;
    };

    // 0. Direct gate refusal checks: active world+0x4B8, dynamic motionId, added body, linked body.
    {
        const auto l=buildReal(137,8,4,false,false,false);
        const Stock s=ResolveStock(image);
        auto* const rawWorld=w.base;   // first Take(0x900,64)
        auto* const w18=rawWorld+0x18;
        auto* const bodyArr=At<unsigned char*>(rawWorld,0x38);
        unsigned char* outBody=nullptr;
        CHECK(EligibleDetachedStaticBody(s,w18,0x01000001u,outBody) && outBody==bodyArr+0xB0,"normal body eligible");
        auto* const p4B8=At<unsigned char*>(rawWorld,0x4B8);
        const int one=1,zero=0;
        std::memcpy(p4B8+0x28,&one,4);
        CHECK(!EligibleDetachedStaticBody(s,w18,0x01000001u,outBody),"active world+0x4B8 refused");
        std::memcpy(p4B8+0x28,&zero,4);
        std::memcpy(bodyArr+0xB0+0x80,&one,4);
        CHECK(!EligibleDetachedStaticBody(s,w18,0x01000001u,outBody),"dynamic motionId!=0 refused");
        std::memcpy(bodyArr+0xB0+0x80,&zero,4);
        bodyArr[0xB0+0x88]=1;
        CHECK(!EligibleDetachedStaticBody(s,w18,0x01000001u,outBody),"added body[0x88]!=0 refused");
        bodyArr[0xB0+0x88]=0;
        (void)l;
    }

    // 1. Exact bit-for-bit check across normal + aliased + linked + listener fallback + full-frame coalesced (1650x22) cases.
    struct Case { const char* name; unsigned count,nodesPer; bool alias,linkPair,listener; bool expectParallel; };
    const Case cases[]{
        {"detached static (300x12)",300,12,false,false,false,true},
        {"detached static + cross-task body/node aliases",300,12,true,false,false,true},
        {"detached static + linked body ring",300,12,false,true,false,true},
        {"non-empty listener flag -> serial fallback",300,12,false,false,true,false},
        {"coalesced bench:1500 scale (1650x22 = 36300 nodes)",1650,22,false,false,false,true},
    };
    for(const auto& tc:cases) {
        calls.clear();
        RunStock(buildReal(137,tc.count,tc.nodesPer,tc.alias,tc.linkPair,tc.listener));
        const Snapshot ref=Take(w);
        const std::initializer_list<unsigned> workerSets=tc.count>1000 ? std::initializer_list<unsigned>{8u}
                                                                       : std::initializer_list<unsigned>{0u,1u,8u};
        for(const unsigned workers:workerSets)for(const bool fold:{true,false}) {
            auto* const e=new Engine();
            CHECK(e->Init(image,workers),"parallel commit init");
            e->foldCommit=fold;
            CHECK(e->stock.parallelCommit,"parallelCommit verified on EDF.dll");
            const Layout l=buildReal(137,tc.count,tc.nodesPer,tc.alias,tc.linkPair,tc.listener);
            calls.clear();
            RunEngine(*e,l,1);
            CHECK(Same(ref,Take(w),tc.name),"%s (%u workers, fold %d) differs from stock 0xE51570!",tc.name,workers,fold);
            CHECK(!e->claimAhead || fold,"%s: claimed ahead with the fold off",tc.name);
            if(workers>0 && tc.expectParallel) {
                const unsigned minNodes=tc.count>1000 ? tc.count*tc.nodesPer : 3000u;
                CHECK(e->stats.parallelFlushes>=1 && e->stats.parallelNodes.load()>=minNodes,
                      "%s (%u workers): expected parallel commit (flushes=%u nodes=%u min=%u)",
                      tc.name,workers,e->stats.parallelFlushes,e->stats.parallelNodes.load(),minNodes);
            } else if(!tc.expectParallel) {
                CHECK(e->stats.parallelNodes.load()==0,"%s must fall back to serial",tc.name);
            }
            e->Shutdown();delete e;
        }
    }

    // A fresh native reader and one motion record make both the membership
    // test and a detached mode-2 transform go through the DLL's real slots.
    const auto nativeScene=[&](unsigned count,unsigned nodes,bool aliases=false) {
        auto l=buildReal(137,count,nodes,aliases,false,false);
        auto* const reader=image+kReader;
        std::memcpy(w.base+0x20,&reader,8);
        auto* const motion=w.Take(0x80);
        std::memcpy(w.base+0x178,&motion,8);
        const unsigned one=1;
        std::memcpy(w.base+0x180,&one,4);
        auto* const islands=At<int*>(w.base,0x138);
        for(unsigned i=0;i<count;++i)islands[kWorldIds+i]=0;
        return l;
    };
    const auto firstPart=[](const Layout& l,unsigned i){return At<unsigned char*>(l.containers[i],kCParts);};
    const auto firstNode=[&](const Layout& l,unsigned i){return At<unsigned char*>(firstPart(l,i),kPartNode);};
    const auto wrapper=[&](const Layout& l,unsigned i){return At<unsigned char*>(firstNode(l,i),kNodeBody);};
    const auto snapshot=[&](){return Snapshot{{w.base,w.base+w.used},calls};};
    const auto restore=[&](const Snapshot& s) {
        std::memcpy(w.base,s.memory.data(),s.memory.size());
        calls.clear();
    };
    const auto drain=[](Engine& e) {
        unsigned index;
        while(e.TryClaim(index))e.Run(index);
        for(unsigned i=0;i<e.pending;++i)
            while(!e.tasks[i].done.load(std::memory_order_acquire))SwitchToThread();
    };

    // 同线程单步执行两轮并行提交，截在串行补交之前检查活刚体和调用者的 MXCSR。
    // 节点 0 在容差内，节点 1 会移动。仅把后者的形状半径放到下一页，
    // 让类型读取、写姿态和更新逆变换通过，直到 computeAabb 读尺寸才触发保护页。
    {
        const auto l=nativeScene(1,2);
        auto* const body=At<unsigned char*>(w.base,0x38)+2*0xB0;
        auto* const page=static_cast<unsigned char*>(w.Take(8192,4096))+4096;
        auto* const shape=page-0x20;
        std::memcpy(shape,At<const void*>(body,0x78),0x60);
        std::memcpy(body+0x78,&shape,sizeof(shape));
        calls.clear();
        const auto initial=snapshot();
        RunStock(l);
        const auto ref=snapshot();
        const auto offset=body-w.base;
        CHECK(std::memcmp(body,initial.memory.data()+offset,0x30) &&
              std::memcmp(body+0x60,initial.memory.data()+offset+0x60,24),"fixture must change pose and box");
        restore(initial);
        Engine e;
        CHECK(e.Init(image,0),"guarded commit init");
        e.Open();
        e.Register(l.containers[0]);
        drain(e);
        auto& t=e.tasks[0];
        e.GuardedCommitRange(1,0,1);
        CHECK(t.r.nodes[1].eligible && t.r.nodes[1].bodyPtr==body,"moving body claimed");
        static ULONG_PTR faultAddress;
        faultAddress=0;
        e.onFault=[](EXCEPTION_POINTERS* info,void*) {
            const auto* const record=info->ExceptionRecord;
            if(record->ExceptionCode==STATUS_GUARD_PAGE_VIOLATION && record->NumberParameters>=2)
                faultAddress=record->ExceptionInformation[1];
        };
        DWORD old=0;
        CHECK(VirtualProtect(page,4096,PAGE_READWRITE|PAGE_GUARD,&old),"guard shape extents");
        const unsigned saved=_mm_getcsr();
        t.mxcsr=saved^_MM_FLUSH_ZERO_MASK;
        e.GuardedCommitRange(2,0,1);
        const unsigned after=_mm_getcsr();
        CHECK(after==saved,"commit fault leaked MXCSR %#x -> %#x",saved,after);
        CHECK(e.commitFault.load() && faultAddress>=reinterpret_cast<ULONG_PTR>(page) &&
              faultAddress<reinterpret_cast<ULONG_PTR>(page+12) && !t.r.nodes[1].committed,
              "computeAabb must fault before publishing the moving node");
        CHECK(!std::memcmp(body,initial.memory.data()+offset,0xB0),"commit fault changed live body");
        CHECK(VirtualProtect(page,4096,old,&old),"restore shape extents");
        e.CommitTask(t,true,true);
        CHECK(Same(ref,snapshot(),"commit fault fallback"),"serial fallback differs from untouched stock");
        e.Shutdown();
    }

    // Include both the cold phase-1 path and the next batch's early claims.
    for(const unsigned count:{1u,63u,64u,65u,512u,2048u}) {
        const auto l=nativeScene(count,24);
        calls.clear();
        const auto initial=snapshot();
        RunStock(l);
        const auto ref=snapshot();
        for(const unsigned workers:{0u,1u,6u}) {
            Engine e;
            CHECK(e.Init(image,workers) && e.threadCount==workers,"worker set %u",workers);
            for(unsigned batch=0;batch<2;++batch) {
                restore(initial);
                RunEngine(e,l);
                const bool parallel=workers && count>=64;
                CHECK(Same(ref,snapshot(),"folded commit") && !e.disabled && !e.stats.handedBack &&
                      e.stats.parallelFlushes==(parallel ? batch+1 : 0) && e.claimAhead==parallel &&
                      e.tasks[0].claimed==(parallel && batch==1),"batch %u x 24, workers=%u pass=%u",count,workers,batch);
            }
            e.Shutdown();
        }
    }

    enum class Change { Aliases,NodeBody,WorldBody,Listener,NewlyEligible,Relocate,Mode2Id,Unreadable,Exception,Unmasked,Captured };
    for(const auto change:{Change::Aliases,Change::NodeBody,Change::WorldBody,Change::Listener,Change::NewlyEligible,
                           Change::Relocate,Change::Mode2Id,Change::Unreadable,Change::Exception,Change::Unmasked,Change::Captured}) {
        const auto l=nativeScene(65,16,change==Change::Aliases);
        auto* const bodies=At<unsigned char*>(w.base,0x38);
        const std::size_t bodyBytes=std::size_t{At<unsigned>(w.base,0x40)}*0xB0;
        void* const replacement=w.Take(bodyBytes,64);
        auto* const part=firstPart(l,0);
        auto* const target=static_cast<unsigned char*>(w.Take(0x110));
        auto* const other=wrapper(l,1);
        if(change==Change::Aliases || change==Change::Mode2Id) {
            std::memcpy(target,change==Change::Aliases ? other : wrapper(l,0),0x110);
            const unsigned mode=2;
            std::memcpy(part+kPartMode,&mode,4);
            std::memcpy(part+kPartBody,&target,8);
        }
        if(change==Change::NewlyEligible)bodies[0xB0+0x88]=1;
        const auto changeLive=[&] {
            auto* const k=l.containers[0]+kCCompound;
            switch(change) {
            case Change::NodeBody:std::memcpy(firstNode(l,0)+kNodeBody,&other,8);break;
            case Change::WorldBody:std::memcpy(k+kKWorldBody,l.containers[1]+kCCompound+kKWorldBody,8);break;
            case Change::Listener:w.base[0x18+0x760]=2;break;
            case Change::NewlyEligible:bodies[0xB0+0x88]=0;break;
            case Change::Relocate:std::memcpy(replacement,bodies,bodyBytes);std::memcpy(w.base+0x38,&replacement,8);break;
            case Change::Mode2Id:std::memcpy(target+kBodyId,other+kBodyId,4);break;
            default:break;
            }
        };
        calls.clear();
        const auto initial=snapshot();
        changeLive();
        RunStock(l);
        const auto ref=snapshot();
        restore(initial);
        Engine e;
        CHECK(e.Init(image,6),"change test init");
        e.claimAhead=true;
        static std::atomic<unsigned> faults;
        faults.store(0);
        e.onFault=[](EXCEPTION_POINTERS* info,void*) {
            if(info->ExceptionRecord->ExceptionCode==0xE0000123u)++faults;
            else faults.fetch_add(2);
        };
        if(change==Change::Exception)e.beforeClaim=[](unsigned i){if(!i)RaiseException(0xE0000123u,0,0,nullptr);};
        DWORD old=0;
        if(change==Change::Unreadable)CHECK(VirtualProtect(bodies,4096,PAGE_NOACCESS,&old),"deny body page");
        e.Open();
        const unsigned csr=_mm_getcsr();
        if(change==Change::Unmasked)_mm_setcsr((csr&~0x3Fu)&~_MM_MASK_OVERFLOW);
        e.Register(l.containers[0],change==Change::Captured);
        _mm_setcsr(csr);
        // Force both SEH cases onto a worker. A lone small captured pose can
        // deliberately leave the pool asleep until the next registration.
        if(change==Change::Unreadable || change==Change::Exception)
            while(!e.tasks[0].done.load(std::memory_order_acquire))SwitchToThread();
        for(unsigned i=1;i<l.containers.size();++i)e.Register(l.containers[i]);
        drain(e);
        if(change==Change::Unreadable)CHECK(VirtualProtect(bodies,4096,old,&old),"restore body page");
        const bool fault=change==Change::Exception;
        const bool av=change==Change::Unreadable;
        CHECK(e.tasks[0].claimed==(!fault && !av && change!=Change::Captured) &&
              e.claimTable->overflow.load()==(av || fault),"early claim state %d",int(change));
        changeLive();
        e.Close();
        const bool parallel=change==Change::Aliases || change==Change::Unmasked || change==Change::Captured;
        CHECK(e.stats.parallelFlushes==unsigned(parallel) && e.disabled==fault && e.stats.faults==unsigned(fault) &&
              faults.load()==unsigned(fault) && e.stats.handedBack==unsigned(fault) &&
              Same(ref,snapshot(),"claim recheck"),"change %d flush=%u faults=%u",int(change),e.stats.parallelFlushes,e.stats.faults);
        if(change==Change::Aliases)CHECK(!e.tasks[1].r.nodes[0].committed && !e.quietTail.load(),"mode 2 excludes mode 1");
        if(change==Change::Unmasked)CHECK(!e.quietTail.load() && e.stats.parallelNodes.load()==64*16,"unmasked nodes only");
        e.Shutdown();
    }

    // Cross product of body membership, shape tolerance and XYZ equality.
    // A real +70 hit, a live island, a sleeping island and no island are distinct.
    {
        const auto l=nativeScene(96,16);
        RunStock(l);
        auto* const islands=At<int*>(w.base,0x138);
        At<int*>(w.base,0x128)[4]=-1;
        auto* const bodies=At<unsigned char*>(w.base,0x38);
        bodies[0x88]=1;
        const float margins[]{-0.0f,0.25f,std::numeric_limits<float>::quiet_NaN()};
        for(unsigned i=0;i<96;++i) {
            auto* const k=l.containers[i]+kCCompound;
            auto* const shape=At<unsigned char*>(k,kKShape);
            auto* const wb=At<unsigned char*>(k,kKWorldBody);
            if(i%4==0)std::memcpy(wb+kBodyId,bodies+0x50,4);
            else islands[kWorldIds+i]=(i%4==1 ? 0 : i%4==2 ? 1 : -1);
            std::memcpy(shape+0x20,&margins[(i/4)%3],4);
            shape[0x4C]^=1; // W differs even when the three significant lanes agree
            if((i/12)%2)shape[(i/24)%2 ? 0x40 : 0x58]^=1;
            std::memset(k+kKAabb,0xA5,32);
            k[kKDone]=0;
        }
        calls.clear();
        const auto initial=snapshot();
        RunStock(l);
        const auto ref=snapshot();
        restore(initial);
        Engine e;
        CHECK(e.Init(image,6),"tail init");
        RunEngine(e,l);
        CHECK(e.quietTail.load() && e.stats.committed==96 && Same(ref,snapshot(),"tail effects"),"activation and shape side effects");
        for(unsigned i=0;i<96;++i)
            CHECK(e.tasks[i].tailDone==(i%24<2),"worker tail %u",i);
        e.Shutdown();
    }

    {
        const auto l=nativeScene(64,16);
        calls.clear();
        RunStock(l);
        const auto ref=snapshot();
        Engine e;
        CHECK(e.Init(image,1),"generation stress init");
        static Engine* observing;
        static unsigned begins;
        observing=&e;begins=0;
        // Observe Begin itself: checking queue after Flush cannot distinguish a
        // reset after publication, since registration runs on the same thread.
        e.claimTable->beforeBegin=[] {
            const auto q=observing->queue.load();
            if(Engine::Published(q)==64 && Engine::Claimed(q)==64 && (q>>48)==(begins&65535u))++begins;
        };
        for(unsigned i=0;i<70000;++i) {
            RunEngine(e,l);
            if(begins!=i+1 || e.claimTable->nodeGen!=(i+1)%255+1 || e.claimTable->bodyGen!=(i+1)%65535+1 ||
               e.stats.parallelNodes.load()!=(i+1)*1024 || e.tasks[0].claimed!=(i!=0) || !e.tasks[0].tailDone) {
                CHECK(false,"claim generation or stale ownership at flush %u",i);
                break;
            }
        }
        CHECK(e.stats.parallelFlushes==70000 && Same(ref,snapshot(),"generation wrap"),"70000 stable batches");
        RunEngine(e,Layout{{l.containers[0]}});
        const auto gen=e.claimTable->bodyGen;
        CHECK(!e.claimAhead && e.tasks[0].claimed,"first small batch drains early claims");
        RunEngine(e,Layout{{l.containers[0]}});
        CHECK(e.claimTable->bodyGen==gen && !e.tasks[0].claimed,"small flushes skip table reset");
        e.Shutdown();
    }

    // Same non-captured 512 x 24 workload on both revisions. Measure just the
    // stock Engine counters and report wait separately from the commit median.
    {
        const auto l=nativeScene(512,24);
        Engine e;
        CHECK(e.Init(image,6),"fold timing init");
        e.measure=true;
        LARGE_INTEGER freq;
        QueryPerformanceFrequency(&freq);
        const double tickMs=1000.0/static_cast<double>(freq.QuadPart);
        for(unsigned moving=0;moving<2;++moving) {
            std::array<double,101> commit{},wait{},total{};
            for(unsigned rep=0;rep<commit.size()+8;++rep) {
                if(moving)for(auto* c:l.containers) {
                    auto* const parts=At<unsigned char*>(c,kCParts);
                    for(unsigned j=0;j<24;++j)if(j%5) {
                        const auto* bind=At<const void*>(parts+j*kPartStride,kPartBind);
                        auto* bone=At<unsigned char*>(At<void*>(bind,0x40),0);
                        const float tx=At<float>(bone,0xE0)+(rep%2 ? 0.05f : -0.05f);
                        std::memcpy(bone+0xE0,&tx,4);
                    }
                }
                e.stats.Reset();
                const auto start=std::chrono::steady_clock::now();
                RunEngine(e,l);
                const auto elapsed=std::chrono::steady_clock::now()-start;
                CHECK(e.stats.parallelNodes.load()==512*24 && !e.stats.handedBack,"timed batch fully parallel");
                if(rep<8)continue;
                commit[rep-8]=static_cast<double>(e.stats.commitTicks)*tickMs;
                wait[rep-8]=static_cast<double>(e.stats.waitTicks)*tickMs;
                total[rep-8]=std::chrono::duration<double,std::milli>(elapsed).count();
            }
            std::sort(commit.begin(),commit.end());
            std::sort(wait.begin(),wait.end());
            std::sort(total.begin(),total.end());
            std::printf("512x24 %s, 6 workers, median 101: commit %.4f ms wait %.4f ms total %.4f ms\n",
                        moving ? "80% moving" : "stationary",commit[50],wait[50],total[50]);
        }
        e.Shutdown();
    }

    // 2. Timing: stock serial 0xE51570 vs parallel detached commit (600 containers x 12 nodes = 7200 real hknpBody).
    // Perturb bone translations each tick on moving parts so 0xE51570 executes real bodyWritePose + bodyUpdateInv +
    // computeAabb (just like live animated enemies), instead of hitting the stationary tolerance early-out on reps 1..7.
    {
        const DWORD cores=GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        const unsigned workers=cores>1 ? std::min<unsigned>(cores-1,Engine::kMaxThreads) : 0;
        auto* const ePar=new Engine();
        auto* const eSer=new Engine();
        CHECK(ePar->Init(image,workers) && eSer->Init(image,workers),"parallel timing init");
        eSer->stock.parallelCommit=false;   // compare serial Commit() vs parallel Commit() with identical workers!
        ePar->measure=eSer->measure=true;
        const Layout l=buildReal(211,600,12,false,false,false);
        auto stepMovingBones=[&](unsigned tick) {
            const float dx=0.05f*static_cast<float>(tick&31u);
            for(auto* C:l.containers) {
                auto* const parts=At<unsigned char*>(C,kCParts);
                const auto pc=At<std::uint64_t>(C,kCPartCount);
                for(std::uint64_t i=0;i<pc;++i) {
                    if(i%5==0)continue;   // keep 20% stationary to mirror mixed live frames
                    auto* const bind=At<unsigned char*>(parts+i*kPartStride,kPartBind);
                    auto* const bone=At<unsigned char*>(At<void*>(bind,0x40),0);
                    float tx=At<float>(bone,0xB0+48)+dx;
                    std::memcpy(bone+0xB0+48,&tx,4);
                }
            }
        };
        std::array<double,5> serMs{},parMs{},serCommitMs{},parCommitMs{};
        LARGE_INTEGER freq;QueryPerformanceFrequency(&freq);
        const double tickMs=1000.0/static_cast<double>(freq.QuadPart);
        for(unsigned round=0;round<5;++round) {
            for(unsigned pass=0;pass<2;++pass) {
                const bool parallel=((pass^round)&1)!=0;
                Engine& eng=parallel ? *ePar : *eSer;
                eng.stats.Reset();
                calls.clear();
                const auto t0=std::chrono::steady_clock::now();
                for(unsigned rep=0;rep<8;++rep) {
                    stepMovingBones(round*16+pass*8+rep+1);
                    eng.Open();
                    for(auto* c:l.containers)eng.Register(c,true);
                    eng.Close();
                }
                const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count()/8;
                const double cMs=static_cast<double>(eng.stats.commitTicks)*tickMs/8.0;
                (parallel ? parMs : serMs)[round]=ms;
                (parallel ? parCommitMs : serCommitMs)[round]=cMs;
            }
        }
        const double serCommit=Median(serCommitMs);
        const double parCommit=Median(parCommitMs);
        std::printf("parallel detached commit (600x12 = 7200 moving real hknpBody, %u workers): total %.3f ms -> %.3f ms; "
                    "commit %.3f ms -> %.3f ms (%.2fx commit speedup, parallelNodes=%u, median of five)\n",
                    workers,Median(serMs),Median(parMs),serCommit,parCommit,
                    parCommit>0.0 ? serCommit/parCommit : 0.0,ePar->stats.parallelNodes.load()/8);
        ePar->Shutdown();delete ePar;
        eSer->Shutdown();delete eSer;
    }

    *shapeGlobal=savedShapeTable;
    VirtualProtect(shapeGlobal,sizeof(void*),oldProt,&oldProt);
}

void Timing(World& w,bool capture) {
    const Layout l=Build(w,53,600,16,false);
    const auto stock=reinterpret_cast<void(*)(void*)>(image+kBonesToProxies);
    auto* const e=new Engine();
    const DWORD cores=GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    const unsigned workers=cores>1 ? std::min<unsigned>(cores-1,Engine::kMaxThreads) : 0;
    e->Init(image,workers);
    e->measure=true;
    std::array<double,5> a{},b{};
    for(unsigned round=0;round<5;++round) {
        for(unsigned pass=0;pass<2;++pass) {
            calls.clear();
            const auto t0=std::chrono::steady_clock::now();
            for(unsigned rep=0;rep<10;++rep) {
                if((pass^round)&1){e->Open();for(auto* c:l.containers)e->Register(c,capture);e->Close();}
                else for(auto* c:l.containers)stock(c);
            }
            const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count()/10;
            ((pass^round)&1 ? b : a)[round]=ms;
        }
    }
    const double compute=static_cast<double>(e->stats.computeTicks.load());
    LARGE_INTEGER f;QueryPerformanceFrequency(&f);
    const double commitMs=static_cast<double>(e->stats.commitTicks)*1000/static_cast<double>(f.QuadPart)/50,computeMs=compute*1000/static_cast<double>(f.QuadPart)/50;
    CHECK(e->stats.committed==30000 && e->stats.captures==(capture ? 30000u : 0u) && !e->stats.handedBack,
          "timing used all requested tasks without a native fallback");
    std::printf("timing (%s): 600 containers a frame, stock %.3f ms -> registered + %u workers %.3f ms (median of five); "
                "of which compute %.3f ms (parallel, summed over threads), serial commit %.3f ms\n",
                capture ? "captured" : "live",Median(a),workers,Median(b),computeMs,commitMs);
    e->Shutdown();delete e;
}
}  // namespace

int main(int argc,char** argv) {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    if(argc<2 || !argv[1][0] || GetFileAttributesA(argv[1])==INVALID_FILE_ATTRIBUTES) {
        std::puts("SKIP: object update multithread comparison requires EDF.dll");
        return 77;
    }
    image=reinterpret_cast<unsigned char*>(LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES));
    if(!image)return 1;
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    if(nt->FileHeader.TimeDateStamp!=0x678CCB46){std::puts("SKIP: not the supported EDF.dll");return 77;}
    worldVtable[0x68/8]=reinterpret_cast<void*>(&WorldActivate);
    worldVtable[0x80/8]=reinterpret_cast<void*>(&WorldDeactivate);
    worldVtable[0x88/8]=reinterpret_cast<void*>(&WorldSetPose);
    worldVtable[0xA0/8]=reinterpret_cast<void*>(&WorldOther);
    motionVtable[0x70/8]=reinterpret_cast<void*>(&WorldIsAdded);
    motionVtable[0x80/8]=reinterpret_cast<void*>(&WorldRecord);
    motionVtable[0xF8/8]=reinterpret_cast<void*>(&WorldState);
    World w{};
    w.size=std::size_t{96}<<20;
    w.base=static_cast<unsigned char*>(VirtualAlloc(nullptr,w.size,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    world=&w;
    Signatures();
    PureCompute(w);
    Equivalence(w);
    NativeReader(w);
    ImmediateBodies(w);
    SpanWrites(w);
    SmallPoseWake(w);
    SleepInterleavings(w);
    WatchedPoses(w);
    SparseArena();
    DetachedPose(w);
    FrozenRepose(w);
    AuditChanges(w);
    HandBack(w);
    Triggers(w);
    ParallelDetachedCommit(w);
    CommitTiming(w);
    Timing(w,false);
    Timing(w,true);
    if(failures){std::printf("object update multithread: %d failures\n",failures);return 1;}
    std::printf("object update multithread: all checks passed (%u checks)\n",checks);
    return 0;
}
