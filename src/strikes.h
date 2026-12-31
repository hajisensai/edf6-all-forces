// Air strikes, barrages, the ultimate strike and the support dispatch (airstrike.cpp, barrage.cpp,
// ultimate.cpp, support_dispatch.cpp).
#pragma once
#include <Windows.h>
#include <cstddef>
#include <cstdint>

namespace crew {
void ResetAirstrikes() noexcept;  // airstrike.cpp
// barrage.cpp: the long-range barrages (docs/plans/plan-2026-10-25-strikes.md §1.1, src/barrage_plan.h): the map's bar
// (airstrike.cpp SupportStrikeAt) starts kind `kind` (barrage::Kind) at `at` along `heading` by `caller` (this machine's
// player) with `damage` a round; it is told to every peer (barrage_net_protocol.h), which plays it on its copy of the caller.
// BarrageTick fires its rounds (SharedFrameTick); the rounds' flight is RocketBullet01's update wrapped (InstallBarrages, at
// load). Anything but started: not started, and why (said on the bar's line; its pt are not taken).
enum class BarrageResult : int { started, noTarget, noHook, full, noCaller, noRounds };
BarrageResult BarrageStart(int kind,const unsigned char* caller,const float* at,const float* heading,float damage,bool steel=false) noexcept;
void BarrageTick() noexcept;
void BarrageMissileTerminal(const unsigned char* round,std::size_t hits,bool dead) noexcept;
void ResetBarrages() noexcept;
bool InstallBarrages() noexcept;
// Read-only identities for the picture recorder. A changed slot cannot
// be accepted just because this module once claimed it.
struct BarrageDrawState {
    struct Call {std::size_t site,stock;const void* hook;};
    const void* head;
    const void* next;
    Call calls[5];
};
BarrageDrawState BarrageDrawObserver() noexcept;

// ultimate.cpp: the ultimate strike (docs/plans/plan-2026-10-19-ultimate.md, src/ultimate_plan.h): the map's bar (airstrike.cpp
// SupportStrikeAt) starts its show at `at` by `caller` with `damage`; UltimateTick plays it a frame at a time
// (SharedFrameTick); ResetUltimate at a new mission forgets it, nothing touched (its objects were the last mission's).
// False: no show (its rounds not preloaded, every show slot taken; its pt are not taken).
// Several play at once; online every machine plays each machine's player's shows (ultimate_net_protocol.h).
bool UltimateStart(const unsigned char* caller,const float* at,float damage,std::uint64_t seed) noexcept;
void UltimateTick() noexcept;
void ResetUltimate() noexcept;
void PreloadUltimate(void* mgr) noexcept;   // the magic circles, with the shells (jet_spawn.cpp)

// blackhole.cpp: the black hole call (src/blackhole_plan.h): the map's bar (airstrike.cpp SupportStrikeAt) opens it over
// `at` by `caller` with `damage` (the crushes' and the burst's together); BlackholeTick plays it a frame at a time
// (SharedFrameTick); ResetBlackhole at a new mission forgets it. False: no show (every show slot taken: its pt not taken).
// Online every machine plays each machine's player's shows (blackhole_net_protocol.h); the pulls and damage are the caller's.
bool BlackholeStart(const unsigned char* caller,const float* at,float damage,std::uint64_t seed) noexcept;
void BlackholeTick() noexcept;
void ResetBlackhole() noexcept;

// airstrike.cpp
bool InstallAirstrikes() noexcept;
void SupportDispatchTick() noexcept;
void ResetSupportDispatch() noexcept;
}  // namespace crew
