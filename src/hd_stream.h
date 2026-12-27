#pragma once
namespace crew::hdstream {
// Only the texture worker is reordered. The job lifetime, native loading
// pause, packet contents and game thread's GPU resource update stay native.
bool Install() noexcept;
void Preload() noexcept;
void InstallSharing() noexcept;
void SceneOver() noexcept;
void Frame() noexcept;
// Non-blocking render hint. A false result never certifies a binding.
bool Pending() noexcept;
}
