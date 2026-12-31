#include "step_ab.h"
#include "idle_slot.h"
#include "edf_layout.h"
#include "edf/memory.h"
#include "plugin_log.h"

namespace crew::stepab {
namespace {
constexpr unsigned kStepCall=0x1198FF9,kStepArg=0x1189BE0;      // the first call of each simulation step
constexpr unsigned kSystem=0x20B2958,kUpdateCount=0x458;
using StepArgFn=void*(__fastcall*)(void*,float,unsigned,unsigned,unsigned);

void* __fastcall StepArg(void* out,float dt,unsigned remaining,unsigned total,unsigned step) {
    const auto* system=*reinterpret_cast<unsigned char* const*>(image+kSystem);
    Begin(step,system ? static_cast<unsigned>(*reinterpret_cast<const std::uint64_t*>(system+kUpdateCount)) : 0);
    return reinterpret_cast<StepArgFn>(image+kStepArg)(out,dt,remaining,total,step);
}
}

bool Install() noexcept {
    if(!idleslot::Installed()) {
        Log("STEPAB REFUSED: the physics sleep is not hooked, nothing is measured");
        return false;
    }
    if(!Cfg().stepAb && !Cfg().livePerf) {
        Log("STEPAB off (ini StepAb=0)");
        return false;
    }
    bool changed=false;
    if(!edf::RedirectCall(image+kStepCall,image+kStepArg,reinterpret_cast<void*>(&StepArg),changed)) {
        Log("STEPAB REFUSED: 0x%X not the stock call, nothing is measured",kStepCall);
        return false;
    }
    // Aircraft also use Slot5Work when object workers are disabled.
    Ready(Item::slot5,&Config::slot5Work);
    Log("STEPAB installed: whole steps from 0x%X",kStepCall);
    return true;
}
}
