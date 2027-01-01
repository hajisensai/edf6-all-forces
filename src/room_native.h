#pragma once
// Native HUiRoom direct integration (verified static RE on EDF.dll 0x678CCB46):
//   - Read real room title, difficulty, armor/weapon limits, password flag, real member names (HUiRoom +0x900),
//     and formatted chat log (HUiRoom +0x788 deque, last 20 lines);
//   - Send text chat directly via eos::chat::Chat_Room::SendTextChat (0x722AD0) without spawning native HUiChat;
//   - Put a member out of the room, by its id (0x12BE770, EOS_Lobby_KickMember);
//   - Open the game's own menu of a member (OnRequest_Profile 0x8FC790).
// All game memory reads/calls are signature-checked at load and SEH-guarded.
#include <cstddef>
#include <cstdint>

namespace crew::roomnative {

inline constexpr int kMaxNativeMembers=64;
inline constexpr int kMaxChatLines=20;
inline constexpr std::size_t kNameCap=64;
inline constexpr std::size_t kIdCap=65;
inline constexpr std::size_t kChatTextCap=160;

struct ChatLine {
    wchar_t sender[kNameCap]{};
    wchar_t text[kChatTextCap]{};
};

struct NativeMember {
    char id[kIdCap]{};          // EOS ProductUserId text (EDF6Coop's memberId)
    wchar_t name[kNameCap]{};
};

struct NativeRoomState {
    bool valid=false;
    wchar_t roomName[128]{};
    int difficulty=-1;          // 0..4, -1 unknown
    bool armorLimit=false;
    bool weaponLimit=false;
    bool hasPassword=false;
    bool ready=false;           // this member is ready (Request_ReadyWait 0x8FD8F0; +0x9D0)
    int memberCount=0;
    NativeMember member[kMaxNativeMembers]{};
    int chatCount=0;
    ChatLine chat[kMaxChatLines]{};
};

// Verify native signatures once at load (returns true if chat/kick hooks are usable).
bool InstallRoomNative() noexcept;
bool NativeChatReady() noexcept;
bool NativeKickReady() noexcept;
bool NativeMemberReady() noexcept;

// UI thread only (room is live HUiRoom*): reads live room metadata, real player display names, and recent chat lines.
void ReadNativeRoom(unsigned char* room,NativeRoomState* out) noexcept;

// This member is ready, as the room itself has it.
bool NativeReady(const unsigned char* room) noexcept;

// UI thread: sends a text chat line directly to the current room via 0x722AD0.
bool SendNativeChat(const wchar_t* text) noexcept;

// UI thread (host only): puts member `id` out, found in the room's list as it is now. False: not there, or the
// sortie is locked in. Who hosts is the caller's to know (CanKick); a guest's call the game drops without a word (0x12BE580).
bool KickNativeMember(unsigned char* room,const char* id) noexcept;

// UI thread, after the room's own update: the game's own menu of member `id` opened (host transfer, friend request, voice off,
// kick: HUiRoom::OnRequest_Profile, what his panel's press does). False: no panel of his in the room now.
bool OpenNativeMember(unsigned char* room,const char* id) noexcept;

}  // namespace crew::roomnative
