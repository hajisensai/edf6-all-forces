#include "step_ab.h"
#include "edf_layout.h"
#include "edf/memory.h"
#include "plugin_log.h"
#include <initializer_list>
#include <tuple>

namespace crew::stepab {
namespace {
constexpr unsigned kStepCall=0x1198FF9,kStepArg=0x1189BE0;      // the first call of each simulation step
constexpr unsigned kSleepCall=0xA0FC48,kSleep=0x9EAE60;        // hkTaskQueue's processing loop: no task left, wait for one
constexpr unsigned kSystem=0x20B2958,kUpdateCount=0x458;
using StepArgFn=void*(__fastcall*)(void*,float,unsigned,unsigned,unsigned);
using SleepFn=DWORD(__fastcall*)(void*);

void* __fastcall StepArg(void* out,float dt,unsigned remaining,unsigned total,unsigned step) {
    const auto* system=*reinterpret_cast<unsigned char* const*>(image+kSystem);
    Begin(step,system ? static_cast<unsigned>(*reinterpret_cast<const std::uint64_t*>(system+kUpdateCount)) : 0);
    return reinterpret_cast<StepArgFn>(image+kStepArg)(out,dt,remaining,total,step);
}
// Workers sleep here too: Blocked counts the game thread's only.
DWORD __fastcall Sleep(void* event) {
    const Blocked b;
    return reinterpret_cast<SleepFn>(image+kSleep)(event);
}
}

bool Install() noexcept {
    if(!Cfg().stepAb && !Cfg().livePerf) {
        Log("STEPAB off (ini StepAb=0)");
        return false;
    }
    // The sleep first: without it a step would look cheaper than it is, and nothing rotates without the step call.
    for(const auto& [site,target,hook]:{std::tuple{kSleepCall,kSleep,reinterpret_cast<void*>(&Sleep)},
                                        std::tuple{kStepCall,kStepArg,reinterpret_cast<void*>(&StepArg)}}) {
        bool changed=false;
        if(!edf::RedirectCall(image+site,image+target,hook,changed)) {
            Log("STEPAB REFUSED: 0x%X not the stock call, nothing is measured",site);
            return false;
        }
    }
    // Aircraft also use Slot5Work when object workers are disabled.
    Ready(Item::slot5,&Config::slot5Work);
    Log("STEPAB installed: whole steps from 0x%X",kStepCall);
    return true;
}
}
