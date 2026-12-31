#pragma once
namespace crew::simlod {
bool Install() noexcept;
void SeeView(const float* camera,float fov) noexcept;
void NoteFire(const void* shooter) noexcept;
// A spawned projectile's weak owner, for PerfProbe only.
void NoteRound(const void* owner,const void* control) noexcept;
void NoteDamage(const void* attacker,const void* victim) noexcept;
unsigned Period(const void* object) noexcept;
void Reset() noexcept;
void Report(unsigned frames) noexcept;
}
