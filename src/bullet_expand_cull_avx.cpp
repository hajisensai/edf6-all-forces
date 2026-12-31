// 8-wide AVX flat-group box overlap and conservative float slab pre-filter for ExpandCull.
// Compiled with /arch:AVX (runtime-gated by AvxSupported); SSE2 fallback lives in bullet_expand_cull_logic.h.
#include "bullet_expand_cull_logic.h"
#include <immintrin.h>
#include <intrin.h>

namespace crew::expand_cull {
bool AvxSupported() noexcept {
    static const bool supported=[]() noexcept {
        int info[4]{};
        __cpuid(info,1);
        constexpr int kOsxsave=1<<27,kAvx=1<<28;
        if((info[2]&(kOsxsave|kAvx))!=(kOsxsave|kAvx))return false;
        return (_xgetbv(0)&6ull)==6ull;
    }();
    return supported;
}

unsigned CutAvxChunk(const Sweep& sw,const float* b,unsigned stride,unsigned active,unsigned& at,
                     unsigned* outIdx,unsigned maxOut) noexcept {
    const std::size_t st=stride;
    const __m256 flo0=_mm256_set1_ps(sw.flo[0]),flo1=_mm256_set1_ps(sw.flo[1]),flo2=_mm256_set1_ps(sw.flo[2]);
    const __m256 fhi0=_mm256_set1_ps(sw.fhi[0]),fhi1=_mm256_set1_ps(sw.fhi[1]),fhi2=_mm256_set1_ps(sw.fhi[2]);
    const __m256 zero=_mm256_setzero_ps(),one=_mm256_set1_ps(1.0f);
    unsigned count=0;
    for(;at<stride && count+8<=maxOut;at+=8) {
        const __m256 lx=_mm256_load_ps(b+at),hx=_mm256_load_ps(b+3*st+at);
        __m256 m=_mm256_and_ps(_mm256_cmp_ps(lx,fhi0,_CMP_LE_OQ),_mm256_cmp_ps(flo0,hx,_CMP_LE_OQ));
        const __m256 ly=_mm256_load_ps(b+st+at),hy=_mm256_load_ps(b+4*st+at);
        m=_mm256_and_ps(m,_mm256_and_ps(_mm256_cmp_ps(ly,fhi1,_CMP_LE_OQ),_mm256_cmp_ps(flo1,hy,_CMP_LE_OQ)));
        const __m256 lz=_mm256_load_ps(b+2*st+at),hz=_mm256_load_ps(b+5*st+at);
        m=_mm256_and_ps(m,_mm256_and_ps(_mm256_cmp_ps(lz,fhi2,_CMP_LE_OQ),_mm256_cmp_ps(flo2,hz,_CMP_LE_OQ)));
        unsigned long bits=static_cast<unsigned long>(_mm256_movemask_ps(m));
        if(!bits)continue;
        if(sw.anyFslab) {
            __m256 t0=zero,t1=one;
            const auto slab=[&](int k,__m256 lo,__m256 hi) noexcept {
                if(!sw.fslab[k])return;
                const __m256 inv=_mm256_set1_ps(sw.finv[k]);
                const __m256 sLo=_mm256_set1_ps(sw.fseLo[k]),sHi=_mm256_set1_ps(sw.fseHi[k]);
                const __m256 slack=_mm256_set1_ps(sw.fslack[k]);
                const __m256 uRaw=_mm256_mul_ps(_mm256_sub_ps(lo,sLo),inv);
                const __m256 vRaw=_mm256_mul_ps(_mm256_sub_ps(hi,sHi),inv);
                const __m256 u=_mm256_sub_ps(sw.finv[k]>0.0f ? uRaw : vRaw,slack);
                const __m256 v=_mm256_add_ps(sw.finv[k]>0.0f ? vRaw : uRaw,slack);
                // Put u / v as first operand: if NaN (e.g. inf*finv), AVX max/min returns second operand (t0/t1).
                t0=_mm256_max_ps(u,t0);
                t1=_mm256_min_ps(v,t1);
            };
            slab(0,lx,hx);
            slab(1,ly,hy);
            slab(2,lz,hz);
            bits&=static_cast<unsigned long>(_mm256_movemask_ps(_mm256_cmp_ps(t0,t1,_CMP_NGT_UQ)));
        }
        for(;bits;bits&=bits-1) {
            unsigned long k=0;
            _BitScanForward(&k,bits);
            const unsigned i=at+static_cast<unsigned>(k);
            if(i>=active)break;
            outIdx[count++]=i;
        }
    }
    _mm256_zeroupper();
    return count;
}
}  // namespace crew::expand_cull
