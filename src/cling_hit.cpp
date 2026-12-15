// Cling ground hits: a Havok hit with a non-finite point or normal is no hit for the Cling controller (cling_hit.h,
// cling_hit_logic.h). The add-hit runs inside Update's query on whichever thread steps the insect; it keeps no state
// but the report quota.
#include "cling_hit.h"
#include "cling_hit_logic.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "edf/patch.h"
#include <Windows.h>
#include <cstdint>
#include <cstring>

namespace crew::clinghit {
namespace {
using AddHit=void(*)(void* collector,const void* hit);
AddHit stockAddHit=nullptr;
SRWLOCK reportLock=SRWLOCK_INIT;
unsigned reports=0;

void Report(const void* collector,const float* hit) noexcept {
    AcquireSRWLockExclusive(&reportLock);
    const bool take=TakeReport(reports);
    ReleaseSRWLockExclusive(&reportLock);
    if(!take)return;
    std::uint32_t body=0;
    std::memcpy(&body,reinterpret_cast<const unsigned char*>(hit)+kHitBody,sizeof body);
    // collector+0xA0: the Cling controller that asked (0x6DB3B6), +0x10 its body wrapper.
    void* ctrl=nullptr;
    std::memcpy(&ctrl,reinterpret_cast<const unsigned char*>(collector)+0xA0,sizeof ctrl);
    Log("CLING hit dropped (not finite) ctrl=%p thread=%lu point=(%g,%g,%g) normal=(%g,%g,%g,%g) fraction=%g hitBody=%#x",
        ctrl,GetCurrentThreadId(),hit[0],hit[1],hit[2],hit[4],hit[5],hit[6],hit[7],hit[kHitFraction/4],body);
}

void ClingAddHit(void* collector,const void* hit) noexcept {
    const auto* const f=static_cast<const float*>(hit);
    if(!HitUsable(f)) {
        Report(collector,f);
        return;
    }
    stockAddHit(collector,hit);
}
}  // namespace

bool InstallClingHitGuard() noexcept {
    auto** const slot=reinterpret_cast<void**>(image+kAddHitSlot);
    stockAddHit=reinterpret_cast<AddHit>(image+kAddHit);
    if(!edf::PatchVtableSlot(slot,image+kAddHit,reinterpret_cast<void*>(&ClingAddHit))) {
        Log("CLING hit guard not installed: FitTargetCollector slot 4 (EDF+0x%X) no longer holds EDF+0x%X",kAddHitSlot,kAddHit);
        return false;
    }
    Log("CLING hit guard on: the Cling controller's ground query drops hits with a non-finite point or normal");
    return true;
}
}  // namespace crew::clinghit
