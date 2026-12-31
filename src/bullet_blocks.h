#pragma once
#include <cstddef>

namespace crew {
namespace blocks {
constexpr std::size_t kArena=64u<<20;
constexpr std::size_t kClasses[]={16,32,64,128,256,512,1024,2048,4096,8192};

void* Take(std::size_t size) noexcept;
bool Owns(const void* p) noexcept;
void Give(void* p) noexcept;
}  // namespace blocks

bool InstallBulletBlocks() noexcept;
void BulletBlocksFrame() noexcept;
void ReportBulletBlocks(unsigned frames) noexcept;
}  // namespace crew
