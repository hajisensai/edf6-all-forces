// Ordinary and line particle *recordings*, never gameplay state. The producer
// owns the source buffers until Copy returns. No live pointer survives it.
// EFS streams have no established per-point velocity. Projectile tails and
// their terminal colours belong to the projectile recorder, not this code.
#pragma once
#include "particle_ring.h"
#include "snapshot.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace crew::picture::effects {
using U64=std::uint64_t;
using XYZ=std::array<float,3>;
using particle_ring::Entry;
using particle_ring::Snapshot;

struct Window {
    std::uint32_t epoch=0;  // changes on every recording, even without a step
    U64 tick=0;
    float alpha=1.f;

    static Window Select(const snapshot::SnapshotHeader& now,const snapshot::SnapshotHeader* previous,
                         std::uint32_t binding,float alpha) noexcept {
        if(!binding)return {};
        Window result{binding,now.tick};
        if(previous && !now.cutAll && previous->tick<now.tick && now.tick-previous->tick==1 &&
           !std::memcmp(previous->origin,now.origin,sizeof(now.origin)) && alpha>=0.f && alpha<=1.f)
            result.alpha=alpha;
        return result;
    }
    // The recording owner supplies snapshot::feed::View(). Never take a
    // second lease or keep a pointer to either published snapshot.
    static Window Borrow(const snapshot::FrameView& view,std::uint32_t binding) noexcept {
        if(!view)return {};
        const auto* prior=view.prev && !view.starved && view.gap==1 ? &view.prev->Header() : nullptr;
        return Select(view.cur->Header(),prior,binding,view.alpha);
    }
};

// Native motion adds v to the position, then stores drag*v + acceleration.
// A core with pre-roll, an unknown birth time or an identity break must not
// claim a single completed advance. A zero-drag record has only its end velocity.
enum class Advance { Unknown,Single };
inline XYZ Displacement(const float* velocity,const float* acceleration,float drag) noexcept {
    if(!std::isfinite(drag))return {};
    XYZ step{};
    double length2=0.;
    for(int k=0;k<3;++k) {
        if(!std::isfinite(velocity[k]) || !std::isfinite(acceleration[k]))return {};
        const double x=std::abs(drag)>1.e-4f ? (double(velocity[k])-acceleration[k])/drag : velocity[k];
        length2+=x*x;
        if(length2>2500.)return {};
        step[k]=static_cast<float>(x);
    }
    return step;
}

// Each surviving line particle contributes two vertices. Only the first
// moves by its own velocity. Mode zero also rewrites the other endpoint,
// but it is a history sample and does not have an independent velocity.
struct alignas(16) End {
    float position[4];
    unsigned char fields[0x20];
};
struct alignas(16) Line {
    End ends[2];
    float velocity[4];
    unsigned char fields[0x20];
    std::int32_t remaining;
    unsigned char tail[12];
};
static_assert(sizeof(End)==0x30 && sizeof(Line)==0xA0 &&
              offsetof(Line,velocity)==0x60 && offsetof(Line,remaining)==0x90);
struct Lines {
    const Line* entries;
    U64 capacity,count,first;
    const End* out;
    U64 room,written;  // vertices, not live particles
    float drag,acceleration[3];
};

