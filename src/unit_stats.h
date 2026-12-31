#pragma once
#include <cstdint>

namespace crew::unitstats {
enum class Kind : unsigned char { soldier,humanoid,ground,air,enemy,count };
struct Execution {
    unsigned dispatched,used,castused,faults;
    bool disabled;
};
extern bool active;
extern Execution execution;
void Reset() noexcept;
void Step(std::uint32_t now,unsigned segment,bool split,unsigned phase,unsigned length) noexcept;
Kind BeforeHit(const unsigned char* object) noexcept;
void Hit(const unsigned char* object,Kind kind,unsigned char* attacker,float damage,float hp,bool dead) noexcept;
}
