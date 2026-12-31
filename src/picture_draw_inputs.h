// Projection inputs are captured once per recording, including recordings
// between steps. Camera and player addresses below are identity tokens only.
#pragma once
#include "gun_shake.h"
#include "render_snapshot.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace crew::picture::draw {
constexpr unsigned kViews=4;
struct Player {
    const void* human=nullptr;
    gunshake::State shake{};
};

struct ShakeFrame {
    std::array<Player,kViews> actors{};
    std::uint32_t epoch=0;
    double frame=0;
    float gain=0;

    void Capture(std::uint32_t generation,const Player (&source)[kViews],
                 std::uint64_t time,float scale,bool blocked) noexcept {
        epoch=generation;
        frame=static_cast<double>(time);
        gain=blocked || !std::isfinite(scale) ? 0.f : scale;
        for(unsigned i=0;i<kViews;++i)actors[i]=source[i];
    }

    // Sample each projection from the same impulse, not from a previous
    // projection. A second local view can share the same source player.
    bool Apply(std::uint32_t generation,const void* target,float field,float alpha,
               const float* world,float* destination) const noexcept {
        if(!target || !generation || epoch!=generation || !(gain>0.f) || !(alpha>=0.f && alpha<=1.f))return false;
        const float amount=gain*gunshake::SightGain(field);
        if(!(amount>0.f))return false;
        for(const auto& actor:actors)if(actor.human==target) {
            auto sample=actor.shake;
            if(!sample.live)return false;
            gunshake::Advance(sample,(frame-1.+alpha)/60.);
            return sample.live && gunshake::Apply(world,gunshake::Now(sample),amount,destination);
        }
        return false;
    }
};

// 11B30C0 takes half axes and a centre. The centre stays at the current
// eye. On a cut there is no interpolated interval; do not span the map.
inline float EyeExtent(const float* previous,const float* current,float base) noexcept {
    if(!previous || !current)return base;
    const float dx=current[0]-previous[0],dy=current[1]-previous[1],dz=current[2]-previous[2];
    const float distance=std::sqrt(dx*dx+dy*dy+dz*dz);
    return std::isfinite(distance)?(std::min)(12.f,base+distance):base;
}

// Written only by the projection side, drained only in the next exclusive
// window. Never update the simulation's debug counters from a submit hook.
struct SubmitStats {
    unsigned total=0,different=0;
    float peak=0;
    void Observe(const float* built,const float* drawn) noexcept {
        float offset=0;
        for(unsigned i=0;i<16;++i)offset+=std::fabs(built[i]-drawn[i]);
        ++total;
        if(offset>1e-3f){++different;peak=std::fmax(peak,offset);}
    }
    void Drain(unsigned& all,unsigned& off,float& maximum) noexcept {
        all+=total;off+=different;maximum=std::fmax(maximum,peak);*this={};
    }
};

struct CameraInput {
    const void* source=nullptr;
    const void* player=nullptr;
    std::uint32_t epoch=0;
    unsigned session=0;
    bool active=false,probe=false;
    float reference[16]{};
    SubmitStats stats{};
    void Capture(std::uint32_t generation,unsigned scene,const void* camera,
                 const void* actor,bool visible,const float* built) noexcept {
        source=camera;player=actor;epoch=generation;session=scene;
        active=visible;probe=built!=nullptr;
        stats={};
        if(probe)std::memcpy(reference,built,sizeof(reference));
    }
    bool Matches(std::uint32_t generation,const void* camera) const noexcept {
        return generation && generation==epoch && camera && camera==source;
    }
    bool SameOwner(unsigned scene,const void* camera,const void* actor) const noexcept {
        return source && source==camera && player==actor && session==scene;
    }
};

// The bench is consumed by the simulation thread, possibly several pictures
// later. Its reader advances only on a complete publication, once per pose.
struct BenchTarget {
    const void* human=nullptr;
    std::uint64_t frame=0;
    int set=0;
    std::uint32_t burst=0;
};
struct BenchView {
    BenchTarget target{};
    float matrix[16]{};
};
class BenchFeed {
    RenderSnapshot<BenchView> ready_;
    std::uint64_t consumed_=0;
    std::uint32_t burst_=1; // only read or changed by the simulation owner
public:
    BenchTarget Capture(const void* player,std::uint64_t stamp,int set) const noexcept {
        return {player,stamp,set,burst_};
    }
    void Publish(const BenchTarget& target,const float* matrix) noexcept {
        ready_.Publish([&](BenchView& row){
            row.target=target;
            std::memcpy(row.matrix,matrix,sizeof(row.matrix));
        });
    }
    void Clear() noexcept {
        if(!++burst_)++burst_;
        consumed_=ready_.Revision();
    }
    bool Take(const void* player,int index,BenchView& result) noexcept {
        if(!player || consumed_==ready_.Revision())return false;
        std::uint64_t revision=0;
        BenchView row{};
        if(!ready_.TryRead(row,revision) || revision==consumed_)return false;
        consumed_=revision;
        if(row.target.human!=player || row.target.set!=index || row.target.burst!=burst_)return false;
        result=row;
        return true;
    }
};
} // namespace crew::picture::draw
