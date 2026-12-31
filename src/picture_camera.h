#pragma once
#include "picture_camera_logic.h"

namespace crew::picture {
// Entry points for the picture pipeline. Original addresses are lookup
// keys only. Every returned view expires at the end of this frame.
bool InstallCameras() noexcept;
bool CameraSteps(const void* id,camera::Pair& pair) noexcept;
float PictureAlpha(float beforeWindow) noexcept;
void DrawCameras(float alpha) noexcept;
void FinishCameras() noexcept;
void CheckCameras() noexcept;
void ResetCameras() noexcept;
const PictureCamera* CameraOf(const void* camera) noexcept;
unsigned PictureCameras(const PictureCamera** out) noexcept;
bool PictureEye(const void* camera,float eye[3]) noexcept;
// AtWindow listeners installed after the cameras may borrow both step
// eyes before the first projection. A cut collapses the pair.
bool EyePair(const void* camera,float previous[3],float current[3]) noexcept;
bool SubmitEnvironment() noexcept;
} // namespace crew::picture
