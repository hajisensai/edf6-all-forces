#pragma once
// 0x302EE0 and 0x302960 in the supported EDF.dll. Each emitter owns
// its own native ring and draw snapshot. Never cache an entry, span,
// pointer, or lifetime across calls. The code that can spawn or resize
// stays in the unmodified original.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <immintrin.h>

namespace crew::particle_ring {
using B=unsigned char;
using U=std::uint32_t;
using N=std::uint64_t;
struct SessionStamp {
    const void* system=nullptr;
    const void* scene=nullptr;
    N generation=0;
    U step=0;
    bool allow=false;
    template<class Check>
    bool Offline(const void* sys,const void* current,U ordinal,N stamp,Check confirm) noexcept {
        if(!sys || !current || !stamp)return false;
        if(system!=sys || scene!=current || step!=ordinal || generation!=stamp)
            *this={sys,current,stamp,ordinal,confirm()};
        return allow;
    }
};
struct alignas(16) Snapshot {
    float position[4],color[4],aux[4],phase,size;
    B frame,pad[7];
};
struct alignas(16) Entry {
    Snapshot draw;
    float velocity[4],deltaAngle,deltaSize,extra[2],colorRate[4],animation,rate;
    U remaining,tail;
};
static_assert(sizeof(Snapshot)==64 && sizeof(Entry)==128 && offsetof(Entry,remaining)==0x78);
struct alignas(16) Emitter {
    B h0[0x10];
    U repeats;
    B h1[0x0c];
    float drag;
    B h2[0x0c];
    float acceleration[4];
    B h3[0x10],emits,h4[0x117];
    U frames;
    B h5[0xc];
    Entry* entries;
    N capacity0,capacity,count,first,padA;
    Snapshot* out;
    N room,written;
    B h6[0x50];
    float center[4],extent[4];
    int interval;
    B end[12];
};
static_assert(offsetof(Emitter,emits)==0x50 && offsetof(Emitter,frames)==0x168 && offsetof(Emitter,entries)==0x178);
static_assert(offsetof(Emitter,capacity)==0x188 && offsetof(Emitter,count)==0x190 && offsetof(Emitter,first)==0x198);
static_assert(offsetof(Emitter,out)==0x1a8 && offsetof(Emitter,written)==0x1b8 && offsetof(Emitter,center)==0x210);
static_assert(offsetof(Emitter,interval)==0x230 && sizeof(Emitter)==0x240);
inline bool Separate(const void* p,N n,const void* q,N k) {
    const auto a=reinterpret_cast<std::uintptr_t>(p),b=reinterpret_cast<std::uintptr_t>(q);
    return a<b?b-a>=n:a-b>=k;
}
inline bool Ring(const Emitter& e) {
    return e.capacity && e.capacity<=65536 && e.count<=e.capacity && e.first<e.capacity &&
           e.entries && !(reinterpret_cast<std::uintptr_t>(e.entries)&15) &&
           Separate(&e,sizeof(e),e.entries,e.capacity*sizeof(Entry));
}
inline bool CanUpdate(const Emitter& e) {
    const auto n=e.repeats+1u;
    return Ring(e)&&n<=4&&(!e.emits||!n||e.interval>=static_cast<int>(n));
}
inline bool CanPrepare(const Emitter& e) {
    return Ring(e)&&e.out&&e.room>=e.count&&!(reinterpret_cast<std::uintptr_t>(e.out)&15)&&
           Separate(&e,sizeof(e),e.out,e.count*64)&&Separate(e.entries,e.capacity*128,e.out,e.count*64);
}
// A small finite envelope avoids exceptions, NaN payload selection
// and overflow even on repeated passes. Ignore the unrelated padding.
inline __m128i Bad(__m128 values) noexcept {
    const auto bits=_mm_and_si128(_mm_castps_si128(values),_mm_set1_epi32(0x7fffffff));
    return _mm_cmpgt_epi32(bits,_mm_set1_epi32(0x49742400)); // abs > 1e6, NaN, infinity
}
inline __m128 Two(const float* src) noexcept {
    return _mm_castsi128_ps(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(src)));
}
template<bool Advance>
inline bool SafeSpan(const Entry* p,N count) noexcept {
    auto bad=_mm_setzero_si128();
    for(;count;--count,++p) {
        auto mask=_mm_or_si128(Bad(_mm_load_ps(p->draw.position)),Bad(_mm_load_ps(p->draw.color)));
        mask=_mm_or_si128(mask,Bad(Two(&p->draw.phase)));
        if constexpr(Advance) {
            mask=_mm_or_si128(mask,Bad(_mm_load_ps(p->velocity)));
            mask=_mm_or_si128(mask,Bad(_mm_load_ps(p->colorRate)));
            mask=_mm_or_si128(mask,Bad(Two(&p->deltaAngle)));
            mask=_mm_or_si128(mask,Bad(Two(&p->animation)));
        }
        bad=_mm_or_si128(bad,mask);
    }
    return !_mm_movemask_epi8(bad);
}
template<bool Advance>
inline bool Eligible(const Emitter& e) noexcept {
    if((_mm_getcsr()&0x1f80)!=0x1f80 || e.count<4 || !(Advance?CanUpdate(e):CanPrepare(e)))return false;
    if constexpr(Advance) {
        if(_mm_movemask_epi8(Bad(_mm_load_ps(e.acceleration))) ||
           _mm_movemask_epi8(Bad(_mm_set1_ps(e.drag))))return false;
    }
    const N first=(std::min)(e.count,e.capacity-e.first);
    return SafeSpan<Advance>(e.entries+e.first,first) && SafeSpan<Advance>(e.entries,e.count-first);
}
inline __m128 KeepW(__m128 xyz,__m128 old) {
    const auto mask=_mm_castsi128_ps(_mm_set_epi32(-1,0,0,0));
    return _mm_or_ps(_mm_and_ps(mask,old),_mm_andnot_ps(mask,xyz));
}
inline void UpdateSpan(Entry* p,N count,__m128 end,__m128 drag,__m128 accel) {
    const auto zero=_mm_setzero_ps();
    for(;count;--count,++p) {
        const auto pos=_mm_load_ps(p->draw.position),vel=_mm_load_ps(p->velocity);
        const auto advance=_mm_add_ps(pos,vel);
        _mm_store_ps(p->draw.position,KeepW(advance,pos));
        const auto turn=_mm_add_ss(_mm_load_ss(&p->draw.phase),_mm_load_ss(&p->deltaAngle));
        const auto grow=_mm_add_ss(_mm_load_ss(&p->deltaSize),_mm_load_ss(&p->draw.size));
        _mm_store_ss(&p->draw.phase,turn);_mm_store_ss(&p->draw.size,grow);
        const auto c=_mm_add_ps(_mm_load_ps(p->colorRate),_mm_load_ps(p->draw.color));
        _mm_store_ps(p->draw.color,_mm_andnot_ps(_mm_cmplt_ps(c,zero),c));
        auto key=_mm_add_ss(_mm_load_ss(&p->rate),_mm_load_ss(&p->animation));
        if(_mm_comigt_ss(key,end))key=end;
        _mm_store_ss(&p->animation,key);
        p->draw.frame=static_cast<B>(_mm_cvttss_si64(key));
        const auto scaled=KeepW(_mm_mul_ps(drag,vel),vel);
        _mm_store_ps(p->velocity,KeepW(_mm_add_ps(accel,scaled),vel));
        _mm_store_ss(&p->deltaAngle,_mm_mul_ss(_mm_load_ss(&p->deltaAngle),drag));
        --p->remaining;
    }
}
inline void Update(Emitter& e) noexcept {
    const U passes=e.repeats+1u;e.repeats=0;
    for(U pass=0;pass<passes;++pass) {
        if(e.emits)--e.interval;
        if(!e.count)break;
        while(static_cast<int>(e.entries[e.first].remaining)<=0) {
            if(++e.first==e.capacity)e.first=0;
            if(!--e.count)return;
        }
        const N first=(std::min)(e.count,e.capacity-e.first);
        const auto end=_mm_cvtsi64_ss(_mm_setzero_ps(),static_cast<long long>(e.frames-1u));
        const auto drag=_mm_set1_ps(e.drag),accel=_mm_load_ps(e.acceleration);
        // Origin and state updates are sequential. Only the indexing changes.
        UpdateSpan(e.entries+e.first,first,end,drag,accel);
        UpdateSpan(e.entries,e.count-first,end,drag,accel);
    }
}
inline void PrepareSpan(const Entry* p,N count,Snapshot*& dst,__m128& lo,__m128& hi) {
    const auto one=_mm_set_ss(1.f);
    for(;count;--count,++p) {
        if(static_cast<int>(p->remaining)<=0)continue;
        const auto pos=_mm_load_ps(p->draw.position);
        const auto color=_mm_load_ps(p->draw.color);
        const auto aux=_mm_load_ps(p->draw.aux);
        _mm_store_ps(dst->position,pos);_mm_store_ps(dst->color,color);_mm_store_ps(dst->aux,aux);
        std::memcpy(&dst->phase,&p->draw.phase,8);dst->frame=p->draw.frame; // final 7 bytes remain untouched
        if(_mm_comigt_ss(_mm_shuffle_ps(color,color,255),one))dst->color[3]=1.f;
        const auto r=_mm_set1_ps(p->draw.size);
        lo=_mm_min_ps(lo,KeepW(_mm_sub_ps(pos,r),pos));
        hi=_mm_max_ps(hi,KeepW(_mm_add_ps(pos,r),pos));
        ++dst;
    }
}
inline void Prepare(Emitter& e) noexcept {
    const auto seed=_mm_set1_ps(1.f);
    auto lo=KeepW(_mm_set1_ps((std::numeric_limits<float>::max)()),seed);
    auto hi=KeepW(_mm_set1_ps(-(std::numeric_limits<float>::max)()),seed);
    auto* out=e.out;
    const N first=(std::min)(e.count,e.capacity-e.first);
    PrepareSpan(e.entries+e.first,first,out,lo,hi);
    PrepareSpan(e.entries,e.count-first,out,lo,hi);
    e.written=static_cast<N>(out-e.out);
    lo=KeepW(lo,seed);hi=KeepW(hi,seed);
    const auto half=_mm_set1_ps(.5f);
    const auto middle=_mm_mul_ps(half,_mm_add_ps(lo,hi));
    const auto size=_mm_mul_ps(half,_mm_sub_ps(hi,lo));
    const auto radius=_mm_max_ps(size,_mm_set1_ps(.0001f));
    _mm_store_ps(e.center,KeepW(middle,seed));
    _mm_store_ps(e.extent,KeepW(radius,seed));
}
} // namespace crew::particle_ring
