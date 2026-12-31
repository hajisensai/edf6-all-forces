#pragma once
namespace crew::simlod {
bool Install() noexcept;
void SeeView(const float* camera,float fov) noexcept;
void NoteFire(const void* shooter) noexcept;
void NoteDamage(const void* attacker,const void* victim) noexcept;
unsigned Period(const void* object) noexcept;
void Reset() noexcept;
void Report(unsigned frames) noexcept;
}
