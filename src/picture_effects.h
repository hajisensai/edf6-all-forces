// Only a subset of SnapshotEffects can run today. It can amend positions
// in a successful, complete GPUFX batch for a standalone ParticleObject.
// The stock draw, split view, embedded cores, lines, EFS and weather do not
// change. This is not capability bit 0x10 and never enables another thread.
#pragma once
#include "picture_modes.h"
#include <cstdint>

namespace crew::gpufx {struct Instance;}
namespace crew::picture {
constexpr bool ParticleRequest(Modes requested,Modes active) noexcept {
    // No rejected request for a larger combination may opt into this path.
    return requested.rounds && requested.effects && !(requested.Bits()&~31u) && active.Bits()==15u;
}
void InstallParticleWindow() noexcept;
void SelectParticleWindow(bool requested) noexcept;
void ProjectParticles(float alpha) noexcept;
void FinishParticles() noexcept;
void ResetParticles() noexcept;

// After GPUFX has committed to drawing the entire batch, before it hands
// the instances to the device. No ownership or output pointer escapes.
void ApplyParticleWindow(int mode,bool standalone,const void* core,const void* recorded,
                         std::uint64_t live,std::uint64_t count,const float* world,
                         gpufx::Instance* out,int accepted) noexcept;
} // namespace crew::picture
