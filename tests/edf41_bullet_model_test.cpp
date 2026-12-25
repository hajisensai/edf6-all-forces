// Which plugin-made (model-less) bullets leave the per-frame model list (src/edf41_bullet_model_logic.h,
// docs/re/plugin-bullet-model-re.md). No game needed.
#include "../src/edf41_bullet_model_logic.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
int checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok) { std::fprintf(stderr,"FAIL: %s\n",what); std::exit(1); }
}
using namespace crew::edf41bullet;
}  // namespace

int main() {
    // GrenadeBullet01 (Blast / QuietBlast): the crash dumps' class, model at +0x1170
    const ModelPoser* g=PoserOf(0x2648F0);
    Check(g && g->modelAt==0x1170 && std::strcmp(g->name,"GrenadeBullet01")==0,"GrenadeBullet01's slot 3 poses +0x1170");
    Check(MustLeaveModelList(0x2648F0,0),"a model-less grenade leaves the model list");
    Check(!MustLeaveModelList(0x2648F0,0x1000),"a grenade with a model stays on it");
    // every poser: a plugin bullet (no model) leaves, one with a model stays
    for(const ModelPoser& p:kModelPosers) {
        Check(PoserOf(p.slot3)==&p,"each poser found by its slot 3");
        Check(MustLeaveModelList(p.slot3,0),"each model-less poser leaves the list");
        Check(!MustLeaveModelList(p.slot3,0x10),"each poser with a model stays");
        Check(p.modelAt>=0xF00 && p.modelAt<0x1500,"each model field lies past the bullet core");
    }
    for(std::size_t i=0;i<sizeof(kModelPosers)/sizeof(kModelPosers[0]);++i)
        for(std::size_t j=i+1;j<sizeof(kModelPosers)/sizeof(kModelPosers[0]);++j)
            Check(kModelPosers[i].slot3!=kModelPosers[j].slot3,"slot 3 entries are unique");
    // the classes the plugin fires that touch no model in slot 3 stay on the list: their lights / trails keep running
    constexpr std::uint32_t kKeep[]={0x254D10 /*LaserBullet02*/,0x287DD0 /*RocketBullet01[_LowLight]*/,0x24D430 /*BeamBullet01*/,
                                     0x25ACF0 /*LightningBullet01*/,0x25CC10 /*PlasmaBullet01*/,0x262080 /*FlameBullet02*/,
                                     0x26A810 /*MissileBullet01: checks its model*/};
    for(std::uint32_t s:kKeep) {
        Check(PoserOf(s)==nullptr,"a class that poses no model is not a poser");
        Check(!MustLeaveModelList(s,0),"a model-less bullet of such a class stays on the list");
    }
    // a bullet living more than one frame gets the model it carries; a 1-frame one (Blast) none; no model: nothing to give
    Check(GivesModel(60,true) && GivesModel(2,true),"a multi-frame bullet with a model is given it");
    Check(!GivesModel(1,true) && !GivesModel(0,true),"a 1-frame bullet is given none");
    Check(!GivesModel(60,false),"no model carried: none given");
    // with the model in place, slot 3 runs on the list (its class stays), whatever its life; only a model-less poser leaves
    for(const ModelPoser& p:kModelPosers) {
        Check(!MustLeaveModelList(p.slot3,0x2000),"a multi-frame poser with its model stays on the list: slot 3 runs");
        Check(LosesSlot3(60,p.slot3,0),"a multi-frame poser with no model loses slot 3 (logged)");
        Check(!LosesSlot3(1,p.slot3,0) && !LosesSlot3(60,p.slot3,0x2000),"a 1-frame blast or a modelled bullet loses nothing");
    }
    Check(!LosesSlot3(60,0x254D10,0),"a class that poses nothing loses nothing");
    // the InitParam's reference on the model block: both counts, only while neither is zero
    Counts c{1,2};
    Check(Retain(c) && c.at0==2 && c.at4==3,"retain takes both counts");
    Counts dead{0,2},weak{1,0};
    Check(!Retain(dead) && dead.at0==0 && dead.at4==2,"a dead block is not retained, untouched");
    Check(!Retain(weak) && weak.at0==1 && weak.at4==0,"a block with no weak count is not retained");
    // Two simultaneous projectiles using one resource receive separate mutable poses and reference blocks.
    int created=0,freed=0;
    auto alloc=[&](std::size_t size) {++created;return ::operator new(size);};
    auto release=[&](void* p,std::size_t) {++freed;::operator delete(p);};
    const int asset=42;
    auto ctor=[](void* pose){Check(*static_cast<unsigned char*>(pose)==0,"new pose is zeroed before construction");};
    auto bind=[&](void* pose){*static_cast<const int**>(pose)=&asset;};
    auto prepare=[&](ModelRef& ref){return MakePose(reinterpret_cast<unsigned char*>(&ref),alloc,release,ctor,bind);};
    ModelRef first{},second{};
    Check(prepare(first) && prepare(second),"both pose requests succeed");
    Check(first.owner!=second.owner && first.pose!=second.pose && first.owner->pose==first.pose &&
          second.owner->pose==second.pose,"each shot owns its pose");
    Check(first.owner->strong==1 && first.owner->weak==1 && *static_cast<const int**>(first.pose)==&asset,
          "the initial owner is the InitParam, bound to the shared resource");
    auto drop=[&](ModelRef& ref){release(ref.pose,0xC0);release(ref.owner,sizeof(ModelOwner));ref={};};
    drop(first);drop(second);
    ModelRef failed{};
    auto failControl=[&](std::size_t size)->void* {if(size==sizeof(ModelOwner))throw std::bad_alloc();return alloc(size);};
    Check(!MakePose(reinterpret_cast<unsigned char*>(&failed),failControl,release,ctor,bind) && !failed.owner &&
          created==freed,"failed control allocation frees the unconstructed pose");
    Check(!MakePose(reinterpret_cast<unsigned char*>(&failed),alloc,release,ctor,[](void*){throw std::bad_alloc();}) &&
          failed.owner && failed.owner->pose==failed.pose,"bind failure leaves the pair owned by the InitParam");
    drop(failed);
    Check(created==freed,"all fixture allocations released");
    std::printf("edf41_bullet_model_test: %d checks passed\n",checks);
    return 0;
}
