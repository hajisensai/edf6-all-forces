// src/cling_hit_logic.h offline: a Havok hit with a NaN / infinite point or normal is no ground for the Cling controller, a
// finite one (a zero normal too: the stock code keeps it unnormalised) is; the report quota. With the real EDF.dll
// (argv[1]): the collector's add-hit slot, the one place the collector is built, and the stock bytes the rule relies on
// (the nearest-hit copy's layout, Update taking the kept normal and its NaN-passing length test).
#include "cling_hit_logic.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <limits>

namespace {
int checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",what);std::exit(1);}
}

bool Bytes(const unsigned char* image,unsigned rva,const unsigned char* want,std::size_t n) {
    return std::memcmp(image+rva,want,n)==0;
}
unsigned Rel32Target(const unsigned char* image,unsigned at,unsigned len) {
    std::int32_t rel=0;
    std::memcpy(&rel,image+at+len-4,4);
    return static_cast<unsigned>(static_cast<std::int64_t>(at)+len+rel);
}

void CheckImage(const char* path) {
    using namespace crew::clinghit;
    auto* const image=reinterpret_cast<unsigned char*>(LoadLibraryExA(path,nullptr,DONT_RESOLVE_DLL_REFERENCES));
    if(!image)return;
    const auto* const dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto* const nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+dos->e_lfanew);
    if(nt->FileHeader.TimeDateStamp!=0x678CCB46)return;
    std::uint64_t slot=0;
    std::memcpy(&slot,image+kAddHitSlot,8);
    const std::uint64_t here=reinterpret_cast<std::uintptr_t>(image),preferred=nt->OptionalHeader.ImageBase;
    Check(slot==here+kAddHit || slot==preferred+kAddHit,"FitTargetCollector slot 4 holds the add-hit 0x6DBC90");
    // 0x6DB3AA: lea rax, [rip+vtable] (48 8D 05 rel32), the only reference to the vtable.
    Check(image[kCollectorBuild]==0x48 && image[kCollectorBuild+1]==0x8D && image[kCollectorBuild+2]==0x05 &&
          Rel32Target(image,kCollectorBuild,7)==kCollectorVtable,"Update builds the collector at 0x6DB3AA");
    bool callsKeep=false;
    for(unsigned at=kAddHit;at<kAddHit+0xA0;++at)callsKeep=callsKeep || (image[at]==0xE8 && Rel32Target(image,at,5)==kKeepNearest);
    Check(callsKeep,"the add-hit hands a filtered hit to the nearest-hit keep 0xD93980");
    static const unsigned char keepFraction[]{0xF3,0x0F,0x10,0x4A,0x20};          // movss xmm1,[rdx+0x20]
    static const unsigned char keepPoint[]{0x0F,0x10,0x02,0x0F,0x11,0x41,0x30};   // hit+0x00 -> collector+0x30
    static const unsigned char keepNormal[]{0x0F,0x10,0x4A,0x10,0x0F,0x11,0x49,0x40};   // hit+0x10 -> collector+0x40
    Check(Bytes(image,kKeepNearest,keepFraction,sizeof keepFraction),"the keep compares the fraction at hit+0x20");
    Check(Bytes(image,kKeepNearest+0x12,keepPoint,sizeof keepPoint),"the keep copies the point from hit+0x00");
    Check(Bytes(image,kKeepNearest+0x19,keepNormal,sizeof keepNormal),"the keep copies the normal from hit+0x10");
    static const unsigned char takeNormal[]{0x0F,0x28,0x45,0xB0,0x0F,0x11,0x43,0x50};   // collector+0x40 -> ctrl+0x50
    static const unsigned char lengthTest[]{0x41,0x0F,0x2E,0xCC,0x7A,0x02,0x74,0x3A};   // ucomiss; jp (NaN: divide); je
    Check(Bytes(image,0x6DB413,takeNormal,sizeof takeNormal),"Update takes the kept normal into ctrl+0x50");
    Check(Bytes(image,0x6DB434,lengthTest,sizeof lengthTest),"Update normalises a NaN normal (jp to the divide)");
    Check(image[0x6DB51C]==0xE8 && Rel32Target(image,0x6DB51C,5)==0x11B1A00,"Update writes the place at 0x6DB51C");
    std::printf("cling_hit_test: EDF.dll checked\n");
}
}  // namespace

int main(int argc,char** argv) {
    using namespace crew::clinghit;
    const float nan=std::numeric_limits<float>::quiet_NaN(),inf=std::numeric_limits<float>::infinity();
    auto hit=[&](float px,float nx,float ny,float nz) {
        struct H { float f[20]; } h{};
        h.f[0]=px;h.f[1]=12.f;h.f[2]=-52.f;h.f[3]=1.f;
        h.f[4]=nx;h.f[5]=ny;h.f[6]=nz;h.f[7]=0.f;
        h.f[8]=0.5f;
        return h;
    };
    Check(HitUsable(hit(45.f,0.f,1.f,0.f).f),"a finite hit is ground");
    Check(HitUsable(hit(45.f,0.f,0.f,0.f).f),"a zero normal stays the stock case (place = point)");
    Check(HitUsable(hit(45.f,1e-30f,0.f,0.f).f),"a tiny finite normal stays the stock case");
    Check(!HitUsable(hit(45.f,nan,nan,nan).f),"a NaN normal (#148) is no hit");
    Check(!HitUsable(hit(45.f,0.f,nan,0.f).f),"one NaN component of the normal is no hit");
    Check(!HitUsable(hit(45.f,inf,0.f,0.f).f),"an infinite normal (its length divides to NaN) is no hit");
    Check(!HitUsable(hit(nan,0.f,1.f,0.f).f),"a NaN point is no hit");
    Check(!HitUsable(hit(-inf,0.f,1.f,0.f).f),"an infinite point is no hit");
    {
        auto h=hit(45.f,0.f,1.f,0.f);
        h.f[7]=nan;h.f[3]=nan;
        Check(HitUsable(h.f),"the w lanes are not read");
    }
    unsigned used=0,taken=0;
    for(unsigned i=0;i<kMostReports+5;++i)taken+=TakeReport(used) ? 1u : 0u;
    Check(taken==kMostReports && used==kMostReports,"the report quota");

    if(argc>1)CheckImage(argv[1]);
    std::printf("cling_hit_test: %d checks passed\n",checks);
    return 0;
}
