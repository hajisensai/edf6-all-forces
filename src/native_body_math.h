#pragma once

#include <cstdint>

namespace crew {
inline constexpr unsigned kNativeBodyMathSites=13;
using BulletAddBodyFn=void(__fastcall*)(void*,std::uint32_t);
unsigned InstallNativeBodyMath() noexcept;
bool UmbraLatentQueriesActive() noexcept;
BulletAddBodyFn BulletCollectorFastPath() noexcept;
}
