#include "native_bone_update.h"
#if defined(EDF6VehicleCrew_EXPORTS)
#include "close_combat.h"
#endif
#include "native_bone_range.h"
#include "distant_pose.h"
#include "edf_layout.h"
#include "edf/memory.h"
#include "edf/patch.h"
#include <climits>
#include <immintrin.h>
#include <intrin.h>

namespace crew {
namespace {
using namespace native_bones;
constexpr unsigned kUpdateBranch=0x1100010,kBranchLoop=0x1100080,kBranchAdvance=0x11001B8;
constexpr unsigned kSites[]={0x110053B,0x1100BC8,0x1100BDA};
constexpr unsigned char kUpdateSig[]={0x48,0x83,0xEC,0x48,0x4C,0x8B,0x51,0x10,0x4C,0x8B,0xD9,
    0x48,0x63,0xC2,0x48,0x69,0xC8,0x10,0x01,0x00,0x00,0x4A,0x63,0x44,0x11,0x14};
constexpr unsigned char kLoopSig[]={0x80,0x7A,0x80,0x01,0x0F,0x85,0x2E,0x01,0x00,0x00,0x48,0x63,0x42,0x88};
constexpr unsigned char kAdvanceSig[]={0x49,0x81,0xC0,0x10,0x01,0x00,0x00,0x48,0x81,0xC2,0x10,0x01,0x00,0x00};
constexpr unsigned kRecords=0x10,kCount=0x20,kFirstChild=0x14,kAfterBranch=0x20;
using UpdateFn=void(__fastcall*)(unsigned char*,int);

bool AvxAvailable() noexcept {
    int registers[4]{};
    __cpuid(registers,0);
    if(registers[0]<1)return false;
    __cpuid(registers,1);
    constexpr int kAvxAndOsxsave=(1<<28)|(1<<27);
    return (registers[2]&kAvxAndOsxsave)==kAvxAndOsxsave && (_xgetbv(0)&6)==6;
}

bool TryUpdateBranch(unsigned char* skeleton,int root) noexcept {
    if(!skeleton || root<0)return false;
    const auto count=edf::At<std::uint64_t>(skeleton,kCount);
    auto* const records=edf::At<unsigned char*>(skeleton,kRecords);
    if(!records || count>INT_MAX || static_cast<unsigned>(root)>=count)return false;
    const auto* base=records+static_cast<std::ptrdiff_t>(root)*kStride;
    const int begin=edf::At<int>(base,kFirstChild);
    if(begin==-1)return true;
    const int stop=edf::At<int>(base,kAfterBranch);
    const int end=stop==-1 ? static_cast<int>(count) : stop;
    if(begin<0 || end<begin || static_cast<unsigned>(end)>count)return false;
    if(begin!=end)ApplyAvx(records,begin,end);
    return true;
}

void __fastcall UpdateBranch(unsigned char* skeleton,int root) noexcept {
    if(!TryUpdateBranch(skeleton,root))reinterpret_cast<UpdateFn>(image+kUpdateBranch)(skeleton,root);
}
}

namespace {
constexpr unsigned kPalette=0x11009A0,kDrawPalette=0x1104131,kUpload=0x113F860;
constexpr int kPaletteLimit=distant::kUploadBones;
using PaletteFn=void*(__fastcall*)(unsigned char*,void*,const unsigned char*,void*);
using UploadFn=void(__fastcall*)(unsigned char*,void*,const float*);

bool PaletteCode(unsigned rva,unsigned bytes,unsigned expected) noexcept {
    if(!edf::Readable(image+rva,bytes))return false;
    unsigned hash=2166136261u;
    for(unsigned i=0;i<bytes;++i)hash=(hash^image[rva+i])*16777619u;
    return hash==expected;
}

// Preserve the entire native scratch area for private and nested draws.
// Keep its 48 KiB stack probe off the cached path.
__declspec(noinline) void* DrawLive(unsigned char* skeleton,void* context,const unsigned char* records,
                                   const float* pose,int count) noexcept {
    alignas(16) float rows[kPaletteLimit*12];
    PaletteAvx(records,pose,rows,count);
    reinterpret_cast<UploadFn>(image+kUpload)(skeleton+0x48,context,rows);
    return nullptr;
}

// The caller discards RAX. The native upload is made on every pass.
void* __fastcall DrawPalette(unsigned char* skeleton,void* context,const unsigned char* list,void* extra) noexcept {
    const auto count=edf::At<int>(skeleton,kCount);
    if(count<=0)return nullptr;
    if(count>kPaletteLimit)return reinterpret_cast<PaletteFn>(image+kPalette)(skeleton,context,list,extra);
    const auto* records=edf::At<const unsigned char*>(skeleton,kRecords);
    const auto* pose=edf::At<const float*>(list,8);
#if defined(EDF6VehicleCrew_EXPORTS)
    if(count>=distant::kMinBones && count<=distant::kMaxBones &&
       distant::Submit(skeleton,records,pose,count,context,reinterpret_cast<UploadFn>(image+kUpload)))return nullptr;
#endif
    return DrawLive(skeleton,context,records,pose,count);
}
}

namespace {
constexpr unsigned kSyncPose=0x6C06CB,kBounds=0x11005E0,kCopyPose=0x1100F10;
constexpr unsigned char kSyncPoseCode[]={
    0xE8,0x10,0xFF,0xA3,0x00,0x48,0x8D,0x8E,0xA0,0x00,0x00,0x00,
    0xE8,0x34,0x08,0xA4,0x00,0x48,0x8D,0x8E,0xA0,0x00,0x00,0x00,
    0xE8,0xF8,0xFE,0xA3,0x00};
using SyncFn=void(__fastcall*)(unsigned char*);
void StockSync(unsigned char* skeleton) noexcept {
    reinterpret_cast<SyncFn>(image+kBounds)(skeleton);
    reinterpret_cast<SyncFn>(image+kCopyPose)(skeleton);
    reinterpret_cast<SyncFn>(image+kBounds)(skeleton);
}
void __fastcall SyncPose(unsigned char* skeleton) noexcept {
#if defined(EDF6VehicleCrew_EXPORTS)
    closecombat::ComposeForDraw(skeleton);
#endif
    const auto count=edf::At<std::uint64_t>(skeleton,kCount);
    const auto* records=edf::At<const unsigned char*>(skeleton,kRecords);
    auto* pose=edf::At<float*>(skeleton,0x30);
    const auto* model=edf::At<const unsigned char*>(skeleton,0);
    if(!skeleton[0xB0] || !model || model[0xF0]==1 || !count || count>kPaletteLimit || !records || !pose)
        return StockSync(skeleton);
    const auto src=reinterpret_cast<std::uintptr_t>(records),dst=reinterpret_cast<std::uintptr_t>(pose);
    if(src<dst ? dst-src<count*kStride : src-dst<count*64)return StockSync(skeleton);
    skeleton[0xB0]=0;
    BoundsPoseAvx(skeleton,records,pose,static_cast<int>(count),edf::At<int>(model,0x48)==0);
}
}
bool InstallNativePoseSync() noexcept {
    if(!image || !AvxAvailable() || !PaletteCode(kBounds,0x3BD,0x5367D789) ||
       !PaletteCode(kCopyPose,0x5E,0x4BE45958) || !PaletteCode(0x6C06AA,0x4D,0xD98B81DE))return false;
    auto* site=image+kSyncPose;
    void* thunk=edf::AllocateNearThunk(site,reinterpret_cast<void*>(&SyncPose));
    return thunk && edf::RedirectToThunk(site,kSyncPoseCode,sizeof(kSyncPoseCode),thunk);
}

bool InstallNativePalette() noexcept {
    if(!image || !AvxAvailable() || !PaletteCode(kPalette,0x1EF,0x2E9EC7F5) ||
       !PaletteCode(kDrawPalette-12,0x16,0x30121907) || !PaletteCode(kUpload,0x30,0x13AA0DC3) ||
       !PaletteCode(0x113D240,0xB,0xDF088481))return false;
    bool changed=false;
    edf::RedirectCall(image+kDrawPalette,image+kPalette,reinterpret_cast<void*>(&DrawPalette),changed);
#if defined(EDF6VehicleCrew_EXPORTS)
    if(changed)distant::Register();
#endif
    return changed;
}

unsigned InstallNativeBoneUpdate() noexcept {
    if(!image || !AvxAvailable() || !edf::Matches(image,kUpdateBranch,kUpdateSig,sizeof(kUpdateSig)) ||
       !edf::Matches(image,kBranchLoop,kLoopSig,sizeof(kLoopSig)) ||
       !edf::Matches(image,kBranchAdvance,kAdvanceSig,sizeof(kAdvanceSig)))return 0;
    unsigned installed=0;
    for(const auto site:kSites) {
        bool changed=false;
        edf::RedirectCall(image+site,image+kUpdateBranch,reinterpret_cast<void*>(&UpdateBranch),changed);
        installed+=changed;
    }
    return installed;
}
}

#if defined(EDF6VehicleCrew_EXPORTS)
#include "distant_pose_runtime.inc"
#endif
