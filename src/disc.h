#pragma once
#include <atomic>

namespace crew {
namespace plugin_net { struct Channel; }
namespace disc {
// Deliberately session-only. No INI, preset or network message can opt a player in to sharing.
enum class Item:int { None, CD, Badge };
inline std::atomic<Item> equipped{Item::None};
inline std::atomic<bool> listening{true},onAir{false};
inline Item Equipped() noexcept { return equipped.load(); }
inline void Equip(Item item) noexcept { equipped.store(item); }
inline bool Listening() noexcept { return listening.load(); }
inline void Listen(bool enable) noexcept { listening.store(enable); }
inline bool Broadcasting() noexcept { return onAir.load(); }
void Stop() noexcept;
plugin_net::Channel Channel() noexcept;
} // namespace disc
} // namespace crew
