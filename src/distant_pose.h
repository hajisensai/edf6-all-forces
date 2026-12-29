// The final skin palette only. Bone records, draw poses, weapons, hit
// proxies and the simulation keep their original clocks and contents.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <immintrin.h>

namespace crew::distant {
constexpr int kMaxBones=192,kMinBones=16,kUploadBones=1024;
constexpr unsigned kViews=8;

// The projection eye is a game-thread temporary. A zoom, a camera cut,
// a non-game view or a foreground observer keeps full-rate poses.
struct Eyes {
    struct Lens { float eye[3],near2,forward[3]; };
    Lens lens[kViews]{};
    unsigned count=0;
    bool Add(const float* camera,float fov) noexcept {
        if(count==kViews || !camera || !(fov>=.64f && fov<3.f))return false;
        // A 1.8 m soldier occupies under 2% of the vertical field.
        const float radius=(std::max)(120.f,48.f/std::tan(.5f*fov));
        for(int i=0;i<3;++i) {
            if(!std::isfinite(camera[12+i]) || !std::isfinite(camera[8+i]))return false;
            lens[count].forward[i]=camera[8+i];
            lens[count].eye[i]=camera[12+i];
        }
        const float axis=camera[8]*camera[8]+camera[9]*camera[9]+camera[10]*camera[10];
        if(!(axis>.99f && axis<1.01f))return false;
        lens[count++].near2=radius*radius;
        return true;
    }
    unsigned Period(const float* root,bool insect=false) const noexcept {
        if(!count || !root)return 0;
        unsigned period=3;
        for(unsigned i=0;i<count;++i) {
            const auto& e=lens[i];
            const float x=root[12]-e.eye[0],y=root[13]-e.eye[1],z=root[14]-e.eye[2];
            const float d=x*x+y*y+z*z;
            const float min2=e.near2*(insect ? 3.0625f : 1.f);
            if(!(d>=min2 && std::isfinite(d)))return 0;
            // Protect the central sight line for BOTH views, including the
            // wider silhouette of a distant insect. Sign-independent here.
            const float axis=e.forward[0]*x+e.forward[1]*y+e.forward[2]*z;
            if(axis*axis>d*(insect ? .98f : .992f))return 0;
            if(d<=min2*4.f)period=2;
        }
        return period;
    }
};

struct Stamp {
    std::uint32_t tick;
    float alpha;
    float Elapsed(Stamp before) const noexcept {
        // Modular subtraction before converting to float: works over tick
        // wrap and retains sub-tick precision on long-running missions.
        return static_cast<float>(tick-before.tick)+(alpha-before.alpha);
    }
};

struct Identity {
    const void* actor=nullptr;
    const void* control=nullptr;
    const void* vtable=nullptr;
    const void* definition=nullptr;
    const void* records=nullptr;
    const void* pose=nullptr;
    int bones=0;
    int track=0;
    float hp=0;
    bool Matches(const Identity& b) const noexcept {
        return actor==b.actor && control==b.control && vtable==b.vtable && definition==b.definition && records==b.records &&
            pose==b.pose && bones==b.bones && track==b.track && hp==b.hp;
    }
};

struct alignas(16) Storage {
    // These rows are palette coefficients for rendering only. The display
    // cache is never used as an interpolation endpoint.
    float endpoint[2][kMaxBones*12];
    // Only these rows can belong to an eligible actor. The native buffer
    // size is handled by one serialized full-length transfer below.
    float shown[kMaxBones*12];
    float first[32],last[16];
};

// The active upload borrows this block after dropping the registry lock.
// Its full native extent stays readable. Clear only the high-water range
// retired by a shorter skeleton; never leak another actor's tail rows.
struct alignas(16) Staging {
    float rows[kUploadBones*12]{};
    std::size_t previous=0;
    const Storage* source=nullptr;
    const float* Prepare(const Storage& input,unsigned count,bool unchanged=false) noexcept {
        if(!count || count>kMaxBones)return nullptr;
        if(unchanged && previous==count && source==&input)return rows;
        constexpr std::size_t stride=12*sizeof(float);
        std::memcpy(rows,input.shown,count*stride);
        if(previous>count)std::memset(rows+count*12,0,(previous-count)*stride);
        previous=count;source=&input;
        return rows;
    }
};
static_assert(kMaxBones<=kUploadBones && sizeof(Staging::rows)==1024u*48u);

struct Clip {
    Stamp sampled{};
    float root[2][16]{};
    unsigned newest=0;
    std::uint32_t lastTick=0;
    bool primed=false,pair=false,identical=false;
    std::uint64_t drawn=0;
    void Invalidate() noexcept {primed=pair=identical=false;drawn=0;}

