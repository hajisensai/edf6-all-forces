// Two same-thread calls of the game's recording routine. All other entry
// paths (including a nested recording on this thread) retain both phases.
#pragma once
#include "render_record.h"

namespace crew::picture {
bool PrepareRecording(renderrecord::Draw& front,renderrecord::Draw& back) noexcept;
// A foreign patch after installation must not turn either half into a second whole recording.
bool BoundariesValid() noexcept;
}
