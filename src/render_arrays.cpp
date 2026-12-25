// The map model renderer's three shared arrays (render_arrays_logic.h): every append of the game's goes through here first, so the game
// never finds one full and never frees one a draw may be walking (the crash EDF.dll+0x175EFA of 2026-12-24, docs/re/streamworld-objects-re.md).
#define NOMINMAX
#include "streamworld_props_logic.h"   // before windows.h: its far
#include "render_arrays.h"
#include "render_arrays_logic.h"
#include "frame_pacing.h"
#include "edf_layout.h"
#include "memory.h"
#include "plugin_log.h"
#include <windows.h>
#include <cstring>

namespace crew {
namespace {
namespace ra=renderarrays;
// The appends, each called with rcx = the renderer + 0x68: the groups (one a model part), the colour scales, the rotations.
constexpr unsigned kAddGroup=0x16FE00,kAddScale=0x1431C0,kAddTurn=0x1702A0;
constexpr unsigned kGroupCalls[2]={0x16F688,0x173366},kScaleCalls[3]={0x16F115,0x14256E,0x1426A8},kTurnCalls[1]={0x172DD4};
// 0x1729D0 has the scales' append inlined: it calls the growth itself (rcx = the renderer + 0x68, rdx the new room; the generic one of
// every 0x10-byte vector, so only this call), then reads the array's pointer and count again. The lock is held there.
constexpr unsigned kGrowVecs=0x143D50,kInlineScaleGrow=0x172E8B;
const unsigned char kInlineScaleGrowSig[]={0x48,0x8D,0x4E,0x68,0xE8,0xC0,0x0E,0xFD,0xFF,0x48,0x8B,0x86,0x80,0x00,0x00,0x00,0x48,0x8B,0x56,0x70};
const unsigned char kAddGroupSig[]={0x41,0x56,0x48,0x83,0xEC,0x60,0x4C,0x8B,0x49,0x60,0x4C,0x8B,0xF2,0x48,0x8B,0x51,0x50};
const unsigned char kAddScaleSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x4C,0x8B,0x41,0x08};
const unsigned char kAddTurnSig[]={0x41,0x56,0x41,0x57,0x48,0x83,0xEC,0x78,0x0F,0xB7,0x41,0x40};
// The game's allocation (throws) and the arrays' frees: over 0xFFF bytes 32-aligned, the block's own start in the 8 bytes before.
constexpr unsigned kNew=0x12D85B0,kFreeGroups=0x171820,kFreeVecs=0x1696D0;
const unsigned char kNewSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0xEB,0x0F};
const unsigned char kFreeGroupsSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0x48,0x8B,0x49,0x08,0x48,0x85,0xC9};
const unsigned char kFreeVecsSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0x48,0x8B,0x49,0x08,0x48,0x85,0xC9};
// Of the renderer, from rcx: its lock (0x16EE60 and 0x1729D0 hold it round their appends, 0x1422C0 does not) and the arrays.
constexpr std::size_t kFromLock=0x108-0x68,kFromScales=0,kFromTurns=0x88-0x68,kFromGroups=0xB0-0x68;

// The blocks taken out. Looked at when the next one comes (a renderer's all together are smaller than the block it uses) and at the scene's end.
using ra::Old;
SRWLOCK oldLock=SRWLOCK_INIT;
ra::OldBlocks& oldBlocks=*new ra::OldBlocks;   // never destroyed: a builder may outlive the module's statics

