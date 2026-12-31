// The publisher borrows recorded data for just the recording window.
// Painting uses a different receiver and its own strip storage. No write,
// including the native fade of an end point, ever reaches simulation RAM.
#pragma once

#include "edf/hash_index.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace crew::picture::rounds {
using Byte=unsigned char;
constexpr unsigned kPointBytes=0x30;  // recorded points. The updating ring has stride 0x70!
constexpr unsigned kMaxPoints=4096,kObjects=65536,kInline=0x1400;
enum class Route : unsigned char {
    External,  // unowned buffers, model references, or an unverified transform
    Owned,     // the continuous laser renderer owns this slot
    Oversize,  // known reads beyond the supported packet
    Cannon,Homing,Rocket,Pile,Solid,Solid2,Spear,Needle,Pulse,
};
struct Kind {
    unsigned type,record,receiver,table,draw,extent;
    Route route;
    constexpr bool Supported() const noexcept {
        return route>=Route::Cannon && extent<=kInline && extent>receiver;
    }
};
inline constexpr Kind kinds[]={
#include "picture_round_kinds.inc"
};

struct Code {
    unsigned rva,length,stamp;
};
inline constexpr Code functions[]={
    {0x24B5B0,0x383,0xD90BE37Du},
    {0x2505D0,0x1BF,0x470509F4u},
    {0x287B70,0x25F,0x1CF50045u},
    {0x289840,0x1A,0x9C594721u},
    {0x28B6A0,0x455,0xE4F982D9u},
    {0x28CEB0,0x44B,0x73D9150Eu},
    {0x259510,0x4F8,0x7F8E1C42u},
    {0x273ED0,0x500,0x8702432Eu},
    {0x25F030,0x43C,0xC1FFE6CBu},
    {0x2F5940,0x17B,0x1C4C61A8u},
    {0x2F5AC0,0x47E,0x5145557Cu},
    {0x2F6110,0x1FA,0x3032D570u},
    {0x115DA20,0xE1,0x37C2DEF7u},
    {0x115DB10,0xE4,0xAD392B70u},
    {0x259C20,0x85,0x8A0529DEu},
};

struct Layout {
    unsigned first;       // aligned beginning of the copy, including fields before 'this'
    unsigned position;    // world translation or the first beam endpoint
    unsigned endpoint;    // independent other endpoint, never translated with the first
    unsigned strips[2];
    bool visibleHead;     // false for a pure history (no cap to translate)
};
constexpr Layout Fields(Route route) noexcept {
    switch(route) {
    case Route::Cannon:return {0xB70,0xFC0,0xFD0,{},true};
    case Route::Homing:return {0xC30,0x1140,0,{0xF50},true};
    case Route::Rocket:return {0xB80,0x1340,0,{0xF60,0x1150},true};
    case Route::Pile:return {0xE90,0xCC0,0,{0xF50},false};
    case Route::Spear:return {0xB70,0xF80,0,{},true};
    case Route::Needle:return {0xB70,0x1060,0,{},true};
    case Route::Pulse:
    case Route::Solid:
    case Route::Solid2:return {0x60,0x90,0,{},true};
    default:return {};
    }
}

struct Clock {
    std::uint32_t epoch;  // new on every recording, even on a zero-step frame
    std::uint64_t step;   // recording window's completed step, not the system pointer
    double origin[3];     // same convention as snapshot::SnapshotHeader
    bool fresh,cut;
};
struct Input {
    const Kind* kind;
    const Byte* object;
    const void* control;
    std::size_t bytes;
};
struct Checks {
    unsigned seen=0,moved=0,jumped=0,strips=0,skipped=0,wrong=0;
    unsigned excluded=0,invalid=0,matched=0,probes=0,sampled=0,failed=0;
};
struct Point {float xyz[3];};

// Tests exercise both orientations. The verified stock strip recorder
// appends at the tail. Sign, width, colour and UV bytes must survive.
unsigned MovingEnd(unsigned count,bool newestFirst,unsigned distance) noexcept;
void PlaceEnd(Byte* point,const Point& kept,const Point& delta,float weight) noexcept;

using Readable=bool(*)(const void*,std::size_t) noexcept;
using Weak=void(*)(const void*) noexcept;
class Frame {
public:
    // Weak callbacks pin control block identities only. A control block
    // never grants a reader the right to dereference the live object.
    explicit Frame(Weak retain=nullptr,Weak release=nullptr) noexcept : hold_(retain),drop_(release) {}
    Frame(const Frame&)=delete;
    Frame& operator=(const Frame&)=delete;
    ~Frame() {Reset();}

    bool Bind(const Clock& time,const Input* items,std::size_t count,Readable read,bool audit) noexcept;
    bool Draw(std::uint32_t epoch,float alpha) noexcept;
    // A key is only compared to the receiver. All data returned by this
    // lookup was copied in Bind and cannot move until after the fence.
    Byte* Shadow(std::uint32_t epoch,const void* receiver,unsigned draw) noexcept;
    void Restore(std::uint32_t epoch) noexcept;
    void Reset() noexcept;
    bool HasReceivers() const noexcept {return epoch_ && !rows_.empty();}
    const Checks& Stats() const noexcept {return counts_;}
private:
    struct Position {
        edf::PtrPair key{};
        unsigned type=0;
        Point pos{},end{};
        float speed=0;
    };
    struct History {
        std::vector<Position> rows;
        edf::HashIndex<edf::PtrPair> lookup;
        Clock clock{};
        const Position* Find(const Position& p) const noexcept;
    };
    struct Strip {
        std::size_t begin=0;
        unsigned count=0;
        Point kept[2]{};
        bool checked=false;
        std::uint64_t seal=0;
    };
    struct Bound {
        const Kind* kind=nullptr;
        std::size_t begin=0;
        Point pos{},end{},previous{},other{};
        Strip strips[2]{};
        bool moved=false;
    };
    std::vector<Byte> storage_;
    std::vector<Bound> rows_;
    edf::HashIndex<const void*> bindings_;
    History current_,previous_;
    Weak hold_,drop_;
    std::uint32_t epoch_=0;
    bool advance_=false;
    bool projected_=false;
    Checks counts_{};

    void Forget(History& h) noexcept;
    void Rotate(const Clock& time,std::size_t count);
    bool Append(const Input& source,const Clock& time,Readable read,bool audit);
    void Match(Position& p,Bound& binding,const Clock& time);
    Byte* At(std::size_t index) noexcept {return storage_.data()+index;}
    Byte* Field(const Bound& b,unsigned at) noexcept {
        return At(b.begin)+(at-Fields(b.kind->route).first);
    }
    void Apply(const Bound& b,float alpha) noexcept;
};
} // namespace crew::picture::rounds
