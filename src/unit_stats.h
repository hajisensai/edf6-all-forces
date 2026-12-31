#pragma once
#include <cstdint>

namespace crew::unitstats {
extern bool active;
void Reset() noexcept;
void Step(std::uint32_t now,unsigned segment,bool split,unsigned phase,unsigned length) noexcept;
void Hit(const unsigned char* object,unsigned char* attacker,float damage,float hp,bool dead) noexcept;
}
