// NANWATCH (Debug=1): the first time an enemy / friend / player-team object's place or body speed stops being a finite number.
// Player crash #148 (a 4.1 GiantSpider whose body went NaN, kept "alive", then the laser aim's ray walked its NaN body in the
// stock hknpCompoundShape traversal EDF+0xDC9B90): nothing says who wrote the NaN, so this finds the step and the state it
// first showed in. It changes nothing (no filtering of NaN anywhere): it reads, once per scene step that has come since the
// last pass, the team manager's sets of teams 0, 1 and 2 (perf_census.cpp's walk) and writes `NANWATCH first` lines.
// Rules (nan_watch_logic.h): a channel reports once per object; a speed that goes bad before the place shows as its own line.
#pragma once

namespace crew::nanwatch {
// Once a frame on the game thread (crew.cpp SharedFrameTick, after PerfTick): a pass when the scene step moved and Debug=1.
void Tick() noexcept;
// NANWRITE (Debug=1, module table kFeatures): every rel32 call / tail jump of EDF.dll to the body place write 0x11B1A00
// (14 sites) goes through a check that logs the site, the thread, the stack (EDF RVAs) and, for the Cling controller's
// own sites (0x6DA000..0x6DC000, argument = controller +0x20), the controller's fields, the first times a non-finite place
// is written. #148: the dump shows a place-only write (the body's orientation and the motion's speed finite, its centre a
// double NaN), so the writer is one of these callers; NANWATCH only sees the step after. It changes nothing: the stock
// write runs with the same argument.
bool InstallNanWriter() noexcept;
}  // namespace crew::nanwatch
