// How far the stock scene draws would merge, from the notes of one world view (scene_draw/measure.cpp takes them).
// No game address and no D3D type: tests/scene_measure_test.cpp runs it.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace crew::scenedraw {
constexpr std::uint64_t kHashSeed=0xCBF29CE484222325ull;
// Eight bytes at a time, order kept: a key is a list of parts.
inline std::uint64_t Mix(std::uint64_t h,std::uint64_t v) noexcept {
    h=(h^v)*0x9E3779B97F4A7C15ull;
    return h^(h>>32);
}
inline std::uint64_t MixBytes(std::uint64_t h,const void* data,std::size_t bytes) noexcept {
    const auto* p=static_cast<const unsigned char*>(data);
    for(;bytes>=8;bytes-=8,p+=8) {std::uint64_t v;std::memcpy(&v,p,8);h=Mix(h,v);}
    if(bytes) {std::uint64_t v=0;std::memcpy(&v,p,bytes);h=Mix(h,v);}
    return h;
}

constexpr unsigned kPasses=6;
struct DrawNote {
    std::uint64_t exact=0;      // everything the draw reads but its transform rows
    std::uint64_t loose=0;      // the same without the contents of the material constants
    std::uint32_t segment=0;    // a new number after every Flush that went out and every occlusion query batch
    std::uint8_t pass=0;
    bool model=false;           // drawn by an animation model (0x6BF9F0), not by one of the other callers
};

// Batch sizes: 1, 2, 3-4, 5-8, 9-16, 17 and more. A bucket holds draws, not batches.
constexpr unsigned kSizes=6;
constexpr unsigned SizeBucket(std::uint32_t n) noexcept {
    return n<=2 ? n-1 : n<=4 ? 2u : n<=8 ? 3u : n<=16 ? 4u : 5u;
}
struct Merge {
    std::uint64_t batches=0;
    std::uint64_t draws[kSizes]{};
    void Add(std::uint32_t n) noexcept { if(n){++batches;draws[SizeBucket(n)]+=n;} }
};
struct PassStats {
    std::uint64_t views=0,draws=0,outside=0;   // outside: not an animation model's
    Merge run,segment,view,loose;              // neighbours only; sorted between barriers; sorted over the view; the same by `loose`
};
struct SceneStats {
    PassStats pass[kPasses];
    // One view's notes in draw order. `work` is scratch, kept by the caller so that a view allocates nothing.
    // Only the models' draws are merged: the others stay outside the first chain and break a run.
    void Add(const DrawNote* notes,std::size_t count,std::vector<DrawNote>& work) {
        for(unsigned p=0;p<kPasses;++p) {
            auto& s=pass[p];
            work.clear();
            std::uint32_t run=0;
            std::uint64_t last=0;
            std::uint32_t segment=0;
            bool any=false;
            for(std::size_t i=0;i<count;++i) {
                const auto& n=notes[i];
                if(n.pass!=p)continue;
                any=true;
                if(!n.model){++s.outside;s.run.Add(run);run=0;continue;}
                ++s.draws;
                if(run && last==n.exact && segment==n.segment)++run;
                else {s.run.Add(run);run=1;last=n.exact;segment=n.segment;}
                work.push_back(n);
            }
            s.run.Add(run);
            if(any)++s.views;
            const auto merge=[&](Merge& into,auto key) {
                std::sort(work.begin(),work.end(),[&](const DrawNote& a,const DrawNote& b){return key(a)<key(b);});
                std::uint32_t n=0;
                for(std::size_t i=0;i<work.size();++i) {
                    if(i && key(work[i-1])<key(work[i])){into.Add(n);n=0;}
                    ++n;
                }
                into.Add(n);
            };
            struct Pair { std::uint64_t a,b; bool operator<(const Pair& o) const noexcept {return a!=o.a ? a<o.a : b<o.b;} };
            merge(s.segment,[](const DrawNote& n){return Pair{n.segment,n.exact};});
            merge(s.view,[](const DrawNote& n){return Pair{n.exact,0};});
            merge(s.loose,[](const DrawNote& n){return Pair{n.loose,0};});
        }
    }
};
inline double PerBatch(std::uint64_t draws,const Merge& m) noexcept {
    return m.batches ? static_cast<double>(draws)/static_cast<double>(m.batches) : 0.0;
}
// The share of the draws that lie in batches of three or more, 0..100.
inline double Batched(std::uint64_t draws,const Merge& m) noexcept {
    return draws ? 100.0*static_cast<double>(m.draws[2]+m.draws[3]+m.draws[4]+m.draws[5])/static_cast<double>(draws) : 0.0;
}
}  // namespace crew::scenedraw
