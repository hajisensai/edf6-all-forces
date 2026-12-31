#include "native_bone_range.h"
#include "distant_pose.h"
#include <immintrin.h>
#include <cfloat>

namespace crew::native_bones {
namespace {
inline __m256 RepeatRow(const float* row) noexcept {
    const auto v=_mm_loadu_ps(row);
    return _mm256_insertf128_ps(_mm256_castps128_ps256(v),v,1);
}

// Keep the original addition chain, with two rows in separate lanes; no FMA or affine shortcuts.
inline __m256 ComposeRows(__m256 local,__m256 p0,__m256 p1,__m256 p2,__m256 p3) noexcept {
    const auto x=_mm256_mul_ps(_mm256_shuffle_ps(local,local,0x00),p0);
    const auto y=_mm256_mul_ps(_mm256_shuffle_ps(local,local,0x55),p1);
    const auto z=_mm256_mul_ps(_mm256_shuffle_ps(local,local,0xAA),p2);
    const auto w=_mm256_mul_ps(_mm256_shuffle_ps(local,local,0xFF),p3);
    return _mm256_add_ps(_mm256_add_ps(_mm256_add_ps(y,x),z),w);
}
}

// On a clean model only the draw array still needs updating. Each
// 272-byte record contributes exactly its 64-byte world transform.
// Stage both lines of unaligned transforms without reading a next bone.
void CopyPoseAvx(const unsigned char* records,float* pose,int count) noexcept {
    constexpr int lead=12;
    for(;count>0;--count,records+=kStride,pose+=16) {
        const auto* world=records+kWorld;
        if(count>lead) {
            const auto* next=reinterpret_cast<const char*>(world+lead*kStride);
            _mm_prefetch(next,_MM_HINT_T0);
            _mm_prefetch(next+63,_MM_HINT_T0);
        }
        const auto* w=reinterpret_cast<const float*>(world);
        _mm256_storeu_ps(pose,_mm256_loadu_ps(w));
        _mm256_storeu_ps(pose+8,_mm256_loadu_ps(w+8));
    }
    _mm256_zeroupper();
}

// A model's ordinary bounds and draw pose consume the same four rows.
// Keep the game's order for both sums, including abs after each product.
// Some records do not affect bounds but every record has a pose.
void BoundsPoseAvx(unsigned char* skeleton,const unsigned char* records,float* pose,int count,bool seeded) noexcept {
    const auto signs=_mm_set1_ps(-0.0f),epsilon=_mm_set1_ps(.001f);
    auto lo=_mm_set1_ps(seeded ? 0.f : FLT_MAX),hi=_mm_set1_ps(seeded ? .0001f : -FLT_MAX);
    for(int i=0;i<count;++i,records+=kStride,pose+=16) {
        // The 272-byte record is not a packed matrix stream. Stage the
        // flag, world and radius lines while processing the current
        // record. No address outside this exact skeleton is issued.
        constexpr int lead=8;
        if(i+lead<count) {
            const auto* next=reinterpret_cast<const char*>(records+lead*kStride);
            _mm_prefetch(next+9,_MM_HINT_T0);
            _mm_prefetch(next+kWorld,_MM_HINT_T0);
            _mm_prefetch(next+kWorld+64,_MM_HINT_T0);
        }
        const auto* w=reinterpret_cast<const float*>(records+kWorld);
        const auto xy=_mm256_loadu_ps(w),zt=_mm256_loadu_ps(w+8);
        _mm256_storeu_ps(pose,xy);
        _mm256_storeu_ps(pose+8,zt);
        if(!records[9])continue;
        const auto x=_mm256_castps256_ps128(xy),y=_mm256_extractf128_ps(xy,1);
        const auto z=_mm256_castps256_ps128(zt),t=_mm256_extractf128_ps(zt,1);
        const auto r=_mm_max_ps(_mm_loadu_ps(w+16),epsilon);
        const auto c=_mm_loadu_ps(w+20);
        const auto cx=_mm_mul_ps(_mm_shuffle_ps(c,c,0),x);
        const auto cy=_mm_mul_ps(_mm_shuffle_ps(c,c,85),y);
        const auto cz=_mm_mul_ps(_mm_shuffle_ps(c,c,170),z);
        const auto center=_mm_add_ps(_mm_add_ps(_mm_add_ps(cx,cy),cz),t);
        const auto rx=_mm_andnot_ps(signs,_mm_mul_ps(_mm_shuffle_ps(r,r,0),x));
        const auto ry=_mm_andnot_ps(signs,_mm_mul_ps(_mm_shuffle_ps(r,r,85),y));
        const auto rz=_mm_andnot_ps(signs,_mm_mul_ps(_mm_shuffle_ps(r,r,170),z));
        const auto radius=_mm_add_ps(_mm_add_ps(ry,rx),rz);
        lo=_mm_min_ps(lo,_mm_sub_ps(center,radius));
        hi=_mm_max_ps(hi,_mm_add_ps(center,radius));
    }
    const auto half=_mm_set1_ps(.5f);
    const auto size=_mm_mul_ps(_mm_sub_ps(hi,lo),half);
    const auto position=_mm_mul_ps(_mm_add_ps(hi,lo),half);
    auto* m=reinterpret_cast<float*>(skeleton+0x70);
    _mm_store_ss(m,size);
    _mm_store_ss(m+5,_mm_shuffle_ps(size,size,85));
    _mm_store_ss(m+10,_mm_shuffle_ps(size,size,170));
    _mm_storeu_ps(m+12,_mm_blend_ps(position,_mm_set1_ps(1.f),8));
    _mm256_zeroupper();
}

// Skinning accumulates two pairs, unlike the sequential sums in the subtree update.
static inline __m256 SkinRows(__m256 local,__m256 p0,__m256 p1,__m256 p2,__m256 p3) noexcept {
    const auto x=_mm256_mul_ps(_mm256_shuffle_ps(local,local,0x00),p0);
    const auto y=_mm256_mul_ps(_mm256_shuffle_ps(local,local,0x55),p1);
    const auto z=_mm256_mul_ps(_mm256_shuffle_ps(local,local,0xAA),p2);
    const auto w=_mm256_mul_ps(_mm256_shuffle_ps(local,local,0xFF),p3);
    return _mm256_add_ps(_mm256_add_ps(w,z),_mm256_add_ps(y,x));
}

void PaletteAvx(const unsigned char* records,const float* pose,float* dst,int count) noexcept {
    constexpr int lead=8;
    for(int i=0;i<count;++i,records+=kStride,pose+=16,dst+=12) {
        if(i+lead<count) {
            const auto* const nextBind=reinterpret_cast<const char*>(records+lead*kStride+0x30);
            _mm_prefetch(nextBind,_MM_HINT_T0);
            _mm_prefetch(nextBind+63,_MM_HINT_T0);
            _mm_prefetch(reinterpret_cast<const char*>(pose+lead*16),_MM_HINT_T0);
        }
        const auto* const bind=reinterpret_cast<const float*>(records+0x30);
        const auto p0=RepeatRow(pose),p1=RepeatRow(pose+4),p2=RepeatRow(pose+8),p3=RepeatRow(pose+12);
        const auto lo=SkinRows(_mm256_loadu_ps(bind),p0,p1,p2,p3);
        const auto hi=SkinRows(_mm256_loadu_ps(bind+8),p0,p1,p2,p3);
        auto a=_mm256_castps256_ps128(lo),b=_mm256_extractf128_ps(lo,1);
        auto c=_mm256_castps256_ps128(hi),d=_mm256_extractf128_ps(hi,1);
        _MM_TRANSPOSE4_PS(a,b,c,d);
        _mm_storeu_ps(dst,a);
        _mm_storeu_ps(dst+4,b);
        _mm_storeu_ps(dst+8,c);
    }
    _mm256_zeroupper();
}

void ApplyAvx(unsigned char* records,int begin,int end) noexcept {
    // The original iteration order lets each descendant read its parent's updated world pose.
    constexpr int lead=6;
    auto* const limit=records+static_cast<std::ptrdiff_t>(end)*kStride;
    auto* const prefetchLimit=end-begin>lead ? limit-static_cast<std::ptrdiff_t>(lead)*kStride : records;
    int lastParent=-1;
    __m256 p0=_mm256_setzero_ps(),p1=_mm256_setzero_ps(),p2=_mm256_setzero_ps(),p3=_mm256_setzero_ps();
    for(auto* record=records+static_cast<std::ptrdiff_t>(begin)*kStride;record!=limit;record+=kStride) {
        if(record<prefetchLimit) {
            const auto* const next=reinterpret_cast<const char*>(record+static_cast<std::ptrdiff_t>(lead)*kStride);
            _mm_prefetch(next,_MM_HINT_T0);
            _mm_prefetch(next+kLocal,_MM_HINT_T0);
            _mm_prefetch(next+kWorld,_MM_HINT_T0);
        }
        if(record[kOwnedLocally]!=1)continue;
        const auto index=edf::At<std::int32_t>(record,kParent);
        if(index!=lastParent) {
            lastParent=index;
            const auto* const parent=reinterpret_cast<const float*>(records+static_cast<std::ptrdiff_t>(index)*kStride+kWorld);
            p0=RepeatRow(parent);p1=RepeatRow(parent+4);p2=RepeatRow(parent+8);p3=RepeatRow(parent+12);
        }
        const auto* const local=reinterpret_cast<const float*>(record+kLocal);
        auto* const world=reinterpret_cast<float*>(record+kWorld);
        _mm256_storeu_ps(world,ComposeRows(_mm256_loadu_ps(local),p0,p1,p2,p3));
        _mm256_storeu_ps(world+8,ComposeRows(_mm256_loadu_ps(local+8),p0,p1,p2,p3));
    }
    _mm256_zeroupper();
}
}

