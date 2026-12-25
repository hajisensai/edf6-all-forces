// 整备方案 at run time (docs/plans/plan-2026-11-24-ui-rewrite.md stage 1; the pure part is loadout_preset.h, the player's slot
// rules player_slots.h): the book file beside the plugin's ini, EDF6VehicleCrew.presets.ini, read once per open and
// written atomically (loadout_file.h ReplaceFileAtomic) after every change, and a preset switched in:
//   - the support keys of EDF6VehicleCrew.ini made exactly the preset's (loadout_preset.h SwitchEdits) by one
//     loadout_store.h SaveSupportLoadouts (all or none, each value checked by the plugin's parsers, the config reloaded),
//     then the variant generator started (StartVariantGeneration); room_sync.cpp encodes SupportCfg() on its next tick,
//     so the room hears the new loadout without a call from here;
//   - the player's class and weapons written into GameStatus +0x6E90 / +0x6E98 (docs/re/loadout-re.md §1): only rows the
//     installed weapon table has by that name (0xE1BA0), the player owns (record flags bit 0) and the slot takes
//     (player_slots.h). The UI thread only, where the stock weapon select writes them (docs/re/armory-re.md §4).
// Every call: the UI thread (room_ui.cpp's screen frames, through armory.cpp).
#pragma once
#include "armory_edit.h"
#include "armory_logic.h"
#include "loadout_preset.h"
#include <cstddef>

namespace crew::armorypresets {

// The book read again from its file (absent: an empty book, not an error). False: unreadable or malformed (*why says,
// logged): the book is empty and every change refused until a later Load succeeds, so a file we could not read is
// never written over.
bool Load(wchar_t* why,std::size_t cap) noexcept;
// The book's chips for armory_logic.h (names UTF-16, the current one).
void Fill(armory::Presets* out,int who=0) noexcept;
// One preset operation the screen asked for (armory::Effects op / index / name). False, *why set, when refused or when
// it failed; what was not done is left as it was (a failed switch writes neither the ini nor the book). True with *why
// set: a line for the screen (share: the code copied / sent to the room; import / takeRoom: the new preset, what this
// machine lacked left empty; preset_share.h, preset_share_room.h).
// The map applies its mission preset to player 0. The armory always supplies its editing target.
bool Apply(const armory::Effects& fx,wchar_t* why,std::size_t cap,int who=0) noexcept;
// Stage 6, the world map's 本关出动 (worldmap.cpp, the UI thread): the preset mission `key` (the list's field 2, e.g.
// L"EDF6/M000B") is remembered to start with, -1 none (or the book unread).
int MissionPreset(const wchar_t* key) noexcept;
// Mission `key` remembered to start with preset `index`, the book written; false, *why set, when refused (the book
// unread, no such preset, a key the book does not take, the book full) or not written (the book as it was).
bool RememberMission(const wchar_t* key,int index,wchar_t* why,std::size_t cap) noexcept;
// Remove mission `key`'s dedicated preset binding so it follows whichever preset is currently active.
bool ForgetMission(const wchar_t* key,wchar_t* why,std::size_t cap) noexcept;
// The player's class and every slot's weapon now, by row name. False: no game status or weapon table yet.
bool ReadPlayer(preset::Player* out,int who) noexcept;

// src/armory_edit.h's one save rule at run time.
// What is in force now: the ini's support keys, the player (cls -1 when it cannot be read yet) and the current preset.
// False (*why set): the ini could not be read.
bool Capture(armory::edit::Snapshot* out,wchar_t* why,std::size_t cap,int who) noexcept;
// `to` written back (an undo): its support keys, its player and its current preset, all or nothing exactly as a preset
// switch (the same writer: one SaveSupportLoadouts, the book, GameStatus; a later step failing undoes the earlier ones).
bool Restore(const armory::edit::Snapshot& to,wchar_t* why,std::size_t cap,int who) noexcept;
// The current preset does not hold `now` (armory_edit.h Holds, the preset's weapons as the game can apply them: names
// not in the weapon table, not owned or of a category their slot does not take are left out). False with no current
// preset.
bool Modified(const armory::edit::Snapshot& now) noexcept;

}  // namespace crew::armorypresets
