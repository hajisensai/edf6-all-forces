#pragma once
#include <immintrin.h>

namespace crew::snapshot {
// a + (b - a) * t on a bone's twelve floats. The angle between two steps is small (more is a cut), so the matrices are
// blended as they are; the shrink of the axes is below (angle^2)/8.
inline void BlendBone(const float* a,const float* b,__m128 t,const float* shift,float* out) noexcept {
    const __m128 a0=_mm_loadu_ps(a),a1=_mm_loadu_ps(a+4);
    const __m128 a2=_mm_add_ps(_mm_loadu_ps(a+8),_mm_setr_ps(0.f,shift[0],shift[1],shift[2]));
    _mm_storeu_ps(out,_mm_add_ps(a0,_mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(b),a0),t)));
    _mm_storeu_ps(out+4,_mm_add_ps(a1,_mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(b+4),a1),t)));
    _mm_storeu_ps(out+8,_mm_add_ps(a2,_mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(b+8),a2),t)));
}
// The engine stores affine matrices as four rows of four, while a
// snapshot omits the constant column. The translation is row three.
inline void ExpandBone(const float* a,float* out) noexcept {
    for(int i=0;i<4;++i) {
        for(int k=0;k<3;++k)out[i*4+k]=a[i*3+k];
        out[i*4+3]=i==3 ? 1.f : 0.f;
    }
}
}  // namespace crew::snapshot
