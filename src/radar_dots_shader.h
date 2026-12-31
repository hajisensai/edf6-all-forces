// The shaders of the radar's instanced dots (radar_dots.h Instance is their input).
#pragma once
#include "embedded_dxbc.h"

namespace crew::radar {
bool Shaders(dxbc::Code& vertex,dxbc::Code& pixel) noexcept;
}  // namespace crew::radar
