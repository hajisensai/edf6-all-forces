#pragma once
#include <vector>

namespace crew {
namespace gpufx { struct ShapePrim; }
namespace continuous { struct ViewKey; }

bool InstallContinuousLaser() noexcept;
void ResetContinuousLaser() noexcept;
void TickContinuousLaser() noexcept;

// Only the thread in 0x696FD0 knows which weapon and muzzle supplied a shot.
// The shot hook restores the previous source even on an abnormal exit.
struct LaserShotContext { const unsigned char* weapon;unsigned muzzle; };
inline thread_local LaserShotContext laserShot{};
inline LaserShotContext BeginLaserShot(const unsigned char* weapon,unsigned muzzle) noexcept {
    const auto previous=laserShot;
    laserShot={weapon,muzzle};
    return previous;
}
inline void EndLaserShot(LaserShotContext previous) noexcept { laserShot=previous; }

// Render-only placement after a model identity check; first-person transform per viewport.
bool ContinuousLaserMuzzle(const void* view,const unsigned char* weapon,const void* control,unsigned muzzle,float from[3]) noexcept;

// A main viewport keeps one snapshot for both its umbra suppression and its shape batch.
void BeginContinuousLaserView(const continuous::ViewKey& key,bool enabled) noexcept;
void EndContinuousLaserView() noexcept;
void AppendContinuousLasers(const void* view,std::vector<gpufx::ShapePrim>& out);
void ContinuousLaserDrawResult(bool submitted,bool idle) noexcept;
}  // namespace crew
