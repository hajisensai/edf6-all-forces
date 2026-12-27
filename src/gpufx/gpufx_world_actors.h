// Per-bone shadow proxies. The game thread owns the skeleton and only
// publishes copied transforms. A single reusable DXR unit cube is instanced
// per accepted bone; never turn the entire vehicle AABB into an opaque hull.
#pragma once
#include "gpufx_world_geometry.h"

namespace crew::gpufx::worldgeo {
constexpr unsigned kActorRoots=rays::kSupplementSlots;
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
    void Clear() noexcept {count=seen=represented=0;best=0.f;}
    rays::Actor* Allocate(float importance) noexcept {
        if(!(importance>0) || !std::isfinite(importance))return nullptr;
        Row row{importance,seen++,count};
        if(count==rows.size()) {
            if(!(row<rows[0]))return nullptr;
            row.slot=rows[0].slot;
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
        out.reserve(count+extra);
        for(unsigned i=0;i<count;++i)out.push_back(transforms[rows[i].slot]);
        for(unsigned i=0;i<extra;++i)out.push_back(primaries[missing[i]].actor);
    }
    // Model-local centre and half lengths from the same box as 0x11005E0.
    // Reject singular, undersized, hidden and discontinuous poses. The
    // slight inset keeps skin on the source silhouette out of the proxy.
    bool Bone(Vec3 eye,Vec3 root,unsigned material,const float* world,const float* half,const float* centre) noexcept {
        const auto pos=Point(world+12);
        if(!Finite(eye) || !Finite(root) || !Finite(pos) || !Finite(Point(half)) || !Finite(Point(centre)) ||
           !(std::abs(world[15]-1.f)<.002f))return false;
        Vec3 mid=pos,axes[3]{};
        float lengths[3]{};
        for(unsigned i=0;i<3;++i) {
            if(!(half[i]>.0f) || !(std::abs(world[4*i+3])<.002f))return false;
            const auto a=Point(world+4*i);
            mid=mid+a*centre[i];
            axes[i]=a*half[i];
            const float n=Dot(axes[i],axes[i]);
            if(!(n>.025f*.025f && n<120.f*120.f))return false;
            lengths[i]=n;
        }
        const float d2=Distance2(mid,eye);
        if(!(d2<=kActorReach*kActorReach) || !(Distance2(root,mid)<240.f*240.f))return false;
        const float volume=Dot(Cross(axes[0],axes[1]),axes[2]);
        if(!(volume*volume>.96f*lengths[0]*lengths[1]*lengths[2]))return false;
        const float size=lengths[0]+lengths[1]+lengths[2];
        if(d2<=size+.09f)return false; // the eye must be outside the enclosing sphere
        const float area=std::sqrt(lengths[0]*lengths[1]+lengths[0]*lengths[2]+lengths[1]*lengths[2]);
        if(area<.001f)return false;
        const float score=area/(1.f+d2);
        const bool strongest=score>best && represented<kActorRoots;
        auto* selected=Allocate(score);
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
