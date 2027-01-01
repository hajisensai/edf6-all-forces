// Shared offline fixture for the voxel and aircraft Havok shape tests.
// Map the supported executable as data without starting the game.
// Each test executable includes this fixture in one translation unit.
#pragma once
#include <algorithm>
#include <Windows.h>
#include "edf_layout.h"
#include <intrin.h>
#include <malloc.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace crew {
unsigned char* image=nullptr;
void Log(const char* format,...) noexcept { va_list args;va_start(args,format);std::vprintf(format,args);va_end(args);std::puts(""); }
}

namespace havok_fixture {
using Byte=unsigned char;

int failed=0,checks=0;
void Check(bool ok,const char* what) { ++checks;if(!ok){++failed;std::printf("FAIL: %s\n",what);} }

void* __fastcall Gone(void* a,int) { return a; }
void* __fastcall Take(void*,std::size_t n,int) { return _aligned_malloc(n,16); }
void __fastcall Give(void*,void* p,std::size_t) { _aligned_free(p); }
void* __fastcall TakeSome(void*,int* n,int) { return _aligned_malloc(static_cast<std::size_t>(*n),16); }
void* __fastcall Again(void*,void* p,std::size_t old,int* n,int) {
    void* const q=_aligned_malloc(static_cast<std::size_t>(*n),16);
    if(p!=nullptr && q!=nullptr){std::memcpy(q,p,(std::min)(old,static_cast<std::size_t>(*n)));_aligned_free(p);}
    return q;
}
void __fastcall Odd() { std::puts("FAIL: a slot of the heap nobody has written");std::fflush(stdout);ExitProcess(1); }
void* methods[32];
void* heap[1]={methods};
template<class F> F Fn(unsigned rva) { return reinterpret_cast<F>(crew::image+rva); }
void Write(void* at,const void* value) { DWORD old;VirtualProtect(at,8,PAGE_READWRITE,&old);std::memcpy(at,value,8); }

bool Start(int argc,char** argv) {
    const HMODULE module=argc==2 ? LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES) : nullptr;
    if(module==nullptr)return false;
    crew::image=reinterpret_cast<Byte*>(module);
    Byte* const image=crew::image;
    void* const slots[]={reinterpret_cast<void*>(&Gone),reinterpret_cast<void*>(&Take),reinterpret_cast<void*>(&Give),
        reinterpret_cast<void*>(&TakeSome),reinterpret_cast<void*>(&Give),reinterpret_cast<void*>(&Again)};
    for(std::size_t i=0;i<std::size(methods);++i)methods[i]=i<std::size(slots) ? slots[i] : reinterpret_cast<void*>(&Odd);
    const auto* const nt=reinterpret_cast<IMAGE_NT_HEADERS64*>(image+reinterpret_cast<IMAGE_DOS_HEADER*>(image)->e_lfanew);
    if(nt->FileHeader.TimeDateStamp!=0x678CCB46)return false;
    for(auto* d=reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(image+nt->OptionalHeader.DataDirectory[1].VirtualAddress);d->Name!=0;++d) {
        const char* const name=reinterpret_cast<char*>(image)+d->Name;
        bool ours=false;
        for(const char* const some:{"api-ms","vcruntime","kernel32","msvcp"})ours=ours || _strnicmp(name,some,std::strlen(some))==0;
        const HMODULE from=ours ? LoadLibraryA(name) : nullptr;
        if(from==nullptr)continue;
        const auto* want=reinterpret_cast<IMAGE_THUNK_DATA64*>(image+d->OriginalFirstThunk);
        for(auto* to=reinterpret_cast<IMAGE_THUNK_DATA64*>(image+d->FirstThunk);want->u1.AddressOfData!=0;++want,++to) {
            if((want->u1.Ordinal&IMAGE_ORDINAL_FLAG64)!=0)continue;
            const FARPROC got=GetProcAddress(from,reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(image+want->u1.AddressOfData)->Name);
            Write(to,&got);
        }
    }
    // The thread's block of the DLL, in a table of blocks of our own, and in it Havok's router with the heap behind it.
    static Byte block[0x1000];
    static void* blocks[128];
    static void* thread[0x100];
    alignas(16) static void* router[0x40];
    const auto* const tls=reinterpret_cast<IMAGE_TLS_DIRECTORY64*>(image+nt->OptionalHeader.DataDirectory[9].VirtualAddress);
    std::memcpy(block,reinterpret_cast<void*>(tls->StartAddressOfRawData),static_cast<std::size_t>(tls->EndAddressOfRawData-tls->StartAddressOfRawData));
    void** const was=reinterpret_cast<void**>(__readgsqword(0x58));
    MEMORY_BASIC_INFORMATION about{};
    VirtualQuery(was,&about,sizeof about);
    std::memcpy(blocks,was,8*(std::min)(std::size_t{64},static_cast<std::size_t>(static_cast<Byte*>(about.BaseAddress)+about.RegionSize-reinterpret_cast<Byte*>(was))/8));
    blocks[100]=block;
    *reinterpret_cast<int*>(tls->AddressOfIndex)=100;
    thread[0]=router;thread[1]=thread+0x31;
    Fn<void*(__fastcall*)(void*)>(0x979C10)(router);
    constexpr std::size_t kStack=64u<<20;
    Byte* const stack=static_cast<Byte*>(_aligned_malloc(kStack,128));
    if(stack==nullptr)return false;
    router[2]=reinterpret_cast<void*>(kStack);router[3]=stack;router[4]=stack+kStack;
    for(int slot=0x50/8;slot<=0x70/8;++slot)router[slot]=heap;
    void* const mine=thread;
    std::memcpy(block+8,&mine,8);block[0x24]=1;
    __writegsqword(0x58,reinterpret_cast<unsigned long long>(blocks));
    void* const table=methods;
    for(unsigned at=0x20B7200;at<0x20B7240;at+=8)Write(image+at,&table);
    InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(image+0x213A638));
    int result[4]{};
    Fn<void*(__fastcall*)(int*,void**)>(0xD9A450)(result,reinterpret_cast<void**>(image+0x20F1930));
    return true;
}
} // namespace havok_fixture
