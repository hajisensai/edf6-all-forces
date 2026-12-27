// Private EDF.dll mapping without its entry point or a running scene.
// Only provide test storage and an empty broadphase. The native
// constructor, dispatcher, attachment logic, velocity, cast endpoints,
// cache updates and getters are unchanged. No on-disk edits.
#define NOMINMAX
#include "streamworld_shift_exposure.h"
#include "streamworld_shift_logic.h"
#include "edf/memory.h"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
namespace ex=swshift::exposure;
using PointRead=float*(__fastcall*)(const void*,float*);
using Tick=void(__fastcall*)(void*,const int*);
using Attach=void(__fastcall*)(void*);
unsigned char* image=nullptr;
int checks=0,failures=0;
#define CHECK(c) do{++checks;if(!(c)){++failures;std::printf("FAIL %d %s\n",__LINE__,#c);}}while(0)

unsigned allocations=0,frees=0,casts=0;
void* nextStorage=nullptr;
void* oldStorage=nullptr;
float castStart[4]{},castEnd[4]{};
void* __fastcall NewBuffer(std::size_t size) {
    CHECK(size==ex::kCacheBytes && nextStorage);
    ++allocations;
    return nextStorage;
}
void __fastcall DropOld(void* old,std::size_t size) {
    CHECK(size==ex::kCacheBytes && old==oldStorage);
    ++frees;
}
void __fastcall EmptyWorld(unsigned char* collector,const void*,const float* from,const float* to,const float*) {
    CHECK(*reinterpret_cast<const int*>(collector+0x20)==0);
    std::memcpy(castStart,from,sizeof castStart);
    std::memcpy(castEnd,to,sizeof castEnd);
    ++casts;
}
bool ConnectFixture() {
    bool changed=false;
    return edf::RedirectCall(image+0x2352D1,image+0x12D85B0,reinterpret_cast<void*>(&NewBuffer),changed) && changed &&
           edf::RedirectCall(image+0x235389,image+0x12D85EC,reinterpret_cast<void*>(&DropOld),changed) && changed &&
           edf::RedirectCall(image+0x234982,image+0x11A70B0,reinterpret_cast<void*>(&EmptyWorld),changed) && changed;
}

