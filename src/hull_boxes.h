#pragma once

#include <cmath>
#include <cstddef>
#include <emmintrin.h>
#include <limits>
#include <vector>

namespace crew::hullbox {

struct Box { float lo[3],hi[3]; };

inline bool SegmentHits(const float* a,const float* b,const Box& box) noexcept {
    // Fast bounding-box reject before slab clip.
    const float minX=a[0]<b[0] ? a[0] : b[0],maxX=a[0]>b[0] ? a[0] : b[0];
    if(maxX<box.lo[0] || minX>box.hi[0])return false;
    const float minZ=a[2]<b[2] ? a[2] : b[2],maxZ=a[2]>b[2] ? a[2] : b[2];
    if(maxZ<box.lo[2] || minZ>box.hi[2])return false;
    const float minY=a[1]<b[1] ? a[1] : b[1],maxY=a[1]>b[1] ? a[1] : b[1];
    if(maxY<box.lo[1] || minY>box.hi[1])return false;
    float tmin=0.0f,tmax=1.0f;
    for(int axis=0;axis<3;++axis) {
        const float d=b[axis]-a[axis];
        if(std::fabs(d)<1e-6f) {
            if(a[axis]<box.lo[axis] || a[axis]>box.hi[axis])return false;
            continue;
        }
        const float invD=1.0f/d;
        float t0=(box.lo[axis]-a[axis])*invD;
        float t1=(box.hi[axis]-a[axis])*invD;
        if(t0>t1){const float tmp=t0;t0=t1;t1=tmp;}
        if(t0>tmin)tmin=t0;
        if(t1<tmax)tmax=t1;
        if(tmin>tmax)return false;
    }
    return true;
}

struct Ray4 {
    __m128 minv[3],maxv[3],from[3],inv[3];
    bool flat[3];
    bool finite=true;

    Ray4(const float* a,const float* b) noexcept {
        for(int axis=0;axis<3;++axis) {
            const float x=a[axis],y=b[axis],d=y-x;
            if(!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(d)) {
                finite=false;
                return;
            }
            minv[axis]=_mm_set1_ps(x<y ? x : y);
            maxv[axis]=_mm_set1_ps(x>y ? x : y);
            from[axis]=_mm_set1_ps(x);
            flat[axis]=std::fabs(d)<1e-6f;
            inv[axis]=_mm_set1_ps(flat[axis] ? 0.0f : 1.0f/d);
        }
    }

    __m128 Outside(int axis,__m128 lower,__m128 upper) const noexcept {
        return _mm_or_ps(_mm_cmplt_ps(maxv[axis],lower),_mm_cmpgt_ps(minv[axis],upper));
    }

    static __m128 Select(__m128 mask,__m128 yes,__m128 no) noexcept {
        return _mm_or_ps(_mm_and_ps(mask,yes),_mm_andnot_ps(mask,no));
    }

    void Clip(int axis,__m128 lower,__m128 upper,__m128& missed,__m128& tmin,__m128& tmax) const noexcept {
        const __m128 start=from[axis];
        if(flat[axis]) {
            missed=_mm_or_ps(missed,_mm_or_ps(_mm_cmplt_ps(start,lower),_mm_cmpgt_ps(start,upper)));
            return;
        }
        // Ordered comparisons keep unordered bounds from replacing a finite limit.
        const __m128 left=_mm_mul_ps(_mm_sub_ps(lower,start),inv[axis]);
        const __m128 right=_mm_mul_ps(_mm_sub_ps(upper,start),inv[axis]);
        const __m128 swap=_mm_cmpgt_ps(left,right);
        const __m128 t0=Select(swap,right,left),t1=Select(swap,left,right);
        tmin=Select(_mm_cmpgt_ps(t0,tmin),t0,tmin);
        tmax=Select(_mm_cmplt_ps(t1,tmax),t1,tmax);
    }
};

class Boxes {
public:
    void Clear() noexcept {
        count=0;
        owners.clear();
        for(int axis=0;axis<3;++axis) {
            lo[axis].clear();
            hi[axis].clear();
        }
    }
    void Reserve(std::size_t n) {
        owners.reserve(n);
        const std::size_t padded=(n+3)&~std::size_t{3};
        for(int axis=0;axis<3;++axis) {
            lo[axis].reserve(padded);
            hi[axis].reserve(padded);
        }
    }
    void Add(const Box& box,const void* owner) {
        if(count%4==0) {
            // Finite rays reject every unused lane before it can address an owner.
            constexpr float inf=std::numeric_limits<float>::infinity();
            for(int axis=0;axis<3;++axis) {
                lo[axis].resize(count+4,inf);
                hi[axis].resize(count+4,-inf);
            }
        }
        Set(count,box);
        owners.push_back(owner);
        ++count;
    }
    void Set(std::size_t i,const Box& box) noexcept {
        for(int axis=0;axis<3;++axis) {
            lo[axis][i]=box.lo[axis];
            hi[axis][i]=box.hi[axis];
        }
    }
    std::size_t Size() const noexcept { return count; }

    bool Any(const float* a,const float* b,const void* skip1,const void* skip2) const noexcept {
        if(!count)return false;
        const Ray4 ray(a,b);
        if(!ray.finite) {
            for(std::size_t i=0;i<count;++i) {
                if(Skipped(i,skip1,skip2))continue;
                const Box box{{lo[0][i],lo[1][i],lo[2][i]},{hi[0][i],hi[1][i],hi[2][i]}};
                if(SegmentHits(a,b,box))return true;
            }
            return false;
        }
        for(std::size_t i=0;i<count;i+=4) {
            const __m128 lx=_mm_loadu_ps(lo[0].data()+i),hx=_mm_loadu_ps(hi[0].data()+i);
            __m128 missed=ray.Outside(0,lx,hx);
            if(_mm_movemask_ps(missed)==15)continue;
            const __m128 lz=_mm_loadu_ps(lo[2].data()+i),hz=_mm_loadu_ps(hi[2].data()+i);
            missed=_mm_or_ps(missed,ray.Outside(2,lz,hz));
            if(_mm_movemask_ps(missed)==15)continue;
            const __m128 ly=_mm_loadu_ps(lo[1].data()+i),hy=_mm_loadu_ps(hi[1].data()+i);
            missed=_mm_or_ps(missed,ray.Outside(1,ly,hy));
            if(_mm_movemask_ps(missed)==15)continue;

            __m128 tmin=_mm_setzero_ps(),tmax=_mm_set1_ps(1.0f);
            ray.Clip(0,lx,hx,missed,tmin,tmax);
            ray.Clip(1,ly,hy,missed,tmin,tmax);
            ray.Clip(2,lz,hz,missed,tmin,tmax);
            const int hits=15 ^ _mm_movemask_ps(_mm_or_ps(missed,_mm_cmpgt_ps(tmin,tmax)));
            if(!hits)continue;
            if(!skip1 && !skip2)return true;
            for(int lane=0;lane<4;++lane)
                if((hits&(1<<lane)) && !Skipped(i+lane,skip1,skip2))return true;
        }
        return false;
    }
    bool Any(const float* a,const float* b) const noexcept { return Any(a,b,nullptr,nullptr); }

private:
    bool Skipped(std::size_t i,const void* skip1,const void* skip2) const noexcept {
        const void* owner=owners[i];
        return owner && (owner==skip1 || owner==skip2);
    }

    std::vector<float> lo[3],hi[3];
    std::vector<const void*> owners;
    std::size_t count=0;
};

}  // namespace crew::hullbox
