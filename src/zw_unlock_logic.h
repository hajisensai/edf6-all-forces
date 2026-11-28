// The Vehicler's later vehicles unlocked (docs/newclass-re/vehicler-v4v9-plan.md §2; pylib/zw_vehicles.py UNLOCKS): the pure
// part, no game and no Windows (tests/zw_v4v9_test.cpp).
//
// Progress is the EDF6 story's (content 0, campaign.h GameContentId): the current mode's save (mission_packs.h ModeSave,
// GS+0x57A4) keeps a byte a mission row a class (its bits the difficulties cleared). A row counts as cleared when any class
// cleared it on any difficulty: the unlock is the campaign's progress, not one class's. The stock story has kStoryMissions
// rows in that order; its last row is the final mission.
//   mid    a third of the rows cleared
//   late   two thirds
//   final  the last row cleared
// The grant itself (zw_unlock.cpp) owns the row's weapon record (unlock_ported.h Own: NEW the first time) and never takes
// one back: a save that has a vehicle keeps it.
//
// The grant runs at the save's load / a new game, at each mission's snapshot, and at the mission's CLEAR (the current row
// counted cleared: ApplyResult writes it only after, and its Save then keeps what was granted): a stage reached by this
// mission is the save's before the result screen, not one mission later.
//
// Capture (a vehicle with ZwVehicleSpec::capture, V4 Object 279): an intact one is left in the ruins of one story mission
// (kRuinRow; the host, offline this machine, makes it ownerless on every machine, catalog zwdispatch::kZwCaptureCatalog),
// placed kRuinAhead out from where the players start, that start its extraction point. A Vehicler of this machine who
// boarded it captures it, on this machine's save, when either
//   - it drives it back to the extraction point (aboard, the hull within kExtractRadius of it), or
//   - the mission ends cleared with the hull still intact.
#pragma once
#include "zw_vehicle_catalog.h"
#include <cstddef>
#include <cstdint>

namespace crew::zwunlock {
inline constexpr int kStoryMissions=147;   // the EDF6 story's mission rows (content 0)
inline constexpr int kStoryContent=0;
// The ruin mission: EDF6/M008, row 9 of MISSIONLIST.OFFLINE.LIST.SGO (nw_Haikyo601, the ruined city; tests/zw_vehicles_test.py
// checks the row's key against the game's list). Early in the story: the 279 may be had long before its stage (mid).
inline constexpr int kRuinRow=9;
inline constexpr float kRuinAhead[]={120.0f,90.0f,60.0f};   // m from the start, tried in order (8 headings each)
inline constexpr int kRuinHeadings=8;
inline constexpr float kExtractRadius=20.0f;               // m, the hull's centre to the extraction point (flat)
inline constexpr float kRuinReach=kRuinAhead[0]+5.0f;      // Validate: the hull no farther than this from the start

constexpr bool RuinMission(int content,int row) noexcept { return content==kStoryContent && row==kRuinRow; }
// The capture kind (the first with ZwVehicleSpec::capture: V4), -1 none.
constexpr int CaptureKind() noexcept {
    for(int k=0;k<kZwVehicleCount;++k)if(kZwVehicles[k].capture)return k;
    return -1;
}

// How many of the first `rows` rows any of `classes` classes cleared: clear[c * stride + r] != 0.
constexpr int Cleared(const std::uint8_t* clear,std::size_t classes,std::size_t stride,int rows) noexcept {
    if(!clear || rows<=0)return 0;
    int n=0;
    for(int r=0;r<rows;++r) {
        bool any=false;
        for(std::size_t c=0;c<classes && !any;++c)any=clear[c*stride+static_cast<std::size_t>(r)]!=0;
        if(any)++n;
    }
    return n;
}

// Whether row `row` is cleared by any of `classes` classes.
constexpr bool RowCleared(const std::uint8_t* clear,std::size_t classes,std::size_t stride,int row) noexcept {
    if(!clear || row<0)return false;
    for(std::size_t c=0;c<classes;++c)if(clear[c*stride+static_cast<std::size_t>(row)]!=0)return true;
    return false;
}
// The progress with row `also` counted cleared too (-1 none, or outside the rows: nothing added): the mission being cleared.
struct Progress { int cleared=0; bool last=false; };
constexpr Progress ProgressOf(const std::uint8_t* clear,std::size_t classes,std::size_t stride,int rows,int also=-1) noexcept {
    Progress p;
    p.cleared=Cleared(clear,classes,stride,rows);
    if(also>=0 && also<rows && !RowCleared(clear,classes,stride,also))++p.cleared;
    p.last=rows>0 && (also==rows-1 || RowCleared(clear,classes,stride,rows-1));
    return p;
}

// Whether stage `u` is reached with `cleared` rows of `rows` cleared and the last one cleared or not.
constexpr bool Reached(ZwUnlock u,int cleared,int rows,bool lastCleared) noexcept {
    switch(u) {
    case ZwUnlock::start:return true;
    case ZwUnlock::mid:return rows>0 && cleared*3>=rows;
    case ZwUnlock::late:return rows>0 && cleared*3>=rows*2;
    case ZwUnlock::final:return lastCleared;
    }
    return false;
}

// The kinds progress unlocks (bit k: kZwVehicles[k]), the start ones excluded (the table owns them).
constexpr std::uint32_t ProgressKinds(int cleared,int rows,bool lastCleared) noexcept {
    std::uint32_t out=0;
    for(int k=0;k<kZwVehicleCount;++k)
        if(kZwVehicles[k].unlock!=ZwUnlock::start && Reached(kZwVehicles[k].unlock,cleared,rows,lastCleared))out|=1u<<k;
    return out;
}

// Whether this machine's Vehicler captures the hull of `kind`: a capture kind it does not own, the hull intact, boarded by
// it this mission, and now either aboard at the extraction point or the mission ending cleared.
struct CaptureFacts {
    int kind=-1;              // the hull's (ZwVehicleKind), -1 not a Vehicler's vehicle
    bool vehicler=false;      // the player is the Vehicler (soldier::ZwType 4)
    bool alive=false;         // the hull is not destroyed
    bool boarded=false;       // the player rode it at some time this mission
    bool aboard=false;        // the player rides it now
    float extract=1e9f;       // m, flat, the hull's centre to its extraction point
    bool cleared=false;       // the mission is ending cleared (MissionResult CLEAR) this frame
    std::uint32_t owned=0;    // this machine's ZwUnlockedKinds
};
enum class CaptureWay : std::uint8_t { none, extracted, cleared };
constexpr CaptureWay Captures(const CaptureFacts& f) noexcept {
    const ZwVehicleSpec* v=ZwVehicleInfo(f.kind);
    if(!v || !v->capture || !f.vehicler || !f.alive || (f.owned>>f.kind&1u) || !f.boarded)return CaptureWay::none;
    if(f.aboard && f.extract<=kExtractRadius)return CaptureWay::extracted;
    return f.cleared ? CaptureWay::cleared : CaptureWay::none;
}
}  // namespace crew::zwunlock
