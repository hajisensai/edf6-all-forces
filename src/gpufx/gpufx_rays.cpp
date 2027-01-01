#include "../render_transfer11.h"
#include "gpufx_rays.h"
#include "../plugin_log.h"
#include "../render_coverage.h"
#include "gpufx_rays_pages.h"
#include "gpufx_rays_actors.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d3d11_4.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <vector>
#ifdef EDF6_DXR
#include <d3d12.h>
#include "ray_Mesh.h"
#include "ray_Trace.h"
#include "gpufx_rays_residency_win.h"
#endif

namespace crew::gpufx::rays {
using Microsoft::WRL::ComPtr;
#ifdef EDF6_DXR
namespace {
constexpr UINT kFrames=4;
constexpr D3D12_CLEAR_VALUE kWarmupClear{DXGI_FORMAT_R16G16B16A16_FLOAT,{{.36f,.4f,.47f,12.f}}};
constexpr UINT kInstanceOffset=320;
constexpr UINT kOldExtra=512+kBaseInstances*sizeof(D3D12_RAYTRACING_INSTANCE_DESC);
constexpr UINT kExtraOffset=kOldExtra+kPageInstances*sizeof(D3D12_RAYTRACING_INSTANCE_DESC);
constexpr UINT64 kPageOffset=kExtraOffset+sizeof(Triangle)*kMaxExtra;
constexpr UINT64 kPageBytes=kPageFaces*sizeof(LocalFace);
constexpr UINT64 kUpload=kPageOffset+PageQuota::maxWrites*kPageBytes;
static_assert(kInstanceOffset%16==0 && kInstanceOffset>=sizeof(Camera));
static_assert(kDescriptorBytes==sizeof(D3D12_RAYTRACING_INSTANCE_DESC));
static_assert(kInstanceOffset==kActorOffset && kExtraOffset==kTerrainOffset && kUpload==kSlotBytes);
static_assert(kInstanceOffset+(2+kBaseInstances+kPageInstances)*sizeof(D3D12_RAYTRACING_INSTANCE_DESC)<=kExtraOffset);
constexpr UINT kHullVertices=36;
struct Surface {
    ComPtr<ID3D12Resource> texture;
    ComPtr<ID3D11Texture2D> alias;
    ComPtr<ID3D11ShaderResourceView> read;
};
struct Slot {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12Resource> source;
    unsigned char* mapped=nullptr;
    Surface input,output;
    ComPtr<ID3D11RenderTargetView> pack;
    D3D12_GPU_DESCRIPTOR_HANDLE sourceTable{},resultTable{},bankTable{};
    D3D12_CPU_DESCRIPTOR_HANDLE bankStart{};
    UINT64 boundGeneration=UINT64_MAX;
    Camera camera{};
    PageReceipt receipt;
#ifdef EDF6VehicleCrew_EXPORTS
    // Diagnostic receipt belongs to this submission, even if its scene
    // expired or was superseded before the fence. Never keep a scene alive.
    UINT64 auditFence=0,auditTime=0;
    void ObserveFence(UINT64 done) noexcept {
        if(!auditFence || done<auditFence || done==UINT64_MAX)return;
        Log("DXRTRACE done fence=%llu latency_ms=%llu",auditFence,GetTickCount64()-auditTime);
        auditFence=0;
    }
#endif
    // Even a replaced or retired pool stays alive for every submitted
    // command list that references it, until that slot's GPU fence.
    std::shared_ptr<ResidentSet> extended;
    std::shared_ptr<const ResidentTop> upper;
    ObservationGuardRef observations;
    OwnerMask observed;
    ActorReceipt actors;
    unsigned reserved=0,delivered=0,withdrawnFaces=0;
    ComPtr<ID3D12Resource> actorSource;
    unsigned char* actorMapped=nullptr;
    void FreeExtra() noexcept {
        if(actorSource && actorMapped)actorSource->Unmap(0,nullptr);
        actorMapped=nullptr;actorSource.Reset();reserved=0;
    }
    UINT64 retry=0,retryExtra=0;
    bool unsignalled=false;
    UINT64 uploaded=0;
    UINT64 complete=0;
};
D3D12_RESOURCE_BARRIER Change(ID3D12Resource* r,D3D12_RESOURCE_STATES from,D3D12_RESOURCE_STATES to) noexcept {
    D3D12_RESOURCE_BARRIER b{};
    b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,from,to};
    return b;
}
D3D12_RESOURCE_BARRIER UavBarrier(ID3D12Resource* r) noexcept {
    D3D12_RESOURCE_BARRIER b{};
    b.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
    b.UAV.pResource=r;
    return b;
}
std::uint16_t FloatToHalf(float f) noexcept {
    std::uint32_t bits=0;
    std::memcpy(&bits,&f,sizeof(bits));
    const std::uint32_t sign=(bits>>16)&0x8000u;
    int exp=int((bits>>23)&0xFFu)-127+15;
    std::uint32_t mant=bits&0x7FFFFFu;
    if(exp<=0)return std::uint16_t(sign);
    if(exp>=31)return std::uint16_t(sign|0x7C00u);
    return std::uint16_t(sign|(std::uint32_t(exp)<<10)|((mant+0x1000u)>>13));
}
constexpr UINT64 AlignAs(UINT64 size) noexcept {
    constexpr UINT64 a=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT;
    return (size+a-1)&~(a-1);
}
struct Library {
    HMODULE dll=nullptr;
    ~Library(){if(dll)FreeLibrary(dll);}
};
// Only immutable code is shared across eyes. The private queues, history,
// geometry, descriptor heaps and warm-up dispatches stay independent.
struct Pipelines {
    SRWLOCK creation=SRWLOCK_INIT;
    ComPtr<ID3D12Device5> device;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> buildMesh,trace;
};
struct Exclusive {
    SRWLOCK* lock;
    explicit Exclusive(SRWLOCK& l) noexcept : lock(&l) {AcquireSRWLockExclusive(lock);}
    ~Exclusive() noexcept {ReleaseSRWLockExclusive(lock);}
    Exclusive(const Exclusive&)=delete;
    Exclusive& operator=(const Exclusive&)=delete;
};
SRWLOCK cacheLock=SRWLOCK_INIT;
std::weak_ptr<Pipelines> lastPrograms;
std::atomic<unsigned> startedWorkers{},retiredWorkers{},cancelledWorkers{},compiledPrograms{},reusedPrograms{};
using Progress=std::atomic<const char*>;
}
struct Bridge::Impl {
    Library library;  // destroyed last
    ComPtr<ID3D11Device5> graphics;
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D12Device5> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence,producer;
    ComPtr<ID3D11Fence> sharedFence,produced;
    ComPtr<ID3D12GraphicsCommandList4> list;
    ComPtr<ID3D12DescriptorHeap> descriptors;
    std::shared_ptr<Pipelines> programs;
    Slot slots[kFrames];
#ifdef EDF6VehicleCrew_EXPORTS
    std::weak_ptr<const Scene> auditScene;
    UINT64 auditRevision=0;
#endif
    Slot* shown=nullptr;
    ComPtr<ID3D12Resource> vertices,blas,worldBlas,tlas,workspace;
    ComPtr<ID3D12Resource> hullVertices,hullBlas;
    ComPtr<ID3D12Resource> pageVertices,pageBlas;
    UINT64 pageStride=0,workspaceBytes=0;
    UINT64 scratchWorldOffset=0,scratchHullOffset=0,scratchPageOffset=0,scratchPageStride=0;
    PageCache pages;
    PagePool pool;
    bool validExtra=false;
    ActorCoverage coverage;
    SceneLifetime lifetime;
    bool pendingRelease=false;
    UINT64 queuedFrames=0;
    Snapshot world;
    UINT64 revision=0;
    bool rebuilt=false;
    D3D12_RAYTRACING_GEOMETRY_DESC geometry{};
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS bottom{},top{};
    unsigned attached=0;
    UINT64 serial=0;
    const char* failure=nullptr;
    HRESULT reason=S_OK;
    bool packed=false,valid=false;
    // Intrusive ownership: retirement must work even on allocation failure.
    // No static destructor may release live GPU work under the loader lock.
    Impl* retiredNext=nullptr;
    inline static Impl* retired=nullptr; // render thread only
    inline static unsigned pendingCount=0;
    // Cancelled startup jobs can finish on a worker. Only failed warmups
    // with outstanding GPU work need a handoff to the render thread.
    inline static std::atomic<Impl*> abandoned{nullptr};
    ComPtr<ID3D12Resource> failedWarmup;
    HANDLE completion=nullptr;
#ifdef EDF6_RAYS_TEST
    const bool* removedForTest=nullptr;
#endif
    UINT64 Completed() const noexcept {return fence ? fence->GetCompletedValue() : 0;}
    bool Idle() const noexcept {
#ifdef EDF6_RAYS_TEST
        if(removedForTest && *removedForTest)return true;
#endif
        // Loss of the host DX11 context alone cannot stop the private DXR queue.
        if(device && FAILED(device->GetDeviceRemovedReason()))return true;
        for(const auto& slot:slots)if(slot.unsignalled)return false;
        const auto done=Completed();
        return done!=UINT64_MAX && done>=serial;
    }
    void Drain() noexcept {
        if(Idle())return;
        if(context)crew::coverage::Host11(crew::coverage::HostStage::rays,context).Flush();
        // There is no completion event for an unsuccessful Signal. Wait
        // only for the last signalled submission, then recheck the whole state.
        auto target=serial;
        for(const auto& slot:slots)if(slot.unsignalled && target){--target;break;}
        if(fence && Completed()<target) {
            if(!completion)completion=CreateEventW(nullptr,FALSE,FALSE,nullptr);
            if(completion && SUCCEEDED(fence->SetEventOnCompletion(target,completion)))
                WaitForSingleObject(completion,2500);
        }
    }
    static void Retire(std::unique_ptr<Impl> state) noexcept {
        if(!state)return;
        state->Drain();
#ifdef EDF6VehicleCrew_EXPORTS
        // There may be no next render after the final submission. Only
        // report fences actually observed by the existing drain.
        const auto completed=state->Completed();
        for(auto& slot:state->slots)slot.ObserveFence(completed);
#endif
        if(state->Idle())return;
        state->retiredNext=retired;
        retired=state.release();
        ++pendingCount;
#ifdef EDF6VehicleCrew_EXPORTS
        Log("GPUFX DXR retired pending=%u serial=%llu done=%llu",pendingCount,retired->serial,retired->Completed());
#endif
    }
    static void Collect() noexcept {
        if(abandoned.load(std::memory_order_acquire)) {
            auto* job=abandoned.exchange(nullptr,std::memory_order_acquire);
            while(job) {
                auto* following=job->retiredNext;
                Retire(std::unique_ptr<Impl>(job));
                job=following;
            }
        }
        for(auto** link=&retired;*link;) {
            auto* entry=*link;
            if(!entry->Idle()){link=&entry->retiredNext;continue;}
            *link=entry->retiredNext;
            --pendingCount;
            delete entry;
        }
    }
    ~Impl() {
        if(completion)CloseHandle(completion);
        const D3D12_RANGE none{};
        for(auto& s:slots)if(s.mapped && s.source) {
            s.source->Unmap(0,&none);
            s.mapped=nullptr;
        }
    }
    void EndScene() noexcept {
        lifetime.End(serial);
        packed=valid=rebuilt=false;shown=nullptr;
        pool.Reset();validExtra=false;
        world.reset();
        const auto pageBytes=pages.info.allocated;
        pages=PageCache{};pages.info.allocated=pageBytes;
        const auto capacity=coverage.capacity;
        coverage={};coverage.capacity=capacity;
        pendingRelease=false;
        for(auto& slot:slots) {
            // Receipts contain weak CPU references. The upload heaps and
            // their completion fences still belong to the original slots.
            slot.receipt={};slot.actors={};slot.observations.reset();slot.uploaded=slot.retry=slot.retryExtra=0;
            if(slot.extended || slot.upper)pendingRelease=true;
            if(slot.actorSource) {
                pendingRelease=true;
                coverage.extraUploadBytes+=slot.actorSource->GetDesc().Width;
            }
        }
    }
    void CollectRetired(UINT64 done) noexcept {
        if(!pendingRelease || done==UINT64_MAX)return;
        pendingRelease=false;
        for(auto& slot:slots) {
            if((!slot.actorSource && !slot.extended && !slot.upper) || slot.unsignalled || lifetime.Current(slot.complete))continue;
            if(!lifetime.CanRelease(slot.complete,done)) {pendingRelease=true;continue;}
            slot.extended.reset();slot.upper.reset();
            if(slot.actorSource) {
                coverage.extraUploadBytes-=slot.actorSource->GetDesc().Width;
                slot.FreeExtra();
            }
        }
    }
    bool Ok(HRESULT hr,const char* stage) noexcept {
        if(SUCCEEDED(hr))return true;
        reason=hr;failure=stage;valid=false;return false;
    }
    bool Buffer(UINT64 size,D3D12_HEAP_TYPE heap,D3D12_RESOURCE_STATES state,ComPtr<ID3D12Resource>& dst,
                bool optional=false) noexcept {
        D3D12_HEAP_PROPERTIES props{};props.Type=heap;props.CreationNodeMask=props.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=size;d.Height=d.DepthOrArraySize=d.MipLevels=1;
        d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if(heap==D3D12_HEAP_TYPE_DEFAULT)d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        // Ordinary buffers are promoted from COMMON at their first UAV
        // access. Acceleration structures keep their immutable AS state.
        const auto initial=state==D3D12_RESOURCE_STATE_UNORDERED_ACCESS ? D3D12_RESOURCE_STATE_COMMON : state;
        const auto hr=device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&d,initial,nullptr,IID_PPV_ARGS(&dst));
        return optional ? SUCCEEDED(hr) : Ok(hr,"DXR buffer");
    }
    bool Texture(Surface& dst,bool writeBy11) noexcept {
        D3D12_HEAP_PROPERTIES props{};props.Type=D3D12_HEAP_TYPE_DEFAULT;props.CreationNodeMask=props.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=kWidth;d.Height=kHeight;
        d.DepthOrArraySize=d.MipLevels=1;d.SampleDesc.Count=1;d.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET |
            (writeBy11 ? D3D12_RESOURCE_FLAG_NONE : D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        return Ok(device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_SHARED,&d,D3D12_RESOURCE_STATE_COMMON,
                writeBy11 ? &kWarmupClear : nullptr,IID_PPV_ARGS(&dst.texture)),"DXR shared texture");
    }
    bool Import(Surface& dst,bool writeBy11) noexcept {
        HANDLE handle=nullptr;
        if(!Ok(device->CreateSharedHandle(dst.texture.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"DXR texture handle"))return false;
        const HRESULT opened=graphics->OpenSharedResource1(handle,IID_PPV_ARGS(&dst.alias));
        CloseHandle(handle);
        return Ok(opened,writeBy11 ? "DX11 input import" : "DX11 output import") && Ok(graphics->CreateShaderResourceView(dst.alias.Get(),nullptr,&dst.read),"DX11 shared SRV");
    }
    bool UnitHull() noexcept {
        // Pairs of triangles are ordered -X,+X,-Y,+Y,-Z,+Z. The ray
        // shader uses the pair index to recover the exact face normal.
        constexpr unsigned faces[6][4]={{0,4,6,2},{1,3,7,5},{0,1,5,4},{2,6,7,3},{0,2,3,1},{4,5,7,6}};
        float corners[kHullVertices][3]{};
        unsigned index=0;
        for(const auto& face:faces)for(unsigned i:{0u,1u,2u,2u,3u,0u}) {
            for(unsigned a=0;a<3;++a)corners[index][a]=face[i]&(1u<<a) ? 1.f : -1.f;
            ++index;
        }
        if(!Buffer(sizeof(corners),D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ,hullVertices))return false;
        D3D12_RANGE read{};
        void* data=nullptr;
        if(!Ok(hullVertices->Map(0,&read,&data),"DXR hull vertices"))return false;
        std::memcpy(data,corners,sizeof(corners));
        hullVertices->Unmap(0,nullptr);
        return true;
    }
    bool Scene() noexcept {
        constexpr UINT count=(kVisibleTriangles+kMaxExtra)*3;
        if(!Buffer(count*12,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,vertices))return false;
        geometry.Type=D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        geometry.Flags=D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        auto& tri=geometry.Triangles;
        tri.VertexFormat=DXGI_FORMAT_R32G32B32_FLOAT;tri.VertexCount=count;
        tri.VertexBuffer={vertices->GetGPUVirtualAddress(),12};
        bottom.Type=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        bottom.Flags=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        bottom.NumDescs=1;bottom.DescsLayout=D3D12_ELEMENTS_LAYOUT_ARRAY;bottom.pGeometryDescs=&geometry;
        top.Type=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        top.Flags=bottom.Flags;top.NumDescs=2+kBaseInstances;top.DescsLayout=D3D12_ELEMENTS_LAYOUT_ARRAY;
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO bi{},ti{},wi{},hi{},pi{},oldTop{};
        device->GetRaytracingAccelerationStructurePrebuildInfo(&top,&oldTop);
        top.NumDescs=2+kMaxInstances+kPageInstances;
        tri.VertexCount=kPageFaces*3;
        device->GetRaytracingAccelerationStructurePrebuildInfo(&bottom,&pi);
        if(!UnitHull())return false;
        tri.VertexCount=kHullVertices;
        device->GetRaytracingAccelerationStructurePrebuildInfo(&bottom,&hi);
        tri.VertexCount=kMaxExtra*3;
        device->GetRaytracingAccelerationStructurePrebuildInfo(&bottom,&wi);
        tri.VertexCount=kVisibleTriangles*3;
        device->GetRaytracingAccelerationStructurePrebuildInfo(&bottom,&bi);
        device->GetRaytracingAccelerationStructurePrebuildInfo(&top,&ti);
        const auto state=D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE;
        // Partition scratch so screen BLAS, world BLAS, hull BLAS and all
        // kPageWrites page BLAS builds execute in parallel with a single
        // batched UAV barrier before TLAS build (TLAS reuses offset 0).
        const UINT64 blasScratch=AlignAs(bi.ScratchDataSizeInBytes);
        const UINT64 worldScratch=AlignAs(wi.ScratchDataSizeInBytes);
        const UINT64 hullScratch=AlignAs(hi.ScratchDataSizeInBytes);
        scratchWorldOffset=blasScratch;
        scratchHullOffset=scratchWorldOffset+worldScratch;
        scratchPageOffset=scratchHullOffset+hullScratch;
        scratchPageStride=AlignAs(pi.ScratchDataSizeInBytes);
        const UINT64 oldScratch=(std::max)(scratchPageOffset,AlignAs(oldTop.ScratchDataSizeInBytes));
        const UINT64 totalScratch=(std::max)(scratchPageOffset+(kPageWrites+PageQuota::maxWrites)*scratchPageStride,AlignAs(ti.ScratchDataSizeInBytes));
        if(!Buffer(bi.ResultDataMaxSizeInBytes,D3D12_HEAP_TYPE_DEFAULT,state,blas) ||
           !Buffer(wi.ResultDataMaxSizeInBytes,D3D12_HEAP_TYPE_DEFAULT,state,worldBlas) ||
           !Buffer(hi.ResultDataMaxSizeInBytes,D3D12_HEAP_TYPE_DEFAULT,state,hullBlas))return false;
        // Select a supported TLAS on the cold worker. Failure at any
        // extended tier must leave the original descriptor budget intact.
        for(unsigned cap:{kMaxInstances,4096u,3072u,kBaseInstances}) {
            top.NumDescs=2+cap+kPageInstances;
            device->GetRaytracingAccelerationStructurePrebuildInfo(&top,&ti);
            const auto scratch=(std::max)(totalScratch,AlignAs(ti.ScratchDataSizeInBytes));
            if(Buffer(ti.ResultDataMaxSizeInBytes,D3D12_HEAP_TYPE_DEFAULT,state,tlas,cap!=kBaseInstances) &&
               Buffer(scratch,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,workspace,cap!=kBaseInstances)) {
                coverage.capacity=cap;break;
            }
            tlas.Reset();workspace.Reset();
        }
        if(!coverage.capacity)return false;
        workspaceBytes=workspace->GetDesc().Width;
        // Reserve all GPU storage on the cold worker. A refused page
        // pool leaves the original, independently valid scene enabled.
        pageStride=AlignAs(pi.ResultDataMaxSizeInBytes);
        const auto allocated=[&](ID3D12Resource* r,UINT64 width=0) {
            auto desc=r->GetDesc();if(width)desc.Width=width;
            return device->GetResourceAllocationInfo(0,1,&desc).SizeInBytes;
        };
        const auto oldUpload=kOldExtra+sizeof(Triangle)*kMaxExtra;
        pages.info.allocated=kFrames*(allocated(slots[0].source.Get())-allocated(slots[0].source.Get(),oldUpload))+
            allocated(tlas.Get())-allocated(tlas.Get(),oldTop.ResultDataMaxSizeInBytes)+
            allocated(workspace.Get())-allocated(workspace.Get(),oldScratch);
        if(pageStride && scratchPageStride &&
           Buffer(kPageCount*kPageBytes,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COMMON,pageVertices,true) &&
           Buffer(kPageCount*pageStride,D3D12_HEAP_TYPE_DEFAULT,state,pageBlas,true)) {
            pages.info.allocated+=allocated(pageVertices.Get())+allocated(pageBlas.Get());
        } else {
            pageVertices.Reset();pageBlas.Reset();
        }
        return true;
    }
    bool Programs(const std::atomic<bool>& cancelled,Progress& stage) noexcept {
        stage.store("select pipelines",std::memory_order_relaxed);
        std::shared_ptr<Pipelines> candidate,prior;
        try {candidate=std::make_shared<Pipelines>();}
        catch(...) {return Ok(E_OUTOFMEMORY,"DXR pipeline ownership");}
        candidate->device=device;
        {
            // Never hold the global lock over a driver call. Waiting for a
            // compiler on one adapter cannot stall a different adapter.
            Exclusive guard(cacheLock);
            prior=lastPrograms.lock();
            if(prior && prior->device.Get()==device.Get())programs=prior;
            else {programs=candidate;lastPrograms=programs;}
        }
        prior.reset();candidate.reset();
        stage.store("waiting for same-device pipeline",std::memory_order_relaxed);
        Exclusive guard(programs->creation);
        if(cancelled.load(std::memory_order_relaxed))return false;
        if(programs->trace) {
            reusedPrograms.fetch_add(1,std::memory_order_relaxed);
            return true;
        }
        stage.store("root signature",std::memory_order_relaxed);
        if(!programs->root && !Ok(device->CreateRootSignature(0,gMesh,sizeof(gMesh),
              IID_PPV_ARGS(&programs->root)),"DXR root signature"))return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature=programs->root.Get();desc.CS={gMesh,sizeof(gMesh)};
        stage.store("mesh PSO",std::memory_order_relaxed);
        if(cancelled.load(std::memory_order_relaxed) || (!programs->buildMesh &&
           !Ok(device->CreateComputePipelineState(&desc,IID_PPV_ARGS(&programs->buildMesh)),"DXR mesh pipeline")))return false;
        desc.CS={gTrace,sizeof(gTrace)};
        stage.store("trace PSO",std::memory_order_relaxed);
        if(cancelled.load(std::memory_order_relaxed) ||
           !Ok(device->CreateComputePipelineState(&desc,IID_PPV_ARGS(&programs->trace)),"DXR tracing pipeline"))return false;
        compiledPrograms.fetch_add(1,std::memory_order_relaxed);
        return true;
    }
    // Worker thread. No graphics device, immediate context or owner object is
    // available here. A reset can abandon the whole result at any point.
    bool Build(IDXGIAdapter* adapter,const std::atomic<bool>& cancelled,Progress& stage) noexcept {
        if(cancelled.load(std::memory_order_relaxed))return false;
        stage.store("load runtime",std::memory_order_relaxed);
        library.dll=LoadLibraryExW(L"d3d12.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!library.dll)return Ok(E_NOINTERFACE,"D3D12 runtime");
        const FARPROC symbol=GetProcAddress(library.dll,"D3D12CreateDevice");
        decltype(&D3D12CreateDevice) create=nullptr;
        static_assert(sizeof(symbol)==sizeof(create));
        std::memcpy(&create,&symbol,sizeof(create));
        if(!create)return Ok(E_NOINTERFACE,"D3D12CreateDevice entry");
        stage.store("create device",std::memory_order_relaxed);
        if(!Ok(create(adapter,D3D_FEATURE_LEVEL_12_0,IID_PPV_ARGS(&device)),"DX12 same adapter") ||
           cancelled.load(std::memory_order_relaxed))return false;
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
        if(!Ok(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5,&options,sizeof(options)),"DXR tier"))return false;
        if(options.RaytracingTier<D3D12_RAYTRACING_TIER_1_1)return Ok(DXGI_ERROR_UNSUPPORTED,"DXR 1.1 unavailable");
        // DXGI residency is optional. No query failure disables the original scene.
        (void)adapter->QueryInterface(IID_PPV_ARGS(&pool.adapter));
        if(!Programs(cancelled,stage) || cancelled.load(std::memory_order_relaxed))return false;
        stage.store("create queue and fences",std::memory_order_relaxed);
        // Hardware Async Compute queue: every DXR build, copy and trace
        // command is compute-queue legal, overlapping with D3D11 3D passes.
        D3D12_COMMAND_QUEUE_DESC q{};q.Type=D3D12_COMMAND_LIST_TYPE_COMPUTE;
        if(!Ok(device->CreateCommandQueue(&q,IID_PPV_ARGS(&queue)),"DXR queue") ||
           !Ok(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence)),"DXR fence"))return false;
        if(!Ok(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&producer)),"DXR producer fence"))return false;
        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;heapDesc.NumDescriptors=(2+kExtraBanks)*kFrames;
        heapDesc.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if(!Ok(device->CreateDescriptorHeap(&heapDesc,IID_PPV_ARGS(&descriptors)),"DXR descriptors"))return false;
        const UINT increment=device->GetDescriptorHandleIncrementSize(heapDesc.Type);
        auto handle=descriptors->GetCPUDescriptorHandleForHeapStart();
        auto table=descriptors->GetGPUDescriptorHandleForHeapStart();
        stage.store("create shared images",std::memory_order_relaxed);
        for(auto& slot:slots) {
            if(cancelled.load(std::memory_order_relaxed) || !Texture(slot.input,true) || !Texture(slot.output,false))return false;
            slot.sourceTable=table;
            device->CreateShaderResourceView(slot.input.texture.Get(),nullptr,handle);
            handle.ptr+=increment;table.ptr+=increment;
            slot.resultTable=table;
            device->CreateUnorderedAccessView(slot.output.texture.Get(),nullptr,nullptr,handle);
            handle.ptr+=increment;table.ptr+=increment;
            slot.bankStart=handle;slot.bankTable=table;
            handle.ptr+=kExtraBanks*increment;table.ptr+=kExtraBanks*increment;
        }
        stage.store("create upload slots",std::memory_order_relaxed);
        const D3D12_RANGE noRead{};
        for(auto& s:slots) {
            void* mapped=nullptr;
            if(cancelled.load(std::memory_order_relaxed) ||
               !Ok(device->CreateCommandAllocator(q.Type,IID_PPV_ARGS(&s.allocator)),"DXR allocator") ||
               !Buffer(kUpload,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ,s.source) ||
               !Ok(s.source->Map(0,&noRead,&mapped),"DXR upload map"))return false;
            s.mapped=static_cast<unsigned char*>(mapped);
        }
        stage.store("allocate scene",std::memory_order_relaxed);
        return Ok(device->CreateCommandList1(0,q.Type,D3D12_COMMAND_LIST_FLAG_NONE,IID_PPV_ARGS(&list)),"DXR list") &&
               !cancelled.load(std::memory_order_relaxed) && Scene() && !cancelled.load(std::memory_order_relaxed) && Prime(stage);
    }
    // Some drivers defer the costly part of shader setup until the first
    // ExecuteCommandLists. Exercise a real mesh, BLAS/TLAS and trace on the
    // private compute queue before publication. This dispatch neither advances
    // the shared fences nor seeds history with a synthetic frame.
    bool Prime(Progress& stage) noexcept {
        stage.store("record warmup",std::memory_order_relaxed);
        ComPtr<ID3D12Fence> done;
        if(!Ok(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&done)),"DXR warmup fence"))return false;
        const auto texDesc=slots[0].input.texture->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
        UINT numRows=0;
        UINT64 rowBytes=0,totalBytes=0;
        device->GetCopyableFootprints(&texDesc,0,1,0,&fp,&numRows,&rowBytes,&totalBytes);
        ComPtr<ID3D12Resource> warmupInput;
        if(!Buffer(totalBytes,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ,warmupInput))return false;
        const D3D12_RANGE noRead{};
        void* raw=nullptr;
        if(!Ok(warmupInput->Map(0,&noRead,&raw),"DXR warmup upload"))return false;
        const std::uint16_t pixel[4]={FloatToHalf(kWarmupClear.Color[0]),FloatToHalf(kWarmupClear.Color[1]),
                                      FloatToHalf(kWarmupClear.Color[2]),FloatToHalf(kWarmupClear.Color[3])};
        auto* base=static_cast<unsigned char*>(raw)+fp.Offset;
        for(UINT y=0;y<numRows;++y) {
            auto* dst=reinterpret_cast<std::uint16_t*>(base+std::size_t(y)*fp.Footprint.RowPitch);
            for(UINT x=0;x<kWidth;++x)std::memcpy(dst+x*4,pixel,sizeof(pixel));
        }
        warmupInput->Unmap(0,nullptr);
        Camera sample{};
        sample.projection[0]=.5625f;sample.projection[1]=1.f;
        sample.light[0]=.6f;sample.light[2]=.8f;sample.light[3]=1.f;
        sample.up[1]=1.f;sample.up[3]=-1.f;
        for(unsigned i=0;i<16;i+=5)sample.view[i]=1.f;
        if(!Record(slots[0],sample,nullptr,warmupInput.Get(),&fp))return false;
        stage.store("submit warmup",std::memory_order_relaxed);
        ID3D12CommandList* commands[]{list.Get()};
        queue->ExecuteCommandLists(1,commands);
        // Only the private worker waits. This queue has no outside dependency.
        stage.store("warmup fence",std::memory_order_relaxed);
        const bool signalled=Ok(queue->Signal(done.Get(),1),"DXR warmup signal");
        if(!signalled || !Ok(done->SetEventOnCompletion(1,nullptr),"DXR warmup completion")) {
            // The worker never publishes this queue for rendering. Keep its
            // private upload and completion evidence until retirement too.
            failedWarmup=std::move(warmupInput);
            fence=std::move(done);
            slots[0].unsignalled=!signalled;
            serial=1;
            return false;
        }
        hullVertices.Reset(); // private queue finished the immutable build
        return Ok(device->GetDeviceRemovedReason(),"DXR device lost during warmup");
    }
    // Render thread, after the worker has transferred exclusive ownership.
    // Even a SINGLETHREADED D3D11 device stays entirely on this thread.
    bool AttachFences() noexcept {
        if(!Ok(graphics->GetDeviceRemovedReason(),"DX11 device lost") ||
           !Ok(device->GetDeviceRemovedReason(),"DXR device lost"))return false;
        HANDLE share=nullptr;
        if(!Ok(device->CreateSharedHandle(fence.Get(),nullptr,GENERIC_ALL,nullptr,&share),"DXR fence handle"))return false;
        const HRESULT opened=graphics->OpenSharedFence(share,IID_PPV_ARGS(&sharedFence));CloseHandle(share);
        if(!Ok(opened,"DX11 fence import") ||
           !Ok(device->CreateSharedHandle(producer.Get(),nullptr,GENERIC_ALL,nullptr,&share),"DXR producer handle"))return false;
        const HRESULT imported=graphics->OpenSharedFence(share,IID_PPV_ARGS(&produced));CloseHandle(share);
        return Ok(imported,"DX11 producer import");
    }
    // Spread shared texture imports over frames so the first actual pack
    // and producer signal have their own slot.
    void AttachNext() noexcept {
        reason=S_FALSE;
        if(!attached && !AttachFences())return;
        auto& slot=slots[attached];
        if(Import(slot.input,true) && Import(slot.output,false) &&
           Ok(graphics->CreateRenderTargetView(slot.input.alias.Get(),nullptr,&slot.pack),"DX11 packing RTV"))++attached;
    }
    void BindBanks(Slot& s) noexcept {
        const auto generation=s.extended ? s.extended->generation : 0;
        if(generation==s.boundGeneration)return;
        // Each frame owns its range until its GPU fence. Never change
        // an earlier draw's descriptor while appending a bank.
        auto handle=s.bankStart;
        const auto step=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
        view.Format=DXGI_FORMAT_UNKNOWN;
        view.Buffer.StructureByteStride=12;
        for(unsigned i=0;i<kExtraBanks;++i) {
            const auto* bank=s.extended ? s.extended->banks[i].get() : nullptr;
            view.Buffer.NumElements=bank ? bank->slots*kPageFaces*3 : 1;
            device->CreateShaderResourceView(bank ? bank->vertices.Get() : nullptr,&view,handle);
            handle.ptr+=step;
        }
        s.boundGeneration=generation;
    }
    bool Record(Slot& s,const Camera& camera,const Triangle* triangles,ID3D12Resource* warmupInput=nullptr,
                const D3D12_PLACED_SUBRESOURCE_FOOTPRINT* warmupFootprint=nullptr,
                const Actor* actors=nullptr,unsigned actorCount=0,const Snapshot& snapshot={}) noexcept {
        // The screen reconstruction changes every frame. World geometry
        // stays in local coordinates, with the view transform on the TLAS
        // instance. Compare owned bytes (the caller may reuse an address).
        const auto next=pageBlas && snapshot ? snapshot->layer : Layer{};
        if(next!=pages.layer)validExtra=next && ExtraCache::Valid(*next);
        if(!pages.Select(next,queuedFrames))return false;
        const auto extra=validExtra && next ? next->extra : ExtraSnapshot{};
        s.observations.reset();s.observed.reset();
        OwnerMask live;
        if(extra && next->guard)live=next->guard->Live(GetTickCount64())&~snapshot->suppressed;
        const auto others=(camera.additional ? 2u : 1u)+pages.info.instances;
        const auto wanted=TopGrowth(actorCount,extra ? extra->instances : 0u,coverage.capacity,others);
        const auto room=(std::max)(coverage.capacity,wanted)+kActorExtras-others;
        const auto spare=actorCount<room ? room-actorCount : 0u;
        const auto demand=DemandPages(extra,spare);
        const bool provisional=extra && extra->residentOnly;
        s.extended=provisional ? pool.current :
            pool.Request(device.Get(),pageStride,demand,extra && spare && !extra->references.empty(),wanted,workspaceBytes);
        const auto activeLimit=pool.upper ? (std::max)(pool.upper->capacity,coverage.capacity) : coverage.capacity;
        const bool settled=pages.info.active==pages.info.planned;
        auto* extended=s.extended ? &s.extended->cache : nullptr;
        if(extended)extended->Select(extra,s.extended->slots,PageQuota::Streaming(pages,queuedFrames));
        BindBanks(s);
        pages.info.addedPages=extended ? extended->active : 0u;
        pages.info.addedBuilds=extended ? extended->built : 0u;
        pages.info.addedInstances=pages.info.addedTriangles=0;
        pages.info.extraBytes=(s.extended ? s.extended->bytes : 0u)+(pool.upper ? pool.upper->bytes : 0u);
        if(snapshot && extra) {
            snapshot->extendedSlots.count.store(s.extended ? s.extended->slots : 0u,std::memory_order_relaxed);
            snapshot->extendedBytes.count.store(pages.info.extraBytes,std::memory_order_relaxed);
            snapshot->extendedStatus.count.store(static_cast<unsigned>(pool.status),std::memory_order_relaxed);
            snapshot->bankCount.count.store(s.extended ? s.extended->layout.count : 0u,std::memory_order_relaxed);
            snapshot->treeEntries.count.store(activeLimit+kActorExtras,std::memory_order_relaxed);
        }
        const std::size_t bytes=camera.additional*sizeof(Triangle);
        // Holding the immutable publication prevents address reuse. Skip
        // all comparisons on unchanged frames. A fresh object with equal
        // bytes still shares the BLAS. Unowned input is copied on change.
        rebuilt=false;
        if(bytes && (!snapshot || world!=snapshot)) {
            rebuilt=!world || camera.additional!=world->size() || std::memcmp(world->data(),triangles,bytes)!=0;
            if(snapshot)world=snapshot;
            else if(rebuilt) {
                try {world=std::make_shared<const rays::Scene>(triangles,triangles+camera.additional);}
                catch(...) {return Ok(E_OUTOFMEMORY,"DXR geometry snapshot");}
            }
            if(rebuilt)++revision;
        }
        const auto grow=[&](unsigned desired,UINT64& retry) {
                if(serial<retry)return false;
                ComPtr<ID3D12Resource> larger;
                const auto size=std::size_t(desired+kActorExtras)*kDescriptorBytes;
                D3D12_RANGE empty{};
                void* mapped=nullptr;
                if(!Buffer(size,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ,larger,true) ||
                   FAILED(larger->Map(0,&empty,&mapped))) {
                    ++coverage.allocationFailures;retry=serial+120;return false;
                }
                // The ring slot is retired. Keep the base upload intact,
                // including its world revision, until the extension exists.
                ++coverage.grownSlots;
                if(s.actorSource)coverage.extraUploadBytes-=s.actorSource->GetDesc().Width;
                s.FreeExtra();
                coverage.extraUploadBytes+=size;
                s.actorSource=std::move(larger);
                s.actorMapped=static_cast<unsigned char*>(mapped);
                return true;
            };
        const auto core=PlaceActors(actorCount,coverage.capacity,others,bytes,s.reserved,
            [&](unsigned desired){return grow(desired,s.retry);});
        const auto extraPoses=settled && extra && core.count==actorCount ?
            static_cast<unsigned>(extra->references.size())+(extended ? extended->instances : 0u) : 0u;
        const auto layout=AddStaticPoses(core,extraPoses,activeLimit,others,bytes,s.reserved,
            [&](unsigned desired){return !provisional && pool.status==PoolStatus::available && grow(desired,s.retryExtra);});
        actorCount=s.delivered=core.count;
        if(layout.tail && !bytes)s.uploaded=0; // a hidden world can return with the same revision
        const bool upload=bytes && s.uploaded!=revision;
        top.NumDescs=others+actorCount;
        top.InstanceDescs=layout.external ? s.actorSource->GetGPUVirtualAddress() :
            s.source->GetGPUVirtualAddress()+layout.offset;
        PageStaging stage;
        for(unsigned i=0;i<pages.info.built;++i) {
            const auto n=pages.entries[pages.writes[i]].page->faces.size();
            if(!stage.Add(static_cast<unsigned>(n),stage.primary[i]))return Ok(E_INVALIDARG,"DXR primary page range");
        }
        for(unsigned i=0;i<pages.info.addedBuilds;++i) {
            const auto n=extended->entries[extended->writes[i]].page->faces.size();
            if(!stage.Add(static_cast<unsigned>(n),stage.extra[i]))return Ok(E_INVALIDARG,"DXR extra page range");
        }
        unsigned char* const data=s.mapped;
        if(!data)return Ok(E_POINTER,"camera upload");
        std::memcpy(data,&camera,sizeof(camera));
        // Write once to the persistently mapped upload heap. Never read or
        // update bitfields there. The producer/consumer fences protect this slot.
        auto* cursor=layout.external ? s.actorMapped : static_cast<unsigned char*>(data)+layout.offset;
        D3D12_RAYTRACING_INSTANCE_DESC desc{};
        desc.Transform[0][0]=desc.Transform[1][1]=desc.Transform[2][2]=1.f;
        desc.InstanceMask=kScreenMask;desc.AccelerationStructure=blas->GetGPUVirtualAddress();
        std::memcpy(cursor,&desc,sizeof(desc));cursor+=sizeof(desc);
        if(bytes) {
            desc.InstanceID=1;desc.InstanceMask=kWorldMask;desc.AccelerationStructure=worldBlas->GetGPUVirtualAddress();
            for(int row=0;row<3;++row)for(int col=0;col<4;++col)desc.Transform[row][col]=camera.view[4*col+row];
            std::memcpy(cursor,&desc,sizeof(desc));cursor+=sizeof(desc);
        }
        desc.InstanceMask=kBoneMask;desc.AccelerationStructure=hullBlas->GetGPUVirtualAddress();
        for(unsigned i=0;i<actorCount;++i) {
            const auto& actor=actors[i];
            desc.InstanceID=2u+(actor.material&3u);
            InstanceTransform(actor,camera.view,desc.Transform);
            std::memcpy(cursor,&desc,sizeof(desc));cursor+=sizeof(desc);
        }
        desc.InstanceMask=kPageMask;
        for(unsigned i=0;i<pages.info.planned;++i) {
            const auto slot=pages.mapping[i];
            if(slot==PageCache::missing)continue;
            desc.InstanceID=kPageTag+slot*kPageFaces;
            desc.AccelerationStructure=pageBlas->GetGPUVirtualAddress()+slot*pageStride;
            for(const auto& pose:pages.layer->pages[i]->poses) {
                InstanceTransform(pose,camera.view,desc.Transform);
                std::memcpy(cursor,&desc,sizeof(desc));cursor+=sizeof(desc);
            }
        }
        // Append after the complete original prefix. Existing pages can
        // take extra placements even with no new local-memory allocation.
        unsigned additional=layout.count-actorCount,withdrawn=0;
        s.withdrawnFaces=0;
        const auto append=[&](unsigned id,UINT64 address,const Actor& pose,unsigned faces) {
            desc.InstanceID=id;desc.AccelerationStructure=address;
            InstanceTransform(pose,camera.view,desc.Transform);
            std::memcpy(cursor,&desc,sizeof(desc));cursor+=sizeof(desc);
            --additional;++pages.info.addedInstances;pages.info.addedTriangles+=faces;
        };
        if(extra && additional)for(const auto& ref:extra->references) {
            if(!additional)break;
            const auto slot=pages.mapping[ref.page];
            append(kPageTag+slot*kPageFaces,pageBlas->GetGPUVirtualAddress()+slot*pageStride,
                   ref.pose,static_cast<unsigned>(next->pages[ref.page]->faces.size()));
        }
        if(extended)for(unsigned i=0;i<extended->planned && additional;++i) {
            const auto slot=extended->mapping[i];
            if(slot==ExtraCache::missing)continue;
            const auto& page=*extra->pages[i];
            const auto& location=s.extended->layout.locations[slot];
            const auto& bank=*s.extended->banks[location.bank];
            for(std::size_t j=0;j<page.poses.size() && additional;++j) {
                if(!page.Admit(j,live,s.observed)){++withdrawn;s.withdrawnFaces+=static_cast<unsigned>(page.faces.size());continue;}
                append(location.Instance(),bank.blas->GetGPUVirtualAddress()+location.local*pageStride,
                       page.poses[j],static_cast<unsigned>(page.faces.size()));
            }
        }
        if(s.observed.any())s.observations=next->guard;
        top.NumDescs+=pages.info.addedInstances;
        s.upper=top.NumDescs>coverage.capacity+kActorExtras ? pool.upper : nullptr;
        auto* topTarget=s.upper ? s.upper->tree.Get() : tlas.Get();
        if(snapshot && extra)snapshot->invalidExtra.count.store(withdrawn,std::memory_order_relaxed);
        for(unsigned i=0;i<pages.info.addedBuilds;++i) {
            const auto& faces=extended->entries[extended->writes[i]].page->faces;
            std::memcpy(static_cast<unsigned char*>(data)+kPageOffset+stage.extra[i],
                        faces.data(),faces.size()*sizeof(LocalFace));
        }
        for(unsigned i=0;i<pages.info.built;++i) {
            const auto& faces=pages.entries[pages.writes[i]].page->faces;
            std::memcpy(static_cast<unsigned char*>(data)+kPageOffset+stage.primary[i],faces.data(),faces.size()*sizeof(LocalFace));
        }
        if(upload) {
            std::memcpy(data+kExtraOffset,triangles,bytes);
            s.uploaded=revision;
        }
        if(!Ok(s.allocator->Reset(),"DXR allocator reset") ||
           !Ok(list->Reset(s.allocator.Get(),programs->buildMesh.Get()),"DXR list reset"))return false;
        const auto common=D3D12_RESOURCE_STATE_COMMON;
        const auto uav=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        const auto readOnly=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        auto inputState=common;
        if(warmupInput && warmupFootprint) {
            inputState=D3D12_RESOURCE_STATE_COPY_DEST;
            const auto copyDst=Change(s.input.texture.Get(),common,inputState);
            list->ResourceBarrier(1,&copyDst);
            D3D12_TEXTURE_COPY_LOCATION dstLoc{},srcLoc{};
            dstLoc.pResource=s.input.texture.Get();dstLoc.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            srcLoc.pResource=warmupInput;srcLoc.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            srcLoc.PlacedFootprint=*warmupFootprint;
            list->CopyTextureRegion(&dstLoc,0,0,0,&srcLoc,nullptr);
        }
        D3D12_RESOURCE_BARRIER begin[3]{Change(s.input.texture.Get(),inputState,readOnly),
                                        Change(s.output.texture.Get(),common,uav),{}};
        UINT beginCount=2;
        if(pages.info.built)begin[beginCount++]=Change(pageVertices.Get(),common,D3D12_RESOURCE_STATE_COPY_DEST);
        list->ResourceBarrier(beginCount,begin);
        ID3D12DescriptorHeap* heaps[]{descriptors.Get()};
        list->SetDescriptorHeaps(1,heaps);
        list->SetComputeRootSignature(programs->root.Get());
        list->SetComputeRootConstantBufferView(0,s.source->GetGPUVirtualAddress());
        list->SetComputeRootShaderResourceView(1,topTarget->GetGPUVirtualAddress());
        list->SetComputeRootShaderResourceView(2,s.source->GetGPUVirtualAddress()+kExtraOffset);
        list->SetComputeRootDescriptorTable(3,s.sourceTable);
        list->SetComputeRootUnorderedAccessView(4,vertices->GetGPUVirtualAddress());
        list->SetComputeRootDescriptorTable(5,s.resultTable);
        if(pages.info.built) {
            for(unsigned i=0;i<pages.info.built;++i) {
                const unsigned slot=pages.writes[i];
                const auto size=pages.entries[slot].page->faces.size()*sizeof(LocalFace);
                list->CopyBufferRegion(pageVertices.Get(),slot*kPageBytes,s.source.Get(),kPageOffset+stage.primary[i],size);
            }
            const auto copyDone=Change(pageVertices.Get(),D3D12_RESOURCE_STATE_COPY_DEST,readOnly);
            list->ResourceBarrier(1,&copyDone);
        }
        if(pages.info.addedBuilds) {
            std::array<bool,kExtraBanks> touched{};
            for(unsigned i=0;i<pages.info.addedBuilds;++i) {
                const auto slot=extended->writes[i];
                const auto& location=s.extended->layout.locations[slot];
                auto* dest=s.extended->banks[location.bank]->vertices.Get();
                if(!touched[location.bank]) {
                    auto copy=Change(dest,common,D3D12_RESOURCE_STATE_COPY_DEST);
                    list->ResourceBarrier(1,&copy);
                    touched[location.bank]=true;
                }
                const auto size=extended->entries[slot].page->faces.size()*sizeof(LocalFace);
                list->CopyBufferRegion(dest,location.local*kPageBytes,s.source.Get(),
                    kPageOffset+stage.extra[i],size);
            }
            for(unsigned i=0;i<s.extended->layout.count;++i)if(touched[i]) {
                auto copy=Change(s.extended->banks[i]->vertices.Get(),D3D12_RESOURCE_STATE_COPY_DEST,readOnly);
                list->ResourceBarrier(1,&copy);
            }
        }
        list->SetComputeRootShaderResourceView(6,(pageVertices ? pageVertices.Get() : s.source.Get())->GetGPUVirtualAddress());
        list->SetComputeRootDescriptorTable(7,s.bankTable);
        static_assert(kVisibleTriangles%128==0);
        const UINT count=kVisibleTriangles+(rebuilt ? camera.additional : 0);
        list->Dispatch((count+127)/128,1,1);
        const auto ready=Change(vertices.Get(),uav,readOnly);
        list->ResourceBarrier(1,&ready);
        // Build all dirty BLASes concurrently using disjoint scratch slices,
        // then synchronize once with targeted UAV barriers before TLAS build.
        const auto scratchBase=workspace->GetGPUVirtualAddress();
        D3D12_RESOURCE_BARRIER blasBarriers[5]{};
        UINT blasBarrierCount=0;
        geometry.Triangles.VertexBuffer.StartAddress=vertices->GetGPUVirtualAddress();
        geometry.Triangles.VertexCount=kVisibleTriangles*3;
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC make{};
        make.ScratchAccelerationStructureData=scratchBase;
        make.Inputs=bottom;make.DestAccelerationStructureData=blas->GetGPUVirtualAddress();
        list->BuildRaytracingAccelerationStructure(&make,0,nullptr);
        blasBarriers[blasBarrierCount++]=UavBarrier(blas.Get());
        if(rebuilt) {
            geometry.Triangles.VertexBuffer.StartAddress+=kVisibleTriangles*3*12;
            geometry.Triangles.VertexCount=camera.additional*3;
            make.ScratchAccelerationStructureData=scratchBase+scratchWorldOffset;
            make.Inputs=bottom;make.DestAccelerationStructureData=worldBlas->GetGPUVirtualAddress();
            list->BuildRaytracingAccelerationStructure(&make,0,nullptr);
            blasBarriers[blasBarrierCount++]=UavBarrier(worldBlas.Get());
        }
        if(hullVertices) { // private warmup only
            geometry.Triangles.VertexBuffer.StartAddress=hullVertices->GetGPUVirtualAddress();
            geometry.Triangles.VertexCount=kHullVertices;
            make.ScratchAccelerationStructureData=scratchBase+scratchHullOffset;
            make.Inputs=bottom;make.DestAccelerationStructureData=hullBlas->GetGPUVirtualAddress();
            list->BuildRaytracingAccelerationStructure(&make,0,nullptr);
            blasBarriers[blasBarrierCount++]=UavBarrier(hullBlas.Get());
        }
        for(unsigned i=0;i<pages.info.built;++i) {
            const auto slot=pages.writes[i];
            geometry.Triangles.VertexBuffer.StartAddress=pageVertices->GetGPUVirtualAddress()+slot*kPageBytes;
            geometry.Triangles.VertexCount=static_cast<UINT>(pages.entries[slot].page->faces.size())*3;
            make.ScratchAccelerationStructureData=scratchBase+scratchPageOffset+i*scratchPageStride;
            make.Inputs=bottom;
            make.DestAccelerationStructureData=pageBlas->GetGPUVirtualAddress()+slot*pageStride;
            list->BuildRaytracingAccelerationStructure(&make,0,nullptr);
        }
        for(unsigned i=0;i<pages.info.addedBuilds;++i) {
            const auto slot=extended->writes[i];
            const auto& location=s.extended->layout.locations[slot];
            const auto& bank=*s.extended->banks[location.bank];
            geometry.Triangles.VertexBuffer.StartAddress=bank.vertices->GetGPUVirtualAddress()+location.local*kPageBytes;
            geometry.Triangles.VertexCount=static_cast<UINT>(extended->entries[slot].page->faces.size())*3;
            make.ScratchAccelerationStructureData=scratchBase+scratchPageOffset+(pages.info.built+i)*scratchPageStride;
            make.Inputs=bottom;
            make.DestAccelerationStructureData=bank.blas->GetGPUVirtualAddress()+location.local*pageStride;
            list->BuildRaytracingAccelerationStructure(&make,0,nullptr);
        }
        if(pages.info.addedBuilds) {
            const auto allReady=UavBarrier(nullptr);
            list->ResourceBarrier(1,&allReady);
        } else {
            if(pages.info.built)blasBarriers[blasBarrierCount++]=UavBarrier(pageBlas.Get());
            blasBarriers[blasBarrierCount++]=UavBarrier(workspace.Get());
            list->ResourceBarrier(blasBarrierCount,blasBarriers);
        }
        make.ScratchAccelerationStructureData=scratchBase;
        if(s.upper && s.upper->workspace)make.ScratchAccelerationStructureData=s.upper->workspace->GetGPUVirtualAddress();
        make.Inputs=top;make.DestAccelerationStructureData=topTarget->GetGPUVirtualAddress();
        list->BuildRaytracingAccelerationStructure(&make,0,nullptr);
        const auto tlasReady=UavBarrier(topTarget);
        list->ResourceBarrier(1,&tlasReady);
        list->SetPipelineState(programs->trace.Get());
        list->Dispatch((kWidth+7)/8,(kHeight+7)/8,1);
        const D3D12_RESOURCE_BARRIER end[]={Change(s.input.texture.Get(),readOnly,common),Change(s.output.texture.Get(),uav,common),
            Change(vertices.Get(),readOnly,uav)};
        list->ResourceBarrier(3,end);
        return Ok(list->Close(),"DXR close");
    }
    bool Dispatch(const Camera& camera,const Triangle* triangles,bool asynchronous,const Actor* actors,unsigned count,const Snapshot& snapshot,
                  const ActorSnapshot& actorSnapshot) noexcept {
        if(!packed || failure)return false;
        packed=false;valid=false;
        if(camera.width!=kWidth || camera.height!=kHeight || camera.additional>kMaxExtra ||
           count>kMaxInstances || (count && !actors) ||
           (actorSnapshot && (actorSnapshot->data()!=actors || actorSnapshot->size()!=count)) ||
           (snapshot && (snapshot->data()!=triangles || snapshot->size()!=camera.additional)) ||
           (camera.additional && !triangles) || camera.bounces>4 || !(std::abs(camera.projection[0])>1.e-6f) ||
           !(std::abs(camera.projection[1])>1.e-6f))return false;
        Slot& s=slots[serial%kFrames];
        if(!Record(s,camera,triangles,nullptr,nullptr,actors,count,snapshot))return false;
        if(!Ok(crew::coverage::Host11(crew::coverage::HostStage::rays,context).Signal(produced.Get(),serial+1),"DX11 signal"))return false;
        if(!asynchronous)crew::coverage::Host11(crew::coverage::HostStage::rays,context).Flush();
        if(!Ok(queue->Wait(producer.Get(),serial+1),"DXR wait"))return false;
        ID3D12CommandList* commands[]{list.Get()};queue->ExecuteCommandLists(1,commands);
        // Mesh reconstruction and inline ray queries. BLAS builds and
        // the private pipeline warmup are not workload dispatches.
        crew::coverage::Count(crew::coverage::Channel::ray_dispatch,crew::coverage::Op::Dispatch,crew::coverage::Path::Extra12,2);
        ++serial; // ExecuteCommandLists already transferred ownership to the GPU.
        s.unsignalled=true;
        if(!Ok(queue->Signal(fence.Get(),serial),"DXR signal"))return false;
        s.unsignalled=false;
        s.complete=serial;
        s.receipt.Submit(snapshot,pages.info.triangles,s.complete,pages.info.addedTriangles);
#ifdef EDF6VehicleCrew_EXPORTS
        static const bool trace=[] {
            wchar_t value[2]{};
            return GetModuleHandleW(L"EDF6Autopilot.dll") &&
                GetEnvironmentVariableW(L"EDF6_DXR_TRACE",value,2)==1 && value[0]==L'1';
        }();
        if(trace && snapshot && snapshot->layer) {
            const auto& audited=snapshot->layer;
            if(auditScene.owner_before(snapshot) || snapshot.owner_before(auditScene)) {
                auditScene=snapshot;++auditRevision;
            }
            s.auditTime=GetTickCount64();s.auditFence=s.complete;
            Log("DXRTRACE submit fence=%llu scene=%llu time_ms=%llu pages=%u primary=%u plan=%u sent=%u invalid=%u "
                "built=%u resident=%u slots=%u actors=%u provisional=%u",
                s.complete,auditRevision,s.auditTime,audited->triangles,pages.info.triangles,
                audited->extra ? audited->extra->triangles : 0u,pages.info.addedTriangles,s.withdrawnFaces,
                pages.info.addedBuilds,pages.info.addedPages,s.extended ? s.extended->slots : 0u,
                s.delivered,audited->extra && audited->extra->residentOnly ? 1u : 0u);
        }
#endif
        if(snapshot && snapshot->layer && snapshot->layer->extra) {
            snapshot->placedExtra.count.store(pages.info.addedInstances,std::memory_order_relaxed);
            snapshot->pageWrites.count.fetch_add(pages.info.addedBuilds,std::memory_order_relaxed);
            snapshot->submissions.count.fetch_add(1,std::memory_order_relaxed);
        }
        s.actors.Submit(actorSnapshot,count,s.delivered,s.complete,coverage);
        s.camera=camera;
        if(asynchronous) {
            const UINT64 done=fence->GetCompletedValue();
            if(done==UINT64_MAX)return Ok(DXGI_ERROR_DEVICE_REMOVED,"DXR device lost");
            shown=nullptr;
            const auto now=GetTickCount64();
            for(auto& slot:slots)
                if(lifetime.Current(slot.complete) && slot.complete<=done &&
                   (!shown || slot.complete>shown->complete) &&
                   (!slot.observations || slot.observations->Covers(slot.observed,now)))shown=&slot;
            // A cold start, slow device or busy ring still presents the
            // current frame. Never queue a DX11 wait for a late ray pass.
            valid=shown && serial-shown->complete<=2;
        } else {
            if(!Ok(crew::coverage::Host11(crew::coverage::HostStage::rays,context).Wait(sharedFence.Get(),serial),"DX11 wait"))return false;
            shown=&s;
            valid=!s.observations || s.observations->Covers(s.observed,GetTickCount64());
        }
        return true;
    }
};

