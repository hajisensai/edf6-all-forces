#pragma once
// The names of 整备's pages in the bar's order (armory_nav.h, armory.cpp kPages), then 任务 (the mission select): the index
// armory.h AskOpen takes, kMission standing for the page open last (the world map's B / Esc).
#include "hudtext.h"

namespace crew::armory::tabs {

enum : int { kPlayer, kSquad, kVehicle, kLook, kRoom, kMission, kCount };

inline constexpr hudtext::Tx kName[kCount]={hudtext::Tx::armoryTabPlayer,hudtext::Tx::armoryTabSquad,
                                            hudtext::Tx::armoryTabVehicle,hudtext::Tx::armoryTabLook,
                                            hudtext::Tx::armoryTabRoom,hudtext::Tx::armoryTabMission};
static_assert(kMission==kCount-1,"任务 is the last tab");

inline const wchar_t* Name(int tab) noexcept { return hudtext::Tr(kName[tab]); }

}  // namespace crew::armory::tabs
