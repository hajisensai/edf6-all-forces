#pragma once

namespace crew::mushroom {
// One animation release on one side of the cap. Positions and the cap's unit
// right vector are world-space XYZ. All four spores start on this game frame.
// Give replicated releases dealsDamage=false, so only the owner deals damage.
bool ThrowSporeFan(void* owner,const float* origin,const float* target,const float* right,bool left,
                   bool dealsDamage=true,const void* targetActor=nullptr) noexcept;
void TickSpores() noexcept;
void ResetSpores() noexcept;
}
