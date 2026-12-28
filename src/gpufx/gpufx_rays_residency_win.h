// DXR-only. The loader owns immutable device references, never the
// immediate context or a view. Submissions hold the pool until their
// original GPU fences retire. A cancelled allocator cannot publish.
#pragma once
#include "gpufx_rays_residency.h"
#include <dxgi1_4.h>

namespace crew::gpufx::rays {
struct ResidentSet {
    ResidencyLease lease;
    Microsoft::WRL::ComPtr<ID3D12Resource> vertices,blas;
    ExtraCache cache;
    unsigned slots=0,bytes=0;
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
    std::shared_ptr<ResidentSet> result;
    std::uint64_t stride=0;
    unsigned requested=0,current=0;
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
    void Allocate() {
        if(cancelled.load(std::memory_order_acquire))return;
        DXGI_QUERY_VIDEO_MEMORY_INFO memory{};
        if(FAILED(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&memory)))return;
        const auto room=PageAllowance((std::max)(1u,requested),memory.Budget,memory.CurrentUsage,stride);
        if(!requested){status=room.slots ? PoolStatus::available : PoolStatus::pressure;return;}
        if(room.pressure || (!current && !room.slots)){status=PoolStatus::pressure;return;}
        const bool shrink=current && requested<=current/2 && room.slots==requested;
        if(room.slots<=current && !shrink){status=PoolStatus::available;return;}
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type=D3D12_HEAP_TYPE_DEFAULT;heap.CreationNodeMask=heap.VisibleNodeMask=1;
        status=PoolStatus::allocationFailed;
        for(unsigned n=room.slots;shrink ? n==requested : n>current;n/=2) {
            if(cancelled.load(std::memory_order_acquire))return;
            const auto v=Describe(UINT64(n)*kPageFaces*sizeof(LocalFace),false);
            const auto b=Describe(UINT64(n)*stride,true);
            const auto vBytes=device->GetResourceAllocationInfo(0,1,&v).SizeInBytes;
            const auto bBytes=device->GetResourceAllocationInfo(0,1,&b).SizeInBytes;
            if(vBytes>room.bytes || bBytes>room.bytes-vBytes)continue;
            auto next=std::make_shared<ResidentSet>();
            if(!next->lease.Acquire(account,vBytes+bBytes))continue;
            if(FAILED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&v,D3D12_RESOURCE_STATE_COMMON,
                         nullptr,IID_PPV_ARGS(&next->vertices))))continue;
            if(cancelled.load(std::memory_order_acquire))return;
            if(FAILED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&b,
                         D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,nullptr,IID_PPV_ARGS(&next->blas))))continue;
            next->slots=n;next->bytes=static_cast<unsigned>(vBytes+bBytes);
            result=std::move(next);status=PoolStatus::available;return;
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
    ULONGLONG lastActive=0;
    ResidencyReview review;
    PoolStatus status=PoolStatus::idle;
    ~PagePool(){Reset();}
    void Reset() noexcept {
        if(pending)pending->cancelled.store(true,std::memory_order_release);
        pending.reset();current.reset();lastActive=0;review={};status=PoolStatus::idle;
    }
    std::shared_ptr<ResidentSet> Request(ID3D12Device5* device,UINT64 stride,unsigned demand,bool poses) noexcept {
        if(!demand && !poses && !current && !pending)return {};
        const auto now=GetTickCount64();
        if(!demand) {
            if(now-lastActive>=2000 && current)Reset();
            if(!poses) {
                if(pending && now-lastActive>=2000)Reset();
                return {};
            }
        } else lastActive=now;
        if(!adapter || !stride){status=PoolStatus::unavailable;return {};}
        if(pending && pending->ready.load(std::memory_order_acquire)) {
            status=pending->status;
            if(pending->result)current=std::move(pending->result);
            else if(status==PoolStatus::pressure)current.reset();
            const auto admitted=current ? current->slots : 0u;
            review.Arm(now,pending->requested,status==PoolStatus::available && admitted>=pending->requested);
            pending.reset();
        }
        if(!pending && review.Due(now,demand,current ? current->slots : 0u)) {
            review.Arm(now,demand,false);
            try {
                if(!account)account=std::make_shared<ResidencyAccount>();
                auto job=std::make_shared<PagePoolJob>();
                job->account=account;
                job->device=device;job->adapter=adapter;job->stride=stride;
                job->requested=demand;job->current=current ? current->slots : 0;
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
