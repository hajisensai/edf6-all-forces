#include "bullet_world_fixture.h"
#include "wheel_probe_logic.h"
#include "unit_step_logic.h"
#include "object_update_pose_gate.h"
#include "edf/memory.h"
#include <limits>

namespace {
using namespace crew::wheelprobe;
unsigned checks=0;
#define CHECK(x) do {++checks;if(!(x)){std::fprintf(stderr,"failed line %d: %s\n",__LINE__,#x);std::exit(1);}} while(false)

void Gates(Byte* image) {
    using namespace crew::objmt;
    const auto* g=QueryGateSite(0x11A70B0);
    CHECK(kQueryCount==4 && g && g->size==6 && g->site==0x11A70EE);
    GateSite table[]={*g};
    for(unsigned i=0;i<4;++i) {
        auto& m=table[0];m=*g;
        if(i==0)++m.site;
        if(i==1)++m.size;
        if(i==2)m.src=Src::kR8;
        if(i==3)m.gate=Gate::kBody;
        CHECK(!QueryGateSite(g->function,table));
    }
    Byte bytes[kCaveMax+16]{0xE9};
    Store(bytes,1,11);bytes[5]=0x90;
    std::uint32_t pending=0;
    CHECK(BuildGateCave(bytes+16,kCaveMax,&pending,g->src,static_cast<unsigned>(g->gate),image,
                        g->bytes,g->size,bytes+6)>0);
    CHECK(VerifyGateBytes(g,bytes,bytes+16,&pending,image));
    CHECK(!std::memcmp(g->bytes,image+g->site,6));
    unsigned end=0;
    for(auto s:signatures)end=(std::max)(end,s.end);
    for(auto c:calls)end=(std::max)(end,c.site+5);
    std::vector<Byte> copy(end);
    for(auto s:signatures)std::memcpy(copy.data()+s.first,image+s.first,s.end-s.first);
    for(auto c:calls)std::memcpy(copy.data()+c.site,image+c.site,5);
    unsigned applied=0;
    auto apply=[&](){++applied;return 0u;};
    auto none=[](unsigned,unsigned&,unsigned&,Byte (&)[10]){return false;};
    CHECK(!InstallChecked(copy.data(),none,apply) && applied==1);
    std::memcpy(copy.data()+g->site,bytes,6);
    auto restore=[&](unsigned f,unsigned& site,unsigned& count,Byte (&original)[10]) {
        if(f!=g->function || !VerifyGateBytes(g,bytes,bytes+16,&pending,image))return false;
        site=g->site;count=g->size;std::memcpy(original,g->bytes,count);return true;
    };
    CHECK(!InstallChecked(copy.data(),restore,apply) && applied==2);
    std::memcpy(copy.data()+g->site,image+g->site,6);
    for(auto s:signatures)for(unsigned i=s.first;i<s.end;++i) {
        copy[i]^=1;
        CHECK(InstallChecked(copy.data(),none,apply)==s.first && applied==2);
        for(auto c:calls) {
            Byte expected[5];std::memcpy(expected,image+c.site,5);
            if(i>=c.site && i<c.site+5)expected[i-c.site]^=1;
            CHECK(!std::memcmp(expected,copy.data()+c.site,5));
        }
        copy[i]^=1;
    }
}

alignas(16) Byte wrappers[8][0x110]{},bodies[8][0xB0]{};
Byte* identities[8]{};
unsigned Valid(void*,Id id) { return unsigned(id<8 && identities[id]); }
Byte** Property(void*,Id id,Id,Id) { return &identities[id]; }
Byte* TransformOf(void*,Id id) { CHECK(id<8);return bodies[id]; }
const void* self=nullptr;
const void* Owner(Id id) { return id==5 ? self : nullptr; }
void Bounds(const Byte*,const Byte* m,__m128* out) {
    const auto p=Load<__m128>(m,48);
    out[0]=_mm_sub_ps(p,_mm_set1_ps(0.25f));out[1]=_mm_add_ps(p,_mm_set1_ps(0.25f));
}
struct Request {
    Id kind,filter,mode;
    const void* shape;
    float from[4],end[4];
};
struct Trace {
    unsigned boxes,count;
    Id mask;
    float center[4],half[4];
    Request cast[kMaxWheels];
};
Trace trace{};
bool overflow=false,hitMode=false;
void RecordBox(void* collector,void*,const float* a,const float* b,const float* half) {
    CHECK(a==b);
    ++trace.boxes;
    trace.mask=Load<Id>(collector,16);
    std::memcpy(trace.center,a,16);std::memcpy(trace.half,half,16);
    auto add=Load<void(*)(void*,Id)>(Load<const void*>(collector,0),0);
    if(overflow)for(unsigned i=0;i<49;++i)add(collector,4);
    else for(Id id:{4u,5u,6u,7u})add(collector,id);
}
template<Id Kind>
void RecordCast(void*,void* hit,const void* request,const Id* ids,int count) {
    CHECK(trace.count<kMaxWheels && count==2 && ids[0]==4 && ids[1]==7);
    auto& r=trace.cast[trace.count++];
    const auto* p=static_cast<const Byte*>(request)+(Kind==1 ? 0x40 : 0);
    r.kind=Kind;r.filter=Load<Id>(p,32);r.mode=Load<Id>(p,36);
    if constexpr(Kind==1)r.shape=Load<const void*>(request,0);
    std::memcpy(r.from,p,16);std::memcpy(r.end,p+16,16);
    CHECK(Load<Id>(hit,12)==0 && Load<Id>(hit,0x50)==0x7F7FFFEE);
    // Keep stock on its miss path: its contact solver requires the game's CRT and TLS.
    Id h=2166136261u;
    for(unsigned i=0;i<40;++i)h=(h^p[i])*16777619u;
    for(auto x:bodies[4])h=(h^x)*16777619u;
    Store(hit,0x30,static_cast<float>(h&255));
    Store(hit,0x44,1.0f);Store(hit,0x50,static_cast<float>(h%100)*0.01f);
    Store(hit,0x78,4u);
    for(unsigned off:{0x70u,0x90u,0x98u})Store(hit,off,request);
    if(hitMode)Store(hit,12,1u);
}
void CheckTake(const Native& n) {
    Prepared p{};p.ok=true;p.answers=8;
    for(auto& a:p.answer) {
        a.kind=2;a.at=identities[4];a.shape=Load<const void*>(bodies[4],0x78);
        Store(a.hit,12,1u);Store(a.hit,0x78,4u);
    }
    float f[3]={0.04f,0,0};
    CHECK(Take(n,p,2,f)==p.answer);
    f[0]=0.06f;CHECK(!Take(n,p,2,f));
    f[0]=0;CHECK(!Take(n,p,1,f));
    identities[4]=nullptr;CHECK(!Take(n,p,2,f));
    identities[4]=wrappers[3];CHECK(!Take(n,p,2,f));
    identities[4]=wrappers[4];
    f[0]=std::numeric_limits<float>::quiet_NaN();CHECK(!Take(n,p,2,f));
    f[0]=f[1]=0.04f;CHECK(!Take(n,p,2,f));
    f[0]=f[1]=0;
    CHECK(Take(n,p,2,f)==p.answer+7);CHECK(!Take(n,p,2,f) && p.taken==8);
    Byte shape[0x70]{};
    Store(shape,0,1.0f);Store(shape,0x40,kMostShift);
    p.taken=0;p.answer[0].kind=1;
    CHECK(Take(n,p,1,shape)==p.answer);
}
void Compare(Byte* image) {
    bulletfixture::World fixture(image);
    bulletfixture::Patches patches(image);
    auto* physics=Load<Byte*>(image,0x20B2958);
    auto* reader=Load<Byte*>(physics,0x68)+32;
    auto* vt=Load<Byte*>(reader,0);
    Store(vt,0x68,&Valid);Store(vt,0x70,&Valid);Store(vt,0x80,&TransformOf);Store(vt,0xE8,&Property);
    Store(Load<Byte*>(image,0x20F1930),0x1418,&Bounds);
    patches.Jump(0x108260,&Owner);
    void* hooks[]={reinterpret_cast<void*>(&RecordBox),reinterpret_cast<void*>(&RecordCast<1>),reinterpret_cast<void*>(&RecordCast<2>)};
    for(unsigned i=0;i<3;++i) {
        bool changed=false;
        CHECK(edf::RedirectCall(image+calls[i].site,image+calls[i].target,hooks[i],changed) && changed);
    }
    Native n{image,RecordBox,RecordCast<1>,RecordCast<2>,physics};
    alignas(16) Byte v[0x1B00]{},parts[3][0xC0]{},bones[3][0x50]{},wheels[25][0xE0]{},shape[64]{};
    shape[0x18]=0x14;
    self=v;
    for(Id i=0;i<8;++i) {
        Store(wrappers[i],0x100,physics+16);Store(wrappers[i],0xF0,i);
        identities[i]=wrappers[i];
    }
    Store(bodies[6],0x8c,0x19u);
    Store(v,0x1698,wrappers[0]);Store(v,0x16F8,bones);Store(v,0x1708,3ull);Store(v,0x1398,parts);
    for(Id i=0;i<3;++i){Store(bones[i],4,i);Store(parts[i],0x50,wrappers[i+1]);}
    Store(v,0x1720,wheels);
    Id ids[kMaxBodies]{};
    auto add=image+0x6735A0;
    Store(v,0x19C8,&add);Store(v,0x19D8,12345u);Store(v,0x19E0,ids);Store(v,0x19EC,0x80000030u);
    struct Guarded { Prepared p; Id sentinel; } guarded{};
    guarded.sentinel=0x11223344;
    auto& p=guarded.p;p.vehicle=v;
    std::mt19937 rng(731);
    auto random=[&](){return static_cast<float>(int(rng()%20001)-10000)/10000.0f;};
    unsigned total=0,shapes=0;
    for(unsigned trial=0;trial<500;++trial) {
        const unsigned count=trial%25;
        Store(v,0x1730,std::uint64_t(count));Store(v,0x1520,trial%2);
        for(unsigned i=0;i<4;++i) {
            const float angle=random()*3.14f,c=std::cos(angle),s=std::sin(angle);
            const float m[16]={c,0,s,0,0,1,0,0,-s,0,c,0,random()*10000,random()*10000,random()*10000,1};
            std::memcpy(bodies[i],m,64);
        }
        for(unsigned i=0;i<count;++i) {
            auto* w=wheels[i];
            const auto k=rng()%100;
            Store(w,0,k<48 ? 0 : k<94 ? 1 : 2);Store(w,4,Id(rng()));
            Store(w,8,rng()%2 ? shape : nullptr);w[16]=rng()%12!=0;
            Store(w,0x14,int(rng()%4)-1);
            Store(w,0x20,_mm_set_ps(1,random()*5,random(),random()*3));
            Store(w,0x30,_mm_set_ps(0,random(),-1,random()));
            Store(w,0x40,1+random());Store(w,0x5C,0.5f+random()*0.2f);
        }
        trace={};
        const crew::unitstep::StepArg arg{1.0f/60,0,1,trial};
        reinterpret_cast<void(*)(Byte*)>(image+0x668320)(v);
        reinterpret_cast<void(*)(Byte*,const crew::unitstep::StepArg*)>(image+0x67B560)(v,&arg);
        const auto stock=trace;trace={};
        std::memset(v+0x16B0,0,64);
        for(auto& bone:bones)std::memset(bone+16,0,64);
        Prepare(n,p);
        if(!count){CHECK(!p.ok && !p.answers && !stock.count);continue;}
        CHECK(p.ok && p.answers==stock.count && trace.count==stock.count);
        CHECK(trace.boxes==1 && stock.boxes==1 && trace.mask==stock.mask);
        CHECK(!std::memcmp(trace.center,stock.center,16) && !std::memcmp(trace.half,stock.half,16));
        for(unsigned j=0;j<trace.count;++j) {
            const auto& a=stock.cast[j];const auto& b=trace.cast[j];
            CHECK(a.kind==b.kind && a.filter==b.filter && a.shape==b.shape && a.mode==b.mode);
            CHECK(!std::memcmp(p.answer[j].from,b.from,12));
            float start2=0,end2=0;
            for(int k=0;k<3;++k) {
                const float x=a.from[k]-b.from[k],y=a.end[k]-b.end[k];
                start2+=x*x;end2+=y*y;
            }
            CHECK(std::sqrt(start2)<=1e-4f && std::sqrt(end2)<=1e-3f);
            CHECK(a.from[3]==b.from[3] && a.end[3]==b.end[3]);
            ++total;shapes+=a.kind==1;
        }
    }
    CHECK(total>=5000 && shapes && shapes<total);
    std::printf("500 vehicles, %u casts (%u shape, %u ray)\n",total,shapes,total-shapes);
    trace={};hitMode=true;
    Byte oldShape{},newShape{};
    Store(bodies[4],0x78,&oldShape);
    Prepare(n,p);
    CHECK(p.ok && p.answers>0);
    for(unsigned i=0;i<p.answers;++i) {
        const auto& a=p.answer[i];
        CHECK(Load<Id>(a.hit,0x78)==4 && a.at==wrappers[4]);
        CHECK(a.shape==&oldShape);
        for(unsigned off:{0x70u,0x90u,0x98u})CHECK(!Load<const void*>(a.hit,off));
    }
    const auto& first=p.answer[0];
    Byte request[0x70]{};
    std::memcpy(request+(first.kind==1 ? 0x40 : 0),first.from,sizeof first.from);
    Store(bodies[4],0x78,&newShape);
    CHECK(!Take(n,p,first.kind,request) && p.taken==1);
    Store(bodies[4],0x78,&oldShape);
    p.taken=0;
    CHECK(Take(n,p,first.kind,request)==&first);
    CheckTake(n);
    struct Bounded { Collector c; Id sentinel; } bounded{{},0xABCDABCD};
    auto& sink=bounded.c;
    sink.native=&n;
    Store(sink.data,0x28,v);
    for(unsigned i=0;i<kMaxBodies;++i)Collect(&sink,4);
    CHECK(!sink.overflow && Load<Id>(sink.data,0x20)==kMaxBodies);
    Collect(&sink,7);
    CHECK(sink.overflow && Load<Id>(sink.data,0x20)==kMaxBodies && sink.ids[kMaxBodies-1]==4);
    CHECK(bounded.sentinel==0xABCDABCD);
    overflow=true;
    Prepare(n,p);CHECK(!p.ok && !p.answers && guarded.sentinel==0x11223344);
    overflow=false;
    Store(v,0x1730,25ull);Prepare(n,p);CHECK(!p.ok && !p.answers && guarded.sentinel==0x11223344);
    Store(v,0x1730,1ull);
    for(int bone:{3,32}) {
        Store(wheels[0],0x14,bone);Prepare(n,p);CHECK(!p.ok && !p.answers);
    }
    Store(wheels[0],0x14,0);
    Store(bones[0],4,-1);Prepare(n,p);CHECK(!p.ok);
    Store(bones[0],4,0);
    Store(parts[0],0x50,nullptr);Prepare(n,p);CHECK(!p.ok);
    struct List { unsigned values[kMaxVehicles]; unsigned sentinel; } list{{},42};
    unsigned size=0;
    for(unsigned i=0;i<65;++i)CHECK(Remember(list.values,size,i)==(i<64));
    CHECK(size==64 && list.sentinel==42);
    CHECK(Eligible(v,0,false) && !Eligible(v,1,false) && !Eligible(v,0,true));
    v[0x2E8]=1;CHECK(!Eligible(v,0,false));v[0x2E8]=0;
    v[0x19C0]=1;CHECK(!Eligible(v,0,false));
}
} // namespace

int wmain(int argc,wchar_t** argv) {
    if(argc<2 || !*argv[1] || !std::filesystem::exists(argv[1]))return 77;
    bulletfixture::Mapping dll(argv[1]);
    Gates(dll.Base());
    Compare(dll.Base());
    std::printf("wheel_probe %u checks\n",checks);
    return 0;
}
