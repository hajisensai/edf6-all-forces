// Who allocates the blocks of one size, and which of theirs stay: heap_census.h tells what kind of block grows, this whose it is. The
// process's allocations of that size are noted with their stacks (every module's import of HeapAlloc / HeapReAlloc goes through here while
// it is on: the game, its CRT, D3D and the driver alike), and a walk of the heap laps later says which stacks' blocks are still there.
// For a probe's run, never in play: on, every allocation of the process passes one compare more.
#pragma once
#include "edf/patch.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <Psapi.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>

namespace crew::heaptrace {
constexpr int kFrames=14;
constexpr std::uint32_t kRows=1u<<17,kTries=64;
// The last allocation at an address. `at` is written last: a row half written is not read as the new one's.
struct Row { std::atomic<const void*> at{nullptr}; std::uint32_t lap=0,n=0; const void* by[kFrames]{}; };
struct Said { std::uint32_t blocks=0,n=0; const void* by[kFrames]{}; std::uint64_t first[4]{}; };   // a stack's blocks still there, what one of them begins with

class Trace {
public:
    Trace()=default;
    Trace(const Trace&)=delete;
    Trace& operator=(const Trace&)=delete;
    // The rows' own memory (kRows of them, 16 MB of the system's pages, not the heap's), taken before anything is measured: by the first
    // Start it is a step in the very commit the run judges.
    bool Reserve() noexcept {
        if(!rows_)rows_=static_cast<Row*>(VirtualAlloc(nullptr,kRows*sizeof(Row),MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        return rows_!=nullptr;
    }
    // Note every allocation of `bytes` from now on. False: nothing is noted.
    bool Start(std::size_t bytes) noexcept {
        if(on_)return false;
        const HMODULE k=GetModuleHandleW(L"kernel32.dll");
        alloc_=reinterpret_cast<AllocFn>(reinterpret_cast<void*>(GetProcAddress(k,"HeapAlloc")));
        realloc_=reinterpret_cast<ReallocFn>(reinterpret_cast<void*>(GetProcAddress(k,"HeapReAlloc")));
        if(!alloc_ || !realloc_ || !Reserve())return false;
        lost_.store(0);
        bytes_=bytes;
        me=this;
        slots_=Swap(reinterpret_cast<void*>(alloc_),reinterpret_cast<void*>(&Alloc))+Swap(reinterpret_cast<void*>(realloc_),reinterpret_cast<void*>(&Realloc));
        return on_=slots_>0;
    }
    // The imports as they were. (A thread in Alloc comes back out of it: this module stays loaded.)
    void Stop() noexcept {
        if(!on_)return;
        Swap(reinterpret_cast<void*>(&Alloc),reinterpret_cast<void*>(alloc_));
        Swap(reinterpret_cast<void*>(&Realloc),reinterpret_cast<void*>(realloc_));
        on_=false;
    }
    bool On() const noexcept { return on_; }
    int Slots() const noexcept { return slots_; }
    std::size_t Bytes() const noexcept { return bytes_; }
    std::uint32_t Lost() const noexcept { return lost_.load(); }
    void Lap(int lap) noexcept { lap_.store(static_cast<std::uint32_t>(lap)); }
    // The busy blocks of the size noted before lap `before`, by the stack they came from, the most first; `unnoted`: busy ones no row has
    // (there before Start, or by a way no import shows). -1: the heap was not walked to its end.
    int Kept(HANDLE heap,int before,Said* out,int most,std::uint32_t& unnoted) const noexcept {
        static Said all[512];
        int have=0;
        unnoted=0;
        if(!rows_ || !HeapLock(heap))return -1;
        PROCESS_HEAP_ENTRY e{};
        while(HeapWalk(heap,&e)) {
            if(!(e.wFlags&PROCESS_HEAP_ENTRY_BUSY) || e.cbData!=bytes_)continue;
            const Row* const r=Of(e.lpData);
            if(!r){++unnoted;continue;}
            if(static_cast<int>(r->lap)>=before)continue;
            int i=0;
            while(i<have && !(all[i].n==r->n && !std::memcmp(all[i].by,r->by,r->n*sizeof r->by[0])))++i;
            if(i==have) {
                if(have==static_cast<int>(std::size(all)))continue;
                all[have]=Said{};
                all[have].n=r->n;
                std::memcpy(all[have].first,e.lpData,(std::min)(sizeof all[have].first,static_cast<std::size_t>(e.cbData)));
                std::memcpy(all[have].by,r->by,sizeof r->by);
                ++have;
            }
            ++all[i].blocks;
        }
        const bool whole=GetLastError()==ERROR_NO_MORE_ITEMS;
        HeapUnlock(heap);
        if(!whole)return -1;
        std::sort(all,all+have,[](const Said& a,const Said& b){return a.blocks>b.blocks;});
        have=(std::min)(have,most);
        std::copy(all,all+have,out);
        return have;
    }
private:
    using AllocFn=void*(WINAPI*)(HANDLE,DWORD,SIZE_T);
    using ReallocFn=void*(WINAPI*)(HANDLE,DWORD,void*,SIZE_T);
    static std::uint32_t Slot(const void* p) noexcept { return static_cast<std::uint32_t>((reinterpret_cast<std::uint64_t>(p)>>4)*0x9E3779B97F4A7C15ull>>47)&(kRows-1); }
    const Row* Of(const void* p) const noexcept {
        for(std::uint32_t i=Slot(p),n=0;n<kTries;i=(i+1)&(kRows-1),++n) {
            const void* const at=rows_[i].at.load(std::memory_order_acquire);
            if(at==p)return rows_+i;
            if(!at)return nullptr;
        }
        return nullptr;
    }
    // One address is one thread's at a time (it was just given it), so a row that has it is that thread's to write; a free one is claimed.
    __declspec(noinline) void Note(const void* p) noexcept {
        for(std::uint32_t i=Slot(p),n=0;n<kTries;i=(i+1)&(kRows-1),++n) {
            const void* at=rows_[i].at.load(std::memory_order_acquire);
            if(at!=p && (at || !rows_[i].at.compare_exchange_strong(at,p)) && at!=p)continue;
            Row& r=rows_[i];
            r.lap=lap_.load(std::memory_order_relaxed);
            r.n=RtlCaptureStackBackTrace(2,kFrames,const_cast<void**>(r.by),nullptr);
            return;
        }
        lost_.fetch_add(1);
    }
    __declspec(noinline) static void* WINAPI Alloc(HANDLE heap,DWORD flags,SIZE_T bytes) {
        void* const p=me->alloc_(heap,flags,bytes);
        if(bytes==me->bytes_ && p)me->Note(p);
        return p;
    }
    __declspec(noinline) static void* WINAPI Realloc(HANDLE heap,DWORD flags,void* old,SIZE_T bytes) {
        void* const p=me->realloc_(heap,flags,old,bytes);
        if(bytes==me->bytes_ && p)me->Note(p);
        return p;
    }
    // Every loaded module's import slots that hold `from` hold `to`. How many.
    static int Swap(void* from,void* to) noexcept {
        static HMODULE mods[1024];
        DWORD need=0;
        if(!K32EnumProcessModules(GetCurrentProcess(),mods,sizeof mods,&need))return 0;
        int n=0;
        const DWORD count=(std::min)(need,static_cast<DWORD>(sizeof mods))/static_cast<DWORD>(sizeof mods[0]);
        for(DWORD m=0;m<count;++m)n+=SwapIn(reinterpret_cast<unsigned char*>(mods[m]),from,to);
        return n;
    }
    static int SwapIn(unsigned char* base,void* from,void* to) noexcept {
        int n=0;
        __try {
            const auto* const nt=reinterpret_cast<const IMAGE_NT_HEADERS*>(base+reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
            const IMAGE_DATA_DIRECTORY& dir=nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
            if(!dir.VirtualAddress || !dir.Size)return 0;
            for(auto d=reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base+dir.VirtualAddress);d->Name;++d)
                for(auto s=reinterpret_cast<void**>(base+d->FirstThunk);*s;++s)
                    if(*s==from && edf::PatchVtableSlot(s,from,to))++n;   // a slot of an import table is one like any other: claimed, and let go when put back
        } __except(EXCEPTION_EXECUTE_HANDLER) {}
        return n;
    }
    inline static Trace* me=nullptr;
    AllocFn alloc_=nullptr;
    ReallocFn realloc_=nullptr;
    Row* rows_=nullptr;
    std::size_t bytes_=0;
    std::atomic<std::uint32_t> lap_{0},lost_{0};
    int slots_=0;
    bool on_=false;
};

// `p` as the module it is in and the offset there ("EDF.dll+1149D80"), or as the number it is.
inline int NameOf(const void* p,char* out,std::size_t size) noexcept {
    HMODULE m=nullptr;
    wchar_t path[MAX_PATH];
    if(p && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,static_cast<LPCWSTR>(p),&m) &&
       GetModuleFileNameW(m,path,MAX_PATH)) {
        const wchar_t* const name=std::wcsrchr(path,L'\\');
        return std::snprintf(out,size,"%ls+%llX",name ? name+1 : path,
                             static_cast<unsigned long long>(static_cast<const char*>(p)-reinterpret_cast<const char*>(m)));
    }
    return std::snprintf(out,size,"%llX",static_cast<unsigned long long>(reinterpret_cast<std::uint64_t>(p)));
}
// Several, with `<` between, as many as fit whole.
inline void NamesOf(const void* const* p,int n,char* out,std::size_t size) noexcept {
    std::size_t at=0;
    out[0]=0;
    for(int i=0;i<n;++i) {
        char one[MAX_PATH+24];
        const int k=NameOf(p[i],one,sizeof one);
        if(k<=0 || at+static_cast<std::size_t>(k)+2>size)return;
        at+=static_cast<std::size_t>(std::snprintf(out+at,size-at,"%s%s",i ? "<" : "",one));
    }
}
}  // namespace crew::heaptrace
