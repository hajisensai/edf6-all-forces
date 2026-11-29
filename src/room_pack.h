// The online room's mission pack switch at run time (the pure half and why: room_pack_logic.h; docs/pack-switch-re.md §4).
//   - the host: the room's pack list (HUiRoom::OnRequest_DLCSelect's and HUiRoomSetting::OnRequest_DLC's mode filters,
//     std::function vtables 0x180BAC0 / 0x180E2F8, slot 2) offers another pack of ours only when every member's
//     host-settings word says it takes it;
//   - a guest: the room's follow of the host's pack (HUiRoom::OnUpdate 0x8FE38D) held while the host's word is not read,
//     and, for a pack this machine does not take, never done: the room left the stock way (OnRequest_Exit's Yes,
//     0x9049B0) with a dialog saying why.
// UI thread (the room screen's frames, the dialog's filter calls).
#pragma once
#include <cstddef>

namespace crew::roompack {

// At load: both filters chained. False (logged) when their code is not as expected: the room's pack list stays stock.
bool InstallRoomPack() noexcept;
// This machine's k= (room_pack_logic.h FormatInstalled over its installed packs), for its host-settings word.
void FormatMine(char* out,std::size_t size) noexcept;
// The room screen's frame (room_ui.cpp RoomHook), before its update: true when the update must see no input this frame
// (the follow of a pack not admitted, or not decided yet, is then not done; the stock follow needs input).
bool GuestHold(unsigned char* room) noexcept;
// After that update: the room left once for a refused pack (the stock exit and the dialog).
void GuestAfter(unsigned char* room) noexcept;
// The room screen destroyed (its destructor's hook): nothing of it kept.
void RoomGone(const unsigned char* room) noexcept;

}  // namespace crew::roompack