struct Shot {
    alignas(16) unsigned char object[0x1100]{};
    alignas(16) float storage[32]{};
    alignas(16) float source[16]{};
    unsigned char* Core() {return object+ex::kCore;}
    template<class T> T& At(std::size_t offset) {return *reinterpret_cast<T*>(Core()+offset);}
    std::uint32_t& Flags(){return At<std::uint32_t>(ex::kFlags);}
    Shot() {
        *reinterpret_cast<const void**>(object)=image+ex::kTable;
        At<int>(0xBC0)=1;
        At<int>(0xA08)=600;
        At<float>(0xB90)=120.f;
        alignas(16) float previous[32]{};
        At<float*>(ex::kStorage)=previous;
        At<float*>(ex::kEmitter)=source;
        // Rotate about world Y. The local end advances along positive Z,
        // so the actual world line is along X. The source is separate.
        source[2]=-1.f;source[5]=1.f;source[8]=1.f;
        source[12]=-1024.25f;source[13]=11.5f;source[14]=300.75f;source[15]=1.f;
        oldStorage=previous;
        nextStorage=storage;
        const unsigned was=allocations;
        using Initialize=void(__fastcall*)(void*,unsigned char);
        reinterpret_cast<Initialize>(image+0x235280)(Core(),1);
        oldStorage=nextStorage=nullptr;
        CHECK(allocations==was+1 && frees==allocations);
        CHECK(At<float*>(ex::kStorage)==storage && At<unsigned>(ex::kMode)==1);
        CHECK(Flags()&ex::kAttached);
        CHECK(storage[12]==source[12] && storage[13]==source[13] && storage[14]==source[14] && storage[15]==1.f);
        CHECK(storage[19]==1.f && storage[23]==1.f && storage[26]==120.f);
        CHECK(reinterpret_cast<unsigned char*>(storage)[0x70]==1);
    }
    void Step(bool attached,bool contact=true) {
        At<unsigned char>(0xD34)=attached ? 1 : 0;
        const int tick[4]={0,contact ? 0 : 1,1,0};
        const auto before=casts;
        reinterpret_cast<Tick>(image+ex::kDispatch)(Core(),tick);
        CHECK(At<unsigned char>(0xBC4)==static_cast<unsigned char>(contact) && !(Flags()&1u));
        CHECK(casts==before+static_cast<unsigned>(contact));
        if(contact) {
            alignas(16) float a[4]{},b[4]{};
            Get(ex::kStart,a);Get(ex::kEnd,b);
            CHECK(std::memcmp(a,castStart,12)==0 && std::memcmp(b,castEnd,12)==0);
            CHECK(std::memcmp(Core()+0xB80,castEnd,12)==0);
            float tail[3];
            CHECK(ex::Start(storage,tail) && std::memcmp(tail,castStart,12)==0);
        }
    }
    void Refresh() {reinterpret_cast<Attach>(image+ex::kRefresh)(object);}
    void Get(unsigned offset,float* result) {
        CHECK(reinterpret_cast<PointRead>(image+offset)(Core(),result)==result);
    }
    ex::Result Move(const float* off,bool verified=true) {
        ex::Roster one;
        one.Register(Core(),object,source,storage);one.Seal();
        return ex::Translate(one,Core(),At<std::uint32_t>(ex::kMode),Flags(),verified,storage,off);
    }
};
void Compare(Shot& fixed,Shot& travelling,const float* off) {
    alignas(16) float a[4]{},b[4]{};
    for(const auto read:{ex::kStart,ex::kEnd}) {
        fixed.Get(read,a);travelling.Get(read,b);
        for(int k=0;k<3;++k)CHECK(std::abs(double(a[k])+off[k]-b[k])<=.008);
        CHECK(a[3]==b[3]);
    }
    const auto* v=fixed.Core()+0xB90;
    CHECK(std::memcmp(v,travelling.Core()+0xB90,32)==0);
    CHECK(std::memcmp(fixed.storage,travelling.storage,48)==0);
    CHECK(std::memcmp(fixed.storage+15,travelling.storage+15,68)==0);
    CHECK(fixed.Flags()==travelling.Flags());
}
void NativeTimeline(int sign,int axis,int releaseSteps) {
    Shot fixed,travel;
    float by[4]{},zero[4]{};
    by[axis]=sign*1024.f;
    travel.Step(true);fixed.Step(true);
    CHECK(travel.Flags()&ex::kAttached);
    CHECK(travel.Move(by)==ex::Result::Skipped);
    Compare(fixed,travel,zero);
    // A fresh origin on the source produces a fresh cached translation.
    fixed.source[12]+=32.f;travel.source[12]+=32.f;
    // A deferred contact returns before 0x23499F. Bit 13 stays set
    // until a genuine query has finished, even with +D34 cleared.
    fixed.Step(false,false);travel.Step(false,false);
    CHECK(travel.Flags()&ex::kAttached);
    CHECK(travel.Move(by)==ex::Result::Skipped);
    fixed.Step(false);travel.Step(false);
    CHECK(!(travel.Flags()&(ex::kAttached|ex::kDetached)));
    CHECK(travel.storage[12]==travel.source[12] && travel.storage[14]==travel.source[14]);
    // Reattachment is possible before the first detached update.
    travel.Refresh();fixed.Refresh();
    CHECK(travel.Flags()&ex::kAttached);
    travel.Step(false);fixed.Step(false);
    CHECK(!(travel.Flags()&ex::kAttached));
    for(int i=0;i<releaseSteps;++i){travel.Step(false);fixed.Step(false);}
    if(releaseSteps) {
        travel.Refresh();fixed.Refresh();
        CHECK(!(travel.Flags()&ex::kAttached) && (travel.Flags()&ex::kDetached));
    }
    // The old owner can move independently after release.
    travel.source[12]+=650.f;travel.source[14]-=49.f;
    Compare(fixed,travel,zero);
    unsigned char captured[0x80];
    std::memcpy(captured,travel.storage,sizeof captured);
    float untouched[16];std::memcpy(untouched,travel.source,sizeof untouched);
    swshift::MoveRound(reinterpret_cast<float*>(travel.Core()+0xB80),reinterpret_cast<float*>(travel.Core()+0xBB0),1,by);
    // Negative control. The two common projectile coordinates alone
    // do not affect either getter for this subtype.
    alignas(16) float a[4]{},b[4]{};
    fixed.Get(ex::kEnd,a);travel.Get(ex::kEnd,b);
    CHECK(std::abs(double(a[axis])+by[axis]-b[axis])>=1023.9);
    CHECK(travel.Move(by)==ex::Result::Moved);
    CHECK(!std::memcmp(captured,travel.storage,0x30));
    CHECK(!std::memcmp(captured+0x3C,travel.storage+15,0x80-0x3C));
    CHECK(!std::memcmp(untouched,travel.source,sizeof untouched));
    Compare(fixed,travel,by);
    for(int k=0;k<5;++k) {
        fixed.Step(false);travel.Step(false);
        Compare(fixed,travel,by);
        const auto p=fixed.At<float>(0xB80+4*axis),q=travel.At<float>(0xB80+4*axis);
        CHECK(std::abs(double(p)+by[axis]-q)<=.008);
        CHECK(!std::memcmp(untouched,travel.source,sizeof untouched));
    }
    by[axis]=-by[axis];
    swshift::MoveRound(reinterpret_cast<float*>(travel.Core()+0xB80),reinterpret_cast<float*>(travel.Core()+0xBB0),1,by);
    CHECK(travel.Move(by)==ex::Result::Moved);
    Compare(fixed,travel,zero);
    travel.Step(false);fixed.Step(false);
    Compare(fixed,travel,zero);
    CHECK(!std::memcmp(fixed.storage,travel.storage,sizeof fixed.storage));
}
void Refusals() {
    Shot a,b;
    float delta[4]={1024,0,0,0};
    a.Flags()=ex::kDetached;
    float saved[32];std::memcpy(saved,a.storage,sizeof saved);
    for(int other:{0,1,2,3}) {
        ex::Roster registry;
        registry.Register(a.Core(),a.object,a.source,a.storage);
        registry.Register(b.Core(),b.object,other==1 ? a.storage : other==2 ? a.storage+12 : b.source,
                          other==0 ? a.storage : other==3 ? a.storage+4 : b.storage);
        registry.Seal();
        CHECK(ex::Translate(registry,a.Core(),1,a.Flags(),true,a.storage,delta)==ex::Result::Shared);
        CHECK(!std::memcmp(saved,a.storage,sizeof saved));
    }
    ex::Roster overlap;
    overlap.Register(a.Core(),a.object,a.source,a.object+ex::kObjectBytes-16);
    overlap.Seal();
    CHECK(!overlap.Owns(a.Core(),a.object+ex::kObjectBytes-16));
    CHECK(a.Move(delta,false)==ex::Result::Unproven);
    for(unsigned flags:{1u,0x2000u,0x8000u,0x6001u}) {
        a.Flags()=flags;CHECK(a.Move(delta)==ex::Result::Skipped);
    }
    for(unsigned mode:{0u,2u,3u}) {
        a.Flags()=0;a.At<unsigned>(ex::kMode)=mode;
        CHECK(a.Move(delta)==ex::Result::Skipped);
    }
    CHECK(!std::memcmp(saved,a.storage,sizeof saved));
    a.At<unsigned>(ex::kMode)=1;a.storage[19]=0.f;
    CHECK(a.Move(delta)==ex::Result::Invalid);
    a.storage[19]=1.f;a.storage[21]=NAN;
    CHECK(a.Move(delta)==ex::Result::Invalid);
    CHECK(!std::memcmp(saved,a.storage,0x30));
}
} // namespace
int main(int argc,char** argv) {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    if(argc<2 || !argv[1][0] || GetFileAttributesA(argv[1])==INVALID_FILE_ATTRIBUTES) {
        std::puts("SKIP: native exposure test requires EDF.dll");return 77;
    }
    const auto dll=LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);
    if(!dll)return 1;
    image=reinterpret_cast<unsigned char*>(dll);
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+dos->e_lfanew);
    if(nt->FileHeader.TimeDateStamp!=0x678CCB46 || nt->OptionalHeader.SizeOfImage<ex::kTable+8 || !ex::Version(image)) {
        std::puts("FAIL: EDF.dll version or projectile dispatch differs");return 1;
    }
    if(!ConnectFixture()){std::puts("FAIL: could not connect the isolated world");return 1;}
    Refusals();
    for(int axis:{0,2})for(int sign:{-1,1})for(int ticks:{0,1,4})NativeTimeline(sign,axis,ticks);
    std::printf("native initialization=%u old_released=%u actual_sweeps=%u\n",allocations,frees,casts);
    FreeLibrary(dll);
    std::printf("streamworld_shift_exposure: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
