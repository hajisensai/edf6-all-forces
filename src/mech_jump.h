// mech_jump.cpp: the walking mechs' jump (the Begaruta family: 504, Begaruta, 612 Nix, Proteus, and the X-Morph walkers
// built on them), docs/re/mech-jump-re.md; pure part mech_jump_logic.h.
#pragma once
#include <Windows.h>

namespace crew {
// At load: the stock press (seat 0's A|B|L3, 0x6472C0) patched out and the body input history's shift (controller
// slot 1, 0x63C4C0) chained, so the press is the plugin's (the player's combat action / MechJumpButton, an NPC driver's
// decision, another machine's press replayed); the online kind registered. False: the mechs jump as stock.
bool InstallMechJump() noexcept;
void ResetMechJump() noexcept;                    // a new mission
// npcpost.cpp NpcPostInput, after it wrote an NPC driver's walk for a mech this frame (the authority's only): `goal`
// where it walks now (a route waypoint or its post), `throttle` the forward stick it wrote. Jumps a drop or an obstacle
// (mech_jump_logic.h NpcStep).
void MechJumpNpcDrive(unsigned char* vehicle,const float* goal,float throttle) noexcept;
// After the stock input (module_table.h kAfterStockInput): the press made this frame sent to the other machines, and the
// class's NetworkObject chained so its copies hear the others' presses.
void MechJumpFrame(unsigned char* vehicle) noexcept;
}  // namespace crew
