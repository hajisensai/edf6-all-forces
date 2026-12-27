#pragma once
#include <immintrin.h>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <cstddef>

namespace crew::castbounds {
// EDF.dll 0xEB34C6: packed xyz vertices, two shape counts, a cast
// query, a main collector and an optional initial-overlap collector.
// The three basis records are the local A axes expressed in B space.
struct Query {
    float origin[4],motion[4],axis[3][4],translation[4];
    float tolerance[4],initial[4],radiusA[4],radius[4];
    int flags;
};
struct Result {
    float fraction,rest[15];
    int hit;
};
static_assert(sizeof(Query)==164 && sizeof(Result)==68);

struct Bounds { __m128 lo,hi,sum; };
// These are tightly packed 12-byte vertices. Load the last triple
// without reading a fourth float beyond the allocation.
inline __m128 Last(const float* p) noexcept {
    __m128 xy=_mm_setzero_ps();
    std::memcpy(&xy,p,8);
    return _mm_movelh_ps(xy,_mm_load_ss(p+2));
}
template<unsigned N> inline Bounds Box(const float* p) noexcept {
    static_assert(N==3 || N==4 || N==8);
    const auto a=_mm_loadu_ps(p),b=_mm_loadu_ps(p+3);
    Bounds box{_mm_min_ps(a,b),_mm_max_ps(a,b),_mm_add_ps(a,b)};
    for(unsigned i=2;i<N;++i) {
        const auto v=i+1==N ? Last(p+3*i) : _mm_loadu_ps(p+3*i);
        box.lo=_mm_min_ps(box.lo,v);box.hi=_mm_max_ps(box.hi,v);
        box.sum=_mm_add_ps(box.sum,v);
    }
    return box;
}
// Eight corners dominate scene casts. Reduce independent pairs to
// shorten the min/max dependency chain. Preserve the ordered sum
// used to reject non-finite data and the exact last vertex load.
template<> inline Bounds Box<8>(const float* p) noexcept {
    const auto a=_mm_loadu_ps(p),b=_mm_loadu_ps(p+3),c=_mm_loadu_ps(p+6),d=_mm_loadu_ps(p+9);
    const auto e=_mm_loadu_ps(p+12),f=_mm_loadu_ps(p+15),g=_mm_loadu_ps(p+18);
    // The final four floats contain the entire last vertex and one
    // preceding component. Shift that component out, without a
    // partial stack store or any access past the packed triples.
    const auto h=_mm_castsi128_ps(_mm_srli_si128(_mm_castps_si128(_mm_loadu_ps(p+20)),4));
    const auto low=_mm_min_ps(_mm_min_ps(_mm_min_ps(a,b),_mm_min_ps(c,d)),_mm_min_ps(_mm_min_ps(e,f),_mm_min_ps(g,h)));
    const auto high=_mm_max_ps(_mm_max_ps(_mm_max_ps(a,b),_mm_max_ps(c,d)),_mm_max_ps(_mm_max_ps(e,f),_mm_max_ps(g,h)));
    const auto first=_mm_add_ps(_mm_add_ps(_mm_add_ps(a,b),c),d);
    const auto sum=_mm_add_ps(_mm_add_ps(_mm_add_ps(_mm_add_ps(first,e),f),g),h);
    return {low,high,sum};
}
// The query maps B to A by dotting B-translation against each
// axis. Bound that image by interval arithmetic. Sweep A over the full
// range, even where the collector already has a shorter fraction.
// 0xEB350B only forwards a second result whose distance (+0x10)
// is <= the start collector's threshold. Reject the pair only if
// both the entire sweep and that additional margin are separated.
inline bool StartAccepted(const Result& second,float threshold) noexcept {
    return second.hit && second.rest[3]<=threshold;
}
// Four more possible separating directions in A space. The first
// is the triangle normal. The others are perpendicular to its edges.
// A quad need not be planar: include its fourth vertex in every
// projection. No axis has to be exact; only a strictly positive gap
// between the two full projected intervals can exclude a contact.
inline __m128 Cross3(__m128 a,__m128 b) noexcept {
    const auto u=_mm_shuffle_ps(a,a,_MM_SHUFFLE(3,0,2,1));
    const auto v=_mm_shuffle_ps(b,b,_MM_SHUFFLE(3,0,2,1));
    const auto t=_mm_sub_ps(_mm_mul_ps(a,v),_mm_mul_ps(u,b));
    return _mm_shuffle_ps(t,t,_MM_SHUFFLE(3,0,2,1));
}
inline __m128 Project(__m128 dx,__m128 dy,__m128 dz,__m128 p) noexcept {
    const auto x=_mm_mul_ps(dx,_mm_shuffle_ps(p,p,0));
    const auto y=_mm_mul_ps(dy,_mm_shuffle_ps(p,p,85));
    const auto z=_mm_mul_ps(dz,_mm_shuffle_ps(p,p,170));
    return _mm_add_ps(_mm_add_ps(x,y),z);
}
struct Directions {
    __m128 amin,amax,bx,by,bz,length;
};
inline Directions Prepare(const float* a,unsigned na,__m128 start,__m128 end,__m128 x,__m128 y,__m128 z) noexcept {
    const auto p=_mm_loadu_ps(a),q=_mm_loadu_ps(a+3),r=Last(a+6);
    const auto u=_mm_sub_ps(q,p),v=_mm_sub_ps(r,q),w=_mm_sub_ps(p,r);
    auto dx=Cross3(u,v);
    auto dy=Cross3(dx,u),dz=Cross3(dx,v),discard=Cross3(dx,w);
    _MM_TRANSPOSE4_PS(dx,dy,dz,discard);
    const auto sign=_mm_set1_ps(-0.f);
    const auto length=_mm_add_ps(_mm_add_ps(_mm_andnot_ps(sign,dx),_mm_andnot_ps(sign,dy)),_mm_andnot_ps(sign,dz));
    const auto a0=Project(dx,dy,dz,p),a1=Project(dx,dy,dz,q),a2=Project(dx,dy,dz,r);
    const auto a3=na==4 ? Project(dx,dy,dz,Last(a+9)) : a2;
    const auto from=Project(dx,dy,dz,start),to=Project(dx,dy,dz,end);
    const auto amin=_mm_add_ps(_mm_min_ps(_mm_min_ps(a0,a1),_mm_min_ps(a2,a3)),_mm_min_ps(from,to));
    const auto amax=_mm_add_ps(_mm_max_ps(_mm_max_ps(a0,a1),_mm_max_ps(a2,a3)),_mm_max_ps(from,to));

    // Dot each direction into the B -> A transform. Project B's
    // enclosing box by interval arithmetic, without inverting the basis.
    const auto bx=Project(dx,dy,dz,x),by=Project(dx,dy,dz,y),bz=Project(dx,dy,dz,z);
    return {amin,amax,bx,by,bz,length};
}
struct SweptFace {
    __m128 x,y,z,left,right,originSum,boundSum,scale,basis;
};
inline SweptFace Sweep(const float* a,unsigned na,const Query& q) noexcept {
    const auto aa=na==3 ? Box<3>(a) : Box<4>(a);
    auto x=_mm_loadu_ps(q.axis[0]),y=_mm_loadu_ps(q.axis[1]),z=_mm_loadu_ps(q.axis[2]),w=_mm_setzero_ps();
    _MM_TRANSPOSE4_PS(x,y,z,w);
    const auto start=_mm_loadu_ps(q.origin),end=_mm_add_ps(start,_mm_loadu_ps(q.motion));
    const auto left=_mm_add_ps(aa.lo,_mm_min_ps(start,end)),right=_mm_add_ps(aa.hi,_mm_max_ps(start,end));
    const auto extent=[](__m128 v){return _mm_andnot_ps(_mm_set1_ps(-0.f),v);};
    const auto scale=_mm_max_ps(_mm_max_ps(extent(aa.lo),extent(aa.hi)),_mm_max_ps(extent(start),extent(end)));
    const auto basis=_mm_max_ps(extent(x),_mm_max_ps(extent(y),extent(z)));
    return {x,y,z,left,right,_mm_add_ps(start,end),aa.sum,scale,basis};
}
// One entry local to one SolveFinalize invocation. Only the geometry
// and basis used to compute A's projections participate in the key.
// Translation is subtracted from B on each call; B, radii, tolerance,
// collector limit and the final verdict are never reused.
static_assert(offsetof(Query,translation)==80);
struct LastFace {
    float points[12];
    unsigned char transform[offsetof(Query,translation)];
    SweptFace sweep;
    Directions directions;
    unsigned count=0,seen=0,reused=0;
    bool ready=false;
    // Compare all 116 or 128 key bytes with SSE2. Triangles end at byte 36,
    // so overlap the middle and last vector rather than fetching a fourth vertex.
    bool Matches(const float* a,unsigned na,const Query& query) const noexcept {
        const auto diff=[](const void* p,const void* q) {
            return _mm_xor_si128(_mm_loadu_si128(static_cast<const __m128i*>(p)),
                                 _mm_loadu_si128(static_cast<const __m128i*>(q)));
        };
        const unsigned tail=na==3 ? 5 : 8;
        const auto ab=_mm_or_si128(diff(points,a),diff(points+4,a+4));
        const auto* q=reinterpret_cast<const unsigned char*>(&query);
        const auto cd=_mm_or_si128(diff(points+tail,a+tail),diff(transform,q));
        const auto ef=_mm_or_si128(diff(transform+16,q+16),diff(transform+32,q+32));
        const auto gh=_mm_or_si128(diff(transform+48,q+48),diff(transform+64,q+64));
        const auto changed=_mm_or_si128(_mm_or_si128(ab,cd),_mm_or_si128(ef,gh));
        return _mm_movemask_epi8(_mm_cmpeq_epi32(changed,_mm_setzero_si128()))==0xffff;
    }
    void Update(const float* a,unsigned na,const Query& query) noexcept {
        ++seen;
        if(count==na && Matches(a,na,query)) {
            ++reused;
            return;
        }
        count=na;
        std::memcpy(points,a,na*12);
        std::memcpy(transform,&query,sizeof(transform));
        sweep=Sweep(a,na,query);
        ready=false;
    }
};
inline bool FaceGap(const Directions& shape,__m128 lo,__m128 hi,__m128 pad) noexcept {
    const auto& [amin,amax,bx,by,bz,length]=shape;
    const auto x0=_mm_mul_ps(bx,_mm_shuffle_ps(lo,lo,0)),x1=_mm_mul_ps(bx,_mm_shuffle_ps(hi,hi,0));
    const auto y0=_mm_mul_ps(by,_mm_shuffle_ps(lo,lo,85)),y1=_mm_mul_ps(by,_mm_shuffle_ps(hi,hi,85));
    const auto z0=_mm_mul_ps(bz,_mm_shuffle_ps(lo,lo,170)),z1=_mm_mul_ps(bz,_mm_shuffle_ps(hi,hi,170));
    const auto bmin=_mm_add_ps(_mm_add_ps(_mm_min_ps(x0,x1),_mm_min_ps(y0,y1)),_mm_min_ps(z0,z1));
    const auto bmax=_mm_add_ps(_mm_add_ps(_mm_max_ps(x0,x1),_mm_max_ps(y0,y1)),_mm_max_ps(z0,z1));
    const auto gap=_mm_max_ps(_mm_sub_ps(bmin,amax),_mm_sub_ps(amin,bmax));
    // L1 bounds Euclidean length from above. Keep an additional
    // allowance for the extra projections and ignore degenerate axes.
    const auto margin=_mm_mul_ps(length,_mm_add_ps(pad,_mm_set1_ps(.05f)));
    const auto stable=_mm_and_ps(_mm_cmpgt_ps(length,_mm_set1_ps(.0001f)),_mm_cmplt_ps(length,_mm_set1_ps(1.e12f)));
    return _mm_movemask_ps(_mm_and_ps(stable,_mm_cmpgt_ps(gap,margin)))!=0;
}

// B may be a bevelled convex body. Its enclosing box can cross
// an inclined plane even if every vertex stays on the far side.
// Keep a direction only while the whole convex support stays
// outside one of the expanded half spaces. No vertex order assumed.
inline bool VertexGap(const Directions& shape,const float* b,__m128 offset,__m128 pad) noexcept {
    const auto& [amin,amax,bx,by,bz,length]=shape;
    const auto margin=_mm_mul_ps(length,_mm_add_ps(pad,_mm_set1_ps(.05f)));
    const auto stable=_mm_and_ps(_mm_cmpgt_ps(length,_mm_set1_ps(.0001f)),_mm_cmplt_ps(length,_mm_set1_ps(1.e12f)));
    auto less=stable,more=stable;
    for(unsigned i=0;i<8;++i) {
        const auto v=i==7 ? Last(b+21) : _mm_loadu_ps(b+i*3);
        const auto p=Project(bx,by,bz,_mm_sub_ps(v,offset));
        less=_mm_and_ps(less,_mm_cmpgt_ps(_mm_sub_ps(amin,p),margin));
        more=_mm_and_ps(more,_mm_cmpgt_ps(_mm_sub_ps(p,amax),margin));
        if(!_mm_movemask_ps(_mm_or_ps(less,more)))return false;
    }
    return true;
}
template<bool refine=false> inline bool Apart(const float* a,unsigned na,const float* b,unsigned nb,const Query& q,float fraction,bool second,
                  float threshold=2.0f,bool* plane=nullptr,LastFace* cache=nullptr) noexcept {
    if(second && !(threshold>=-1.0f && threshold<=1.0f))return false;
    if(nb!=8 || (na!=3 && na!=4) || !(fraction>=0 && fraction<=1.0f))return false;
    if(q.flags!=256 || q.initial[0]!=0.0f || !(q.tolerance[0]>=0 && q.tolerance[0]<=0.1f) ||
       !(std::fabs(q.radius[0])<=1.0f))return false;
    const auto bb=Box<8>(b);
    const auto tr=_mm_loadu_ps(q.translation);
    const auto lo=_mm_sub_ps(bb.lo,tr),hi=_mm_sub_ps(bb.hi,tr);
    // The uncached path is the differential reference for tests.
    SweptFace cold;
    if(cache)cache->Update(a,na,q);else cold=Sweep(a,na,q);
    const auto& [x,y,z,left,right,originSum,boundSum,scale,basis]=cache ? cache->sweep : cold;
    const auto x0=_mm_mul_ps(x,_mm_shuffle_ps(lo,lo,0)),x1=_mm_mul_ps(x,_mm_shuffle_ps(hi,hi,0));
    const auto y0=_mm_mul_ps(y,_mm_shuffle_ps(lo,lo,85)),y1=_mm_mul_ps(y,_mm_shuffle_ps(hi,hi,85));
    const auto z0=_mm_mul_ps(z,_mm_shuffle_ps(lo,lo,170)),z1=_mm_mul_ps(z,_mm_shuffle_ps(hi,hi,170));
    const auto low=_mm_add_ps(_mm_add_ps(_mm_min_ps(x0,x1),_mm_min_ps(y0,y1)),_mm_min_ps(z0,z1));
    const auto high=_mm_add_ps(_mm_add_ps(_mm_max_ps(x0,x1),_mm_max_ps(y0,y1)),_mm_max_ps(z0,z1));
    const auto gap=_mm_max_ps(_mm_sub_ps(low,right),_mm_sub_ps(left,high));
    const float extra=second ? std::fabs(threshold)+0.05f : 0.0f;
    const auto pad=_mm_set1_ps(std::fabs(q.radius[0])+std::fabs(q.tolerance[0])+0.05f+extra);
    const bool simple=(_mm_movemask_ps(_mm_cmpgt_ps(gap,pad))&7)!=0;
    // All three axes must remain ordinary finite local coordinates.
    const auto sign=_mm_set1_ps(-0.0f);
    const auto extent=[&](__m128 v){return _mm_andnot_ps(sign,v);};
    const auto sum=_mm_add_ps(_mm_add_ps(boundSum,bb.sum),_mm_add_ps(_mm_add_ps(low,high),originSum));
    const auto limit=_mm_set1_ps(16384.0f);
    const auto largest=_mm_max_ps(_mm_max_ps(extent(low),extent(high)),_mm_max_ps(extent(left),extent(right)));
    if((_mm_movemask_ps(_mm_and_ps(_mm_cmpord_ps(sum,sum),_mm_cmplt_ps(largest,limit)))&7)!=7)return false;
    if(simple)return true;
    const auto inputs=_mm_max_ps(scale,_mm_max_ps(extent(lo),extent(hi)));
    if((_mm_movemask_ps(_mm_and_ps(_mm_cmplt_ps(inputs,limit),_mm_cmple_ps(basis,_mm_set1_ps(1.001f))))&7)!=7)return false;
    const auto start=_mm_loadu_ps(q.origin),end=_mm_add_ps(start,_mm_loadu_ps(q.motion));
    if(cache) {
        if(!cache->ready){cache->directions=Prepare(a,na,start,end,x,y,z);cache->ready=true;}
        if(!FaceGap(cache->directions,lo,hi,pad) && (!refine || !VertexGap(cache->directions,b,tr,pad)))return false;
    } else {
        const auto axes=Prepare(a,na,start,end,x,y,z);
        if(!FaceGap(axes,lo,hi,pad) && (!refine || !VertexGap(axes,b,tr,pad)))return false;
    }
    if(plane)*plane=true;
    return true;
}
} // namespace crew::castbounds
