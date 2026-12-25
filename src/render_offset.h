// A vehicle drawn moved from where the game has it (support_arrival.cpp: the drill transport boring out of / into the
// ground while its body stands still at its place). Implemented in firstperson.cpp, on the AnimationModel draw it already
// chains (slot 1 0x6BF9F0: every pass, the shadow's too) and the translucent draw (slot 2 0x6C2C10, chained when a model
// is first moved): before the draw each of the model's skeleton instances' draw poses ([inst+0x30], one 4x4 a bone, row
// vectors) is multiplied by the world move; after it each bone still holding what the draw wrote gets its own value back
// (a copy, not the inverse: the vehicle's update rewrites that array every step, docs/re/fp-render-re.md §2). The physics,
// the hit boxes and the AI see the body where it is.
// A row is the vehicle by identity (its address and control block, as an ObjRef): a draw of another object at the same
// address (a pooled allocation) or of the vehicle once removed (+0x18 bit 2, the native delete on a guest too) is not moved.
#pragma once

namespace crew::renderoffset {
// Game thread. `vehicle`'s model (+0xE40, an AnimationModel) drawn moved by `move` (row-vector 4x4, p' = p x move, a
// rigid move) from now on, until Clear. False: the draw hook is not in (logged by the caller) or the table is full.
bool Set(const void* vehicle,const float* move) noexcept;
void Clear(const void* vehicle) noexcept;
void ClearAll() noexcept;   // a mission's end
}  // namespace crew::renderoffset
