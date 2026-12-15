// Cling ground hits (module table kFeatures; rules and addresses in cling_hit_logic.h): the insects' / Berserkers' Cling
// controller takes a Havok hit with a non-finite point or normal as no hit. #148: such a hit made 0x6DB200 write a NaN
// body place (0x6DB51C), the NaN insect stayed alive, the audio thread spun on its NaN pan angle holding the sound lock
// and a laser aim ray later walked its NaN body (EDF+0xDC9B90). The collector's add-hit (vtable 0x17E74C8 slot 4) is
// wrapped: a usable hit goes on to the stock add-hit, an unusable one is dropped and logged (the first few).
#pragma once

namespace crew::clinghit {
bool InstallClingHitGuard() noexcept;
}  // namespace crew::clinghit
