// DXR-only. The loader owns immutable device references, never the
// immediate context or a view. Submissions hold the pool until their
// original GPU fences retire. A cancelled allocator cannot publish.
#pragma once
#include "gpufx_rays_residency.h"
#include "gpufx_rays_actors.h"
#include <dxgi1_4.h>

namespace crew::gpufx::rays {
struct ResidentTop {
    ResidencyLease lease;
    Microsoft::WRL::ComPtr<ID3D12Resource> tree,workspace;
    unsigned capacity=0,bytes=0;
};
struct ResidentBank {
    ResidencyLease lease;
    Microsoft::WRL::ComPtr<ID3D12Resource> vertices,blas;
    unsigned slots=0,bytes=0;
};
struct ResidentSet {
    std::array<std::shared_ptr<const ResidentBank>,kExtraBanks> banks;
    BankLayout layout;
    ExtraCache cache;
    unsigned slots=0,bytes=0;
    std::uint64_t generation=0;
    bool Add(const std::shared_ptr<const ResidentBank>& bank) noexcept {
        if(!bank || !layout.Append(bank->slots))return false;
        banks[layout.count-1]=bank;
        slots=layout.slots;bytes+=bank->bytes;return true;
    }
    bool Keep(const ResidentSet& prior,unsigned count) noexcept {
        if(count>prior.layout.count)return false;
        for(unsigned i=0;i<count;++i)if(!Add(prior.banks[i]))return false;
        cache.Inherit(prior.cache,slots);
        return true;
    }
};
enum class PoolStatus : unsigned { idle,requesting,available,pressure,unavailable,allocationFailed };
struct PagePoolJob {
    struct Runtime {
        HMODULE library=nullptr;
        ~Runtime(){if(library)FreeLibrary(library);}
    } runtime;
    std::atomic<bool> ready{false},cancelled{false};
    Microsoft::WRL::ComPtr<ID3D12Device5> device;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter;
    std::shared_ptr<ResidencyAccount> account;
    std::shared_ptr<const ResidentBank> bank;
    std::shared_ptr<const ResidentTop> top;
    std::uint64_t stride=0,scratch=0;
    unsigned topDemand=0;
    unsigned requested=0,current=0,prefix=0,banks=0;
    PoolStatus status=PoolStatus::unavailable;
    HMODULE module=nullptr;
    static D3D12_RESOURCE_DESC Describe(UINT64 width,bool as) noexcept {
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=width;
        d.Height=d.DepthOrArraySize=d.MipLevels=1;d.SampleDesc.Count=1;
        d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if(as)d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        return d;
    }
    void AllocateTop(std::uint64_t available) {
        if(!topDemand || topDemand>2*kMaxInstances || !available)return;
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS input{};
        input.Type=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        input.Flags=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        input.NumDescs=topDemand+kActorExtras;
        input.DescsLayout=D3D12_ELEMENTS_LAYOUT_ARRAY;
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
        device->GetRaytracingAccelerationStructurePrebuildInfo(&input,&info);
        if(!info.ResultDataMaxSizeInBytes || !info.ScratchDataSizeInBytes)return;
        const auto resultDesc=Describe(info.ResultDataMaxSizeInBytes,true);
        const auto scratchDesc=Describe(info.ScratchDataSizeInBytes,true);
        const auto treeBytes=device->GetResourceAllocationInfo(0,1,&resultDesc).SizeInBytes;
        const auto scratchBytes=info.ScratchDataSizeInBytes>scratch ?
            device->GetResourceAllocationInfo(0,1,&scratchDesc).SizeInBytes : 0;
        if(treeBytes>available || scratchBytes>available-treeBytes)return;
        auto next=std::make_shared<ResidentTop>();
        if(!next->lease.Acquire(account,treeBytes+scratchBytes))return;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type=D3D12_HEAP_TYPE_DEFAULT;heap.CreationNodeMask=heap.VisibleNodeMask=1;
        if(FAILED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&resultDesc,
                  D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,nullptr,IID_PPV_ARGS(&next->tree))))return;
        if(scratchBytes && FAILED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&scratchDesc,
                  D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&next->workspace))))return;
        next->bytes=static_cast<unsigned>(treeBytes+scratchBytes);next->capacity=topDemand;
        top=std::move(next);
    }
    void Allocate() {
        if(cancelled.load(std::memory_order_acquire))return;
        DXGI_QUERY_VIDEO_MEMORY_INFO memory{};
        if(FAILED(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&memory)))return;
        const auto needed=requested>current ? GrowthTarget(requested)-prefix : 0u;
        if(topDemand)AllocateTop(AvailableLocal(memory.Budget,memory.CurrentUsage));
        const auto room=PageAllowance((std::max)(1u,needed),memory.Budget,memory.CurrentUsage,stride,top ? top->bytes : 0);
        if(room.pressure || (!current && !room.slots)){status=PoolStatus::pressure;return;}
        if(!needed || room.slots<=current-prefix){status=PoolStatus::available;return;}
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type=D3D12_HEAP_TYPE_DEFAULT;heap.CreationNodeMask=heap.VisibleNodeMask=1;
        status=PoolStatus::allocationFailed;
        const auto exact=requested-prefix;
        for(unsigned n=room.slots;n>current-prefix;n=n>exact ? exact : n/2) {
            if(cancelled.load(std::memory_order_acquire))return;
            const auto v=Describe(UINT64(n)*kPageFaces*sizeof(LocalFace),false);
            const auto b=Describe(UINT64(n)*stride,true);
            const auto vBytes=device->GetResourceAllocationInfo(0,1,&v).SizeInBytes;
            const auto bBytes=device->GetResourceAllocationInfo(0,1,&b).SizeInBytes;
            if(vBytes>room.bytes || bBytes>room.bytes-vBytes)continue;
            auto next=std::make_shared<ResidentBank>();
            if(!next->lease.Acquire(account,vBytes+bBytes))continue;
            if(FAILED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&v,D3D12_RESOURCE_STATE_COMMON,
                         nullptr,IID_PPV_ARGS(&next->vertices))))continue;
            if(cancelled.load(std::memory_order_acquire))return;
            if(FAILED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&b,
                         D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,nullptr,IID_PPV_ARGS(&next->blas))))continue;
            next->slots=n;next->bytes=static_cast<unsigned>(vBytes+bBytes);
            bank=std::move(next);status=PoolStatus::available;return;
        }
    }
    static void CALLBACK Run(PTP_CALLBACK_INSTANCE instance,void* ptr) noexcept {
        std::unique_ptr<std::shared_ptr<PagePoolJob>> owner(static_cast<std::shared_ptr<PagePoolJob>*>(ptr));
        auto& job=**owner;
        FreeLibraryWhenCallbackReturns(instance,job.module);
        if(!moduleDetaching.load(std::memory_order_acquire)) {
            try {job.Allocate();}catch(...) {job.status=PoolStatus::allocationFailed;}
        }
        job.ready.store(true,std::memory_order_release);
    }
    static bool Start(const std::shared_ptr<PagePoolJob>& job) noexcept {
        if(moduleDetaching.load(std::memory_order_acquire) ||
           !GetModuleHandleExW(0,L"d3d12.dll",&job->runtime.library) ||
           !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,reinterpret_cast<LPCWSTR>(&Run),&job->module))return false;
        auto* ptr=new(std::nothrow) std::shared_ptr<PagePoolJob>(job);
        if(ptr && TrySubmitThreadpoolCallback(&Run,ptr,nullptr))return true;
        delete ptr;FreeLibrary(job->module);return false;
    }
};
struct PagePool {
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter;
    std::shared_ptr<ResidencyAccount> account;
    std::shared_ptr<PagePoolJob> pending;
    std::shared_ptr<ResidentSet> current;
    std::shared_ptr<const ResidentTop> upper;
    ULONGLONG lastActive=0,lastWide=0,topReview=0;
    ResidencyReview review;
    ResidencyWindow occupancy;
    std::uint64_t generation=0;
    PoolStatus status=PoolStatus::idle;
    ~PagePool(){Reset();}
    void Reset() noexcept {
        if(pending)pending->cancelled.store(true,std::memory_order_release);
        pending.reset();current.reset();upper.reset();lastActive=lastWide=topReview=0;
        review={};occupancy={};status=PoolStatus::idle;
    }
    std::shared_ptr<ResidentSet> Request(ID3D12Device5* device,UINT64 stride,unsigned demand,bool poses,
                                         unsigned wider,UINT64 scratch) noexcept {
        if(!demand && !poses && !current && !pending && !upper)return {};
        const auto now=GetTickCount64();
        if(wider)lastWide=now;
        else if(upper && now-lastWide>=6000)upper.reset();
        if(!demand) {
            review.overflowing=false;
            if(now-lastActive>=2000 && current)Reset();
            if(!poses) {
                if(pending && now-lastActive>=2000)Reset();
                return {};
            }
        } else lastActive=now;
        if(!adapter || !stride){status=PoolStatus::unavailable;return {};}
        if(pending && pending->ready.load(std::memory_order_acquire)) {
            status=pending->status;
            if(pending->top && wider)upper=std::move(pending->top);
            if(pending->bank && demand>(current ? current->slots : 0u)) {
                try {
                    auto next=std::make_shared<ResidentSet>();
                    if((!current || next->Keep(*current,pending->banks)) && next->Add(pending->bank)) {
                        next->generation=++generation;current=std::move(next);
                    } else status=PoolStatus::allocationFailed;
                } catch(...) {status=PoolStatus::allocationFailed;}
            } else if(status==PoolStatus::pressure){current.reset();upper.reset();}
            const auto admitted=current ? current->slots : 0u;
            review.Arm(now,pending->requested,status==PoolStatus::available && admitted>=pending->requested);
            pending.reset();
        }
        if(!pending && current && occupancy.Shrink(demand,current->slots,now)) {
            unsigned count=0,kept=0;
            while(count<current->layout.count && kept<demand)kept+=current->layout.lengths[count++];
            if(count<current->layout.count) {
                try {
                    auto next=std::make_shared<ResidentSet>();
                    if(next->Keep(*current,count)) {next->generation=++generation;current=std::move(next);}
                } catch(...) {} // keep the fully resident set
            }
            occupancy={};
        }
        const bool needTop=wider>(upper ? upper->capacity : 0u) && now>=topReview;
        if(!pending && (needTop || review.Due(now,demand,current ? current->slots : 0u))) {
            review.Arm(now,demand,false);
            try {
                if(!account)account=std::make_shared<ResidencyAccount>();
                auto job=std::make_shared<PagePoolJob>();
                job->account=account;
                job->device=device;job->adapter=adapter;job->stride=stride;
                job->requested=demand;job->current=current ? current->slots : 0;
                if(needTop){job->topDemand=wider;job->scratch=scratch;topReview=now+2000;}
                if(current) {
                    job->prefix=current->layout.PrefixForGrowth();
                    job->banks=(std::min)(kExtraBanks-1,current->layout.count);
                }
                if(PagePoolJob::Start(job)) {
                    pending=std::move(job);
                    if(!current)status=PoolStatus::requesting;
                } else status=PoolStatus::unavailable;
            } catch(...) {status=PoolStatus::allocationFailed;}
        }
        return demand ? current : std::shared_ptr<ResidentSet>{};
    }
};
} // namespace crew::gpufx::rays