namespace detail {
inline const Snapshot& Vertex(const Entry& entry,unsigned) noexcept {return entry.draw;}
inline const End& Vertex(const Line& line,unsigned i) noexcept {return line.ends[i];}
struct Motion {
    XYZ original,delta;
};

template<class T,class Sample,unsigned perItem>
class Recording {
    std::vector<Sample> rows_;
    std::vector<Motion> motion_;
    Window recorded_{};
    U64 live_=0;
public:
    void Clear() noexcept {
        recorded_={};live_=0;rows_.clear();motion_.clear();
    }
    // Call once after the chosen preparation path has returned. Validate the
    // entire compacted group before exposing any of it, including both line
    // endpoints. In particular, a stale written count after an empty ring is
    // not an instruction to draw the previous recording.
    bool Copy(const T& source,Window window,Advance advance) noexcept {
        return Copy(source,window,advance,[](U64,const auto&,const XYZ&) noexcept {return true;});
    }
    template<class Confirm>
    bool Copy(const T& source,Window window,Advance advance,const Confirm& moved) noexcept {
        if constexpr(perItem==1)if(source.repeats)advance=Advance::Unknown;
        Clear();
        const auto visible=source.written;
        if(!window.epoch || !source.count || !source.capacity || source.capacity>65536 ||
           source.first>=source.capacity || source.count>source.capacity ||
           !visible || visible%perItem || visible>source.count*perItem || visible>source.room ||
           !source.entries || !source.out)return false;
        const auto liveBytes=source.capacity*sizeof(*source.entries),drawBytes=visible*sizeof(Sample);
        const auto live=reinterpret_cast<std::uintptr_t>(source.entries);
        const auto draw=reinterpret_cast<std::uintptr_t>(source.out);
        if((live|draw)&15u || live>UINTPTR_MAX-liveBytes || draw>UINTPTR_MAX-drawBytes ||
           !particle_ring::Separate(source.entries,liveBytes,source.out,drawBytes) ||
           !particle_ring::Separate(&source,sizeof(source),source.entries,liveBytes) ||
           !particle_ring::Separate(&source,sizeof(source),source.out,drawBytes))return false;
        try {
            if(visible>rows_.capacity())rows_.reserve(visible+visible/4);
            if(visible>motion_.capacity())motion_.reserve(visible+visible/4);
            rows_.resize(visible);
            motion_.resize(visible);
        } catch(...) {Clear();return false;}
        U64 at=0,index=source.first;
        for(U64 n=0;n<source.count;++n) {
            const auto slot=index;
            const auto& item=source.entries[slot];
            if(++index==source.capacity)index=0;
            if(static_cast<std::int32_t>(item.remaining)<=0)continue;
            for(unsigned end=0;end<perItem;++end) {
                if(at>=visible || std::memcmp(Vertex(item,end).position,source.out[at].position,4*sizeof(float))) {
                    Clear();return false;
                }
                auto& row=motion_[at++];
                std::memcpy(row.original.data(),Vertex(item,end).position,sizeof(row.original));
                if(!end && advance==Advance::Single) {
                    const auto delta=Displacement(item.velocity,source.acceleration,source.drag);
                    if(moved(slot,item,delta))row.delta=delta;
                }
            }
        }
        if(at!=visible){Clear();return false;}
        std::memcpy(rows_.data(),source.out,drawBytes);
        recorded_=window;live_=source.count;
        return true;
    }
    U64 Live() const noexcept {return live_;}
    std::size_t Count() const noexcept {return rows_.size();}
    // The address is private to this recording. The owner must retain the
    // recording unchanged for the entire draw, including the GPUFX split pass.
    const Sample* Project(Window frame) noexcept {
        if(!frame.epoch || frame.epoch!=recorded_.epoch || frame.tick!=recorded_.tick)return nullptr;
        const bool blend=frame.alpha>=0.f && frame.alpha<1.f;
        for(std::size_t i=0;i<rows_.size();++i) {
            auto* p=rows_[i].position;
            const auto& motion=motion_[i];
            std::memcpy(p,motion.original.data(),sizeof(motion.original));
            if(blend)for(unsigned k=0;k<3;++k) {
                if(motion.delta[k]!=0.f && std::isfinite(p[k]))p[k]-=motion.delta[k]*(1.f-frame.alpha);
            }
        }
        return rows_.data();
    }
};
} // namespace detail
using Ordinary=detail::Recording<particle_ring::Emitter,Snapshot,1>;
using LinesPicture=detail::Recording<Lines,End,2>;
} // namespace crew::picture::effects
