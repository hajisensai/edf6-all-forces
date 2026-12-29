#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>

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
// Every admitted map VS has exactly two t0 reads (both halves of a
// float4 pair). Their single address is SV_InstanceID * b2.x + the
// first BLENDINDICES component. With zero StartInstanceLocation and
// a single copy, the integer index is bounded by its unsigned byte
// input regardless of the bone count constant. Multiple copies and
// every other layout still consume the complete original view.
constexpr unsigned PoseElements(unsigned elements,unsigned copies,bool byteIndex,bool map,unsigned start=0) noexcept {
    return !start && map && copies==1 && byteIndex && elements>256 ? 256u : elements;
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
// The live MRTs are R11G11B10_FLOAT (0,1), RGBA16F (2,4), and
// RG16F (3). Compare each stored colour component independently.
// Exact zeros and signs carry meaning in the G-buffer. Never permit
// a changed zero, sign, NaN, infinity, spare output or depth sample.
struct ColourDelta {
    std::uint64_t differingPixels=0,roundingPixels=0,roundedBytes=0,unsafePixels=0;
    std::uint64_t visibilityChanges=0;
    unsigned maxSteps=0;
    bool Channel(unsigned a,unsigned b,unsigned mantissa,bool signedValue) noexcept {
        if(a==b)return true;
        const unsigned sign=1u<<(mantissa+5);
        if(signedValue && ((a^b)&sign))return false;
        a&=sign-1;b&=sign-1;
        if(!a || !b || (a>>mantissa)==31 || (b>>mantissa)==31)return false;
        const unsigned steps=a>b?a-b:b-a;
        if(steps>maxSteps)maxSteps=steps;
        return steps<=1;
    }
    bool Pixel(unsigned plane,const unsigned char* a,const unsigned char* b) noexcept {
        if(plane>4)return false;
        if(plane<2) {
            std::uint32_t left=0,right=0;
            std::memcpy(&left,a,4);std::memcpy(&right,b,4);
            return Channel(left&2047,right&2047,6,false) &&
                   Channel((left>>11)&2047,(right>>11)&2047,6,false) &&
                   Channel(left>>22,right>>22,5,false);
        }
        const unsigned channels=plane==3?2:4;
        for(unsigned k=0;k<channels;++k) {
            std::uint16_t left=0,right=0;
            std::memcpy(&left,a+2*k,2);std::memcpy(&right,b+2*k,2);
            if(!Channel(left,right,10,true))return false;
        }
        return true;
    }
    void Record(unsigned plane,const unsigned char* a,const unsigned char* b,unsigned changedBytes) noexcept {
        ++differingPixels;
        if(Pixel(plane,a,b)){++roundingPixels;roundedBytes+=changedBytes;}
        else ++unsafePixels;
    }
    bool Safe(std::uint64_t bytes,unsigned mask) const noexcept {
        return bytes && mask && !(mask&~0x1Fu) && !visibilityChanges && !unsafePixels &&
            differingPixels && differingPixels==roundingPixels && bytes==roundedBytes && maxSteps==1;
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
