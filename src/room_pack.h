// The online room's mission pack switch at run time (the pure half and why: room_pack_logic.h; docs/re/pack-switch-re.md §7).
//   - the host: the room's pack list (HUiRoom::OnRequest_DLCSelect's and HUiRoomSetting::OnRequest_DLC's mode filters,
//     std::function vtables 0x180BAC0 / 0x180E2F8, slot 2) offers another pack of ours only when every member's
//     host-settings word says it takes it;
//   - a guest: the room's follow of the host's pack (HUiRoom::OnUpdate 0x8FE38D, its own input check the call 0x8FE47A)
//     held while the host's word is not read, and, for a pack this machine does not take, never done: the room left the
//     stock way (OnRequest_Exit's Yes, 0x9049B0) after that frame, with a dialog saying why. Nothing else of the room's
//     frame loses its input meanwhile. Its own hooks (HUiRoom's OnUpdate and destructor chained, that call redirected):
//     independent of RoomLoadout and room_ui.cpp.
//   - a guest's terrain dig data (host_settings_logic.h g=) against the host's: decided from the room's frames once the
//     host's word reads; until then the guest's 准备 is refused (room_sync.cpp SetRoomArmed, so the host cannot start),
//     other data leaves the room the same stock way, and the verdict gates the room's dig channel in the missions
//     (terrain_destruct.cpp, TerrainDestructRefusal).
//   - the host's side of that gate: every guest's word read for its g= and its room pack hook state; one guest that
//     would not dig by the host's events (hooks not installed, other data, its word not read) and the host digs nothing
//     for the whole room (TerrainDestructRefusal(true)), re-decided as members come and go, mid-mission too.
// UI thread (the room screen's frames, the dialog's filter calls) unless said otherwise.
#pragma once
#include <cstddef>

namespace crew::roompack {

// At load: every hook in place, or none working (logged REFUSED: the room's pack list stays stock, this machine's k= is
// empty, so no host offers it a pack of ours and it never has one to follow).
bool InstallRoomPack() noexcept;
// This machine's k= (room_pack_logic.h FormatInstalled over its installed packs), for its host-settings word; "" unless
// InstallRoomPack succeeded.
void FormatMine(char* out,std::size_t size) noexcept;
// A guest's 准备 (room_sync.cpp SetRoomArmed): false while the host's terrain dig data is not read or is not this
// machine's (logged). True not in a room, hosting, or with the hooks not installed (logged once: terrain destruction then
// stays off online here, TerrainDestructRefusal, so nothing can differ).
bool GuestTerrainArmable() noexcept;
// Whether this machine checks its room's terrain dig data (every hook in place): its word's state bit
// (host_settings_logic.h kStateRoomDig), which its host's gate reads. Any thread.
bool ChecksRoomTerrain() noexcept;
// Why this machine may not dig with its room (null: it may). The hooks not installed: never (the check cannot run);
// a guest: only once the host's dig data was found this machine's; hosting: only while every other member's word says
// it digs by this host's events (its hooks in place, its g= the host's: host_settings_logic.h TerrainMemberRefusal),
// surveyed again at most every 250 ms, so a member joining mid-mission closes it until its word reads right, and the
// verdict's changes logged with the member that holds it. Any thread.
const char* TerrainDestructRefusal(bool host) noexcept;

}  // namespace crew::roompack
