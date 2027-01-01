// The render bench's view (bench_view.h). Game thread only.
#include "bench_view.h"
#include "bench_view_logic.h"
#include "camcorder.h"
#include "combined_arms.h"
#include "edf/layout.h"
#include "edf_layout.h"
#include "heli.h"
#include "layout.h"
#include "map.h"
#include "memory.h"
#include "netprobe.h"
#include "perf_hud.h"
#include "plugin_log.h"
#include "scene.h"
#include "sidecar.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cstring>

namespace crew {
namespace {
using namespace benchview;
// MissionMgr *(EDF+0x20B28A8), IsRunning 0x1F68B0: false once the mission has its result (docs/re/mission-cycle-re.md §2).
constexpr unsigned kMissionMgr=0x20B28A8,kIsRunning=0x1F68B0;
const unsigned char kIsRunningSig[]={0x48,0x8B,0x49,0x40,0x48,0x85,0xC9,0x75,0x03,0x32,0xC0,0xC3,0xE9};
constexpr ULONGLONG kBeatMs=1000;
// SpiderNet calls 0x4E8750 at 0x4E7D08. Its candidate check at 0x4E89E3 reads GameObject +0x380 bit 1.
// The ordinary grab message checks it too (0x54A774), but a nonzero message byte at +0x28 bypasses
// that check. HumanBase sets the bit at construction and can set it again on update (0x56AA20,
// 0x572EDA), so the fixed view clears it each step. See docs/re/object-flags-and-grab-re.md.
constexpr std::size_t kFlags=0x380;
constexpr std::uint32_t kSeizable=2;

struct Bench {
    Command cmd;
    float post[3]={};              // the ground he was put on
    ULONGLONG since=0,beat=0;
    float lowest=1.0f;             // the least share of his armour a step found, this beat
    float drift=0.0f;              // the farthest off the post, this beat
    unsigned pulls=0;
};
Bench bench;
std::atomic<bool> live{false};

bool Running() noexcept {
    if(!Readable(image+kMissionMgr,8) || std::memcmp(image+kIsRunning,kIsRunningSig,sizeof(kIsRunningSig))!=0)return false;
    void* const mgr=At<void*>(image,kMissionMgr);
    return mgr && reinterpret_cast<bool(__fastcall*)(void*)>(image+kIsRunning)(mgr);
}

bool Stand(unsigned char* human) noexcept {
    float at[3]={bench.cmd.stand[0],0.0f,bench.cmd.stand[1]};
    if(!MapGroundNear(at[0],at[2],bench.post[1],&at[1],true))return false;
    at[1]+=0.6f;
    return WarpHuman(human,at);
}

void Stop(const char* why) noexcept {
    if(!live.exchange(false))return;
    benchHeld=nullptr;
    if(unsigned char* const human=PlayerHuman();human && Readable(human,kFlags+4))
        Put<std::uint32_t>(human,kFlags,At<std::uint32_t>(human,kFlags)|kSeizable);
    CamcorderScriptOff();
    Log("BENCHVIEW off: %s",why);
}

bool Start(const Command& c) noexcept {
    if(!SteelTideActive() || InSession()) {
        Log("BENCHVIEW refused: only offline in Steel Tide, once deployed");
        return false;
    }
    unsigned char* const human=PlayerHuman();
    if(!human || human[kDead] || !HumanOnFoot(human)){Log("BENCHVIEW refused: no live player on foot");return false;}
    Bench next;
    next.cmd=c;
    if(!MapGroundNear(c.stand[0],c.stand[1],0.0f,&next.post[1],true)){Log("BENCHVIEW refused: no ground to stand on");return false;}
    next.post[0]=c.stand[0];next.post[2]=c.stand[1];
    float under=0.0f;
    if(!MapGroundNear(c.eye[0],c.eye[2],0.0f,&under) || c.eye[1]<under+20.0f) {
        Log("BENCHVIEW refused: the camera %.1f is not 20 m over the ground %.1f",c.eye[1],under);
        return false;
    }
    next.since=next.beat=GetTickCount64();
    bench=next;
    if(!Stand(human)){Log("BENCHVIEW refused: the player could not be placed");return false;}
    if(!CamcorderScript(c.eye,c.look)){Log("BENCHVIEW refused: the camera's line has no heading");return false;}
    benchHeld=human;
    live=true;
    Log("BENCHVIEW on stand=%.1f,%.1f,%.1f eye=%.1f,%.1f,%.1f look=%.1f,%.1f,%.1f over ground %.1f",bench.post[0],bench.post[1],
        bench.post[2],c.eye[0],c.eye[1],c.eye[2],c.look[0],c.look[1],c.look[2],c.eye[1]-under);
    return true;
}

void Tick() noexcept {
    unsigned char* const human=PlayerHuman();
    benchHeld=human;
    const bool alive=human && Readable(human,kHp+4) && !human[kDead] && At<float>(human,kHp)>0.0f;
    if(alive) {
        Put<std::uint32_t>(human,kFlags,At<std::uint32_t>(human,kFlags)&~kSeizable);
        const float most=At<float>(human,kHpMax);
        bench.lowest=(std::min)(bench.lowest,most>0.0f ? At<float>(human,kHp)/most : 0.0f);
        const float full=(std::max)(most,kHealth);
        Put<float>(human,kHpMax,full);
        Put<float>(human,kHp,full);
        const auto* const at=reinterpret_cast<const float*>(human+kPosition);
        bench.drift=(std::max)(bench.drift,Drift(at,bench.post));
        if(PutBack(at,bench.post) && Stand(human))++bench.pulls;
    }
    const ULONGLONG now=GetTickCount64();
    if(now-bench.beat<kBeatMs)return;
    bench.beat=now;
    float eye[3]={},look[3]={};
    const bool shown=MapShownView(eye,look);
    const float off=alive ? Drift(reinterpret_cast<const float*>(human+kPosition),bench.post) : -1.0f;
    Log("BENCHVIEW t=%.0f alive=%d hp=%.2f drift=%.1f pulls=%u off=%.1f shown=%d eyeoff=%.2f turn=%.2f running=%d enemies=%d",
        static_cast<double>(now-bench.since)/1000.0,alive ? 1 : 0,alive ? bench.lowest : 0.0f,bench.drift,bench.pulls,off,shown ? 1 : 0,
        shown ? Apart(eye,bench.cmd.eye) : -1.0f,shown ? Turn(eye,look,bench.cmd.eye,bench.cmd.look) : -1.0f,Running() ? 1 : 0,
        TeamObjectCount(1));
    bench.lowest=1.0f;bench.drift=0.0f;
}
}  // namespace

bool BenchView(const char* args) noexcept {
    Command c;
    if(!Parse(args,&c)){Log("BENCHVIEW refused: not a command: %s",args ? args : "");return false;}
    if(!c.on){Stop("asked");return true;}
    __try { return Start(c); } __except(EXCEPTION_EXECUTE_HANDLER){Log("BENCHVIEW refused: a fault starting it");return false;}
}
void BenchViewTick() noexcept {
    if(!live.load(std::memory_order_relaxed))return;
    __try { Tick(); } __except(EXCEPTION_EXECUTE_HANDLER){Stop("a fault in its frame");}
}
void ResetBenchView() noexcept { Stop("the mission is over"); }
}  // namespace crew

extern "C" __declspec(dllexport) bool __cdecl EDF6VehicleCrew_BenchViewV1(const char* args) { return crew::BenchView(args); }
