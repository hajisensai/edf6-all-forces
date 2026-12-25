#pragma once
// Which bullet classes a plugin-made bullet (FireMade, no model) must take off the per-frame model list
// (docs/re/plugin-bullet-model-re.md). Pure: no game, no Windows.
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
#include <cstring>
#include <new>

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

// What FireMade does with a bullet of life `life` (frames) and a model it may carry (`hasModel`), before it knows the
// class: give the InitParam the model (a bullet living longer than one frame: its slot 3 poses it every frame and its
// per-frame effects need it), or put nothing there (a 1-frame bullet, as Blast makes: nothing of slot 3 is seen).
// Whether the bullet then leaves the list is MustLeaveModelList's, by the model the object really holds.
constexpr bool GivesModel(std::int32_t life,bool hasModel) noexcept { return hasModel && life>1; }

struct ModelOwner { std::int32_t strong,weak; void* pose; };
struct ModelRef { ModelOwner* owner; void* pose; };
static_assert(sizeof(ModelRef)==16 && sizeof(ModelOwner)==16,"EDF projectile reference layout");
// The InitParam takes the initial strong and weak counts. Once the pair is in the InitParam, its destructor
// owns cleanup even when binding the mesh fails. Until then neither allocation belongs to the engine.
template<class Alloc,class Free,class Construct,class Bind>
bool MakePose(unsigned char* slot,Alloc alloc,Free free,Construct construct,Bind bind) {
    constexpr std::size_t size=0xC0;
    void* pose=nullptr;
    ModelOwner* block=nullptr;
    try {
        pose=alloc(size);
        if(!pose)return false;
        block=static_cast<ModelOwner*>(alloc(sizeof(ModelOwner)));
    } catch(const std::bad_alloc&) {}
    if(!block) {
        if(pose)free(pose,size);
        return false;
    }
    std::memset(pose,0,size);
    construct(pose);
    new(block) ModelOwner{1,1,pose};
    const ModelRef pair{block,pose};
    std::memcpy(slot,&pair,sizeof pair);
    try { bind(pose); }
    catch(const std::bad_alloc&) {return false;}
    return true;
}
// A poser-class bullet that leaves the list although it lives longer than one frame: its slot 3 (pose and per-frame
// effects) is lost for want of a model; the log says so once.
constexpr bool LosesSlot3(std::int32_t life,std::uint32_t slot3,std::uintptr_t model) noexcept {
    return life>1 && MustLeaveModelList(slot3,model);
}
// A reference block's counts as the InitParam copy takes them (the poser's constructor 0x265906 does the same: the count at
// +4, then the one at +0, each only while it is not zero, by compare-exchange). `Counts` is both, as plain integers.
struct Counts { std::int32_t at0; std::int32_t at4; };
constexpr bool Retain(Counts& c) noexcept {
    if(c.at4==0)return false;
    if(c.at0==0)return false;
    ++c.at4;++c.at0;
    return true;
}

}  // namespace crew::edf41bullet
