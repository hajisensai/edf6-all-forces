#pragma once
// The game objects' message numbers the plugin hooks or sends, one definition for every module.
#include <cstdint>

namespace crew {
// The damage message. SendMessage 0x1DA480(obj, msg, data) calls slots 10, 9, 11; GameObjectBase's slot 9 0x54A530 does
// `add edx,0xF0000000; cmp edx,0xF` (0x54A555) and jumps through 0x54A928, so it handles 0x10000000..0x1000000F and case 0
// (0x10000000, 0x54A579) is ApplyDamage 0x547C30(obj, GameDamageInfo*). The damage queue 0x543920 writes exactly 0x10000000
// (0x543AB9) for a direct hit and for every object of an area damage alike, the data being its entry + 0x10 (the GDI).
// (0xF0000000 is the switch's addend, not a message: 0xF0000000 + 0xF0000000 = 0xE0000000 > 0xF goes to the default.)
inline constexpr std::uint32_t kMsgDamage=0x10000000u;
}  // namespace crew
