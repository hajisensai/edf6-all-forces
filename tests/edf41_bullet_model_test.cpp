// Which plugin-made (model-less) bullets leave the per-frame model list (src/edf41_bullet_model_logic.h,
// docs/plugin-bullet-model-re.md). No game needed.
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
    std::printf("edf41_bullet_model_test: %d checks passed\n",checks);
    return 0;
}
