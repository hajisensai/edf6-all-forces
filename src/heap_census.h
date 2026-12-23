// What a heap's blocks are, by size and by what they begin with: the one thing that says whose a slow growth is. HeapSummary tells only
// the sum. For a probe's run: a walk holds the heap's lock for some hundred ms.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace crew::heapcensus {
// Blocks of up to kExact bytes by their very size, larger ones by the power of two they fit in.
constexpr std::uint32_t kExact=4096;
constexpr std::uint32_t SizeOf(std::uint64_t bytes) noexcept {
    if(bytes<=kExact)return static_cast<std::uint32_t>(bytes);
    std::uint64_t p=kExact;
    while(p<bytes && p<0x80000000ull)p*=2;
    return static_cast<std::uint32_t>(p);
}
constexpr int kBands=9;
constexpr std::uint64_t kBand[kBands]={32,64,128,256,1024,4096,65536,1048576,~0ull};   // the most bytes of each
constexpr const char* kBandName[kBands]={"32","64","128","256","1k","4k","64k","1m","more"};
constexpr int BandOf(std::uint64_t bytes) noexcept { int b=0;while(bytes>kBand[b])++b;return b; }

struct Module { const unsigned char* at=nullptr; std::size_t size=0; };   // its image: a block that begins with an address in it (a vtable) is named by it
struct Kind { std::uint32_t bytes=0,tag=0,n=0; };   // tag: 0, or 1<<31 for the second module, with the address's offset in it
struct Band { std::uint64_t busyN=0,busyBytes=0,freeN=0,freeBytes=0; };

// Its tables are the system's pages, not the heap's: a walk must not change what it walks.
class Census {
public:
    Census()=default;
    Census(const Census&)=delete;
    Census& operator=(const Census&)=delete;
    ~Census() { if(kinds_)VirtualFree(kinds_,0,MEM_RELEASE); }
    // Every block of `heap`. False: not walked to its end (nothing in here may be compared then).
    bool Take(HANDLE heap,const Module (&modules)[2]) noexcept {
        whole_=false;lost_=0;
        std::memset(band_,0,sizeof band_);
        if(!kinds_)kinds_=static_cast<Kind*>(VirtualAlloc(nullptr,kRows*sizeof(Kind),MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        if(!kinds_)return false;
        std::memset(kinds_,0,kRows*sizeof(Kind));
        if(!HeapLock(heap))return false;
        PROCESS_HEAP_ENTRY e{};
        while(HeapWalk(heap,&e)) {
            if(e.wFlags&(PROCESS_HEAP_REGION|PROCESS_HEAP_UNCOMMITTED_RANGE))continue;
            Band& b=band_[BandOf(e.cbData)];
            if(!(e.wFlags&PROCESS_HEAP_ENTRY_BUSY)){++b.freeN;b.freeBytes+=e.cbData;continue;}
            ++b.busyN;b.busyBytes+=e.cbData;
            std::uint64_t first=0;
            if(e.cbData>=sizeof first)std::memcpy(&first,e.lpData,sizeof first);
            Count(SizeOf(e.cbData),TagOf(first,modules));
        }
        whole_=GetLastError()==ERROR_NO_MORE_ITEMS;
        HeapUnlock(heap);
        return whole_;
    }
    bool Whole() const noexcept { return whole_; }
    const Band& At(int band) const noexcept { return band_[band]; }
    std::uint32_t Lost() const noexcept { return lost_; }   // blocks of kinds the table had no room for
    // The `most` kinds whose blocks grew by the most bytes since `since`: n is how many more. Returns how many it wrote.
    int Grown(const Census& since,Kind* out,int most) const noexcept {
        int have=0;
        if(!whole_ || !since.whole_)return 0;
        for(std::uint32_t i=0;i<kRows;++i) {
            const Kind& k=kinds_[i];
            if(!k.n)continue;
            const std::uint32_t before=since.Of(k.bytes,k.tag);
            if(k.n<=before)continue;
            const Kind g{k.bytes,k.tag,k.n-before};
            const auto size=[](const Kind& x){return static_cast<std::uint64_t>(x.bytes)*x.n;};
            int at=have;
            while(at && size(out[at-1])<size(g))--at;
            if(at>=most)continue;
            for(int j=(std::min)(have,most-1);j>at;--j)out[j]=out[j-1];
            out[at]=g;
            have=(std::min)(have+1,most);
        }
        return have;
    }
    std::uint32_t Of(std::uint32_t bytes,std::uint32_t tag) const noexcept {
        if(!kinds_)return 0;
        for(std::uint32_t i=Slot(bytes,tag),n=0;n<kRows && kinds_[i].n;i=(i+1)&(kRows-1),++n)
            if(kinds_[i].bytes==bytes && kinds_[i].tag==tag)return kinds_[i].n;
        return 0;
    }
    // This walk is what later ones are compared with.
    void Swap(Census& o) noexcept {
        std::swap(kinds_,o.kinds_);std::swap(band_,o.band_);std::swap(whole_,o.whole_);std::swap(lost_,o.lost_);
    }
private:
    static constexpr std::uint32_t kRows=1u<<16;
    static std::uint32_t Slot(std::uint32_t bytes,std::uint32_t tag) noexcept { return ((bytes*0x9E3779B1u)^(tag*0x85EBCA77u)^(tag>>13))&(kRows-1); }
    static std::uint32_t TagOf(std::uint64_t first,const Module (&modules)[2]) noexcept {
        for(int m=0;m<2;++m) {
            const auto at=reinterpret_cast<std::uint64_t>(modules[m].at);
            if(at && first>=at && first-at<modules[m].size)return static_cast<std::uint32_t>(first-at)|(m ? 0x80000000u : 0u);
        }
        return 0;
    }
    void Count(std::uint32_t bytes,std::uint32_t tag) noexcept {
        std::uint32_t i=Slot(bytes,tag);
        for(std::uint32_t n=0;n<kMostTries;i=(i+1)&(kRows-1),++n) {
            Kind& k=kinds_[i];
            if(!k.n){k={bytes,tag,1};return;}
            if(k.bytes==bytes && k.tag==tag){++k.n;return;}
        }
        ++lost_;
    }
    static constexpr std::uint32_t kMostTries=256;
    Kind* kinds_=nullptr;
    Band band_[kBands]{};
    bool whole_=false;
    std::uint32_t lost_=0;
};
}  // namespace crew::heapcensus
