// Renderer fixtures have no game world or live worm.
#include "mech_worm.h"
namespace crew::worm {
bool Active() noexcept { return false; }
void Snapshot(Frame& frame) noexcept { frame.count=0; }
void Drawn() noexcept {}
}
