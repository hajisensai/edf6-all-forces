// What hits a voxel building, from the game's own damage info on (GameDamageInfo, 0x90 bytes; docs/voxel-havok-re.md "What breaks a
// building"): which hit breaks one, where each is taken up, what became of all of them. Nothing here calls the game:
// tests/voxel_yard_test.cpp `heard` goes this way from the bytes to the hole.
//
// Every explosion passes the head of the area damage (0x542860: Area), once or twice, before anything of it reaches a building. The
// building is told of it later, through its slot 13 (Structure): in that same call, or when the shock wave gets there (blast_wave.cpp),
// seconds after. A round, a blade, a wheel is told of there alone. So a hit there that has a radius is one of the explosions heard, and
// nothing more to do; one that was not heard (a few of the stock's bullets give an explosion's damage straight to what they touch,
// 0x541FF0) is taken up there and then. It is never passed over: the stock has been told that it is ours.
#pragma once
#include "voxel_types.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace crew::voxel {
class Yard;

// The stock's rule (0x1268C1, 0x126EF0), kept as it is: a weapon breaks buildings when the damage says so, by bit 1 (0x232117: any
// explosion of 3 m and more, and the weapons that say it of themselves), 4 (forced) or 8 (something big coming down); what is not that strong
// breaks only the small things, whose class (the map object's def type) takes any hit.
constexpr std::uint16_t kBreaksBuildings=0x01|0x04|0x08;
constexpr bool FrailClass(int type) noexcept { return type>=0 && type<32 && ((0x74u>>type)&1u)!=0; }
constexpr bool Breaks(std::uint16_t flags,bool frail) noexcept { return frail || (flags&kBreaksBuildings)!=0; }

// A script's word that a building goes: by its name (0x848: MapObjectDestroy, Destroy3 and 4) or all in a place (0x844: Destroy2, a mission's
// blast). Bit 0x40 has every machine of the room do it by itself (0x1267A0): no weapon's damage has both.
constexpr std::uint16_t kScript=0x840;
constexpr bool ScriptRazes(std::uint16_t flags) noexcept { return (flags&kScript)==kScript && (flags&0x0C)!=0; }

// How far a blast of this radius (blast_effects.h BlastModelAirRadius) breaks each material, m; none goes past the radius itself. False:
// it breaks none.
bool ReachOf(float radius,float reach[kMaterials]) noexcept;
// A round's damage as the event has it.
std::uint16_t Points(float damage) noexcept;

struct Burst {
    float centre[3]{},radius=0,melt=0;          // melt: heat, and its damage
    std::uint16_t flags=0;
    const void* info=nullptr;                   // with `frame` and `centre`: the same one, told a second time
    std::uint64_t frame=0;
};
// Of all hits since Clear. None is lost without being counted under its reason.
struct HitCounts {
    std::uint32_t area=0,slot=0,melts=0;        // told of: explosions at 0x542860, hits on a building at its slot 13, heat
    std::uint32_t queued=0,rounds=0;            // taken up from either
    std::uint32_t weak=0;                       // of `slot`: not one that breaks this building
    std::uint32_t razes=0;                      // of `area`: a script's, no hit
    std::uint32_t harmless=0,wild=0;            // no damage; no place, or no size an explosion has
    std::uint32_t twice=0,full=0;               // heard before; no room
    std::uint32_t later=0,strays=0;             // of `slot`, with a radius: heard before, and not (taken up then)
    std::uint32_t reachless=0,nobody=0,hits=0;  // of `queued`: breaks no material, no building near that it breaks; buildings and blocks hit
};
// A hit kept to be told to the stock later, with its contacts: all of it that has a place moves with the room's origin.
struct KeptHit {
    alignas(16) std::array<unsigned char,0x90> damage{};
    struct alignas(16) Contact { std::array<unsigned char,0x30> bytes{}; };
    std::vector<Contact> contacts;              // the damage's +0x78, +0x88 of them; the point first
    void Shift(const float offset[3]) noexcept;
};
class Hearing {
public:
    enum class On : std::uint8_t { nothing,round,blast };
    static constexpr std::size_t kMost=256;
    static constexpr std::uint64_t kHeatFrames=3,kTravels=60*10;       // frames a wave is on its way, at most
    // Any thread. `info`: 0x64 bytes of it can be read.
    void Area(const unsigned char* info,std::uint64_t frame);
    void Melt(const float point[3],float damage,std::uint64_t frame);
    // A hit on a building, `frail` or not. round: for the caller to take up. blast: it is, or was, by Take.
    On Structure(const unsigned char* info,bool frail,std::uint64_t frame);
    bool Any() const;
    void Age(std::uint64_t frame);              // once a frame
    std::vector<Burst> Take();
    void Shift(const float offset[3]);
    void Clear();
    HitCounts Counts() const;
    void Delivered(std::uint32_t reachless,std::uint32_t nobody,std::uint32_t hits);
private:
    bool Sound(const Burst& b,float amount);
    bool Queue(Burst b);
    struct Heat { float point[3]{},damage=0;std::uint64_t frame=0; };
    mutable std::mutex lock_;
    std::vector<Burst> bursts_;
    std::deque<Burst> known_;                   // all that was heard of and may still arrive somewhere, the last at the end
    std::vector<Heat> heats_;                   // told of before their blast comes by
    HitCounts counts_;
};

// What was heard, given to the buildings. air(centre, radius): BlastModelAirRadius.
void Deliver(Hearing& hearing,Yard& yard,float(*air)(const float centre[3],float radius) noexcept);

// The whole way in one line, "area=.. weak=.. ... stood=..": which stage has a count and the next has not.
std::string HeardLine(const HitCounts& counts,const Yard* yard);

}  // namespace crew::voxel
