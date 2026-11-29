// The online room's mission pack switch at run time (the pure half and why: room_pack_logic.h; docs/pack-switch-re.md §7).
//   - the host: the room's pack list (HUiRoom::OnRequest_DLCSelect's and HUiRoomSetting::OnRequest_DLC's mode filters,
//     std::function vtables 0x180BAC0 / 0x180E2F8, slot 2) offers another pack of ours only when every member's
//     host-settings word says it takes it;
//   - a guest: the room's follow of the host's pack (HUiRoom::OnUpdate 0x8FE38D, its own input check the call 0x8FE47A)
//     held while the host's word is not read, and, for a pack this machine does not take, never done: the room left the
//     stock way (OnRequest_Exit's Yes, 0x9049B0) after that frame, with a dialog saying why. Nothing else of the room's
//     frame loses its input meanwhile. Its own hooks (HUiRoom's OnUpdate and destructor chained, that call redirected):
//     independent of RoomLoadout and room_ui.cpp.
// UI thread (the room screen's frames, the dialog's filter calls).
#pragma once
#include <cstddef>

namespace crew::roompack {

// At load: every hook in place, or none working (logged REFUSED: the room's pack list stays stock, this machine's k= is
// empty, so no host offers it a pack of ours and it never has one to follow).
bool InstallRoomPack() noexcept;
// This machine's k= (room_pack_logic.h FormatInstalled over its installed packs), for its host-settings word; "" unless
// InstallRoomPack succeeded.
void FormatMine(char* out,std::size_t size) noexcept;

}  // namespace crew::roompack