    // A coarse sample may cost at most two / three ticks of *local*
    // animation. The current root's translation is restored on every draw.
    static bool Continuous(const float* old,const float* live) noexcept {
        const float x=old[12]-live[12],y=old[13]-live[13],z=old[14]-live[14];
        if(!(x*x+y*y+z*z<=4.f))return false;
        for(int i=0;i<12;++i)if(!(std::fabs(live[i]-old[i])<=.08f))return false;
        return true;
    }
    // Linear blend skinning is already affine. Bound the *relative*
    // rotation/scale change of a pair before allowing temporal blending.
    // A jumping joint or non-finite endpoint always takes the live path.
    // Both kernels are in native_bone_update_avx.cpp, gated by the
    // same CPU / OS availability checks as the native palette kernel.
    static bool Smooth(const float* a,const float* b,int count,bool& identical) noexcept;
    static void DrawRows(const float* a,const float* b,float* out,const float* anchorA,
                         const float* anchorB,const float* live,int count,float ratio) noexcept;
    enum class Result { sample,interpolate,reuse,exact,warm,unchanged };
    template<class Evaluate>
    Result Draw(Storage& store,const float* pose,int count,Stamp now,std::uint64_t frame,unsigned period,
                Evaluate evaluate) noexcept {
        if(!period || count<kMinBones || count>kMaxBones || !frame) {
            Invalidate();return Result::exact;
        }
        const auto* tail=pose+(count-1)*16;
        if(primed && drawn==frame) {
            // Eligible soldiers have no per-pass viewmodel transformations.
            // Keep an additional head/tail guard for changes of the native
            // pose between passes. Only these anchors are read each draw.
            if(!std::memcmp(store.first,pose,sizeof store.first) &&
               !std::memcmp(store.last,tail,sizeof store.last))return Result::reuse;
            Invalidate();return Result::exact;
        }
        const float elapsed=now.Elapsed(sampled);
        // A catch-up frame with no intervening presentation must show
        // the current sample. Never add one display of latency when the
        // renderer runs at or below this actor's sampling frequency.
        if(primed && (drawn+1!=frame || now.tick-lastTick>=period || !(elapsed>=0.f && elapsed<=4.f) ||
                      !Continuous(root[newest],pose)))Invalidate();
        // Prime at the next tick, using live poses in between. After a
        // discontinuity do not hold or interpolate a stale reaction.
        const bool take=!primed || elapsed>=static_cast<float>(pair ? period : 1u);
        if(take) {
            const unsigned index=newest^1;
            evaluate(store.endpoint[index]);
            pair=primed && Smooth(store.endpoint[newest],store.endpoint[index],count,identical);
            std::memcpy(root[index],pose,64);
            sampled=now;
            newest=index;
            primed=true;
        }
        // Constant endpoints with a stationary root are already the
        // interpolated result. A moving root must still be re-anchored.
        const bool unchanged=!take && identical && pair &&
            std::memcmp(pose+12,store.first+12,3*sizeof(float))==0;
        std::memcpy(store.first,pose,sizeof store.first);
        std::memcpy(store.last,tail,sizeof store.last);
        drawn=frame;lastTick=now.tick;
        if(unchanged)return Result::unchanged;
        if(!pair) {
            if(take)std::memcpy(store.shown,store.endpoint[newest],static_cast<std::size_t>(count)*48);
            else { evaluate(store.shown);return Result::warm; }
        }
        else {
            const auto old=newest^1u;
            const float progress=take ? 0.f : (std::min)(1.f,elapsed/static_cast<float>(period));
            DrawRows(store.endpoint[old],store.endpoint[newest],store.shown,root[old],root[newest],pose,count,progress);
        }
        return take ? Result::sample : Result::interpolate;
    }
};

#if defined(EDF6VehicleCrew_EXPORTS) || defined(EDF6_TEST_DISTANT_POSE)
void Begin(const Eyes& eyes,float alpha) noexcept;
void End() noexcept;
void Reset() noexcept;
void Register() noexcept;
using Upload=void(__fastcall*)(unsigned char*,void*,const float*);
bool Submit(unsigned char* skeleton,const unsigned char* records,const float* pose,int count,void* context,Upload upload) noexcept;
#endif
}  // namespace crew::distant