// Each eye owns a startup ticket. The worker has a separate reference to its
// private job, never a pointer to the ticket or renderer. Cancelling a ticket
// cannot block on a driver call, and a late completion has no new owner.
struct Bridge::Pending {
    struct Job {
        std::atomic<unsigned> refs{1};
        std::atomic<bool> cancelled{false},ready{false};
        Progress stage{"worker scheduled"};
        ComPtr<IDXGIAdapter> adapter;
        std::unique_ptr<Impl> result;
        HMODULE module=nullptr;
        ~Job() {
            if(!result || !result->failedWarmup || result->Idle())return;
            auto* entry=result.release();
            entry->retiredNext=Impl::abandoned.load(std::memory_order_relaxed);
            while(!Impl::abandoned.compare_exchange_weak(entry->retiredNext,entry,std::memory_order_release,
                                                         std::memory_order_relaxed)) {}
        }
        void Release() noexcept {
            if(refs.fetch_sub(1,std::memory_order_acq_rel)==1)delete this;
        }
        static DWORD WINAPI Run(void* data) noexcept {
            auto* self=static_cast<Job*>(data);
            const HMODULE module=self->module;
            startedWorkers.fetch_add(1,std::memory_order_relaxed);
            self->result->Build(self->adapter.Get(),self->cancelled,self->stage);
            self->stage.store("release adapter",std::memory_order_relaxed);
            self->adapter.Reset();
            if(self->cancelled.load(std::memory_order_relaxed))cancelledWorkers.fetch_add(1,std::memory_order_relaxed);
            // No further access to result. The render thread may move it now.
            self->ready.store(true,std::memory_order_release);
            self->Release();
            retiredWorkers.fetch_add(1,std::memory_order_relaxed);
            // Hold the plugin while running, including cleanup after a reset.
            // No wait for this thread is necessary during DLL detach.
            FreeLibraryAndExitThread(module,0);
        }
    };
    ComPtr<ID3D11Device5> graphics;
    ComPtr<ID3D11DeviceContext4> context;
    Job* job=new(std::nothrow) Job();
    ~Pending() {
        if(job) {
            job->cancelled.store(true,std::memory_order_relaxed);
            job->Release();
        }
    }
    bool Start(ID3D11DeviceContext* c,std::unique_ptr<Impl>& state) noexcept {
        if(!job)return state->Ok(E_OUTOFMEMORY,"DXR startup job");
        ComPtr<ID3D11Device> base;
        ComPtr<IDXGIDevice> dxgi;
        c->GetDevice(&base);
        if(!state->Ok(c->QueryInterface(IID_PPV_ARGS(&context)),"DX11 fence context") ||
           !state->Ok(base.As(&graphics),"DX11 fence device") ||
           !state->Ok(graphics->GetDeviceRemovedReason(),"DX11 device lost") ||
           !state->Ok(base.As(&dxgi),"DXGI device") ||
           !state->Ok(dxgi->GetAdapter(&job->adapter),"DXGI adapter"))return false;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,reinterpret_cast<LPCWSTR>(&Job::Run),&job->module))
            return state->Ok(HRESULT_FROM_WIN32(GetLastError()),"DXR worker module");
        job->result=std::move(state);
        job->refs.fetch_add(1,std::memory_order_relaxed);
        HANDLE thread=CreateThread(nullptr,0,&Job::Run,job,0,nullptr);
        if(!thread) {
            const HRESULT error=HRESULT_FROM_WIN32(GetLastError());
            state=std::move(job->result);
            FreeLibrary(job->module);
            job->Release();
            return state->Ok(error,"DXR worker thread");
        }
        CloseHandle(thread);
        return true;
    }
};
#else
struct Bridge::Impl {};
struct Bridge::Pending {};
#endif
Bridge::Bridge() noexcept=default;
Bridge::~Bridge() noexcept {
    if(moduleDetaching.load(std::memory_order_acquire)) {
        (void)pending_.release();(void)state_.release();
    } else Reset();
}
void Bridge::CancelStartup() noexcept {
    pending_.reset();
#ifdef EDF6_DXR
    if(state_ && state_->reason==S_FALSE)Impl::Retire(std::move(state_));
#endif
}
void Bridge::RetireScene(bool changed) noexcept {
#ifdef EDF6_DXR
    Impl::Collect();
    if(changed) {
        CancelStartup();
        if(state_)state_->EndScene();
    }
    if(state_ && state_->pendingRelease && state_->fence)
        state_->CollectRetired(state_->fence->GetCompletedValue());
#else
    (void)changed;
#endif
}
void Bridge::Reset() noexcept {
    pending_.reset();
#ifdef EDF6_DXR
    Impl::Retire(std::move(state_));
#else
    state_.reset();
#endif
}
#ifdef EDF6_RAYS_TEST
bool Bridge::InjectRetirement(ID3D12Fence** control,bool unsignalled,const bool* removed) noexcept {
    if(!state_ || state_->serial!=1 || !state_->context)return false;
    state_->Drain();
    if(!state_->Idle())return false;
    if(FAILED(state_->device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(control))))return false;
    state_->fence=*control;
    state_->slots[0].unsignalled=unsignalled;
    state_->removedForTest=removed;
    return true;
}
#endif
StartupInfo Bridge::Startup() const noexcept {
    StartupInfo info{};
#ifdef EDF6_DXR
    if(pending_ && pending_->job)info.stage=pending_->job->stage.load(std::memory_order_relaxed);
    else if(state_)info.stage=state_->failure ? state_->failure : state_->attached<kFrames ? "attach DX11 resources" : "ready";
    info.started=startedWorkers.load(std::memory_order_relaxed);
    info.retired=retiredWorkers.load(std::memory_order_relaxed);
    info.cancelled=cancelledWorkers.load(std::memory_order_relaxed);
    info.compiled=compiledPrograms.load(std::memory_order_relaxed);
    info.reused=reusedPrograms.load(std::memory_order_relaxed);
#endif
    return info;
}
bool Bridge::SharesPipelines(const Bridge& other) const noexcept {
#ifdef EDF6_DXR
    return state_ && other.state_ && state_->programs && state_->programs==other.state_->programs;
#else
    (void)other;return false;
#endif
}
ID3D11RenderTargetView* Bridge::Prepare(ID3D11DeviceContext* c) noexcept {
#ifdef EDF6_DXR
    Impl::Collect();
    if(!c || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return nullptr;
    if((pending_ && pending_->context.Get()!=c) ||
       (state_ && state_->context && state_->context.Get()!=c))Reset();
    if(pending_) {
        if(!pending_->job->ready.load(std::memory_order_acquire))return nullptr;
        state_=std::move(pending_->job->result);
        state_->context=std::move(pending_->context);
        state_->graphics=std::move(pending_->graphics);
        pending_.reset();
    }
    if(!state_) {
        state_.reset(new(std::nothrow) Impl());
        if(!state_)return nullptr;
        pending_.reset(new(std::nothrow) Pending());
        if(!pending_)state_->Ok(E_OUTOFMEMORY,"DXR startup");
        else if(!pending_->Start(c,state_))pending_.reset();
        return nullptr;
    }
    auto& s=*state_;
    s.packed=s.valid=false;
    if(s.failure || s.context.Get()!=c)return nullptr;
    if(s.attached<kFrames){s.AttachNext();return nullptr;}
    s.reason=S_OK;
    const UINT64 done=s.fence->GetCompletedValue();
    if(done==UINT64_MAX){s.Ok(DXGI_ERROR_DEVICE_REMOVED,"DXR device lost");return nullptr;}
    s.queuedFrames=done>=s.serial ? 0 : s.serial-done;
    s.CollectRetired(done);
    for(auto& slot:s.slots) {
#ifdef EDF6VehicleCrew_EXPORTS
        slot.ObserveFence(done);
#endif
        slot.receipt.Retire(done);slot.actors.Retire(done,s.coverage);
        if(!slot.unsignalled && slot.complete<=done) {slot.extended.reset();slot.upper.reset();}
    }
    if(s.slots[s.serial%kFrames].complete>done)return nullptr;
    s.packed=true;
    return s.slots[s.serial%kFrames].pack.Get();
#else
    (void)c;return nullptr;
#endif
}
ID3D12Resource* Bridge::PreparedTarget() const noexcept {
#ifdef EDF6_DXR
    if(state_ && state_->packed)return state_->slots[state_->serial%kFrames].input.texture.Get();
#endif
    return nullptr;
}
bool Bridge::Trace(const Camera& camera,const Triangle* extra,bool asynchronous,const Actor* actors,unsigned count,const Snapshot& snapshot,
                   const ActorSnapshot& actorSnapshot) noexcept {
#ifdef EDF6_DXR
    return state_ && state_->Dispatch(camera,extra,asynchronous,actors,count,snapshot,actorSnapshot);
#else
    (void)camera;(void)extra;(void)asynchronous;(void)actors;(void)count;(void)snapshot;(void)actorSnapshot;return false;
#endif
}
ID3D11ShaderResourceView* Bridge::Result() const noexcept {
#ifdef EDF6_DXR
    if(state_ && state_->valid)return state_->shown->output.read.Get();
#endif
    return nullptr;
}
ID3D11ShaderResourceView* Bridge::Input() const noexcept {
#ifdef EDF6_DXR
    if(state_ && state_->valid)return state_->shown->input.read.Get();
#endif
    return nullptr;
}
const Camera* Bridge::History() const noexcept {
#ifdef EDF6_DXR
    if(state_ && state_->valid)return &state_->shown->camera;
#endif
    return nullptr;
}
ActorCoverage Bridge::Coverage() const noexcept {
#ifdef EDF6_DXR
    if(state_)return state_->coverage;
#endif
    return {};
}
PageInfo Bridge::Pages() const noexcept {
#ifdef EDF6_DXR
    if(state_)return state_->pages.info;
#endif
    return {};
}
bool Bridge::WorldRebuilt() const noexcept {
#ifdef EDF6_DXR
    return state_ && state_->rebuilt;
#else
    return false;
#endif
}
unsigned Bridge::Age() const noexcept {
#ifdef EDF6_DXR
    if(state_ && state_->valid)return static_cast<unsigned>(state_->serial-state_->shown->complete);
#endif
    return 0;
}
const char* Bridge::Failure() const noexcept {
#ifdef EDF6_DXR
    if(pending_)return nullptr;
    return state_ ? state_->failure : "no DXR bridge";
#else
    return "built without DXC";
#endif
}
long Bridge::Error() const noexcept {
#ifdef EDF6_DXR
    if(pending_)return S_FALSE;
    if(state_)return state_->reason;
#endif
    return E_NOINTERFACE;
}
} // namespace crew::gpufx::rays
