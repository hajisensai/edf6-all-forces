#pragma once
#include <cstdint>

namespace crew::unitstats {
enum class Kind : unsigned char { soldier,humanoid,ground,air,enemy,other,count };
struct Target { Kind kind=Kind::count; int team=-1; };
struct Attack;
struct Execution {
    unsigned dispatched,used,castused,faults;
    bool disabled;
};
extern bool active;
extern Execution execution;
void Reset() noexcept;
void Step(std::uint32_t now,unsigned segment,bool split,unsigned phase,unsigned length) noexcept;
int TeamCount() noexcept;
Target BeforeHit(const unsigned char* object) noexcept;
void Hit(const unsigned char* object,Target target,const Attack& attack,float damage,float hp,bool dead) noexcept;
}
