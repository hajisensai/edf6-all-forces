// The online room's (HUiRoom) and the offline HQ's (HUiHQMain) screen frame (room_ui.cpp; docs/re/room-ui-re.md): their
// OnUpdate chained, 整备 (armory.h) kept open as their picture, the screen's own input taken away under it, what 整备 asks of
// the screen done, the room's pre-sync (room_sync.h) ticked.
#pragma once
namespace crew {
// At load: checks the code it calls and chains both OnUpdates (reading each slot's current value: EDF6Coop chains the
// room's too). False, logged REFUSED, when anything differs: both screens stay as they are.
bool InstallRoomUi() noexcept;
// Whether an older EDF6Coop.dll lies beside us, not loaded yet, that would refuse a room OnUpdate slot another plugin
// already chained (InstallRoomUi then leaves the room's slot stock; room_pack.cpp refuses whole for the same reason).
bool RoomSlotCoopStillToLoad() noexcept;
// mission.cpp MissionStart: the room or HQ screen is gone (its sync stops publishing, the menu closes, nothing is kept).
void ResetRoomUi() noexcept;
}  // namespace crew
