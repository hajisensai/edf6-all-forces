// A private uninitialized EDF.dll only. Exercise both real builders,
// the installed call thunks and 0x11AA620's native body-pointer array.
// The fixture supplies a routing decision, not any game trajectories.
// After each call discard every input ID before checking the command.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../src/bullet_expand_cull.cpp"
#include "streamworld_island_dispatch.h"
#include <array>
#include <cstdarg>
#include <algorithm>
namespace crew {
unsigned char* image=nullptr;
void Log(const char* f,...)noexcept{va_list v;va_start(v,f);std::vprintf(f,v);std::puts("");va_end(v);}
Config c;
const Config& Cfg()noexcept{return c;}
}
namespace {
using namespace crew;
using Byte=unsigned char;
using Id=std::uint32_t;
template<class T>void Wr(Byte* p,std::size_t offset,T x){std::memcpy(p+offset,&x,sizeof x);}
alignas(16) Byte world[0x1000]{},systemData[0x200]{},bodies[8][0xB0]{},shape[0x100]{},core[0xC00]{},shot[0xA0]{},command[0xB0]{};
Byte* rows[64]{};
Id input[64]{};
unsigned redirectMode=0,completed=0,offered=0,failures=0;
void Check(bool good,int line){if(!good){++failures;std::printf("FAIL %d\n",line);}}
#define OK(...) Check((__VA_ARGS__),__LINE__)
unsigned Choose(const islandprobe::Emission& record,Id* ids)noexcept {
 OK(record.ids==input && record.wrapper==systemData+0x10 && record.command==command && record.core==core);
 ++offered;if(!redirectMode)return 0;
 if(redirectMode==2)return islandprobe::kVerifiedEmpty;
 unsigned n=0;for(unsigned i=0;i<record.count;++i)if(record.sphere || i!=1)ids[n++]=record.ids[i];return n;
}
void Finish(const islandprobe::Emission& record,const Id* ids,unsigned n)noexcept {
 ++completed;
 OK(Rd<Id>(record.command,0x38)==n && Rd<const void*>(record.command,0x30)==rows && n==(redirectMode==2 ? 0u : record.count-unsigned(!record.sphere)));
 for(unsigned i=0;i<n;++i)OK(rows[i]==bodies[ids[i]&0xFFFFFFu]);
}
void Ignore(const Byte*,const Id*,const float*)noexcept{}
islandprobe::Observer profile{};
void Test(bool ball,bool dispatch,unsigned n) {
    for(unsigned i=0;i<n;++i)input[i]=0xbb000000u+(i%7u)+1u;
    const auto site=ball ? kBuildCall : kRayBuildCall;
    const auto original=ball ? kBuild : kRayBuild;
    const auto entry=CallsTo(site,original) ? image+original : image+site+5+Rd<std::int32_t>(image,site+1);
    const auto callback=reinterpret_cast<BuildFn>(entry);
    Wr<Id>(core,0x8d0,n);Wr<Id>(core,0x8e0,n);
    const auto calls=offered,deliveries=completed;
    const auto result=callback(core,command);
    OK((result&255)==1 && !islandload::active);
    OK(offered==calls+unsigned(dispatch));
    OK(completed==deliveries+unsigned(dispatch && redirectMode && !(ball && redirectMode==2)));
    const unsigned amount=dispatch && !ball && redirectMode==2 ? 0u : n-unsigned(dispatch && redirectMode && !ball);
    OK(Rd<Id>(command,0x38)==amount);
    for(unsigned k=0;k<n;++k)OK(input[k]==0xbb000000u+k%7u+1);
    std::fill(input,input+n,~0u);
    for(unsigned k=0;k<amount;++k) {
       const unsigned expected=k+(n!=amount && k>=1 ? 1u : 0u);
       OK(rows[k]==bodies[expected%7u+1]);
    }
}
}
int main(int argc,char** argv){
 if(argc<2 || !argv[1][0] || GetFileAttributesA(argv[1])==INVALID_FILE_ATTRIBUTES)return 77;
 if(argc!=3 || (std::strcmp(argv[2],"normal") && std::strcmp(argv[2],"observe") && std::strcmp(argv[2],"dispatch")))return 2;
 {
    namespace terrain=crew::streamworld;
    namespace route=terrain::dispatch;
    std::vector<std::uint16_t> samples(terrain::kSamples*terrain::kSamples,terrain::Quantize(1500.));
    float a[]={16.f,4.f,20.f},b[]={36.f,5.f,40.f};
    OK(route::Above(samples.data(),-1500.f,a,b));
    // The middle of a long segment and every edge of the one-cell ring
    // are covered. A high vertex between two safe endpoints is unsafe.
    for(int j=4;j<=12;++j)for(int i=3;i<=11;++i) {
        auto& h=samples[j*terrain::kSamples+i];const auto old=h;
        h=terrain::Quantize(1504.f);OK(!route::Above(samples.data(),-1500.f,a,b));h=old;
    }
    a[1]=.5f;OK(!route::Above(samples.data(),-1500.f,a,b));a[1]=4.f;
    b[0]=1024.f;OK(!route::Above(samples.data(),-1500.f,a,b));
    b[0]=NAN;OK(!route::Above(samples.data(),-1500.f,a,b));
    const Id all[]={7,5,12,5},subset[]={7,5,5},bad[]={7,5,5,5},swap[]={5,7};
    OK(route::Ordered(all,4,subset,3) && !route::Ordered(all,4,bad,4) && !route::Ordered(all,4,swap,2));
    OK(!route::Ordered(all,4,subset,0));
 }

 const auto dispatch=std::strcmp(argv[2],"dispatch")==0;
 const auto shadow=std::strcmp(argv[2],"normal")!=0;
 SetEnvironmentVariableW(L"EDF6_SW_ISLANDS",dispatch ? L"dispatch" : shadow ? L"observe" : nullptr);
 image=reinterpret_cast<Byte*>(LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES));
 if(!image || reinterpret_cast<IMAGE_NT_HEADERS64*>(image+reinterpret_cast<IMAGE_DOS_HEADER*>(image)->e_lfanew)->FileHeader.TimeDateStamp!=0x678CCB46)return 2;
 c.debug=shadow;c.expandCull=true;c.sweepIndex=true;
 OK(InstallBulletExpandCull());
 OK((islandprobe::installed.load()!=nullptr)==dispatch);
 OK(CallsTo(islandload::kRay,islandload::kLoad)==!dispatch);
 OK(CallsTo(islandload::kSphere,islandload::kLoad)==!dispatch);
 if(dispatch){
    for(const auto& expected:islandload::sites) {
        auto altered=expected;
        altered.before[3]^=1;OK(!altered.Owned());
        altered=expected;altered.after[4]^=1;OK(!altered.Owned());
        altered=expected;altered.target=image+islandload::kLoad;OK(!altered.Owned());
    }
    for(auto f:{kBuild,kRayBuild}){
       Byte b[5];unsigned at=0;
       OK(islandprobe::installed.load()->verify(f,at,b));
       OK(std::int64_t(at)+5+Rd<std::int32_t>(b,1)==0x11aa620);
    }
 }
 if(failures)return 1;
 Wr<Byte*>(image,0x20b2958,systemData);
 Wr<Byte*>(systemData,0x68,world);
 Wr<Byte*>(world,0x20,image+0x18bc9c0);
 Wr<void*>(world,0x38,bodies);
 Wr<Id>(world,0x40,8);
 for(unsigned i=1;i<=7;++i){ Wr<Id>(bodies[i],0x50,0xbb000000u+i);Wr<Id>(bodies[i],0x54,10);bodies[i][0x88]=1; }
 Wr<void*>(command,0x30,rows);Wr<Id>(command,0x3c,0x80000040u);
 core[0x8c0]=1;
 Wr<Byte*>(shot,0,image+0x1768b78);Wr<Byte*>(core,0x8f0,image+0x1768b78);
 Wr<Byte*>(core,0x990,shot);
 Wr<Id*>(core,0x8c8,input);Wr<Id*>(core,0x8d8,input);
 Wr<float>(core,0,.1f);Wr<float>(core,0xbe0,.1f);Wr<Byte*>(core,0x18,shape);
 profile.route=&Choose;profile.loaded=&Finish;profile.witness=&Ignore;
 for(bool b:{false,true})for(unsigned n:{4u,63u}){
    islandprobe::observer.store(nullptr); Test(b,false,n);
    islandprobe::observer.store(&profile);redirectMode=0;Test(b,dispatch,n);
    redirectMode=1;Test(b,dispatch,n);
    redirectMode=2;Test(b,dispatch,n);
 }
 islandprobe::observer.store(nullptr);
 std::printf("%s: %u intercepted %u delivered %u failures\n",argv[2],offered,completed,failures);
 return failures ? 1 : 0;
}
