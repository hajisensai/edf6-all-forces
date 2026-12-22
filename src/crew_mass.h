// A soldier's weight, one figure for everything: the collision mass its body has in the physics, the kit included, and
// the kilograms read off it (soldier_mass.cpp writes the one and reads the other; docs/stores-re.md §12). The user:
// 「原版碰撞质量 也要加上武器之类的重量。可以重写原版逻辑」.
//
//   effective mass  m' = m0 + kit kg / c        (m0: the SGO's human_character_control_mass, as the game made the body)
//   kilograms       kg = c x m'                 (= the person c x m0, plus the kit)
//
// The game's masses are per class and orders of magnitude apart (how hard the body is to shove), so c is the class's: it
// is set by what the person with all that is worn, but no weapon, weighs. A class is known by m0 itself: the body is made
// and the weapons are loaded inside the soldier's constructor, before the object has its class's vtable. Ranger and Air
// Raider share a mass and so a row; so do the plugin's classes (made on the Ranger's constructor and SGO data).
// Pure (soldier_mass.cpp, tests/soldier_mass_test.cpp).
#pragma once
#include <cmath>

namespace crew::crewmass {
struct Row {
    const char* name;
    float stock;        // the game's own mass of the class (Root.cpk OBJECT/*.SGO, all 126 human files)
    float below;        // m0 under this is this row's (a mod's own value goes to the nearest class by order of magnitude)
    float bodyKg;       // the person and what is worn, at `stock`
    constexpr float C() const noexcept { return bodyKg/stock; }
};
constexpr Row kRows[]={
    // no value in the SGO: the constructor's own 100 (EDF.dll+0x56AD8F). A civilian carries nothing.
    {"civilian",100.0f,400.0f,75.0f},
    // light build, no body armour, and the flight unit (it holds the plasma core)
    {"Wing Diver",1000.0f,3000.0f,70.0f},
    // 70 kg and helmet, clothes, body armour (~10 kg)
    {"Ranger / Air Raider / Vehicler / Rune Blade",5000.0f,50000.0f,80.0f},
    // the person and the powered exoskeleton (~175 kg)
    {"Fencer",500000.0f,1.0e7f,250.0f},
    // AISECURITYGUARD: a Ranger the game made immovable (1e8), in heavier armour
    {"security guard",1.0e8f,INFINITY,100.0f},
};
constexpr const Row& RowOf(float stock) noexcept {
    for(const Row& r:kRows)if(stock<r.below)return r;
    return kRows[sizeof(kRows)/sizeof(*kRows)-1];
}

// A weapon weighs what its model is made of. Real arms are hollow: a tube, a receiver, a shield are walls round nothing, so
// the matter in one goes with its surface, not with the room it takes up (by the room a rocket tube, a shield or a hammer
// comes out as if cast in one piece: 40 .. 550 kg beside a 4 kg rifle). The surface is the sum of its parts' boxes, the
// boxes the game itself keeps for a model's bones: one box round the whole gun would count the air beside a grip or a bow.
//
// One wall for every weapon of the game: kKgPerSquareMetre is its thickness times its density, set by the PA-11, an assault
// rifle of 4 kg whose parts' boxes have 0.698 m^2 (0.73 mm of steel). No class, no weapon and none of a weapon's numbers
// (damage, magazine, stars) has a say. docs/stores-re.md §12 has the figures of the game's weapons.
constexpr float kKgPerSquareMetre=5.73f;
// The surface of a part's box, m^2; `half`: its half sizes, m.
inline float BoxSurface(const float* half) noexcept {
    return 8.0f*(half[0]*half[1]+half[1]*half[2]+half[2]*half[0]);
}
// `pieces` of a thing of `surface` m^2 carried: 1 of a gun, as many as there are to throw of a grenade.
inline float KitKg(float surface,int pieces) noexcept { return kKgPerSquareMetre*surface*static_cast<float>(pieces); }
inline float EffectiveMass(float stock,float kitKg) noexcept { return stock+kitKg/RowOf(stock).C(); }
inline float Kilograms(float stock,float effective) noexcept { return RowOf(stock).C()*effective; }
}  // namespace crew::crewmass
