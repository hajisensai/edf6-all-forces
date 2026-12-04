#pragma once
// Native HUiRoom direct integration (verified static RE on EDF.dll 0x678CCB46):
//   - Read real room title, difficulty, armor/weapon limits, password flag, real member names (HUiRoom +0x900),
//     and formatted chat log (HUiRoom +0x788 deque, last 20 lines);
//   - Send text chat directly via eos::chat::Chat_Room::SendTextChat (0x722AD0) without spawning native HUiChat;
//   - Leave room directly via HUiRoom::OnRequest_Exit Yes path (0x9049B0);
//   - Trigger native HUiRoom::Kick (0x8FB620) for a room member.
// All game memory reads/calls are signature-checked at load and SEH-guarded.
#include <cstddef>
#include <cstdint>

namespace crew::roomnative {

inline constexpr int kMaxNativeMembers=64;
inline constexpr int kMaxChatLines=20;
inline constexpr std::size_t kNameCap=64;
inline constexpr std::size_t kChatTextCap=160;

struct ChatLine {
    wchar_t sender[kNameCap]{};
    wchar_t text[kChatTextCap]{};
};

struct NativeRoomState {
    bool valid=false;
    wchar_t roomName[128]{};
    int difficulty=-1;          // 0..4, -1 unknown
    bool armorLimit=false;
    bool weaponLimit=false;
    bool hasPassword=false;
    int memberCount=0;
    wchar_t memberName[kMaxNativeMembers][kNameCap]{};
    int chatCount=0;
    ChatLine chat[kMaxChatLines]{};
};

// Verify native signatures once at load (returns true if chat/leave/kick hooks are usable).
bool InstallRoomNative() noexcept;
bool NativeChatReady() noexcept;
bool NativeLeaveReady() noexcept;
bool NativeKickReady() noexcept;

// UI thread only (room is live HUiRoom*): reads live room metadata, real player display names, and recent chat lines.
void ReadNativeRoom(unsigned char* room,NativeRoomState* out) noexcept;

// UI thread: sends a text chat line directly to the current room via 0x722AD0.
bool SendNativeChat(const wchar_t* text) noexcept;

// UI thread: directly leaves the room via the stock OnRequest_Exit Yes sequence (0x9049B0).
bool LeaveNativeRoom(unsigned char* room) noexcept;

// UI thread (host only): invokes HUiRoom::Kick (0x8FB620) for member at index in HUiRoom +0x900.
bool KickNativeMember(unsigned char* room,int memberIndex) noexcept;

}  // namespace crew::roomnative
