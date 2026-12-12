// Extra visual events for shots which do not go through a Weapon. The native
// provider dispatcher can also be built standalone, with no GPU module present.
#pragma once
#include <atomic>

namespace crew::cannonfx {
using Observer=void (*)(const float*,const void*,const void*) noexcept;
inline std::atomic<Observer> observer{nullptr};

inline void Created(const float* matrix,const void* factory,const void* descriptor) noexcept {
    if(const auto watch=observer.load(std::memory_order_acquire))watch(matrix,factory,descriptor);
}

} // namespace crew::cannonfx

namespace crew::gpufx {
// Plugin aircraft and ship guns use DemoIndirectFire directly. The event takes
// copies of the supplied vectors; source is only an opaque identifier for smoke LOD.
void DirectCannon(const void* source,const float* from,const float* to,float size,bool rapid) noexcept;
} // namespace crew::gpufx
