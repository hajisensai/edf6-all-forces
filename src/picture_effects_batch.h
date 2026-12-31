// GPUFX may already own a complete ParticleRender draw. Change only the xyz
// of those private instances, after its batch was accepted. Do not borrow a
// material, mutate the caller's snapshot or participate in the A/B split.
#pragma once
#include "picture_effects_logic.h"
#include "gpufx/gpufx_sim.h"
#include <utility>

namespace crew::picture::effects {
using particle_ring::Emitter;

struct Batch {
    const void* core=nullptr;
    const void* source=nullptr;
    U64 live=0,count=0;
    const float* world=nullptr;
    gpufx::Instance* output=nullptr;
};

constexpr bool FullTakeover(int mode,bool standalone,U64 recorded,int accepted) noexcept {
    return mode==1 && standalone && accepted>0 && U64(accepted)==recorded;
}

// The object identity is held by the owner's weak reference. Within that
// object the index of a compressed draw row is NOT a particle identity.
// Compare the live ring slot before and after a single completed update.
class Track {
    struct Slot {
        XYZ point,velocity;
        std::uint32_t life;
        bool Same(const Entry& p) const noexcept {
            return life==p.remaining && !std::memcmp(point.data(),p.draw.position,sizeof(point)) &&
                   !std::memcmp(velocity.data(),p.velocity,sizeof(velocity));
        }
        bool Advanced(const Entry& p,const XYZ& delta) const noexcept {
            // A skipped ParticleThrottle update leaves life unchanged;
            // a catch-up update can consume several lifetimes at once.
            if(life!=p.remaining+1 || life>INT32_MAX)return false;
            for(unsigned k=0;k<3;++k) {
                if(!std::isfinite(velocity[k]) || !std::isfinite(point[k]) ||
                   !std::isfinite(p.draw.position[k]) || point[k]+velocity[k]!=p.draw.position[k] ||
                   std::abs(delta[k]-velocity[k])>1.e-3f)return false;
            }
            return true;
        }
    };
    struct History {
        std::uintptr_t allocation=0;  // comparison only
        U64 tick=0,step=0,capacity=0,first=0;
        std::vector<Slot> slots;
        const Slot* Lookup(U64 index,const Emitter& e) const noexcept {
            if(allocation!=reinterpret_cast<std::uintptr_t>(e.entries) || capacity!=e.capacity)return nullptr;
            const auto n=index>=first ? index-first : capacity-first+index;
            return n<slots.size() ? &slots[n] : nullptr;
        }
        void Save(const Emitter& e,U64 stamp,U64 ordinal) {
            slots.resize(e.count);
            first=e.first;capacity=e.capacity;
            U64 i=first;
            for(auto& slot:slots) {
                const auto& p=e.entries[i];
                slot.life=p.remaining;
                std::memcpy(slot.point.data(),p.draw.position,sizeof(slot.point));
                std::memcpy(slot.velocity.data(),p.velocity,sizeof(slot.velocity));
                if(++i==capacity)i=0;
            }
            allocation=reinterpret_cast<std::uintptr_t>(e.entries);
            tick=stamp;step=ordinal;
        }
    };
    struct Centre {XYZ recorded,display;};
    History previous_,current_;
    Ordinary rows_;
    std::vector<Centre> centres_;
    Window recording_{};
    std::uintptr_t core_=0,source_=0;
    float world_[16]{};
    unsigned moving_=0;

    bool Transform(bool projected) noexcept {
        Window w=recording_;
        if(!projected)w.alpha=1.f;
        const auto* points=rows_.Project(w);
        if(!points)return false;
        const gpufx::SnapshotTransform transform(world_);
        for(std::size_t i=0;i<centres_.size();++i) {
            float four[4];
            transform.Position(points[i].position,four);
            if(!std::isfinite(four[0]) || !std::isfinite(four[1]) || !std::isfinite(four[2]))return false;
            auto& at=centres_[i];
            auto& target=projected ? at.display : at.recorded;
            std::memcpy(target.data(),four,sizeof(target));
            if(projected && at.recorded!=at.display)++moving_;
        }
        return true;
    }
public:
    // Must be called in the exclusive recording window, after slot-3 work
    // (including either normal or accelerated ring preparation) has joined.
    // A failed bind discards this tracking entry at the owning table.
    bool Bind(const Emitter& e,const float* world,Window window,U64 ordinal,bool fresh) {
        recording_={};moving_=0;
        if(!world || !window.epoch)return false;
        for(int i=0;i<16;++i)if(!std::isfinite(world[i]))return false;
        if(fresh)std::swap(previous_,current_);
        const bool same=current_.allocation && window.tick==current_.tick && ordinal==current_.step;
        const bool one=previous_.allocation && window.tick>previous_.tick && window.tick-previous_.tick==1 &&
                       ordinal>previous_.step && ordinal-previous_.step==1;
        const auto motion=[&](U64 index,const Entry& p,const XYZ& d) noexcept {
            if(!fresh) {
                const auto* repeat=current_.Lookup(index,e);
                if(!same || !repeat || !repeat->Same(p))return false;
            }
            const auto* prior=previous_.Lookup(index,e);
            return prior && prior->Advanced(p,d);
        };
        if(!rows_.Copy(e,window,one?Advance::Single:Advance::Unknown,motion))return false;
        if(fresh || !same)current_.Save(e,window.tick,ordinal);
        recording_=window;
        std::memcpy(world_,world,sizeof(world_));
        core_=reinterpret_cast<std::uintptr_t>(&e);
        source_=reinterpret_cast<std::uintptr_t>(e.out);
        centres_.resize(rows_.Count());
        return Transform(false);
    }
    unsigned Project(std::uint32_t epoch,float alpha) noexcept {
        moving_=0;
        if(epoch && epoch==recording_.epoch && alpha>=0.f && alpha<1.f && alpha==recording_.alpha &&
           !Transform(true))moving_=0;
        return moving_;
    }
    // All observations below compare values or opaque keys. Never follow
    // the native core, texture, old allocation or weak reference here.
    unsigned Apply(std::uint32_t epoch,const Batch& batch) const noexcept {
        if(!moving_ || !epoch || epoch!=recording_.epoch || !batch.world || !batch.output ||
           reinterpret_cast<std::uintptr_t>(batch.core)!=core_ ||
           reinterpret_cast<std::uintptr_t>(batch.source)!=source_ ||
           batch.count!=centres_.size() || batch.live!=rows_.Live() ||
           std::memcmp(batch.world,world_,sizeof(world_)))return 0;
        const auto size=batch.count*sizeof(gpufx::Instance);
        if(!particle_ring::Separate(batch.source,batch.count*sizeof(Snapshot),batch.output,size) ||
           !particle_ring::Separate(batch.core,sizeof(Emitter),batch.output,size) ||
           !particle_ring::Separate(reinterpret_cast<const void*>(current_.allocation),
                                    current_.capacity*sizeof(Entry),batch.output,size))return 0;
        // A partially replaced or reordered batch must stay entirely stock.
        for(std::size_t i=0;i<centres_.size();++i)
            if(std::memcmp(batch.output[i].pos,centres_[i].recorded.data(),sizeof(XYZ)))return 0;
        for(std::size_t i=0;i<centres_.size();++i)
            std::memcpy(batch.output[i].pos,centres_[i].display.data(),sizeof(XYZ));
        return moving_;
    }
    void Retire() noexcept {
        moving_=0;recording_={};core_=source_=0;
        rows_.Clear();centres_.clear();
    }
};
} // namespace crew::picture::effects
