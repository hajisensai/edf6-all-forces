#include "native_bone_update.h"
#include "scene_draw/measure.h"
#if defined(EDF6VehicleCrew_EXPORTS)
#include "close_combat.h"
#include "boarding_rig.h"
#include "wing_energy.h"
#endif
#include "frame_material_redirect.h"
#include "native_bone_range.h"
#include "native_bone_upload.h"
#include "native_bone_record.h"
#include <memory>
#include <new>
#include <atomic>
#if defined(EDF6VehicleCrew_EXPORTS)
#include "plugin_log.h"
#endif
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

bool branchesInstalled=false;
struct BranchRange {
    unsigned char* records;
    int begin,end;
};
bool CheckBranch(unsigned char* skeleton,int root,BranchRange& range) noexcept {
    if(!skeleton || root<0)return false;
    const auto count=edf::At<std::uint64_t>(skeleton,kCount);
    auto* const records=edf::At<unsigned char*>(skeleton,kRecords);
    if(!records || count>INT_MAX || static_cast<unsigned>(root)>=count)return false;
    const auto* base=records+static_cast<std::ptrdiff_t>(root)*kStride;
    const int begin=edf::At<int>(base,kFirstChild);
    if(begin==-1){range={records,0,0};return true;}
    const int stop=edf::At<int>(base,kAfterBranch);
    const int end=stop==-1 ? static_cast<int>(count) : stop;
    if(begin<0 || end<begin || static_cast<unsigned>(end)>count)return false;
    range={records,begin,end};
    return true;
}

bool TryUpdateBranch(unsigned char* skeleton,int root) noexcept {
    BranchRange range;
    if(!CheckBranch(skeleton,root,range))return false;
    if(range.begin!=range.end)ApplyAvx(range.records,range.begin,range.end);
    return true;
}

void __fastcall UpdateBranch(unsigned char* skeleton,int root) noexcept {
    if(!TryUpdateBranch(skeleton,root))reinterpret_cast<UpdateFn>(image+kUpdateBranch)(skeleton,root);
}
}

