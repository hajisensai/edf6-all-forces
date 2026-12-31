// Exercise the constructor and both helicopter calls on a private EDF.dll mapping.
#include "edf_layout.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
void Check(bool ok,const char* what) {
    if(!ok) {
        std::fprintf(stderr,"FAIL: %s\n",what);
        std::exit(1);
    }
}
constexpr unsigned calls[]={0x3F954F,0x65437B,0x654515};
unsigned char original[3][5];
unsigned failAt=0,writes=0,logs=0;
}

namespace edf {
// Fail one forward write. Restores still go through the real comparison, protection and flush.
bool TestPatch(unsigned char* at,const unsigned char* expected,const unsigned char* replacement,
               std::size_t size,const char* owner=__builtin_FILE()) noexcept {
    if(writes<3 && at==crew::image+calls[writes]) {
        Check(size==5 && std::memcmp(expected,original[writes],5)==0,"original call in installation order");
        if(++writes==failAt)return false;
    }
    return PatchCode(at,expected,replacement,size,Claim::kSole,owner);
}
}
#define PatchCode TestPatch
#include "../src/heli_shield_gate.cpp"
#undef PatchCode

namespace crew {
unsigned char* image=nullptr;
Config config{};
const Config& Cfg() noexcept { return config; }
void Log(const char*,...) noexcept { ++logs; }
}

namespace {
using crew::image;
template<std::size_t N>
void PutCode(unsigned rva,const unsigned char (&code)[N]) {
    unsigned char before[N];
    std::memcpy(before,image+rva,N);
    Check(edf::PatchCode(image+rva,before,code,N),"prepare private test image");
}

void CheckStock() {
    for(unsigned i=0;i<3;++i) {
        Check(std::memcmp(image+calls[i],original[i],5)==0,"all original call bytes retained");
        Check(!edf::CodeOwner(image+calls[i]),"no dangling patch claim");
    }
}

// Supply the Win64 call frame around each in-place E8. Count entries at the actual
// 64FB20 address through RCX, without running a Havok query against a nonexistent world.
void ProbeBoth(unsigned expected) {
    for(unsigned i=1;i<3;++i) {
        unsigned count=0;
        reinterpret_cast<void(*)(unsigned*)>(image+calls[i]-4)(&count);
        Check(count==expected,i==1 ? "probe at 65437B" : "probe at 654515");
    }
}

void Construct() {
    // Supply the live registers for the stock [3F9540,3F9554) block (RSI = owner,
    // R13 = BarrierInfo, EBX = 0). Keep the original byte store and both argument
    // computations intact. The layer setter records its argument on the fake body.
    constexpr unsigned char enter[]={0x53,0x56,0x41,0x55,0x48,0x83,0xEC,0x20,
                                      0x48,0x8B,0xF1,0x4C,0x8B,0xEA,0x33,0xDB};
    constexpr unsigned char leave[]={0x48,0x83,0xC4,0x20,0x41,0x5D,0x5E,0x5B,0xC3};
    PutCode(0x3F9540-sizeof(enter),enter);
    PutCode(0x3F9554,leave);
    PutCode(0x6E9320,{0x89,0x11,0xC3});
    alignas(16) unsigned char owner[0x1000]{};
    auto* info=owner+0xF90;
    info[12]=1;
    reinterpret_cast<void(*)(void*)>(image+0x22E7B0)(info);
    Check(!info[12],"common constructor clears the byte");
    reinterpret_cast<void(*)(void*,void*)>(image+0x3F9540-sizeof(enter))(owner,info);
    Check(info[12]==1 && owner[0xD80]==14,"stock byte store and forwarded body/layer");
}
}

int main(int argc,char** argv) {
    if(argc<2 || !argv[1][0])return 77;
    image=reinterpret_cast<unsigned char*>(LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES));
    Check(image!=nullptr,"map EDF.dll without DllMain");
    const auto* nt=reinterpret_cast<IMAGE_NT_HEADERS64*>(image+reinterpret_cast<IMAGE_DOS_HEADER*>(image)->e_lfanew);
    Check(nt->FileHeader.TimeDateStamp==0x678CCB46 && nt->OptionalHeader.SizeOfImage==0x22CE000,"supported EDF.dll");
    for(unsigned i=0;i<3;++i)std::memcpy(original[i],image+calls[i],5);
    PutCode(0x3F9544,{0});
    Check(!crew::InstallHeliShieldGate() && logs==1 && writes==0,"reject changed writer before patching");
    CheckStock();
    PutCode(0x3F9544,{1});
    // A foreign last call must survive and leave the earlier sites untouched.
    PutCode(calls[2],{0xE9});
    logs=0;
    Check(!crew::InstallHeliShieldGate() && logs==1 && writes==0,"reject a foreign call before patching");
    Check(image[calls[2]]==0xE9,"foreign opcode retained");
    PutCode(calls[2],{0xE8});
    CheckStock();
    for(failAt=1;failAt<=3;++failAt) {
        writes=logs=0;
        Check(!crew::InstallHeliShieldGate() && writes==failAt && logs==1,"fail at each installation stage");
        CheckStock();
    }
    writes=failAt=0;
    Check(crew::config.heliShieldGate,"default on");
    crew::config.heliShieldGate=false;
    Check(crew::InstallHeliShieldGate() && writes==3,"install even when disabled");
    for(unsigned i=1;i<3;++i) {
        PutCode(calls[i]-4,{0x48,0x83,0xEC,0x28});
        PutCode(calls[i]+5,{0x48,0x83,0xC4,0x28,0xC3});
    }
    PutCode(0x64FB20,{0xFF,0x01,0xC3});
    ProbeBoth(1);
    crew::config.heliShieldGate=true;
    ProbeBoth(0);
    crew::config.heliShieldGate=false;
    Construct();
    crew::config.heliShieldGate=true;
    ProbeBoth(1);
    std::puts("heli_shield_gate_native: rollback, both calls, live switch and stock anchor store passed");
}
