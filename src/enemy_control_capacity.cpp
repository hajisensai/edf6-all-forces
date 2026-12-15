#include "enemy_control_capacity.h"
#include <Windows.h>
namespace crew {
bool EnemyControlLocalCapacityReady() noexcept {
    const auto module=GetModuleHandleW(L"EDF6Coop.dll");if(!module)return false;
    const auto get=reinterpret_cast<EDF6CoopGetExtensionApiFn>(GetProcAddress(module,"EDF6CoopGetExtensionApi"));
    if(!get)return false;EDF6CoopExtensionApi api{};
    __try {return get(EDF6COOP_EXTENSION_VERSION,sizeof(api),&api)!=0 && ValidEnemyControlApi(api);}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
}
