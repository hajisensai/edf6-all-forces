#pragma once
#include <atomic>

namespace crew {
namespace plugin_net { struct Channel; }
namespace disc {
// Deliberately session-only. No INI, preset or network message can opt a player in to sharing: only Share, from the look
// page's list (disc_ui.h), equips the disc, with the app it plays (disc_source.h). Taking it off forgets the app.
enum class Item:int { None, CD, Badge };
inline std::atomic<Item> equipped{Item::None};
inline std::atomic<bool> listening{true},onAir{false};
inline Item Equipped() noexcept { return equipped.load(); }
void Equip(Item item) noexcept;                          // Item::CD without a source: nothing
bool Share(unsigned serial,int app) noexcept;            // disc_source::Choose, and the disc on
inline bool Listening() noexcept { return listening.load(); }
inline void Listen(bool enable) noexcept { listening.store(enable); }
inline bool Broadcasting() noexcept { return onAir.load(); }
void Stop() noexcept;
plugin_net::Channel Channel() noexcept;
} // namespace disc
} // namespace crew
