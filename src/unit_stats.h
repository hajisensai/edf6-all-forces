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
enum class Mode : unsigned char { stock,wheels,seats,split };
constexpr Mode ModeOf(bool wheels,bool seats) noexcept {
    return wheels ? (seats ? Mode::split : Mode::wheels) : (seats ? Mode::seats : Mode::stock);
}
void Step(std::uint32_t now,Mode mode,unsigned length) noexcept;
int TeamCount() noexcept;
Target BeforeHit(const unsigned char* object) noexcept;
void Hit(const unsigned char* object,Target target,const Attack& attack,float damage,float hp,bool dead) noexcept;
}
