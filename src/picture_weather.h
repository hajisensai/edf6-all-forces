// Numeric weather inputs only. This is not a copyable EDF object header.
// Never copy the resource owners, mutex or the native camera vector by value.
// Renderers must still prove the material lease and next-step feedback before
// passing anything to a native draw.
#pragma once
#include "snapshot.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <utility>
#include <vector>

namespace crew::picture::weather {
using U64=std::uint64_t;
using Bytes=std::vector<unsigned char>;
enum class Kind { Fog,Dust,Rain,Snow,Leaves };
constexpr std::size_t maxArray=4*1024*1024;
constexpr std::uint32_t mapSide=500;

struct Key {
    snapshot::ObjId owner{};
    U64 tick=0;
    Kind kind=Kind::Fog;
    std::array<double,3> origin{};
    static Key Borrow(const snapshot::FrameView& view,snapshot::ObjId object,Kind type) noexcept {
        if(!view)return {};
        const auto& h=view.cur->Header();
        return {object,h.tick,type,{h.origin[0],h.origin[1],h.origin[2]}};
    }
    bool operator==(const Key& b) const noexcept {
        return owner==b.owner && tick==b.tick && kind==b.kind && origin==b.origin;
    }
};

// 'bytes' is the readable extent established by the exclusive-window owner.
// A count alone is not evidence that the last record can be read.
struct Span {
    const void* data=nullptr;
    U64 count=0,bytes=0;
    bool Holds(std::size_t stride) const noexcept {
        if(!stride || !count || !data || count>maxArray/stride)return false;
        const auto n=count*stride;
        return bytes>=n && reinterpret_cast<std::uintptr_t>(data)<=UINTPTR_MAX-n;
    }
    void Copy(std::size_t stride,Bytes& target) const {
        target.resize(count*stride);
        std::memcpy(target.data(),data,target.size());
    }
};

struct HeightGrid {
    std::uint32_t width=0,height=0;
    float x=0,z=0,sx=0,sz=0,empty=0;
};
struct Input {
    Span primary;                  // 0x30 particles or 0x30 recorded leaf vertices
    Span heights,splashSlots;       // height floats and all slots, not just the live splashes
    HeightGrid grid{};
    U64 outputRows=0;              // rain: batch capacity in drops, otherwise 0x40 rows
    U64 splashVertices=0,activeSplashes=0;
    float opacity=1.f;
};

// Holds only copied, immutable input. Each in-flight viewport has its own
// writable vertex buffers; neither array may be shared with another view.
struct Frame {
    Key key{};
    HeightGrid grid{};
    float opacity=0;
    Bytes primary,heights,splashSlots;
    U64 activeSplashes=0;
    std::size_t outputBytes=0,splashBytes=0;

    bool Fill(Key k,const Input& src) {
        if(!k.owner || !src.primary.Holds(0x30) || !std::isfinite(src.opacity))return false;
        switch(k.kind) {
        case Kind::Fog:case Kind::Dust:case Kind::Snow:
            if(src.outputRows<src.primary.count || src.outputRows>maxArray/0x40)return false;
            outputBytes=src.outputRows*0x40;
            break;
        case Kind::Rain:
            if(!src.outputRows || src.outputRows>5000 || src.activeSplashes>src.splashSlots.count ||
               src.splashVertices>3750*6 || src.splashVertices%6)return false;
            if(src.splashSlots.count) {
                if(!src.splashVertices || !src.splashSlots.Holds(0x20))return false;
                src.splashSlots.Copy(0x20,splashSlots);
                activeSplashes=src.activeSplashes;
                splashBytes=src.splashVertices*0x14;
            }
            outputBytes=src.outputRows*4*0x14;
            break;
        case Kind::Leaves:
            // O+1B8 holds a 6*N-2 strip. O+198 holds live simulation
            // records of a different type and must never reach this input.
            if(src.primary.count<4 || (src.primary.count+2)%6)return false;
            break;
        default:return false;
        }
        if(k.kind==Kind::Rain || k.kind==Kind::Snow) {
            grid=src.grid;
            if(grid.width!=mapSide || grid.height!=mapSide || !std::isfinite(grid.x) ||
               !std::isfinite(grid.z) || !std::isfinite(grid.sx) || !std::isfinite(grid.sz) ||
               grid.sx<=0.f || grid.sz<=0.f || src.heights.count!=U64(grid.width)*grid.height ||
               !src.heights.Holds(sizeof(float)))return false;
            src.heights.Copy(sizeof(float),heights);
        }
        key=k;opacity=src.opacity;
        src.primary.Copy(0x30,primary);
        return true;
    }
};

struct View {
    std::shared_ptr<const Frame> input;
    Bytes output,splash;
};

// One instance per weather object. Only the window owner mutates it.
// A retired View pins its input through its last reader, even if the next
// step is already available or the next capture was refused.
class Recorder {
    std::shared_ptr<const Frame> current_;
public:
    U64 copied=0,skipped=0;
    void Reset() noexcept {current_.reset();}
    bool Record(Key key,bool newStep,const Input& source) noexcept {
        if(!newStep && current_ && current_->key==key)return true;
        Reset();
        if(newStep)try {
            auto next=std::make_shared<Frame>();
            if(next->Fill(key,source)) {
                current_=std::move(next);++copied;return true;
            }
        } catch(const std::bad_alloc&) {
            ++skipped;return false;  // No borrowing live storage on a failed allocation.
        }
        ++skipped;return false;
    }
    bool Bind(Key key,View& target) const noexcept {
        if(!current_ || !(current_->key==key) || target.input)return false;
        try {
            target.output.resize(current_->outputBytes);
            target.splash.resize(current_->splashBytes);
        } catch(...) {return false;}
        target.input=current_;
        return true;
    }
};

// Rain and snow append 0x20 bytes per accepted camera for the NEXT
// simulation step. Only compare a complete sequence against an independently
// observed reference. Do not inject, coalesce or invent camera requests.
struct Camera {
    std::uint32_t view=0;
    std::array<unsigned char,0x20> payload{};
};
struct Feedback {
    Key source{};
    const Camera* entries=nullptr;
    std::size_t size=0;
};
inline bool SameFeedback(Feedback reference,Feedback observed,U64 consumedAt) noexcept {
    const auto& k=reference.source;
    if(!k.owner || !(k==observed.source) || (k.kind!=Kind::Rain && k.kind!=Kind::Snow) ||
       k.tick==UINT64_MAX || consumedAt!=k.tick+1 || reference.size!=observed.size ||
       reference.size>maxArray/sizeof(Camera) || (reference.size && (!reference.entries || !observed.entries)))return false;
    for(std::size_t i=0;i<reference.size;++i) {
        const auto& a=reference.entries[i];
        const auto& b=observed.entries[i];
        if(a.view!=b.view || a.payload!=b.payload)return false;
    }
    return true;
}
} // namespace crew::picture::weather
