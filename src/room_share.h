// One-key room sharing (docs/notes/room-share.md; the pure parts: room_share_logic.h). In 整备 (armory.cpp) Ctrl+Shift+C
// puts this room's invitation (room code + steam://joinlobby link) on the clipboard; Ctrl+Shift+V joins the room a pasted
// code / link / lobby number names; a game Steam started with +connect_lobby (a friend's 加入游戏 while the game was not
// running) joins that lobby once the HQ screen is up. Every join is handed to the game's own
// Steam invitation (GameLobbyJoinRequested, 0x7C5DD0), so it takes the same way in as an invite accepted in Steam,
// and mod_room.cpp JoinRoom refuses rooms of another protocol / pack / without EDF6Coop as for any other join.
#pragma once
#include <cstddef>

namespace crew::roomshare {
// At load (room_ui.cpp InstallRoomUi): the game's addresses checked; false (logged) leaves the keys doing nothing.
bool InstallRoomShare() noexcept;
// Each room / HQ screen frame on the UI thread (room_ui.cpp Frame). `idle`: the screen has its input, nothing of the game's
// is over it and the game is in the foreground (+connect_lobby waits for it, once a run). Its own dialog (+connect_lobby
// refused) is followed every frame whatever `idle`.
void RoomShareTick(bool idle) noexcept;
// 整备's buttons and its Ctrl+Shift+C / V.
// CopyInviteDirect / PasteInviteDirect return true on success and write the full human-readable message into `noteOut`
// without opening a native modal dialog (which would steal input from HUiHQMain and dismiss the custom UI).
bool CopyInviteDirect(bool room,wchar_t* noteOut,std::size_t noteCap) noexcept;
bool PasteInviteDirect(wchar_t* noteOut,std::size_t noteCap) noexcept;
}  // namespace crew::roomshare
