#pragma once
#include <cstdint>

namespace crew::picture {
enum class Shadow : std::uint8_t { kOk,kUnknownCamera,kUnavailable,kBroken };
bool InstallShadow() noexcept;
Shadow RefreshShadow(void* system) noexcept;
void* ShadowSystem() noexcept;
void* RecordSystem() noexcept;
const void* CameraId(const void* camera) noexcept;
void* ShadowOf(const void* camera) noexcept;
// Called only for a mapped camera, after all registered turns. In camera
// snapshot mode this records the projection without recopying its inputs.
void CopyProjectionInputs(void* camera) noexcept;
// A trace camera can be selected during viewport zero's projection.
// The factory and the native activate/deactivate calls always use the owner.
void* BindLens(void* camera,void* control) noexcept;
void AbortShadow() noexcept;
void KeepShadow() noexcept;
// A marker command is queued later than the world commands. Its UI
// handles need the same pins through a fence following that submission.
bool KeepMarkerPins(const void* system,std::uint64_t& fence) noexcept;
void CollectShadow() noexcept;
void CheckRecord() noexcept;
void DropShadow() noexcept;
} // namespace crew::picture
