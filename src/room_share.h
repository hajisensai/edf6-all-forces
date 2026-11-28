// One-key room sharing (docs/room-share.md; the pure parts: room_share_logic.h). In the room / HQ screen:
// Ctrl+Shift+C puts this room's invitation (room code + steam://joinlobby link) on the clipboard; Ctrl+Shift+V joins
// the room a pasted code / link / lobby number names; a game Steam started with +connect_lobby (a friend's 加入游戏
// while the game was not running) joins that lobby once the HQ screen is up. Every join is handed to the game's own
// Steam invitation (GameLobbyJoinRequested, 0x7C5DD0), so it takes the same way in as an invite accepted in Steam,
// and mod_room.cpp JoinRoom refuses rooms of another protocol / pack / without EDF6Coop as for any other join.
#pragma once

namespace crew::roomshare {
// At load (room_ui.cpp InstallRoomUi): the game's addresses checked; false (logged) leaves the keys doing nothing.
bool InstallRoomShare() noexcept;
// Each room / HQ screen frame on the UI thread (room_ui.cpp Frame). `idle`: the screen takes input and nothing of
// ours or the game's is over it, the game in the foreground (the keys and +connect_lobby wait for it); `room` the
// online room screen. Drives its own dialog every frame whatever `idle`.
void RoomShareTick(bool idle,bool room) noexcept;
}  // namespace crew::roomshare
