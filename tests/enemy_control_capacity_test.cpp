#include "../src/enemy_control_capacity.h"
#include <cstdio>
#include <cstdlib>
namespace {
unsigned checks=0;void Check(bool value){++checks;if(!value)std::exit(1);}
std::uint32_t EDF6COOP_CALL Send(std::uint64_t,const EDF6CoopPeer*,std::uint32_t,const void*,std::uint32_t,std::uint32_t,std::uint32_t){return 1;}
std::uint32_t EDF6COOP_CALL State(std::uint64_t,const EDF6CoopPeer*,std::uint32_t,const void*,std::uint32_t){return 1;}
std::uint32_t EDF6COOP_CALL Poll(std::uint64_t,EDF6CoopExtensionMessage*,std::uint32_t,void*,std::uint32_t,std::uint32_t* n){*n=0;return 1;}
}
int main(){
    EDF6CoopExtensionApi api{};api.size=sizeof(api);api.version=EDF6COOP_EXTENSION_VERSION;api.send=&Send;api.sendState=&State;api.poll=&Poll;
    Check(crew::ValidEnemyControlApi(api));
    for(unsigned bad=0;bad<5;++bad){auto next=api;switch(bad){case 0:--next.size;break;case 1:next.version=2;break;case 2:next.send=nullptr;break;case 3:next.sendState=nullptr;break;default:next.poll=nullptr;break;}Check(!crew::ValidEnemyControlApi(next));}
    EDF6CoopExtensionApi old{};Check(!crew::ValidEnemyControlApi(old));
    std::printf("enemy_control_capacity: %u checks passed (extension ABI 3 required for enemy control)\n",checks);return 0;
}