namespace crew::distant {
bool Clip::Smooth(const float* a,const float* b,int count,bool& identical) noexcept {
    const auto sign=_mm256_set1_ps(-0.f);
    const auto limit=_mm256_set_ps(3.f,.21f,.21f,.21f,3.f,.21f,.21f,.21f);
    auto bad=_mm256_setzero_ps(),changes=_mm256_setzero_ps();
    int i=0;
    for(;i+8<=count*12;i+=8) {
        const auto delta=_mm256_sub_ps(_mm256_loadu_ps(b+i),_mm256_loadu_ps(a+i));
        const auto absDelta=_mm256_andnot_ps(sign,delta);
        changes=_mm256_or_ps(changes,absDelta);
        bad=_mm256_or_ps(bad,_mm256_cmp_ps(absDelta,limit,_CMP_NLE_UQ));
    }
    if(i<count*12) {
        const auto delta=_mm_sub_ps(_mm_loadu_ps(b+i),_mm_loadu_ps(a+i));
        const auto d=_mm256_andnot_ps(sign,_mm256_insertf128_ps(_mm256_setzero_ps(),delta,0));
        changes=_mm256_or_ps(changes,d);
        bad=_mm256_or_ps(bad,_mm256_cmp_ps(d,limit,_CMP_NLE_UQ));
    }
    identical=_mm256_movemask_ps(_mm256_cmp_ps(changes,_mm256_setzero_ps(),_CMP_NEQ_UQ))==0;
    const bool ok=_mm256_movemask_ps(bad)==0;
    _mm256_zeroupper();
    return ok;
}

void Clip::DrawRows(const float* a,const float* b,float* out,const float* anchorA,
                    const float* anchorB,const float* live,int count,float ratio) noexcept {
    __m128 shift[3];
    for(int i=0;i<3;++i) {
        const float origin=anchorA[12+i]+ratio*(anchorB[12+i]-anchorA[12+i]);
        shift[i]=_mm_set_ps(live[12+i]-origin,0.f,0.f,0.f);
    }
    // Two consecutive 3x4 affine palettes occupy three AVX registers:
    // rows XY, ZX and YZ. Odd-sized skeletons have one final 3x4 row set.
    const auto xy=_mm256_insertf128_ps(_mm256_castps128_ps256(shift[0]),shift[1],1);
    const auto zx=_mm256_insertf128_ps(_mm256_castps128_ps256(shift[2]),shift[0],1);
    const auto yz=_mm256_insertf128_ps(_mm256_castps128_ps256(shift[1]),shift[2],1);
    const auto t=_mm256_set1_ps(ratio);
    int i=0;
    for(;i+24<=count*12;i+=24) {
        const auto p0=_mm256_loadu_ps(a+i),p1=_mm256_loadu_ps(a+i+8),p2=_mm256_loadu_ps(a+i+16);
        const auto d0=_mm256_sub_ps(_mm256_loadu_ps(b+i),p0);
        const auto d1=_mm256_sub_ps(_mm256_loadu_ps(b+i+8),p1);
        const auto d2=_mm256_sub_ps(_mm256_loadu_ps(b+i+16),p2);
        _mm256_storeu_ps(out+i,_mm256_add_ps(xy,_mm256_add_ps(p0,_mm256_mul_ps(t,d0))));
        _mm256_storeu_ps(out+i+8,_mm256_add_ps(zx,_mm256_add_ps(p1,_mm256_mul_ps(t,d1))));
        _mm256_storeu_ps(out+i+16,_mm256_add_ps(yz,_mm256_add_ps(p2,_mm256_mul_ps(t,d2))));
    }
    for(int j=0;i<count*12;i+=4,++j) {
        const auto p=_mm_loadu_ps(a+i),d=_mm_sub_ps(_mm_loadu_ps(b+i),p);
        _mm_storeu_ps(out+i,_mm_add_ps(shift[j],_mm_add_ps(p,_mm_mul_ps(_mm256_castps256_ps128(t),d))));
    }
    _mm256_zeroupper();
}
}  // namespace crew::distant
