// The weight of a soldier (soldier_mass.cpp; the formulas crew_mass.h, docs/re/stores-re.md §12).
#pragma once
namespace crew {
// Kilograms of the human (HumanBase) `human`, its weapons included: its body's mass in the physics world, converted. The
// only weight of a soldier the plugin uses (what a vehicle carries, the gravity operations, a blast's push, a ram). 0 when it
// has no body to read.
float SoldierKg(const unsigned char* human) noexcept;
// Takes over the mass the game gives a soldier's body: with the weapons it carries, from its creation on. False (logged,
// nothing patched): the masses stay the game's.
bool InstallSoldierMass() noexcept;
}  // namespace crew
