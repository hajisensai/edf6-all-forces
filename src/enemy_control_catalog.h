// Names and commands for the admitted native enemy controller, derived from the
// live class/equipment. Command entries use the same native action lifecycle as
// the object's original ai_script; they never play a naked CAS state.
#pragma once
#include "enemy_control_native.h"
namespace crew::enemy_control { struct Ability; }
namespace crew::enemy_native {
// Total count; at most capacity entries are copied. nullptr queries only count.
unsigned Abilities(const NativeLease&,NativeAbility* out,unsigned capacity) noexcept;
// The ability's name as a msgid (never its translation: the language may change while the catalogue lives; the ids hash
// it, the same in every language), into `out`. A name built from a number (a gun, a weapon) gives its printf format
// and the numbers to fill it with (the count returned, up to 2); shown through enemy_control.cpp LocalizeAbilityName.
unsigned AbilityText(const NativeAbility&,wchar_t* out,std::size_t size,unsigned (&numbers)[2]) noexcept;
// Called once on an admitted, deduplicated press by the owner runtime. Pad
// entries belong to RunInput; this executes only catalogue command entries.
bool ReadAbilityState(const NativeLease&,const NativeAbility&,enemy_control::Ability*) noexcept;
// ReadAbilityState for count entries in order (abilities[i].channel indexes native),
// stopping at the first failure; one refresh shares a single Deiroi battery walk.
bool ReadAbilityStates(const NativeLease&,const NativeAbility* native,enemy_control::Ability* abilities,unsigned count) noexcept;
bool ExecuteAbility(const NativeLease&,const NativeAbility&,std::uint64_t sequence,std::uint64_t seed) noexcept;
}
