#include "native_bone_range.h"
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

// A model's ordinary bounds and draw pose consume the same four rows.
// Keep the game's order for both sums, including abs after each product.
// Some records do not affect bounds but every record has a pose.
void BoundsPoseAvx(unsigned char* skeleton,const unsigned char* records,float* pose,int count,bool seeded) noexcept {
    const auto signs=_mm_set1_ps(-0.0f),epsilon=_mm_set1_ps(.001f);
    auto lo=_mm_set1_ps(seeded ? 0.f : FLT_MAX),hi=_mm_set1_ps(seeded ? .0001f : -FLT_MAX);
    for(int i=0;i<count;++i,records+=kStride,pose+=16) {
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
    for(int i=0;i<count;++i,records+=kStride,pose+=16,dst+=12) {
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
    auto* const limit=records+static_cast<std::ptrdiff_t>(end)*kStride;
    for(auto* record=records+static_cast<std::ptrdiff_t>(begin)*kStride;record!=limit;record+=kStride) {
        if(record[kOwnedLocally]!=1)continue;
        const auto index=edf::At<std::int32_t>(record,kParent);
        const auto* const parent=reinterpret_cast<const float*>(records+static_cast<std::ptrdiff_t>(index)*kStride+kWorld);
        const auto* const local=reinterpret_cast<const float*>(record+kLocal);
        auto* const world=reinterpret_cast<float*>(record+kWorld);
        const auto p0=RepeatRow(parent),p1=RepeatRow(parent+4),p2=RepeatRow(parent+8),p3=RepeatRow(parent+12);
        _mm256_storeu_ps(world,ComposeRows(_mm256_loadu_ps(local),p0,p1,p2,p3));
        _mm256_storeu_ps(world+8,ComposeRows(_mm256_loadu_ps(local+8),p0,p1,p2,p3));
    }
    _mm256_zeroupper();
}
}
