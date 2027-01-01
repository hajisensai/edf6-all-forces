// Voxel buildings: the game behind voxel_yard.h's seams (voxel_world.cpp), and what voxel_runtime.cpp asks of it. Game thread
// but where it says otherwise.
#pragma once
#include "voxel_yard.h"
#include <cstdint>

namespace crew::voxel {
Screen& GameScreen() noexcept;
World& GameWorld() noexcept;
Wire& GameWire() noexcept;
// voxel_fracture.mdb's map pack asked for with the mission's first building, let go with its scene (before its map packs are closed).
bool HasFracturePack() noexcept;
void AskFracture() noexcept;
void DropFracture() noexcept;
// Of the channel, beside the poses: the host's word whether its buildings break by voxels, a state message of its own.
void SaySwitch(const void* bytes,std::size_t size) noexcept;
void WorldMoved() noexcept;                     // the room's origin did: who is where is asked anew
void ForgetPeers() noexcept;                    // the slots the buildings' poses go by
}  // namespace crew::voxel
