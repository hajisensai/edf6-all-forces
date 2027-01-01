#pragma once
// The names of 整备's pages in the bar's order (armory_nav.h, armory.cpp kPages), then 任务 (the mission select): the index
// armory.h AskOpen takes, kMission standing for the page open last (the world map's B / Esc).
#include "hudtext.h"
#include "i18n.h"

namespace crew::armory::tabs {

enum : int { kPlayer, kSquad, kVehicle, kLook, kRoom, kBase, kMission, kCount };

static_assert(kMission==kCount-1,"任务 is the last tab");
inline const wchar_t* Name(int tab) noexcept {
    if(tab==kBase)return EDF_TR(L"基地");
    if(tab==kMission)return hudtext::Tr(hudtext::Tx::armoryTabMission);
    constexpr hudtext::Tx names[]={hudtext::Tx::armoryTabPlayer,hudtext::Tx::armoryTabSquad,
        hudtext::Tx::armoryTabVehicle,hudtext::Tx::armoryTabLook,hudtext::Tx::armoryTabRoom};
    return tab>=0 && tab<kBase ? hudtext::Tr(names[tab]) : L"";
}

}  // namespace crew::armory::tabs
