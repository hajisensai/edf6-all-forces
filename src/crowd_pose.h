#pragma once

namespace crew::crowdpose {
bool Install() noexcept;
// The object loop of this step is over: nothing it prepared may be used by a later update.
void EndWindow() noexcept;
}
