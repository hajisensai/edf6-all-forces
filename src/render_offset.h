// A model drawn moved from where the game has it (support_arrival.cpp: the drill transport boring out of / into the ground
// while its body stands still at its place). Implemented in firstperson.cpp, on the AnimationModel draw it already
// chains (slot 1 0x6BF9F0: every pass, the shadow's too) and the translucent draw (slot 2 0x6C2C10, chained when a model
// is first moved): before the draw each of the model's skeleton instances' draw poses ([inst+0x30], one 4x4 a bone, row
// vectors) is multiplied by the world move, after it by the move's inverse (docs/fp-render-re.md §1: the skinning palette is
// built from that array inside the draw). The physics, the hit boxes and the AI see the body where it is.
#pragma once

namespace crew::renderoffset {
// Game thread. `model` (an AnimationModel: a vehicle's +0xE40) drawn moved by `move` (row-vector 4x4, p' = p x move, a
// rigid move) from now on, until Clear. False: the draw hook is not in (logged by the caller) or the table is full.
bool Set(const void* model,const float* move) noexcept;
void Clear(const void* model) noexcept;
void ClearAll() noexcept;   // a mission's end
}  // namespace crew::renderoffset
