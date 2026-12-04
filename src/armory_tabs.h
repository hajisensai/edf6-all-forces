#pragma once
// The names of 出击准备's pages: the hub's drawers (armory_nav.h Kind, armory.cpp kPages, in this order), then 任务 (the
// mission select). There is no tab strip any more (docs/plan-2026-11-28-armory-redesign.md): the index is what
// armory.h AskOpen takes, a drawer opened over the hub, or kMission: the hub bare (the world map's B / Esc).
#include "hudtext.h"

namespace crew::armory::tabs {

enum : int { kPlayer, kSquad, kVehicle, kLook, kRoom, kMission, kCount };

inline constexpr hudtext::Tx kName[kCount]={hudtext::Tx::armoryTabPlayer,hudtext::Tx::armoryTabSquad,
                                            hudtext::Tx::armoryTabVehicle,hudtext::Tx::armoryTabLook,
                                            hudtext::Tx::armoryTabRoom,hudtext::Tx::armoryTabMission};
static_assert(kMission==kCount-1,"任务 is the last tab");

inline const wchar_t* Name(int tab) noexcept { return hudtext::Tr(kName[tab]); }

}  // namespace crew::armory::tabs
