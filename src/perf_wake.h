#pragma once
#include <cstddef>

namespace crew::perfwake {
// Installed only for combat profiling with Debug=1 and PerfProbe=1.
// All observations run after the host completes its physics graphs.
bool Install(std::size_t imageBytes) noexcept;
void Reset() noexcept;
void Choose(const unsigned char* world) noexcept;
void Step(const unsigned char* world) noexcept;
} // namespace crew::perfwake
