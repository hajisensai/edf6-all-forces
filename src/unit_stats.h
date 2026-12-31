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
enum class Mode : unsigned char { stock,wheels,seats,split };
constexpr Mode ModeOf(bool wheels,bool seats) noexcept {
    return wheels ? (seats ? Mode::split : Mode::wheels) : (seats ? Mode::seats : Mode::stock);
}
void Step(std::uint32_t now,Mode mode,unsigned length) noexcept;
Kind BeforeHit(const unsigned char* object) noexcept;
void Hit(const unsigned char* object,Kind kind,unsigned char* attacker,float damage,float hp,bool dead) noexcept;
}
