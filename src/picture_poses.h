// The recorded poses are transient display destinations. The game
// thread binds them inside the recording window and consumes only pinned
// data at the first projection. The render fence precedes restoration
// and the hit-pose flush; no simulation side query reads the blended rows.
#pragma once
#include "snapshot.h"

namespace crew::picture {
struct PoseTarget {
    snapshot::ObjId id;
    std::uint16_t part,spare;
    std::uint32_t count;
    float* pose;
};
struct PosePlayer {
    const unsigned char* human=nullptr;
    const void* humanCtrl=nullptr;
    const unsigned char* vehicle=nullptr;
    const void* vehicleCtrl=nullptr;
    const unsigned char* leader=nullptr;
};
PosePlayer PoseSubject() noexcept;    // queried only by the recording owner
bool InstallPoses() noexcept;
void BeginPoses() noexcept;
void BindPoses(bool newStep) noexcept;
void DrawPoses(float alpha) noexcept;
bool OwnsPoses() noexcept;
void RestorePoses() noexcept;
void ResetPoses() noexcept;
const PoseTarget* TargetOf(const void* poseArray) noexcept;
// The step-side diagnostic observes the original recorded value. It
// cannot retain the address of a live model's display palette.
bool RecordedBone(const void* inst,std::uint32_t bone,float* matrix) noexcept;
}  // namespace crew::picture