unsigned char* Make(std::size_t bytes) {
    const auto make=reinterpret_cast<void*(__fastcall*)(std::size_t)>(image+kNew);
    if(bytes<0x1000)return static_cast<unsigned char*>(make(bytes));
    auto* const start=static_cast<unsigned char*>(make(bytes+0x27));
    auto* const data=reinterpret_cast<unsigned char*>((reinterpret_cast<std::uintptr_t>(start)+0x27)&~std::uintptr_t{0x1F});
    std::memcpy(data-8,&start,sizeof start);
    return data;
}
void Free(const Old& o) noexcept {
    ra::Array a{nullptr,o.data,o.room,0};
    reinterpret_cast<void(__fastcall*)(ra::Array*)>(image+(o.stride==ra::kGroup ? kFreeGroups : kFreeVecs))(&a);
}
void Keep(unsigned char* data,std::uint64_t room,std::size_t stride) {
    std::uint64_t now=0;
    const bool counted=RenderFencesPassed(now);
    AcquireSRWLockExclusive(&oldLock);
    if(counted)oldBlocks.Release(now,swprops::RetireDue,Free);
    oldBlocks.Push(Old{data,room,now,stride});
    ReleaseSRWLockExclusive(&oldLock);
}
// The renderer's lock over the room made and the game's append.
class Locked {
public:
    explicit Locked(void* at) noexcept : lock_(reinterpret_cast<CRITICAL_SECTION*>(static_cast<unsigned char*>(at)+kFromLock)) { EnterCriticalSection(lock_); }
    ~Locked() { LeaveCriticalSection(lock_); }
    Locked(const Locked&)=delete;
    Locked& operator=(const Locked&)=delete;
private:
    CRITICAL_SECTION* lock_;
};
void Room(void* at,std::size_t offset,std::size_t stride,const char* what) {
    auto& a=*reinterpret_cast<ra::Array*>(static_cast<unsigned char*>(at)+offset);
    const std::uint64_t was=a.room;
    if(ra::MakeRoom(a,stride,&Make,[stride](unsigned char* data,std::uint64_t room) { Keep(data,room,stride); }) && was>=1000)
        Log("RENDERARRAY %s %llu -> %llu (the old block kept until its draw is over)",what,static_cast<unsigned long long>(was),
            static_cast<unsigned long long>(a.room));
}
std::uint64_t __fastcall AddGroup(void* at,void* part) {
    const Locked lock(at);
    Room(at,kFromGroups,ra::kGroup,"groups");
    return reinterpret_cast<std::uint64_t(__fastcall*)(void*,void*)>(image+kAddGroup)(at,part);
}
std::uint64_t __fastcall AddScale(void* at,const float* v) {
    const Locked lock(at);
    Room(at,kFromScales,ra::kVec,"scales");
    return reinterpret_cast<std::uint64_t(__fastcall*)(void*,const float*)>(image+kAddScale)(at,v);
}
std::uint64_t __fastcall AddTurn(void* at,const float* v,float within) {
    const Locked lock(at);
    Room(at,kFromTurns,ra::kVec,"turns");
    return reinterpret_cast<std::uint64_t(__fastcall*)(void*,const float*,float)>(image+kAddTurn)(at,v,within);
}
bool __fastcall GrowScales(void* at,std::uint64_t) {
    const Locked lock(at);
    Room(at,kFromScales,ra::kVec,"scales");
    return true;
}
}  // namespace

void RenderArraysSceneOver() noexcept {
    std::size_t freed=0,left=0;
    for(std::uint64_t k=0;;++k) {
        std::uint64_t now=0;
        const bool counted=RenderFencesPassed(now);
        AcquireSRWLockExclusive(&oldLock);
        if(counted)freed+=oldBlocks.Release(now,swprops::RetireDue,Free);
        left=oldBlocks.Size();
        ReleaseSRWLockExclusive(&oldLock);
        if(!left || k>=swprops::kRetireFences || !WaitRenderFence())break;   // the wait outside the lock: a draw's own thread takes none of it
    }
    if(freed || left)Log("RENDERARRAY scene over: %zu outgrown blocks freed, %zu kept",freed,left);
}

bool InstallRenderArrays() noexcept {
    struct Site { unsigned call,target; void* hook; };
    const Site sites[]={{kGroupCalls[0],kAddGroup,reinterpret_cast<void*>(&AddGroup)},{kGroupCalls[1],kAddGroup,reinterpret_cast<void*>(&AddGroup)},
                        {kScaleCalls[0],kAddScale,reinterpret_cast<void*>(&AddScale)},{kScaleCalls[1],kAddScale,reinterpret_cast<void*>(&AddScale)},
                        {kScaleCalls[2],kAddScale,reinterpret_cast<void*>(&AddScale)},{kTurnCalls[0],kAddTurn,reinterpret_cast<void*>(&AddTurn)},
                        {kInlineScaleGrow,kGrowVecs,reinterpret_cast<void*>(&GrowScales)}};
    if(!image || !Matches(kAddGroup,kAddGroupSig,sizeof kAddGroupSig) || !Matches(kAddScale,kAddScaleSig,sizeof kAddScaleSig) ||
       !Matches(kInlineScaleGrow-4,kInlineScaleGrowSig,sizeof kInlineScaleGrowSig) || !Matches(kAddTurn,kAddTurnSig,sizeof kAddTurnSig) || !Matches(kNew,kNewSig,sizeof kNewSig) ||
       !Matches(kFreeGroups,kFreeGroupsSig,sizeof kFreeGroupsSig) || !Matches(kFreeVecs,kFreeVecsSig,sizeof kFreeVecsSig)) {
        Log("HOOK render arrays NOT installed: unexpected EDF.dll code");
        return false;
    }
    for(const Site& s:sites) {
        bool changed=false;
        if(!RedirectCall(image+s.call,image+s.target,s.hook,changed)) {   // each of them stands alone: those in stay in
            Log("HOOK render arrays NOT installed: the call at %#x could not be redirected",s.call);
            return false;
        }
    }
    Log("HOOK render arrays=1 (the map models' groups, scales and turns grow under a draw)");
    return true;
}
}  // namespace crew
