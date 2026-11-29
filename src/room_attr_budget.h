// Every EDF6Coop member attribute this process publishes (EDF6Coop counts one budget for all of a process's values,
// coop_member_attribute_api.h EDF6COOP_MEMBER_ATTRIBUTE_MAX_TOTAL_VALUE: 4096 bytes, and at most MAX_KEYS keys), each
// one's longest value. Each owner checks its own encoder against its allotment here (static_assert where the value is
// written); room_sync_logic.h gives the room pre-sync's configuration what is left, so every key fits whatever the
// others hold at the time: a value past the budget would be refused by EDF6Coop at run time instead, and whichever key
// was published last would go missing (a guest never seeing the host's room word, for one).
#pragma once
#include "coop_member_attribute_api.h"
#include <cstddef>

namespace crew::roomattr {
// Not counting the room pre-sync's own (room_sync_logic.h: EDF6X_VCCFG..VCCFG3, EDF6X_VCHAVE, EDF6X_VCRDY,
// EDF6X_VCPVEH) and the room word (host_settings_logic.h EDF6X_AF_ROOM kWordMost): room_sync_logic.h adds those.
inline constexpr std::size_t kShareMost=8+1+960;    // EDF6X_VCSHARE (preset_share.h RoomValue: serial;code)
inline constexpr std::size_t kPvpMost=1;            // EDF6X_PVP (pvp.cpp: the protocol version digit)
inline constexpr std::size_t kPvpSelMost=17;        // EDF6X_PVPSEL (room_pvp_logic.h EncodePick)
inline constexpr std::size_t kPvpSetMost=138;       // EDF6X_PVPSET (room_pvp_logic.h EncodeSettings)
inline constexpr std::size_t kPvpLockMost=785;      // EDF6X_PVPLOCK (room_pvp_logic.h EncodeLock)
inline constexpr std::size_t kPvpAckMost=23;        // EDF6X_PVPACK (room_pvp_logic.h EncodeAck)
inline constexpr std::size_t kOutfit41Most=4;       // EDF6X_OUTFIT41 (outfit41_logic.h kWireSize less its NUL)
inline constexpr std::size_t kBvmPlayersMost=1;     // EDF6X_BVMPLAYERS (edf5online_room.h kValue)
inline constexpr std::size_t kOthersMost=kShareMost+kPvpMost+kPvpSelMost+kPvpSetMost+kPvpLockMost+kPvpAckMost+
                                         kOutfit41Most+kBvmPlayersMost;
inline constexpr unsigned kOtherKeys=8;
// The room pre-sync's 7 and the room word: with the 8 above, EDF6Coop's limit exactly (a new key needs one freed).
inline constexpr unsigned kRoomKeys=7+1;
static_assert(kOtherKeys+kRoomKeys<=EDF6COOP_MEMBER_ATTRIBUTE_MAX_KEYS,"every key this process publishes is within EDF6Coop's limit");
}  // namespace crew::roomattr
