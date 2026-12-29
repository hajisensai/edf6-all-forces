// Voxel buildings: the shapes of voxel_havok.cpp's Port, made with EDF.dll's own functions (tests/voxel_shape_native_test.cpp
// makes them of the game's file, without the game).
#pragma once
#include "voxel_collision.h"
#include <Windows.h>
#include <vector>

namespace crew::voxel::havok {

// Every function called here is what was read; one that is not: its line in the log.
bool ShapesMatch() noexcept;
void AddRef(void* shape) noexcept;
void Release(void* shape) noexcept;             // of none: nothing

// Any thread with a memory router of Havok's.
class Shapes {
public:
    // Port::MakeShape. `refused`: what was no number.
    void* Make(const std::vector<Block>& blocks,const char** refused) noexcept;
private:
    // A plate's own shape, its first corner at 0 0 0: one for all of them that a building stands.
    struct Kept { std::weak_ptr<const Forms> of;std::vector<void*> moulds; };
    void* MouldOf(const Block& block) noexcept;
    std::vector<Kept> kept_;
    SRWLOCK lock_=SRWLOCK_INIT;                 // of kept_: two workers may make shapes of one building
};

}  // namespace crew::voxel::havok
