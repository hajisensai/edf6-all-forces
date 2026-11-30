#pragma once
// Which bullet classes a plugin-made bullet (FireMade, no model) must take off the per-frame model list
// (docs/plugin-bullet-model-re.md). Pure: no game, no Windows.
//
// A scene object with +0x1A bit 0 set sits on the scene manager's list +0x420, whose pass (0x11978D0) calls the object's
// vtable slot 3 every frame. Some bullet classes' slot 3 poses the bullet's model there (0x1100B90 writes [model+0xB0])
// without checking it: the model is the one InitParam +0x190 carries, and FireMade builds its own InitParam with none, so
// a plugin bullet of such a class crashes the frame the pass first sees it (C0000005 at 0x1100B90, writing 0xB0).
// The other classes the plugin fires (LaserBullet02, RocketBullet01[_LowLight], BeamBullet01, LightningBullet01,
// PlasmaBullet01, FlameBullet02) touch only their own members in slot 3 and the render lambda it queues, and
// MissileBullet01 checks its model first (0x269661): those stay on the list as the game puts them.
#include <cstddef>
#include <cstdint>

namespace crew::edf41bullet {

// A class whose slot 3 poses an unchecked model: its slot 3 (EDF.dll RVA, shared by subclasses that keep it) and where
// the object holds the model pointer (null for a plugin bullet).
struct ModelPoser {
    std::uint32_t slot3;
    std::size_t modelAt;
    const char* name;
};

inline constexpr ModelPoser kModelPosers[]={
    {0x2648F0,0x1170,"GrenadeBullet01"},       // also GrenadeBullet01_MapNoDamage; poses at 0x2649A9
    {0x264020,0x1170,"NapalmBullet01"},
    {0x26E260,0x1348,"MissileBullet02"},
    {0x2716A0,0x0F20,"Volcanicrock01"},
    {0x296020,0x1088,"BombBullet01"},
    {0x2A80D0,0x1410,"SmokeCandleBullet01"},
    {0x2ADB60,0x1440,"SupportUnitBullet01"},   // its 0x2ADC50 branch poses with no check
};

// The poser entry for a slot 3, or nullptr: the class's slot 3 does not touch a model.
constexpr const ModelPoser* PoserOf(std::uint32_t slot3) noexcept {
    for(const ModelPoser& p:kModelPosers)
        if(p.slot3==slot3)return &p;
    return nullptr;
}

// Whether a bullet whose slot 3 is `slot3` and whose model pointer (read at PoserOf(slot3)->modelAt) is `model` must
// leave the model list: its slot 3 would pose a model it does not have.
constexpr bool MustLeaveModelList(std::uint32_t slot3,std::uintptr_t model) noexcept {
    return PoserOf(slot3)!=nullptr && model==0;
}

}  // namespace crew::edf41bullet
