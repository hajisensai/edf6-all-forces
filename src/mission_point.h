// Where the mission starts its player, known while its map is still loading (docs/notes/streamworld-props.md §3).
//
// The scripts name a point of the mission's RMPA to CreatePlayer (0x1BCC50 -> 0x6F8280 -> 0x6F7FE0). That file is read before
// the script runs (0x1DEEC0 -> 0x6F8540) into the MissionMgr's list (+0x10) and taken out with the script object (0x1DDA00), so
// from the script's PreloadMap on the point is there for the same function to find. The name itself is not known before the
// call: kPlayerPoints are the ones the streamed grounds' missions use, all of them made here (tools/bigworld_mission.py,
// testrange/gen.py; tests/streamworld_props_frame_order_guard.py holds them to it).
#pragma once
#include "edf_layout.h"
#include <cstddef>
#include <string>

namespace crew::missionpoint {
inline constexpr std::size_t kMissionMgr=0x20B28A8,kPoints=0x10,kFind=0x6F7FE0;
inline constexpr const wchar_t* kPlayerPoints[]={L"player",L"プレイヤー"};

// Game thread. The player's point (x, y, z); false: no mission, or it has none of these names.
inline bool Player(float at[3]) {
    unsigned char* const mgr=At<unsigned char*>(image,kMissionMgr);
    if(!mgr || !At<void*>(mgr,kPoints))return false;
    for(const wchar_t* const name:kPlayerPoints) {
        const std::wstring key(name);   // the game's own std::wstring layout
        const auto* const p=reinterpret_cast<const unsigned char*(__fastcall*)(const void*,const std::wstring*)>(image+kFind)(mgr+kPoints,&key);
        if(!p)continue;
        for(int i=0;i<3;++i)at[i]=At<float>(p,4+4*static_cast<std::size_t>(i));
        return true;
    }
    return false;
}
}  // namespace crew::missionpoint
