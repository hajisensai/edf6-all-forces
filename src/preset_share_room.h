// 整备方案的一键分享 at run time (the pure code: preset_share.h; the book's side: armory_presets.cpp Apply, Op::share /
// import / takeRoom):
//   - the clipboard: the code put there as text (CF_UNICODETEXT), the clipboard's text read back;
//   - the online room: a share is this machine's EDF6Coop member attribute kRoomKey, "<serial>;<code>" (preset_share.h
//     RoomValue), published once per share; every other member's value read on a 500 ms beat while 整备 is open in the
//     room, a member's new serial the room's latest offer (taken with 收下房间分享的方案), withdrawn with the room's other
//     keys (room_sync.cpp LeaveRoomSync).
// Why the room, not a plugin_net channel: 整备 is open in the lobby, and the plugin's channels are off there
// (support_net.cpp SupportMissionReturnedToLobby suspends them until the next mission starts); the lobby's one
// plugin-to-plugin path is the member attributes, as the room pre-sync's EDF6X_VCCFG. Every member runs the same build
// (mod_room.h kAllForcesRoomProtocol 33), so every member reads the key.
// UI thread only (the 整备 screen's frames).
#pragma once
#include <cstddef>
#include <string>

namespace crew::presetshare {

inline constexpr char kRoomKey[]="EDF6X_VCSHARE";

// The clipboard's text, UTF-8; false: none, or not text.
bool PasteText(std::string* out) noexcept;
// `ascii` (a code) is the clipboard's text now; false: the clipboard not taken.
bool CopyText(const std::string& ascii) noexcept;

// In an online room now (EDF6Coop says so).
bool InRoom() noexcept;
// `code` published as this machine's share; false, *why set, when EDF6Coop refused it (its reason).
bool PublishToRoom(const std::string& code,wchar_t* why,std::size_t cap) noexcept;
// One 整备 frame (inRoom: opened over the room). True: an offer to take. `news` (cap > 0): a line for the screen when a
// new offer came this frame ("" none).
bool RoomTick(bool inRoom,wchar_t* news,std::size_t cap) noexcept;
// The latest offer's code, taken (the offer gone); false: none.
bool TakeOffer(std::string* code) noexcept;
// The room left (room_sync.cpp LeaveRoomSync): this machine's share withdrawn, the offers forgotten.
void LeaveRoom() noexcept;

}  // namespace crew::presetshare
