#pragma once
#include <cstdint>
#include <cstddef>

namespace crew::instance12 {
constexpr unsigned kCached=0x10FF736,kMaterial=0x10FF7AE;
constexpr unsigned kLod=0x10FF620,kOwnerSite=0x175E60;
constexpr unsigned kSteps=6;
constexpr unsigned kMaxRows=64;
constexpr unsigned StampByte(unsigned hash,unsigned char byte) noexcept {
    return (hash^byte)*16777619u;
}
inline unsigned Stamp(const void* bytes,std::size_t size) noexcept {
    unsigned h=2166136261u;
    const auto* p=static_cast<const unsigned char*>(bytes);
    for(std::size_t i=0;i<size;++i)h=StampByte(h,p[i]);
    return h;
}
struct Signature {
    unsigned bytes=0,stamp=0;
    bool operator==(Signature b) const noexcept {return bytes==b.bytes && stamp==b.stamp;}
};
struct Sample {
    unsigned origin=0,pass=0,flags=0;
    Signature vs{},ps{},layout{};
    unsigned stride[2]{},indexFormat=0,targets=0,depth=0,slice=0;
    bool operator==(const Sample& b) const noexcept {
        return origin==b.origin && pass==b.pass && flags==b.flags && vs==b.vs && ps==b.ps &&
            layout==b.layout && stride[0]==b.stride[0] && stride[1]==b.stride[1] &&
            indexFormat==b.indexFormat && targets==b.targets && depth==b.depth && slice==b.slice;
    }
};
struct Count {
    std::uint64_t calls=0,instances=0,indices=0;
    unsigned peak=0;
    void Add(unsigned n,unsigned copies) noexcept {
        ++calls;
        instances+=copies;
        indices+=std::uint64_t(n)*copies;
        if(copies>peak)peak=copies;
    }
};
struct Row {
    Sample key{};
    Count count{};
    unsigned groups=0,last=0,streak=0,longest=0;
};
struct Census {
    Row rows[kMaxRows]{};
    unsigned used=0,overflow=0,groups=0,unbound=0,largest=0;
    Count total{};
    void Start() noexcept {used=overflow=groups=unbound=largest=0;total={};}
    Row* Add(const Sample& key,unsigned group,unsigned n,unsigned copies,bool& first) noexcept {
        total.Add(n,copies);
        first=false;
        unsigned i=0;
        while(i<used && !(rows[i].key==key))++i;
        if(i==used) {
            if(i==kMaxRows){++overflow;return nullptr;}
            rows[i]=Row{key};++used;first=true;
        }
        auto& row=rows[i];
        if(row.last!=group){row.last=group;row.streak=0;++row.groups;}
        if(++row.streak>row.longest)row.longest=row.streak;
        row.count.Add(n,copies);
        return &row;
    }
};
constexpr unsigned Window(unsigned view) noexcept {
    // Re-sample after map streaming and the initial proofs have settled.
    constexpr unsigned start[]={8,120,600,1800,3600};
    for(auto i:start)if(view>=i && view-i<kSteps)return i;
    return 0;
}
constexpr bool Eligible(unsigned origin,unsigned count,unsigned copies,unsigned first,int base,
                        unsigned start,unsigned expected,bool same) noexcept {
    return same && (origin==kCached || origin==kMaterial) && count && copies && copies==expected &&
           !first && !base && !start;
}
} // namespace crew::instance12
