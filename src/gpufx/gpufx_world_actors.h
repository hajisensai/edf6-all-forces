// Per-bone shadow proxies. The game thread owns the skeleton and only
// publishes copied transforms. A single reusable DXR unit cube is instanced
// per accepted bone; never turn the entire vehicle AABB into an opaque hull.
#pragma once
#include "gpufx_world_actor_scan.h"
#include <bitset>
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace crew::gpufx::worldgeo {
struct PoseSelection {
    struct Row {
        float importance;
        unsigned ordinal;
        unsigned slot;
        // Ranked handles follow identical heap order without repeatedly
        // shuffling the larger bone transforms during replacement.
        bool operator<(const Row& b) const noexcept {
            return importance!=b.importance ? importance>b.importance : ordinal<b.ordinal;
        }
    };
    std::array<Row,rays::kRankedInstances> rows;
    std::array<rays::Actor,rays::kRankedInstances> transforms;
    unsigned count=0,seen=0,represented=0;
    struct Primary {Row rank; rays::Actor actor;};
    std::array<Primary,kActorRoots> primaries;
    float best=0.f;
    struct Tail {rays::Actor actor;unsigned ordinal;};
    std::vector<Tail> tail;
    bool full=false;
    unsigned extended=0,outer=0;
    unsigned Valid() const noexcept {return seen+extended;}
    void Clear() noexcept {count=seen=represented=extended=outer=0;best=0.f;tail.clear();full=false;}
    void Release() noexcept {Clear();std::vector<Tail>{}.swap(tail);}
    // Keep the exact heap prefix. A displaced or lower-ranked bone
    // moves into the tail once, without storing another native handle.
    rays::Actor* Spill(unsigned ordinal) noexcept {
        if(full || ordinal>rays::kMaxInstances || tail.size()>=rays::kMaxInstances)return nullptr;
        try {
            if(tail.size()==tail.capacity()) {
                constexpr std::size_t page=512;
                tail.reserve(tail.size()+page);
            }
            tail.push_back({{},ordinal});
            return &tail.back().actor;
        } catch(...) {full=true;return nullptr;}
    }
    rays::Actor* Allocate(float importance,bool keep=false) noexcept {
        if(!(importance>0) || !std::isfinite(importance))return nullptr;
        Row row{importance,seen++,count};
        if(count==rows.size()) {
            if(!(row<rows[0]))return keep ? Spill(row.ordinal) : nullptr;
            row.slot=rows[0].slot;
            if(keep)if(auto* displaced=Spill(rows[0].ordinal))*displaced=transforms[row.slot];
            std::pop_heap(rows.begin(),rows.end());--count;
        }
        rows[count++]=row;
        if(count==rows.size()) {
            if(seen==count)std::make_heap(rows.begin(),rows.end());
            else std::push_heap(rows.begin(),rows.end());
        }
        return &transforms[row.slot];
    }
    void Offer(const rays::Actor& actor,float importance) noexcept {
        if(auto* slot=Allocate(importance))*slot=actor;
    }
    void FinishActor() noexcept {
        if(best>0.f)++represented;
        best=0.f;
    }
    void Publish(Actors& out) const {
        // The heap root is the last included rank. If the strongest
        // bone lost to that cutoff (ordinal breaks ties), no part of
        // the actor survived. Append only those missing roots and keep
        // every original instance, including the original ordering.
        std::array<unsigned,kActorRoots> missing;
        unsigned extra=0;
        if(count==rows.size())for(unsigned i=0;i<represented;++i)
            if(rows[0]<primaries[i].rank)missing[extra++]=i;
        out.clear();
        out.priority=count+extra;
        out.requested=Valid();
        out.confirmed.count.store(0,std::memory_order_relaxed);
        bool append=!tail.empty(),more=extended!=0;
        try {out.reserve(append ? Valid() : out.priority);}
        catch(...) {
            more=false;
            try {out.reserve(seen);}
            catch(...) {append=false;out.reserve(out.priority);}
        }
        for(unsigned i=0;i<count;++i)out.push_back(transforms[rows[i].slot]);
        for(unsigned i=0;i<extra;++i)out.push_back(primaries[missing[i]].actor);
        if(!append)return;
        // A root's strongest bone may already occupy a supplement slot.
        // Skip that exact ordinal, never another bone with equal geometry.
        std::bitset<rays::kMaxInstances> used;
        for(unsigned i=0;i<extra;++i) {
            const auto id=primaries[missing[i]].rank.ordinal;
            if(id<used.size())used[id]=true;
        }
        for(const auto& t:tail)if(t.ordinal<used.size() && !used[t.ordinal])out.push_back(t.actor);
        // Keep all legacy bones in the same order, even when a large
        // near rig also has animated parts across the old boundary.
        if(more)for(const auto& t:tail)if(t.ordinal==used.size())out.push_back(t.actor);
    }
    struct Geometry {
        Vec3 mid,axes[3];
        float lengths[3],d2;
        bool Scalar(Vec3 eye,Vec3 root,const float* world,const float* half,const float* centre,float reach=kActorReach) noexcept {
            const auto pos=Point(world+12);
            if(!Finite(eye) || !Finite(root) || !Finite(pos) || !Finite(Point(half)) || !Finite(Point(centre)) ||
               !(std::abs(world[15]-1.f)<.002f))return false;
            mid=pos;
            for(unsigned i=0;i<3;++i) {
                if(!(half[i]>.0f) || !(std::abs(world[4*i+3])<.002f))return false;
                const auto a=Point(world+4*i);
                mid=mid+a*centre[i];
                axes[i]=a*half[i];
                const float n=Dot(axes[i],axes[i]);
                if(!(n>.025f*.025f && n<120.f*120.f))return false;
                lengths[i]=n;
            }
            d2=Distance2(mid,eye);
            if(!(d2<=reach*reach) || !(Distance2(root,mid)<240.f*240.f))return false;
            return true;
        }
#if defined(_M_X64) || defined(__SSE2__)
        // Read exactly three values for a centre or extent. Only a
        // complete matrix row has a fourth readable component.
        static __m128 Load(Vec3 v) noexcept {return _mm_set_ps(0.f,v.z,v.y,v.x);}
        static Vec3 FirstThree(__m128 v) noexcept {
            alignas(16) float data[4];_mm_store_ps(data,v);return Point(data);
        }
        static __m128i NonFinite(__m128 v) noexcept {
            const auto exponent=_mm_set1_epi32(0x7f800000);
            return _mm_cmpeq_epi32(_mm_and_si128(_mm_castps_si128(v),exponent),exponent);
        }
        template<bool finiteInputs=false>
        bool Packed(Vec3 eye,Vec3 root,const float* world,const float* half,const float* centre,float reach=kActorReach) noexcept {
            // Almost half of inspected skeleton bones are non-mesh zero-extent joints; reject them
            // before touching world transform rows or running finite masks (NaN > 0 is false too).
            if(!(half[0]>0.f && half[1]>0.f && half[2]>0.f))return false;
            const auto r0=_mm_loadu_ps(world);
            const auto r1=_mm_loadu_ps(world+4);
            const auto r2=_mm_loadu_ps(world+8);
            const auto initial=_mm_loadu_ps(world+12);
            // Pack column 3 = {world[3], world[7], world[11], world[15]} and verify affine tolerance in one SSE compare.
            const auto w01=_mm_unpackhi_ps(r0,r1);
            const auto w23=_mm_unpackhi_ps(r2,initial);
            const auto wCol=_mm_movehl_ps(w23,w01);
            const auto absMask=_mm_castsi128_ps(_mm_set1_epi32(0x7fffffff));
            const auto wDiff=_mm_and_ps(_mm_sub_ps(wCol,_mm_set_ps(1.f,0.f,0.f,0.f)),absMask);
            if(_mm_movemask_ps(_mm_cmplt_ps(wDiff,_mm_set1_ps(.002f)))!=0xf)return false;
            const auto camera=Load(eye);
            auto nonFin=_mm_or_si128(NonFinite(Load(Point(half))),
                                     _mm_or_si128(NonFinite(Load(Point(centre))),NonFinite(initial)));
            if constexpr(!finiteInputs)
                nonFin=_mm_or_si128(nonFin,_mm_or_si128(NonFinite(camera),NonFinite(Load(root))));
            if(_mm_movemask_epi8(nonFin))return false;
            const auto xyz=_mm_castsi128_ps(_mm_set_epi32(0,-1,-1,-1));
            const auto a=_mm_and_ps(r0,xyz);
            const auto b=_mm_and_ps(r1,xyz);
            const auto c=_mm_and_ps(r2,xyz);
            const auto x=_mm_mul_ps(a,_mm_set1_ps(half[0]));
            const auto y=_mm_mul_ps(b,_mm_set1_ps(half[1]));
            const auto z=_mm_mul_ps(c,_mm_set1_ps(half[2]));
            auto p=_mm_add_ps(initial,_mm_mul_ps(a,_mm_set1_ps(centre[0])));
            p=_mm_add_ps(p,_mm_mul_ps(b,_mm_set1_ps(centre[1])));
            p=_mm_add_ps(p,_mm_mul_ps(c,_mm_set1_ps(centre[2])));
            // Each lane computes a separate dot product. Keep the
            // scalar (x*x + y*y) + z*z order, including for the eye.
            const auto delta=_mm_sub_ps(p,camera);
            auto sx=_mm_mul_ps(x,x),sy=_mm_mul_ps(y,y),sz=_mm_mul_ps(z,z),sd=_mm_mul_ps(delta,delta);
            _MM_TRANSPOSE4_PS(sx,sy,sz,sd);
            const auto n=_mm_add_ps(_mm_add_ps(sx,sy),sz);
            const auto valid=_mm_and_ps(_mm_cmpgt_ps(n,_mm_set1_ps(.025f*.025f)),_mm_cmplt_ps(n,_mm_set1_ps(120.f*120.f)));
            if((_mm_movemask_ps(valid)&7)!=7)return false;
            alignas(16) float squares[4];
            _mm_store_ps(squares,n);
            d2=squares[3];mid=FirstThree(p);
            if(!(d2<=reach*reach) || !(Distance2(root,mid)<240.f*240.f))return false;
            lengths[0]=squares[0];lengths[1]=squares[1];lengths[2]=squares[2];
            axes[0]=FirstThree(x);axes[1]=FirstThree(y);axes[2]=FirstThree(z);
            return true;
        }
#endif
    };
    // Model-local centre and half lengths from the same box as 0x11005E0.
    // Reject singular, undersized, hidden and discontinuous poses. The
    // slight inset keeps skin on the source silhouette out of the proxy.
    template<bool packed=true,bool finiteInputs=false>
    bool Bone(Vec3 eye,Vec3 root,unsigned material,const float* world,const float* half,const float* centre,
              ActorPass pass=ActorPass::standard) noexcept {
        Geometry shape;
        const float reach=pass==ActorPass::standard ? kActorReach : kReach;
#if defined(_M_X64) || defined(__SSE2__)
        const bool valid=packed ? shape.Packed<finiteInputs>(eye,root,world,half,centre,reach) : shape.Scalar(eye,root,world,half,centre,reach);
#else
        const bool valid=shape.Scalar(eye,root,world,half,centre,reach);
#endif
        if(!valid)return false;
        const auto& axes=shape.axes;
        const auto& lengths=shape.lengths;
        const auto& mid=shape.mid;
        const float d2=shape.d2;
        const float volume=Dot(Cross(axes[0],axes[1]),axes[2]);
        if(!(volume*volume>.96f*lengths[0]*lengths[1]*lengths[2]))return false;
        const float size=lengths[0]+lengths[1]+lengths[2];
        if(d2<=size+.09f)return false; // the eye must be outside the enclosing sphere
        const float area=std::sqrt(lengths[0]*lengths[1]+lengths[0]*lengths[2]+lengths[1]*lengths[2]);
        if(area<.001f)return false;
        const float score=area/(1.f+d2);
        const bool additional=pass==ActorPass::supplement || !NearActor(d2);
        if(additional && Valid()>=rays::kMaxInstances)return false;
        const bool strongest=!additional && score>best && represented<kActorRoots;
        if(additional){++extended;if(!NearActor(d2))++outer;}
        auto* selected=additional ? Spill(rays::kMaxInstances) : Allocate(score,true);
        if(!selected && !strongest)return true;
        auto& actor=selected ? *selected : primaries[represented].actor;
        actor.material=material;
        Store(actor.centre,mid);
        const float inset=material==1 ? .83f : .72f;
        for(unsigned i=0;i<3;++i)Store(actor.axis[i],axes[i]*inset);
        if(strongest) {
            best=score;
            primaries[represented].rank={score,seen-1,0};
            if(selected)primaries[represented].actor=*selected;
        }
        return true;
    }
};
} // namespace crew::gpufx::worldgeo
