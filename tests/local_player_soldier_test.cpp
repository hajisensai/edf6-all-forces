// soldier_identity.h LocalPlayerSoldier: one of this machine's player soldiers by what it is (player flag, its pad object,
// not another machine's copy), offline split screen's second pad too; no camera (PlayerHuman) asked. No game.
#include "../src/soldier_identity.h"
#include "edf/layout.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace crew {
bool IsSoldierClass(const void* o) noexcept {return Readable(o,8) && edf::At<unsigned>(o,0)==0x534F4C44;}
}
namespace {
int checks=0;
void Check(bool ok,const char* why){++checks;if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}}
unsigned char pads[2][16]{};
unsigned char soldiers[2][0x1EE0]{};
void Player(unsigned i) {
    std::memset(soldiers[i],0,sizeof soldiers[i]);
    edf::Put<unsigned>(soldiers[i],0,0x534F4C44);soldiers[i][edf::kHumanPlayer]=1;
    edf::Put<void*>(soldiers[i],edf::kHumanPad,pads[i]);edf::Put<int>(soldiers[i],0x338,static_cast<int>(i));
}
}
int main() {
    using crew::LocalPlayerSoldier;
    Player(0);Player(1);
    Check(LocalPlayerSoldier(soldiers[0]),"offline pad 0: this machine's player");
    Check(LocalPlayerSoldier(soldiers[1]),"offline split screen pad 1: this machine's player too (not only the camera's)");
    soldiers[1][edf::kRiderNet+edf::kNetFlags]|=1;
    Check(!LocalPlayerSoldier(soldiers[1]),"online: another machine's player copied here (its remote bit) is not this one's");
    Player(1);soldiers[1][edf::kHumanPlayer]=0;
    Check(!LocalPlayerSoldier(soldiers[1]),"an NPC soldier (no player flag) is not a player");
    Player(1);edf::Put<void*>(soldiers[1],edf::kHumanPad,nullptr);
    Check(!LocalPlayerSoldier(soldiers[1]),"a player soldier with no pad object here is not this machine's");
    Player(1);edf::Put<unsigned>(soldiers[1],0,0);
    Check(!LocalPlayerSoldier(soldiers[1]),"not a soldier");
    Check(!LocalPlayerSoldier(nullptr),"null");
    std::printf("local_player_soldier_test: %d checks passed\n",checks);
}
