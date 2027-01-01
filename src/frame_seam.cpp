#include "frame_seam.h"
#include "edf_layout.h"
#include "edf/memory.h"
#include "perf_probe.h"
#include "plugin_log.h"
#include <atomic>

namespace crew {
namespace {
// EDF.dll 0x678CCB46. The 0..3 simulation steps have all finished. The
// fence at 0x11A305A returns with the render thread drained. Its only
// successor before this call is the world argument load, even on a frame
// without a simulation step. Keep both existing call chains intact.
constexpr unsigned kAfterFence=0x11A3066,kSceneEnd=0x119FB40;
constexpr unsigned char kRendererArg[]={0x48,0x8D,0x0D,0x96,0x3F,0xF9,0x00,0xE8};
constexpr unsigned char kWorldArg[]={0x48,0x8B,0x0D,0x02,0xF9,0xF0,0x00};
FrameLanding landings[2]{};
std::atomic<bool> installed{false};
using Next=void(__fastcall*)(void*);
Next next=nullptr;

void __fastcall AfterFence(void* world) {
    for(auto fn:landings)if(fn)fn();
    next(world);
}
} // namespace

bool FrameSeamReady() noexcept {return installed.load(std::memory_order_acquire);}
bool AddFrameSeam(FrameLanding callback) noexcept {
    if(!callback || FrameSeamReady())return false;
    for(auto& slot:landings) {
        if(slot==callback)return true;
        if(!slot){slot=callback;return true;}
    }
    return false;
}
bool InstallFrameSeam() noexcept {
    if(FrameSeamReady())return true;
    if(!landings[0])return false;
    // voxel_render and scene_draw/measure can already own this call. Never
    // replace them with a direct jump to the game's cleanup routine.
    const bool ok=image && edf::Matches(image,0x11A3053,kRendererArg,sizeof kRendererArg) &&
        edf::Matches(image,0x11A305F,kWorldArg,sizeof kWorldArg) &&
        perfprobe::ChainCall(kAfterFence,kSceneEnd,reinterpret_cast<void*>(&AfterFence),reinterpret_cast<void**>(&next));
    installed.store(ok,std::memory_order_release);
    Log("HOOK frame seam=%d subscribers=%d",ok,landings[1]?2:1);
    return ok;
}
} // namespace crew
