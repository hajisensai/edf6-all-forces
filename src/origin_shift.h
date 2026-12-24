// The room's origin moved: what this DLL keeps is moved with it (common/edf/origin_shift.h).
#pragma once
#include "edf/origin_shift.h"

namespace crew {
using edf::OriginShiftFn;
using edf::OriginShiftHook;
using edf::AddOffset;
using edf::TellOriginShifted;
}  // namespace crew