namespace {
constexpr unsigned kPalette=0x11009A0,kDrawPalette=0x1104131,kUpload=0x113F860;
constexpr unsigned kOwnPalette=0x6C2C8A,kQueuePalette=0x1102F2E;
constexpr int kPaletteLimit=distant::kUploadBones;
using PaletteFn=void*(__fastcall*)(unsigned char*,void*,const unsigned char*,void*);
using UploadFn=void(__fastcall*)(unsigned char*,void*,const float*);

bool PaletteCode(unsigned rva,unsigned bytes,unsigned expected) noexcept {
    if(!edf::Readable(image+rva,bytes))return false;
    unsigned hash=2166136261u;
    for(unsigned i=0;i<bytes;++i)hash=(hash^image[rva+i])*16777619u;
    return hash==expected;
}

// All five native calls to the engine's UpdateSubresource wrapper. Any
// intervening upload (ordinary mesh, alternate LOD, command ring, partial
// update or native material) invalidates the destination, even when the
// pointer came from a different wrapper. The native device is untouched.
constexpr unsigned kUpdateBuffer=0x113D240;
constexpr unsigned kWrites[]={0x1116A9E,0x113F470,0x113F886,0x113F8ED,0x113F932};
using UpdateBuffer=void(__fastcall*)(void*,void*,unsigned,const void*,const void*,unsigned,unsigned);
std::unique_ptr<UploadHistory> paletteHistory;
static_assert(kWrites[0]==0x1116A9E);
std::atomic<const unsigned char*> mapWriteThunk{nullptr};
thread_local UploadHistory* viewHistory=nullptr;
std::atomic<bool> paletteViewOwned{false};
std::atomic<std::uint64_t> paletteInterference{0};
void __fastcall ObserveWrite(void* ctx,void* resource,unsigned sub,const void* box,const void* src,
                             unsigned pitch,unsigned slice) noexcept {
    const auto submit=reinterpret_cast<UpdateBuffer>(image+kUpdateBuffer);
    scenedraw::NoteBuffer(resource);
    auto* const cache=viewHistory;
    if(!cache) {
        if(paletteViewOwned.load(std::memory_order_acquire))paletteInterference.fetch_add(1,std::memory_order_release);
        return submit(ctx,resource,sub,box,src,pitch,slice);
    }
    const bool outer=cache->updating;
    cache->updating=true;
    cache->Invalidate(resource);
    __try {submit(ctx,resource,sub,box,src,pitch,slice);}
    __finally {cache->updating=outer;}
}

void AttachHistory() noexcept {
    // Native Gpu_CreateBuffer (0x113F520) stores ByteWidth at holder+18h.
    // Leave all draws on the ordinary path if the writer set is incomplete.
    if(!PaletteCode(0x113F520,0xAA,0x135A2C2B))return;
    for(const unsigned site:kWrites)
        if(!edf::Readable(image+site,5) || image[site]!=0xE8 ||
           image+site+5+edf::At<std::int32_t>(image,site+1)!=image+kUpdateBuffer)return;
    std::unique_ptr<UploadHistory> fresh(new(std::nothrow) UploadHistory);
    if(!fresh)return;
    const unsigned char* installedMapWrite=nullptr;
    for(const unsigned site:kWrites) {
        bool changed=false;
        if(!edf::RedirectCall(image+site,image+kUpdateBuffer,reinterpret_cast<void*>(&ObserveWrite),changed) || !changed)return;
        if(site==kWrites[0])installedMapWrite=pacing::MaterialThunk(image+site);
    }
    paletteHistory=std::move(fresh);
    mapWriteThunk.store(installedMapWrite,std::memory_order_release);
}

// A cache hit suppresses only an identical complete write on this same
// buffer within the current world view. Keep the live AVX evaluation and
// compare every consumed byte. No hash, animation timestamp or joint
// sampling can authorize skipping a changed palette.
enum class Upload {Skin,Rigid,Constant};
template<Upload Kind>
void __fastcall WriteExact(unsigned char* wrapper,void* ctx,const float* src) noexcept {
    const auto upload=reinterpret_cast<UploadFn>(image+kUpload);
    if(auto* const h=edf::At<const unsigned char*>(wrapper,8))scenedraw::NoteWrite(static_cast<unsigned>(Kind),edf::At<unsigned>(h,0x18));
    auto* const cache=viewHistory;
    if(!cache || cache->updating || cache->generation!=paletteInterference.load(std::memory_order_acquire))
        return upload(wrapper,ctx,src);
    auto& stats=Kind==Upload::Rigid ? cache->rigid : Kind==Upload::Constant ? cache->constants : cache->stats;
    ++stats.attempts;
    auto* const holder=edf::At<const unsigned char*>(wrapper,8);
    const auto* const resource=holder ? edf::At<const void*>(holder,0) : nullptr;
    if(!resource || !cache->Select(ctx,edf::At<const void*>(ctx,8)))return upload(wrapper,ctx,src);
    const auto bytes=edf::At<unsigned>(holder,0x18);
    if constexpr(Kind==Upload::Constant) {
        // Only full D3D11 constant buffers after the native dirty clear.
        // Do not move the subsequent binding read before this upload.
        if(!src || !bytes || (bytes&15) || bytes>65536 || cache->assembling || (cache->used&15) ||
           wrapper[0x48] || edf::At<const float*>(wrapper,0x30)!=src)return upload(wrapper,ctx,src);
    } else if constexpr(Kind==Upload::Rigid) {
        if(bytes!=64)return upload(wrapper,ctx,src);
    } else {
        const auto count=edf::At<unsigned>(wrapper-0x48,kCount);
        if(!bytes || !count || count>kPaletteLimit || bytes>count*48u)return upload(wrapper,ctx,src);
    }
    ++stats.eligible;
    if(cache->Same(resource,holder,wrapper,src,bytes,stats)){scenedraw::NoteSame(static_cast<unsigned>(Kind));return;}
    unsigned offset=cache->used;
    if constexpr(Kind==Upload::Constant) {
        // The material's CPU staging array is mutable. Snapshot before
        // entering the driver and send exactly what will be remembered.
        // A nested write invalidates the slot and prevents publication.
        // The prior full write to this same buffer has already returned.
        // Retire its entry before reusing the span for updated contents.
        auto& old=cache->For(resource);
        if(old.epoch==cache->epoch && old.buffer==resource && old.holder==holder &&
           old.owner==wrapper && old.size==bytes && !(old.offset&15)) {
            offset=old.offset;
            old.epoch=0;
        }
        if(bytes>UploadHistory::kArena-offset){++stats.full;return upload(wrapper,ctx,src);}
        auto* const copy=cache->arena+offset;
        std::memcpy(copy,src,bytes);
        src=reinterpret_cast<const float*>(copy);
    }
    const auto before=cache->writes;
    upload(wrapper,ctx,src);
    if(cache->writes==before+1 && cache->generation==paletteInterference.load(std::memory_order_acquire))
        cache->Remember(resource,holder,wrapper,src,bytes,offset,stats);
}

// 0x1144EA0 checks +0x48, loads +0x30 and clears dirty before this
// one call. The stage/slot cache and any real bind still run afterward.
constexpr unsigned kConstantUpload=0x1144EDC;
bool InstallConstantUpload() noexcept {
    if(!paletteHistory || !PaletteCode(0x1144EA0,0x158,0x927D20E0))return false;
    bool changed=false;
    return edf::RedirectCall(image+kConstantUpload,image+kUpload,
        reinterpret_cast<void*>(&WriteExact<Upload::Constant>),changed) && changed;
}

// The rigid-mesh branch writes its transposed 4x4 to the constant
// at +0x548. Keep the following +0x568 bind intact. Two draw paths
// share the same transform; a different resource still gets its write.
constexpr unsigned kRigidSites[]={0x1103F78,0x6C3073};
unsigned InstallRigidUploads() noexcept {
    if(!paletteHistory)return 0;
    constexpr unsigned signatures[]={0x084086C9,0x9C70D8FC};
    unsigned installed=0;
    for(unsigned i=0;i<2;++i) {
        const auto site=kRigidSites[i];
        bool changed=false;
        if(PaletteCode(site-32,53,signatures[i]) &&
           edf::RedirectCall(image+site,image+kUpload,reinterpret_cast<void*>(&WriteExact<Upload::Rigid>),changed) && changed)
            ++installed;
    }
    return installed;
}

// Preserve the entire native scratch area for private and nested draws.
// Keep its 48 KiB stack probe off the cached path.
__declspec(noinline) void* DrawLive(unsigned char* skeleton,void* context,const unsigned char* records,
                                   const float* pose,int count) noexcept {
    alignas(16) float rows[kPaletteLimit*12];
    PaletteAvx(records,pose,rows,count);
    WriteExact<Upload::Skin>(skeleton+0x48,context,rows);
    return nullptr;
}

// Write into the uncommitted tail of the view history. A match uses no
// arena space, and a changed draw commits its existing bytes, with no
// 48 KiB stack probe or second copy. Keep the entire original scratch
// extent available. Custom sizes and nested calls retain private storage.
void* DrawExact(unsigned char* skeleton,void* context,const unsigned char* records,
                const float* pose,int count) noexcept {
    auto* const h=viewHistory;
    if(!h || h->updating || h->assembling || (h->used&15) ||
       UploadHistory::kArena-h->used<kPaletteLimit*48 ||
       h->generation!=paletteInterference.load(std::memory_order_acquire))
        return DrawLive(skeleton,context,records,pose,count);
    const auto* holder=edf::At<const unsigned char*>(skeleton,0x50);
    if(!holder || edf::At<unsigned>(holder,0x18)!=static_cast<unsigned>(count)*48)
        return DrawLive(skeleton,context,records,pose,count);
    auto* const rows=reinterpret_cast<float*>(h->arena+h->used);
    h->assembling=true;
    __try {
        PaletteAvx(records,pose,rows,count);
        WriteExact<Upload::Skin>(skeleton+0x48,context,rows);
    } __finally { h->assembling=false; }
    return nullptr;
}

// All three callers discard RAX. The own-pose and queued paths use
// skeleton+0x28 for the pose list and must never enter the LOD sampler.
template<bool Lod>
void* __fastcall DrawPalette(unsigned char* skeleton,void* context,const unsigned char* list,void* extra) noexcept {
    const auto count=edf::At<int>(skeleton,kCount);
    if(count<=0)return nullptr;
    if(count>kPaletteLimit)return reinterpret_cast<PaletteFn>(image+kPalette)(skeleton,context,list,extra);
    const auto* records=edf::At<const unsigned char*>(skeleton,kRecords);
    const auto* pose=edf::At<const float*>(list,8);
#if defined(EDF6VehicleCrew_EXPORTS)
    wingenergy::Capture(records,pose,count);
    if constexpr(Lod) {
        if(count>=distant::kMinBones && count<=distant::kMaxBones &&
           distant::Submit(skeleton,records,pose,count,context,&WriteExact<Upload::Skin>))return nullptr;
    }
#endif
    return DrawExact(skeleton,context,records,pose,count);
}

unsigned InstallOtherPalettes() noexcept {
    const auto install=[](unsigned site) {
        bool changed=false;
        return edf::RedirectCall(image+site,image+kPalette,reinterpret_cast<void*>(&DrawPalette<false>),changed) && changed;
    };
    unsigned n=0;
    if(PaletteCode(0x6C2C72,0x3E,0x64641840) && install(kOwnPalette))++n;
    if(PaletteCode(0x1102F12,0x40,0xFEE5DBC0) && install(kQueuePalette))++n;
    return n;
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
#if defined(EDF6VehicleCrew_EXPORTS)
// Bake the result once for this scene recording. Colour, depth, shadow and
// translucent passes must all consume the same sample, even across a game step.
__declspec(noinline) void ApplyBoarding(const boardrig::Sample& sample,const unsigned char* records,float* pose,int count) noexcept {
    alignas(16) float out[256*16];
    if(boardrig::Compose(sample,records,pose,count,out))
        std::memcpy(pose,out,static_cast<std::size_t>(count)*64);
}
#endif
void __fastcall SyncPose(unsigned char* skeleton) noexcept {
#if defined(EDF6VehicleCrew_EXPORTS)
    closecombat::ComposeForDraw(skeleton);
    if(record::heard)record::heard(record::recording,skeleton);
#endif
    const auto count=edf::At<std::uint64_t>(skeleton,kCount);
    const auto* records=edf::At<const unsigned char*>(skeleton,kRecords);
    auto* pose=edf::At<float*>(skeleton,0x30);
    const auto* model=edf::At<const unsigned char*>(skeleton,0);
    if(!model || !count || count>kPaletteLimit || !records || !pose)return StockSync(skeleton);
    const auto src=reinterpret_cast<std::uintptr_t>(records),dst=reinterpret_cast<std::uintptr_t>(pose);
    const auto inst=reinterpret_cast<std::uintptr_t>(skeleton);
    // A write into the instance could change the native loop's own
    // pointers, count or dirty flag. Keep all three calls in that case.
    if((src<dst ? dst-src<count*kStride : src-dst<count*64) ||
       (inst<dst ? dst-inst<0xB1 : inst-dst<count*64) ||
       (inst<src ? src-inst<0xB1 : inst-src<count*kStride))return StockSync(skeleton);
    if(record::active)record::active->Note(skeleton,records,pose,model,static_cast<unsigned>(count));
    // 0x11005E4 exits immediately for clean bounds. A model with an
    // authored bound uses 0x1100608 once, clearing dirty before the copy.
    // In both cases every joint is still copied for this recording.
    if(!skeleton[0xB0])CopyPoseAvx(records,pose,static_cast<int>(count));
    else if(model[0xF0]==1) {
        reinterpret_cast<SyncFn>(image+kBounds)(skeleton);
        CopyPoseAvx(records,pose,static_cast<int>(count));
    }else{
        skeleton[0xB0]=0;
        BoundsPoseAvx(skeleton,records,pose,static_cast<int>(count),edf::At<int>(model,0x48)==0);
    }
#if defined(EDF6VehicleCrew_EXPORTS)
    if(stepfresh::Fresh(boardrig::last.load(std::memory_order_acquire),1)){
        boardrig::Sample sample;
        if(boardrig::Get(skeleton,records,sample))ApplyBoarding(sample,records,pose,static_cast<int>(count));
    }
#endif
}
}
bool BeginPaletteView() noexcept {
    if(!paletteHistory)return false;
    if(paletteViewOwned.exchange(true,std::memory_order_acq_rel)) {
        paletteInterference.fetch_add(1,std::memory_order_release);
        return false;
    }
    viewHistory=paletteHistory.get();
    viewHistory->Begin(paletteInterference.load(std::memory_order_acquire));
    return true;
}
void EndPaletteView(bool report) noexcept {
    if(!viewHistory)return;
#if defined(EDF6VehicleCrew_EXPORTS)
    if(report) {
        static UploadStats totals{},rigids{},constants{};
        static unsigned views=0;
        totals.Add(viewHistory->stats);
        rigids.Add(viewHistory->rigid);
        constants.Add(viewHistory->constants);
        if(++views==300) {
            Log("PALETTE views=%u calls=%u eligible=%u exactReuse=%u bytesSaved=%llu full=%u",
                views,totals.attempts,totals.eligible,totals.duplicates,static_cast<unsigned long long>(totals.saved),totals.full);
            Log("RIGIDMATRIX views=%u calls=%u eligible=%u exactReuse=%u bytesSaved=%llu full=%u",
                views,rigids.attempts,rigids.eligible,rigids.duplicates,static_cast<unsigned long long>(rigids.saved),rigids.full);
            Log("MATCONSTANT views=%u calls=%u eligible=%u exactReuse=%u bytesSaved=%llu full=%u",
                views,constants.attempts,constants.eligible,constants.duplicates,
                static_cast<unsigned long long>(constants.saved),constants.full);
            views=0;totals={};rigids={};constants={};
        }
    }
#else
    (void)report;
#endif
    viewHistory=nullptr;
    paletteViewOwned.store(false,std::memory_order_release);
}

bool InstallNativePoseSync() noexcept {
    if(!image || !AvxAvailable() || !PaletteCode(kBounds,0x3BD,0x5367D789) ||
       !PaletteCode(kCopyPose,0x5E,0x4BE45958) || !PaletteCode(0x6C06AA,0x4D,0xD98B81DE))return false;
    auto* site=image+kSyncPose;
    void* thunk=edf::AllocateNearThunk(site,reinterpret_cast<void*>(&SyncPose));
    if(!thunk || !edf::RedirectToThunk(site,kSyncPoseCode,sizeof(kSyncPoseCode),thunk))return false;
    [[maybe_unused]] const bool scene=PaletteCode(0x1197939,0x73,0x5477F9B6) &&
        PaletteCode(0x1198017,0x16,0x9FED97E2) && PaletteCode(0x6C06F7,0x21,0x964762F8) &&
        record::Install(image);
#if defined(EDF6VehicleCrew_EXPORTS)
    Log("BONES scene record lookahead=%d",scene ? 1 : 0);
#endif
    return true;
}

bool PaletteWriteRedirect(unsigned site,const unsigned char* thunk,const void* callback) noexcept {
    return site==kWrites[0] && thunk && thunk==mapWriteThunk.load(std::memory_order_acquire) &&
           callback==reinterpret_cast<const void*>(&ObserveWrite);
}

bool InstallNativePalette() noexcept {
    if(!image || !AvxAvailable() || !PaletteCode(kPalette,0x1EF,0x2E9EC7F5) ||
       !PaletteCode(kDrawPalette-12,0x16,0x30121907) || !PaletteCode(kUpload,0x30,0x13AA0DC3) ||
       !PaletteCode(0x113D240,0xB,0xDF088481))return false;
    bool changed=false;
    edf::RedirectCall(image+kDrawPalette,image+kPalette,reinterpret_cast<void*>(&DrawPalette<true>),changed);
    [[maybe_unused]] const unsigned extra=changed ? InstallOtherPalettes() : 0;
    if(changed)AttachHistory();
    [[maybe_unused]] const unsigned rigid=changed ? InstallRigidUploads() : 0;
    [[maybe_unused]] const bool constant=changed && InstallConstantUpload();
#if defined(EDF6VehicleCrew_EXPORTS)
    if(changed) {
        Log("PALETTE exact world uploads=%d rigidSites=%u skinSites=%u material=%d",
            paletteHistory ? 1 : 0,rigid,1+extra,constant ? 1 : 0);
        distant::Register();
    }
#endif
    return changed;
}

bool BuildWorldFrom(unsigned char* model,const float* matrix) noexcept {
    BranchRange range;
    if(!branchesInstalled || !matrix || !CheckBranch(model,0,range))return false;
    model[0xB0]=1;
    std::memcpy(range.records+native_bones::kWorld,matrix,64);
    if(range.begin!=range.end)native_bones::ApplyAvx(range.records,range.begin,range.end);
    return true;
}

unsigned InstallNativeBoneUpdate() noexcept {
    if(!image || !AvxAvailable() || !edf::Matches(image,kUpdateBranch,kUpdateSig,sizeof(kUpdateSig)) ||
       !edf::Matches(image,kBranchLoop,kLoopSig,sizeof(kLoopSig)) ||
       !edf::Matches(image,kBranchAdvance,kAdvanceSig,sizeof(kAdvanceSig)))return 0;
    unsigned installed=0;
    for(const auto site:kSites) {
        bool changed=false;
        if(edf::RedirectCall(image+site,image+kUpdateBranch,reinterpret_cast<void*>(&UpdateBranch),changed) && changed)
            ++installed;
    }
    branchesInstalled=installed==std::size(kSites);
    return installed;
}
}

#if defined(EDF6VehicleCrew_EXPORTS)
#include "distant_pose_runtime.inc"
#endif
