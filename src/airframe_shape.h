// Optional cover for the 506 flight body only. The caller still owns
// selection of a tagged plugin airframe and the stock helicopter path.
#pragma once

namespace crew::airframe {
bool Install() noexcept;
// Returns a retained compound. Null leaves the original shape in charge.
void* CoarseFor(void* fine) noexcept;
// Preload starts a fresh registry even after an interrupted scene.
void Reset() noexcept;
// Release native references and storage before the group's ragdolls go away.
void SceneOver() noexcept;
}
