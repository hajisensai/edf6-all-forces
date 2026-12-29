// Native peer of gpufx_compute.cpp. It owns all fourteen original kernels.
// The DX11 resources remain a complete rollback state at every stage,
// including the intermediate clear/shift/spawn and volume boundaries.
#include "gpufx_compute12_bridge.h"
#include "gpufx_compile_defs.h"
#include "../render_coverage.h"
#ifdef EDF6VehicleCrew_EXPORTS
#include "../plugin_log.h"
#endif
#include <bitset>
#include <cwchar>
#include <atomic>
#include <new>
#include <utility>

namespace crew::gpufx::compute12 {
using namespace detail;
namespace {
std::atomic<std::uint64_t> session{0};
}
Mode RequestedMode(bool debug,bool nativeCompute12) noexcept {
    // Process-local developer switch. Initialization is deliberately
    // independent of eligibility during menu/loading views.
    static const auto mode=[]() noexcept {
        wchar_t setting[16]{};
        const auto n=GetEnvironmentVariableW(L"EDF6_GPUFX_COMPUTE12",setting,16);
        if(n&&n<16) {
            if(!std::wcscmp(setting,L"proof"))return Mode::Proof;
            if(!std::wcscmp(setting,L"native"))return Mode::Native;
        }
        return Mode::Off;
    }();
    // Debug-only proof always wins over both NativeCompute12 and a
    // developer request for native execution. A release configuration
    // never interprets a developer environment variable.
    if(debug && mode!=Mode::Off)return mode;
    return nativeCompute12?Mode::Native:Mode::Off;
}
bool Requested(bool debug,bool nativeCompute12) noexcept {
    return RequestedMode(debug,nativeCompute12)!=Mode::Off;
}
void SetOffline(bool allowed) noexcept {
    auto value=session.load(std::memory_order_acquire);
    while(((value&1u)!=0)!=allowed &&
          !session.compare_exchange_weak(value,value+1,std::memory_order_acq_rel,std::memory_order_acquire)){}
}

namespace {
enum Storage : unsigned { Particles,Instances,Cover,Keys,Sorted,Histogram,Misc,Arguments,
                          Air,Transport,Pressure0,Pressure1,StorageCount };
constexpr UINT kVolumeCells=kCells*2;
struct Layout {UINT stride,num;};
constexpr Layout layouts[StorageCount]={
    {sizeof(GpuParticle),kGpuParticles},{sizeof(Instance),kGpuParticles},{4,kGpuParticles},
    {8,kGpuParticles},{sizeof(Instance),kGpuParticles},{0,kCoverBuckets},{0,4},{0,4},
    {16,kVolumeCells},{16,kVolumeCells},{8,kVolumeCells},{8,kVolumeCells}};
constexpr unsigned kTables=8,kViews=18,kInFlight=8;
constexpr UINT kConstantBytes=32768;
static_assert(kTables*kChunk==kGpuParticles && kTextures==7);
static_assert(kBytes>=kGpuParticles*(sizeof(Instance)+8+4)+16+8+kCoverBuckets*4);
constexpr UINT Aligned(UINT n,UINT a) noexcept {return (n+a-1u)&~(a-1u);}
constexpr UINT Groups(UINT n,UINT group) noexcept {return (n+group-1)/group;}
struct Upload {
    ComPtr<ID3D12Resource> resource;
    UINT bytes=0;
    bool Reserve(ID3D12Device* d,UINT request) noexcept {
        if(resource && bytes>=request)return true;
        if(!request)return false;
        ComPtr<ID3D12Resource> fresh;
        if(!Buffer(d,request,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_FLAG_NONE,&fresh))return false;
        resource=std::move(fresh);bytes=request;
        return true;
    }
    bool Set(ID3D12Device* d,const void* src,UINT size) noexcept {
        if(!size)return true;
        if(!src || !Reserve(d,size))return false;
        const D3D12_RANGE empty{};
        void* out=nullptr;
        if(FAILED(resource->Map(0,&empty,&out)))return false;
        std::memcpy(out,src,size);
        const D3D12_RANGE used{0,size};
        resource->Unmap(0,&used);
        return true;
    }
};
struct Volume {
    ComPtr<ID3D12Resource> field;
    UINT nx=0,nz=0;
    std::uint64_t serial=0;
};
struct Slot {
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12DescriptorHeap> heap;
    Upload inputs,descs,disturbers,cb,wind[kTextures];
    ComPtr<ID3D12Resource> grids[kTextures];
    std::uint64_t fence=0;
    UINT next=0;
    Byte* mapped=nullptr;
    bool recording=false;
    HRESULT Close() noexcept {
        if(!recording||!list)return E_UNEXPECTED;
        recording=false;
        return list->Close();
    }
    void Cancel() noexcept {if(recording)Close();}
    bool Make(ID3D12Device* d) noexcept {
        if(!alloc) {
            D3D12_DESCRIPTOR_HEAP_DESC desc{};
            desc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            desc.NumDescriptors=kTables*kViews;desc.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            if(FAILED(d->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&heap))) ||
               !cb.Reserve(d,kConstantBytes) ||
               FAILED(d->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&alloc))) ||
               FAILED(d->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,alloc.Get(),nullptr,
                                           IID_PPV_ARGS(&list)))||FAILED(list->Close()))return false;
            const D3D12_RANGE empty{};void* data=nullptr;
            if(FAILED(cb.resource->Map(0,&empty,&data)))return false;
            mapped=static_cast<Byte*>(data);
            // b3 may be unused before the first solve. The histogram
            // reset consumes the same range of zeros as the null cbvs.
            std::memset(mapped,0,Aligned(sizeof(BoundaryConstants),256));
        }
        if(!list || !mapped || FAILED(alloc->Reset())||FAILED(list->Reset(alloc.Get(),nullptr)))return false;
        recording=true;
        for(auto& g:grids)g.Reset();
        next=Aligned(sizeof(BoundaryConstants),256);
        return true;
    }
    ~Slot() {if(mapped)cb.resource->Unmap(0,nullptr);}
    template<class T> bool Bind(unsigned reg,const T& data) noexcept {
        constexpr auto bytes=Aligned(sizeof(T),256);
        if(reg>3||next>kConstantBytes-bytes)return false;
        std::memcpy(mapped+next,&data,sizeof(T));
        list->SetComputeRootConstantBufferView(reg,cb.resource->GetGPUVirtualAddress()+next);
        next+=bytes;
        return true;
    }
};
bool UploadGrid(ID3D12Device* device,Slot& slot,Volume& v,unsigned i,const windflow::Grid& grid) noexcept {
    if(!grid.Valid())return false;
    if(v.serial!=grid.serial || v.nx!=grid.nx || v.nz!=grid.nz || !v.field) {
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        d.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;d.SampleDesc.Count=1;d.MipLevels=1;
        d.Width=grid.nx;d.Height=grid.nz;d.DepthOrArraySize=windflow::kLevels+1;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT f{};UINT64 bytes=0;
        device->GetCopyableFootprints(&d,0,1,0,&f,nullptr,nullptr,&bytes);
        auto& upload=slot.wind[i];
        if(!bytes||bytes>UINT_MAX || !upload.Reserve(device,static_cast<UINT>(bytes)))return false;
        const UINT pitch=grid.nx*sizeof(windflow::Value);
        const auto* data=reinterpret_cast<const Byte*>(grid.values.data());
        const D3D12_RANGE none{};void* ptr=nullptr;
        if(FAILED(upload.resource->Map(0,&none,&ptr)))return false;
        auto* out=static_cast<Byte*>(ptr)+f.Offset;
        for(UINT y=0;y<grid.nz*(windflow::kLevels+1);++y)
            std::memcpy(out+static_cast<std::size_t>(y)*f.Footprint.RowPitch,data+y*pitch,pitch);
        upload.resource->Unmap(0,nullptr);
        // A previous slot may still sample its old allocation. Keep that
        // allocation pinned until the corresponding command list retires.
        if(!v.field||v.nx!=grid.nx||v.nz!=grid.nz) {
            D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;
            hp.CreationNodeMask=hp.VisibleNodeMask=1;
            ComPtr<ID3D12Resource> fresh;
            if(FAILED(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,
                                                       nullptr,IID_PPV_ARGS(&fresh))))return false;
            v.field=std::move(fresh);
        } else Transition(slot.list.Get(),v.field.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION src{},dst{};
        src.pResource=upload.resource.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint=f;dst.pResource=v.field.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        slot.list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        Transition(slot.list.Get(),v.field.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        v.serial=grid.serial;v.nx=grid.nx;v.nz=grid.nz;
    }
    slot.grids[i]=v.field;
    return true;
}
} // namespace

struct Solver::Impl {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> shader[kKernels];
    ComPtr<ID3D12Resource> buffers[StorageCount];
    Bridge bridge;
    quality::Drift drift{};
    Slot ring[kInFlight];
    Volume volume[kTextures];
    GpuDesc descriptions[kDescs]{};
    unsigned initialized=0;
    BoundaryConstants boundary{},remembered{};
    std::uint64_t ticket=0;
    UINT stride=0,slotNumber=0;
    UINT64 submitted=0;
    std::bitset<8192> proven[kStages];
    std::bitset<kStages> loggedProof,loggedNative;
    unsigned key=0,stage=0,dispatch[kKernels]{};
    unsigned inject=UINT_MAX;
    bool scene=false,flowValid=false,joined=false;
    HRESULT hr=S_OK;
    const char* problem=nullptr;

    ~Impl() {
        if(!submitted||!device||FAILED(device->GetDeviceRemovedReason()))return;
        auto* const dc=bridge.context.Get();
        // The final CopyTiles consumes the tile pool after the 12 fence.
        // Let the last DX11 reader retire before releasing that mapping.
        if(dc&&SUCCEEDED(bridge.owner->GetDeviceRemovedReason()) &&
           SUCCEEDED(dc->Signal(bridge.before11.Get(),bridge.value+1))) {
            dc->Flush();bridge.before->SetEventOnCompletion(bridge.value+1,nullptr);
        }
        if(bridge.done->GetCompletedValue()<submitted)bridge.done->SetEventOnCompletion(submitted,nullptr);
    }
    bool Fail(const char* where,HRESULT reason=E_FAIL) noexcept {problem=where;hr=reason;return false;}
    bool Check(HRESULT result,const char* where) noexcept {return SUCCEEDED(result)||Fail(where,result);}
    bool Init(ID3D11Device* host,const Program (&code)[kKernels]) noexcept {
        static HMODULE runtime=LoadLibraryExW(L"d3d12.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto create=dx12::Entry<decltype(&D3D12CreateDevice)>(runtime,"D3D12CreateDevice");
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!create||!serialize)return Fail("DX12 runtime");
        ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> adapter;
        D3D12_COMMAND_QUEUE_DESC q{};q.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(!Check(host->QueryInterface(IID_PPV_ARGS(&dxgi)),"DXGI host") ||
           !Check(dxgi->GetAdapter(&adapter),"same adapter") ||
           !Check(create(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)),"compute device") ||
           !Check(device->CreateCommandQueue(&q,IID_PPV_ARGS(&queue)),"compute queue"))return false;
        if(!bridge.Init(host,device.Get()))return Fail("shared resource handoff");
        D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,10,0,0,0},
                                          {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,8,0,0,10}};
        D3D12_ROOT_PARAMETER params[5]{};
        for(UINT i=0;i<4;++i){params[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;params[i].Descriptor={i,0};}
        params[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[4].DescriptorTable={2,ranges};
        D3D12_STATIC_SAMPLER_DESC sampler{};
        sampler.Filter=D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;sampler.MaxAnisotropy=1;
        sampler.ComparisonFunc=D3D12_COMPARISON_FUNC_NEVER;
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        D3D12_ROOT_SIGNATURE_DESC signature{};
        signature.NumParameters=5;signature.pParameters=params;signature.NumStaticSamplers=1;signature.pStaticSamplers=&sampler;
        ComPtr<ID3DBlob> binary;
        if(!Check(serialize(&signature,D3D_ROOT_SIGNATURE_VERSION_1,&binary,nullptr),"compute root serializer")||
           !Check(device->CreateRootSignature(0,binary->GetBufferPointer(),binary->GetBufferSize(),IID_PPV_ARGS(&root)),
                  "compute root"))return false;
        for(unsigned i=0;i<kKernels;++i) {
            if(!code[i].data || !code[i].bytes)return Fail("missing compute bytecode");
            D3D12_COMPUTE_PIPELINE_STATE_DESC ps{};ps.pRootSignature=root.Get();ps.CS={code[i].data,code[i].bytes};
            if(!Check(device->CreateComputePipelineState(&ps,IID_PPV_ARGS(&shader[i])),"compute pipeline"))return false;
        }
        for(unsigned i=0;i<StorageCount;++i) {
            const auto& v=layouts[i];const auto size=v.num*(v.stride?v.stride:4u);
            if(!Buffer(device.Get(),size,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                       &buffers[i]))return Fail("private compute buffers");
        }
        stride=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        return true;
    }
    void ResetScene() noexcept {
        for(auto& s:proven)s.reset();
        loggedProof.reset();loggedNative.reset();
        for(auto& v:volume)v=Volume{};
        boundary={};drift={};flowValid=false;scene=true;
        problem=nullptr;hr=S_OK;
    }
    void Table(Slot& s,const Plan& p,UINT index,UINT start=0,UINT n=0,bool flip=false) noexcept {
        auto handle=s.heap->GetCPUDescriptorHandleForHeapStart();
        handle.ptr+=static_cast<SIZE_T>(index)*kViews*stride;
        const bool air=p.stage==Stage::Air,particles=p.stage==Stage::Advance,view=p.stage==Stage::View;
        const auto structured=[&](ID3D12Resource* src,UINT width,UINT count,UINT first) {
            D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sd.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
            sd.Buffer.StructureByteStride=width;sd.Buffer.FirstElement=first;
            sd.Buffer.NumElements=count?count:1u;
            device->CreateShaderResourceView(count?src:nullptr,&sd,handle);
            handle.ptr+=stride;
        };
        structured(s.inputs.resource.Get(),air?sizeof(windflow::Jet):sizeof(SpawnRecord),air?p.jetCount:n,start);
        structured(s.descs.resource.Get(),sizeof(GpuDesc),(particles||view)?initialized:0,0);
        structured(s.disturbers.resource.Get(),sizeof(Disturber),particles?p.sim->disturbers:0,0);
        for(unsigned i=0;i<kTextures;++i) {
            D3D12_SHADER_RESOURCE_VIEW_DESC sd{};sd.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;
            sd.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;sd.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE3D;
            sd.Texture3D.MipLevels=1;
            device->CreateShaderResourceView(s.grids[i].Get(),&sd,handle);handle.ptr+=stride;
        }
        const unsigned objects[]={Particles,view ? Instances:Air,view ? Cover:Transport,view ? Keys:flip?Pressure1:Pressure0,
                                 view ? Sorted:flip?Pressure0:Pressure1,Histogram,Misc,Arguments};
        for(const auto dst:objects) {
            D3D12_UNORDERED_ACCESS_VIEW_DESC u{};u.ViewDimension=D3D12_UAV_DIMENSION_BUFFER;
            u.Format=layouts[dst].stride?DXGI_FORMAT_UNKNOWN:DXGI_FORMAT_R32_UINT;
            u.Buffer.NumElements=layouts[dst].num;u.Buffer.StructureByteStride=layouts[dst].stride;
            device->CreateUnorderedAccessView(buffers[dst].Get(),nullptr,&u,handle);handle.ptr+=stride;
        }
    }
    void Use(Slot& s,UINT index) const noexcept {
        auto handle=s.heap->GetGPUDescriptorHandleForHeapStart();
        handle.ptr+=static_cast<UINT64>(index)*kViews*stride;
        s.list->SetComputeRootDescriptorTable(4,handle);
    }
    void Dispatch(Slot& s,Kernel k,UINT x,UINT y=1,UINT z=1) noexcept {
        const unsigned op=static_cast<unsigned>(k);
        s.list->SetPipelineState(shader[op].Get());
        s.list->Dispatch(x,y,z);
        ++dispatch[op];
        // s0 and all CBVs are immutable throughout a dispatch. A UAV
        // barrier orders every producing pass before its first consumer.
        D3D12_RESOURCE_BARRIER barrier{};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
        s.list->ResourceBarrier(1,&barrier);
    }
    bool Slots(Slot& s,const Plan& p,const Stats& stats) noexcept {
        if(!p.sim||(!p.clear&&!p.shift&&!p.recordCount)||p.recordCount>kGpuParticles||
           (p.clear&&p.shift)||(p.recordCount&&!p.records))return Fail("particle record range");
        UINT low=(p.clear||p.shift)?0u:kGpuParticles;
        UINT high=(p.clear||p.shift)?kGpuParticles:0u;
        std::bitset<kGpuParticles> written;
        bool kills=false;
        for(unsigned i=0;i<p.recordCount;++i) {
            const auto& r=p.records[i];
            if(r.op>kRecordKill||r.slot>=kGpuParticles||written[r.slot]||(!r.op&&r.p.desc!=kNoDesc&&r.p.desc>=initialized))
                return Fail("invalid or duplicate particle slot");
            written.set(r.slot);kills|=r.op!=0;
            low=(std::min)(low,r.slot);high=(std::max)(high,r.slot+1);
        }
        key=static_cast<unsigned>(p.clear)+2u*p.shift+4u*kills+8u*Groups(p.recordCount,kChunk);
        if(!s.inputs.Set(device.Get(),p.records,p.recordCount*static_cast<UINT>(sizeof(SpawnRecord))))return Fail("record upload");
        SimConstants cb=*p.sim;cb.count=kGpuParticles;
        Table(s,p,0,0,(std::min)(kChunk,p.recordCount));Use(s,0);
        if(p.clear||p.shift) {
            if(p.shift)std::memcpy(cb.wind,p.offset,sizeof(cb.wind));
            if(!s.Bind(0,cb))return Fail("clear or shift constants");
            Dispatch(s,p.clear?Kernel::Clear:Kernel::Shift,Groups(kGpuParticles,256));
            cb=*p.sim;
        }
        for(UINT at=0;at<p.recordCount;at+=kChunk) {
            const auto n=(std::min)(kChunk,p.recordCount-at);
            if(at){Table(s,p,at/kChunk,at,n);Use(s,at/kChunk);}
            cb.records=n;
            if(!s.Bind(0,cb))return Fail("spawn constants");
            Dispatch(s,Kernel::Spawn,Groups(n,256));
        }
        // An origin change touches all slots. Keep that publication
        // distinct unless every changed slot is covered by the regular
        // advance. The final table is reserved for its immutable SRVs.
        if(!p.clear && !p.shift && p.recordCount<=(kTables-1)*kChunk && CanJoin(stats,p) &&
           high<=p.following->sim->count && p.particles==p.following->particles)
            return Join(s,p,stats,kTables-1);
        constexpr UINT bytes=sizeof(GpuParticle);
        return bridge.Export(s.list.Get(),buffers[Particles].Get(),low*bytes,(high-low)*bytes,p.particles,low*bytes);
    }
    bool Wind(Slot& s,const Plan& p) noexcept {
        if(!p.sim)return Fail("simulation constants");
        key=0;
        for(unsigned i=0;i<kTextures;++i) {
            const bool active=i?p.sim->fineScale[i-1][0]>0.f:p.sim->mapScale[0]>0.f;
            const auto* grid=p.grids.values[i];
            if(!active)continue;
            if(grid && volume[i].field && (volume[i].nx!=grid->nx || volume[i].nz!=grid->nz)) {
                if(volume[i].serial==grid->serial)return Fail("wind shape changed without publication");
                proven[static_cast<unsigned>(Stage::Air)].reset();
                proven[static_cast<unsigned>(Stage::Advance)].reset();
            }
            if(!grid || (i&&(!p.grids.values[0]||p.grids.values[0]->serial!=grid->serial))||
               !UploadGrid(device.Get(),s,volume[i],i,*grid))return Fail("wind grid");
            key|=1u<<i;
        }
        if(!s.Bind(0,*p.sim))return Fail("wind constants");
        if(p.sim->domains==2)key|=128;
        return true;
    }
    bool Solve(Slot& s,const Plan& p,const Stats& stats) noexcept {
        if(!Wind(s,p))return false;
        if(!p.walls||!p.sim->domains||p.sim->domains>2||p.sim->sources>24||
           p.jetCount>UINT_MAX/sizeof(windflow::Jet)||(p.jetCount&&!p.jets))return Fail("volume range");
        const UINT cells=p.sim->domains*kCells;
        for(UINT eye=0;eye<p.sim->domains;++eye)for(UINT tile=0;tile<128;++tile) {
            const auto* interval=p.walls->ranges[eye][tile];
            if(interval[0]>interval[1]||interval[1]>p.jetCount)return Fail("window interval");
        }
        if(!s.inputs.Set(device.Get(),p.jets,p.jetCount*static_cast<UINT>(sizeof(windflow::Jet))))return Fail("windows upload");
        key|=p.jetCount?256u:0u;key|=p.sim->sources?512u:0u;
        if(p.walls->grids[0].count||p.walls->grids[1].count)key|=1024;
        if(p.secondary)key|=2048;
        if(p.controlled)key|=4096;
        Table(s,p,0);Table(s,p,1,0,0,true);
        Use(s,0);
        const auto run=[&](Kernel op){Dispatch(s,op,4,4,8*p.sim->domains);};
        if((p.controlled||p.secondary) && (p.probeByte>cells*16-16||(p.probeByte&15u)))return Fail("probe cell");
        if(p.controlled) {
            auto blank=*p.walls;std::memset(blank.ranges,0,sizeof(blank.ranges));
            if(!s.Bind(3,blank))return Fail("control constants");
            run(Kernel::Advect);
            if(!bridge.Export(s.list.Get(),buffers[Transport].Get(),p.probeByte,16,p.control))
                return Fail("control output");
        }
        if(!s.Bind(3,*p.walls))return Fail("boundary constants");
        run(Kernel::Advect);run(Kernel::Diverge);
        for(unsigned pass=0;pass<10;++pass) {
            Use(s,pass&1u);
            run(Kernel::Jacobi);
        }
        Use(s,0);run(Kernel::Project);
        // The reference solve only consumes the preceding Air. Advect
        // rewrites Transport, Diverge initializes Pressure0, and the
        // first Jacobi rewrites Pressure1, including every solid cell.
        // Keep the complete comparison for every new or proof-only path.
        const bool compact=Approved(stats,stage,key);
        for(unsigned i=0;i<(compact?1u:4u);++i)
            if(!bridge.Export(s.list.Get(),buffers[Air+i].Get(),0,cells*layouts[Air+i].stride,p.air[i]))
                return Fail("volume output");
        if(compact && (p.controlled||p.secondary) &&
           !bridge.Export(s.list.Get(),buffers[Transport].Get(),p.probeByte,16,p.air[1],p.probeByte))
            return Fail("window output");
        boundary=*p.walls;flowValid=true;
        return true;
    }
    static unsigned AdvanceKey(const SimConstants& sim) noexcept {
        unsigned v=sim.mapScale[0]>0.f?1u:0u;
        for(unsigned i=0;i<kTextures-1;++i)if(sim.fineScale[i][0]>0.f)v|=2u<<i;
        if(sim.domains==2)v|=128;
        if(sim.disturbers)v|=256;
        if(sim.flowDt>0.f)v|=512;
        unsigned span=0;
        while(span<7 && sim.count>(static_cast<unsigned>(kSimGroup)<<span))++span;
        return v|(span<<10);
    }
    bool Integrate(Slot& s,const Plan& p,UINT index=0) noexcept {
        if(!Wind(s,p))return false;
        if(!p.sim->count || p.sim->count>kGpuParticles || p.sim->disturbers>kMostDisturbers ||
            (p.sim->flowDt>0.f&&(!flowValid || !p.sim->domains || p.sim->domains>2)))return Fail("simulation range");
        key=AdvanceKey(*p.sim);
        if(!s.disturbers.Set(device.Get(),p.disturbers,p.sim->disturbers*static_cast<UINT>(sizeof(Disturber)))||
           !s.Bind(3,boundary))return Fail("disturber upload");
        Table(s,p,index);Use(s,index);
        Dispatch(s,Kernel::Simulate,Groups(p.sim->count,kSimGroup));
        return bridge.Export(s.list.Get(),buffers[Particles].Get(),0,
                             p.sim->count*static_cast<UINT>(sizeof(GpuParticle)),p.particles);
    }
    bool Approved(const Stats& stats,unsigned which,unsigned category) const noexcept {
        return stats.mode==Mode::Native && inject==UINT_MAX && which<kStages &&
               category<proven[which].size() && proven[which][category];
    }
    bool CanJoin(const Stats& stats,const Plan& p) const noexcept {
        const auto* next=p.following;
        if(!next || !p.advanced || next->stage!=Stage::Advance || !next->sim ||
           !next->particles || !next->sim->count || next->sim->count>kGpuParticles ||
           !Approved(stats,stage,key) ||
           !Approved(stats,static_cast<unsigned>(Stage::Advance),AdvanceKey(*next->sim)))return false;
        // A changed volume shape invalidates its advance proof in Wind().
        // Leave the two stages independent in that case.
        for(unsigned i=0;i<kTextures;++i) {
            const auto* grid=next->grids.values[i];
            if(grid && (volume[i].nx!=grid->nx||volume[i].nz!=grid->nz))return false;
        }
        return bridge.length<=kBytes-next->sim->count*sizeof(GpuParticle);
    }
    bool Join(Slot& s,const Plan& p,const Stats& stats,UINT table) noexcept {
        const unsigned primary=key;
        const bool ok=s.descs.Set(device.Get(),descriptions,initialized*static_cast<UINT>(sizeof(GpuDesc))) &&
                      Integrate(s,*p.following,table) &&
                      Approved(stats,static_cast<unsigned>(Stage::Advance),key);
        key=primary;joined=ok;
        return ok;
    }
    bool View(Slot& s,const Plan& p,const Stats& stats) noexcept {
        const auto* v=p.view;
        if(!v||!v->live||v->n<1024||v->n>kGpuParticles||(v->n&(v->n-1))||v->live>v->n)return Fail("view range");
        key=v->n/1024 + (v->budget>0.f?128u:0u) + (v->lookNegZ?256u:0u);
        if(!s.Bind(1,*v))return Fail("view constants");
        auto* const list=s.list.Get();
        auto* const hist=buffers[Histogram].Get();
        Transition(list,hist,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_DEST);
        list->CopyBufferRegion(hist,0,s.cb.resource.Get(),0,kCoverBuckets*4);
        Transition(list,hist,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Table(s,p,0);Use(s,0);
        const auto n=v->n;bridge.viewN=n;
        Dispatch(s,Kernel::Cull,Groups(n,256));
        Dispatch(s,Kernel::Cap,1);
        Dispatch(s,Kernel::SortLocal,Groups(n,1024));
        for(UINT k=2048;k<=n;k<<=1) {
            for(UINT j=k>>1;j>=1024;j>>=1) {
                if(!s.Bind(2,SortConstants{k,j,{0,0}}))return Fail("sort constants");
                Dispatch(s,Kernel::SortGlobal,Groups(n/2,256));
            }
            if(!s.Bind(2,SortConstants{k,512,{0,0}}))return Fail("merge constants");
            Dispatch(s,Kernel::SortMerge,Groups(n,1024));
        }
        Dispatch(s,Kernel::Gather,Groups(n,256));
        // Compare all defined outputs. The untouched tail of Out has no
        // consumers. Args[1] determines the exact sorted prefix to verify.
        if(!bridge.Export(list,buffers[Arguments].Get(),0,16,p.arguments)||
           !bridge.Export(list,buffers[Sorted].Get(),0,n*static_cast<UINT>(sizeof(Instance)),p.sorted,0,true))return false;
        // No consumer of these four scratch blocks exists after CsGather.
        // A reference view clears or rewrites each block before reading.
        if(Approved(stats,stage,key))return true;
        return bridge.Export(list,buffers[Keys].Get(),0,n*8,p.keys)&&bridge.Export(list,buffers[Cover].Get(),0,n*4,p.cover)&&
               bridge.Export(list,hist,0,kCoverBuckets*4,p.hist)&&bridge.Export(list,buffers[Misc].Get(),0,8,p.misc);
    }
    bool Record(Slot& s,const Plan& p,const Stats& stats) noexcept {
        joined=false;
        if(!s.Make(device.Get()))return Fail("compute list");
        auto* list=s.list.Get();
        ID3D12DescriptorHeap* heaps[]={s.heap.Get()};list->SetDescriptorHeaps(1,heaps);
        list->SetComputeRootSignature(root.Get());
        for(UINT i=0;i<4;++i)list->SetComputeRootConstantBufferView(i,s.cb.resource->GetGPUVirtualAddress());
        bridge.Open(list);
        if((p.stage==Stage::Advance||p.stage==Stage::View)&&
           !s.descs.Set(device.Get(),descriptions,initialized*static_cast<UINT>(sizeof(GpuDesc))))
            return Fail("description upload");
        for(auto& u:buffers)Transition(list,u.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        std::memset(dispatch,0,sizeof(dispatch));
        stage=static_cast<unsigned>(p.stage);
        bool ok=false;
        switch(p.stage) {
        case Stage::Slots:ok=Slots(s,p,stats);break;
        case Stage::Air:
            ok=Solve(s,p,stats);
            if(ok && CanJoin(stats,p)) {
                // Descriptor tables 0 and 1 are still used by the volume
                // iterations. Table 2 is private to the particle dispatch.
                ok=Join(s,p,stats,2);
            }
            break;
        case Stage::Advance:ok=Integrate(s,p);break;
        case Stage::View:ok=View(s,p,stats);break;
        default:break;
        }
        if(!ok||!bridge.length||key>=proven[0].size()) {
            if(!problem)Fail("unsupported compute outputs");
            return false;
        }
        bridge.Pack(list);
        for(auto& u:buffers)Transition(list,u.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COMMON);
        return Check(s.Close(),"compute list close");
    }
    void Count(Stats& stats,bool proof) noexcept {
        auto& counts=proof?stats.proof:stats.native;
        unsigned total=0;
        for(unsigned i=0;i<kKernels;++i){counts[i]+=dispatch[i];total+=dispatch[i];}
        coverage::Count(0,coverage::Op::Dispatch,proof?coverage::Path::Proof12:coverage::Path::Extra12,total);
    }
    bool Fresh() const noexcept {
        return (ticket&1u)!=0 && session.load(std::memory_order_acquire)==ticket;
    }
    bool Retired(ID3D11DeviceContext* context,Slot& s) noexcept {
        if(context!=bridge.context.Get() || FAILED(bridge.owner->GetDeviceRemovedReason()) ||
           FAILED(device->GetDeviceRemovedReason()))return Fail("compute device identity");
        const auto complete=bridge.done->GetCompletedValue();
        if(complete==UINT64_MAX)return Fail("compute removed",DXGI_ERROR_DEVICE_REMOVED);
        if(complete<s.fence) {
            // Reuse a submission only after the upload and descriptor
            // table have actually finished on the direct queue.
            context->Flush();
            if(!Check(bridge.done->SetEventOnCompletion(s.fence,nullptr),"retire upload"))return false;
        }
        return true;
    }
    bool Submit(Slot& s) noexcept {
        if(!Fresh())return false;
        if(!bridge.Before(queue.Get()))return Fail("producer fence");
        ID3D12CommandList* lists[]={s.list.Get()};queue->ExecuteCommandLists(1,lists);
        ++slotNumber;
        if(!bridge.Receive(queue.Get())) {
            // No host buffer has been published. Retire this private
            // submit even if the first consumer signal was rejected.
            if(SUCCEEDED(device->GetDeviceRemovedReason())) {
                if(SUCCEEDED(queue->Signal(bridge.done.Get(),bridge.value)))
                    bridge.done->SetEventOnCompletion(bridge.value,nullptr);
                else if(SUCCEEDED(queue->Signal(bridge.before.Get(),bridge.value+1))) {
                    ++bridge.value;
                    bridge.before->SetEventOnCompletion(bridge.value,nullptr);
                }
            }
            return Fail("consumer fence");
        }
        s.fence=submitted=bridge.value;
        return Fresh();
    }
    bool Seed(ID3D11DeviceContext* context,ID3D11Buffer* host,unsigned id,UINT bytes,Stats& stats) noexcept {
        auto& s=ring[slotNumber%kInFlight];
        if(!Retired(context,s))return false;
        if(!s.Make(device.Get()))return Fail("restore command list");
        auto* const list=s.list.Get();
        bridge.Open(list);
        auto* const gpu=buffers[id].Get();
        if(!bridge.Import(list,host,gpu,bytes) || !bridge.Export(list,gpu,0,bytes,host)) {
            s.Cancel();
            return Fail("restore inputs");
        }
        Transition(list,gpu,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COMMON);
        bridge.Pack(list);
        if(!Check(s.Close(),"restore list close") || !Submit(s))return false;
        const quality::Input check{nullptr,descriptions,initialized,nullptr};
        if(!bridge.Compare(stats,UINT_MAX,static_cast<unsigned>(Stage::Count),id==Air?1u:0u,check)) {
            if(FAILED(bridge.readStatus))return Fail("restore readback",bridge.readStatus);
            ++stats.mismatches;
            return Fail("restore round trip");
        }
        bridge.Forget();
        return true;
    }
    bool Recover(ID3D11DeviceContext* context,ID3D11Buffer* particles,ID3D11Buffer* air,
                 unsigned domains,Stats& stats) noexcept {
        if(domains>2)return Fail("restore domains");
        ResetScene();
        if(!Seed(context,particles,Particles,kBytes,stats))return false;
        if(domains) {
            if(!Seed(context,air,Air,domains*kCells*16,stats))return false;
            boundary=remembered;flowValid=true;
        }
        ++stats.epochs;++stats.recovered;
#ifdef EDF6VehicleCrew_EXPORTS
        Log("GPUFX COMPUTE12 restored epoch=%u domains=%u bytes=%llu",stats.epochs,domains,stats.verifiedBytes);
#endif
        return true;
    }
    bool Execute(ID3D11DeviceContext* context,const Plan& p,Stats& stats,bool& prove) noexcept {
        if(!scene)return Fail("missing scene clear");
        auto& s=ring[slotNumber%kInFlight];
        if(!Retired(context,s))return false;
        if(!Record(s,p,stats)) {
            s.Cancel();
            return false;
        }
        prove=!Approved(stats,stage,key);
        const auto old=slotNumber;
        const bool ok=Submit(s);
        if(slotNumber!=old)Count(stats,prove||!ok);
        return ok;
    }

};

Solver::Solver() noexcept=default;
Solver::~Solver()=default;
bool Solver::Init(ID3D11Device* host,Mode mode,const Program (&code)[kKernels]) noexcept {
    self_.reset();stats_={};stats_.mode=mode;
    if(!host||mode==Mode::Off)return false;
    auto p=std::unique_ptr<Impl>(new(std::nothrow) Impl);
    if(!p){Block("compute allocation");return false;}
    if(!p->Init(host,code)){stats_.hr=p->hr;Block(p->problem);return false;}
    self_=std::move(p);stats_.ready=true;
#ifdef EDF6VehicleCrew_EXPORTS
    Log("GPUFX COMPUTE12 mode=%s shaders=%u shared=1",mode==Mode::Proof?"proof":"native",kKernels);
#endif
    return true;
}
void Solver::Remember(const BoundaryConstants& boundary) noexcept {
    if(self_)self_->remembered=boundary;
}
bool Solver::Authorize(ID3D11DeviceContext* c,bool clear,ID3D11Buffer* particles,
                       ID3D11Buffer* air,unsigned domains) noexcept {
    if(!self_||!stats_.ready)return false;
    const auto grant=session.load(std::memory_order_acquire);
    if(!(grant&1u)) {
        // Not a fault. The D3D11 path may clear or advance several
        // times without us; wait until a confirmed offline frame.
        self_->ticket=0;
        return false;
    }
    if(stats_.blocked&&!clear)return false;
    if(self_->ticket==grant)return true;
    self_->ticket=grant;
    if(clear)return true;
    if(self_->Recover(c,particles,air,domains,stats_))return true;
    if(self_->Fresh()){stats_.hr=self_->hr;Block(self_->problem);}
    else self_->bridge.Forget();
    return false;
}
void Solver::Descriptions(const GpuDesc* data,unsigned n) noexcept {
    if(!self_)return;
    if(!data||n>kDescs){Block("description count");return;}
    if(n>self_->initialized || std::memcmp(self_->descriptions,data,n*sizeof(GpuDesc))!=0) {
        self_->proven[static_cast<unsigned>(Stage::View)].reset();
        self_->proven[static_cast<unsigned>(Stage::Advance)].reset();
    }
    std::memcpy(self_->descriptions,data,n*sizeof(GpuDesc));
    self_->initialized=(std::max)(n,self_->initialized);
}
void Solver::Block(const char* reason) noexcept {
    stats_.error=reason;stats_.blocked=true;++stats_.refusals;
    if(self_)self_->bridge.Forget();
#ifdef EDF6VehicleCrew_EXPORTS
    for(unsigned i=0;i<stats_.differences;++i) {
        const auto& d=stats_.difference[i];
        Log("GPUFX COMPUTE12 diff stage=%u epoch=%u key=%u kernel=%s region=%s bytes=%u first=%u offset=%u "
            "value11=%08X value12=%08X changedBytes=%u changedWords=%u nonfinite=%u "
            "maxAbs=%.9g maxAt=%u maxUnits=%u max11=%08X max12=%08X",
            d.stage,stats_.epochs,d.key,d.kernel,d.region,d.bytes,d.first,d.offset,d.value11,d.value12,
            d.changedBytes,d.changedWords,d.nonfinite,d.maxAbs,d.maxAt,d.maxUnits,d.max11,d.max12);
    }
    Log("GPUFX COMPUTE12 fallback=%s hr=%08lX mismatches=%u first=%llu",reason?reason:"unknown",
        stats_.hr,stats_.mismatches,stats_.firstDifference);
#endif
}
Solver::Path Solver::Begin(ID3D11DeviceContext* c,const Plan& p) noexcept {
    if(!self_||!self_->Fresh())return Path::Reference;
    if(p.clear&&p.stage==Stage::Slots) {
        self_->ResetScene();++stats_.epochs;
        stats_.blocked=false;stats_.hr=S_OK;stats_.error=nullptr;stats_.differences=0;
    }
    if(stats_.blocked)return Path::Reference;
    bool proof=false;
    if(!self_->Execute(c,p,stats_,proof)) {
        if(self_->Fresh()){stats_.hr=self_->hr;Block(self_->problem);}
        else self_->bridge.Forget();
        return Path::Reference;
    }
    if(proof)return Path::Compare;
    self_->bridge.Publish();
    ++stats_.handoffs;stats_.publishedBytes+=self_->bridge.length;
    self_->bridge.Forget();
    if(self_->joined) {
        *p.advanced=true;
        const auto step=static_cast<unsigned>(Stage::Advance);
        const bool air=self_->stage==static_cast<unsigned>(Stage::Air);
        if(air)++stats_.joinedAir;
        else ++stats_.joinedSlots;
        ++stats_.published[step];
#ifdef EDF6VehicleCrew_EXPORTS
        if(!self_->loggedNative[step]) {
            self_->loggedNative.set(step);
            Log("GPUFX COMPUTE12 native stage=%u epoch=%u proofReads=%u joined=%s",step,stats_.epochs,stats_.shadowReads,
                air?"air":"slots");
        }
#endif
    }
    ++stats_.published[self_->stage];
#ifdef EDF6VehicleCrew_EXPORTS
    if(!self_->loggedNative[self_->stage]) {
        self_->loggedNative.set(self_->stage);
        Log("GPUFX COMPUTE12 native stage=%u epoch=%u proofReads=%u",self_->stage,stats_.epochs,stats_.shadowReads);
    }
#endif
    return Path::Published;
}
void Solver::End(const Plan& plan,bool ok) noexcept {
    if(!self_->Fresh()){self_->bridge.Forget();return;}
    if(!ok){Block("reference refused");return;}
    const auto injected=std::exchange(self_->inject,UINT_MAX);
    const quality::Input input{&plan,self_->descriptions,self_->initialized,&self_->drift};
    const auto stage=self_->stage;
    if(!self_->bridge.Compare(stats_,injected,stage,self_->key,input)) {
        if(FAILED(self_->bridge.readStatus)) {
            stats_.hr=self_->bridge.readStatus;Block("compute readback");return;
        }
        ++stats_.mismatches;
        Block(stats_.physics.refused?stats_.physics.refused:"compute bytes");
        return;
    }
    ++stats_.compared[stage];
    quality::Accumulate(stats_.worst[stage],stats_.physics);
    if(stats_.differences) {
        ++stats_.bounded[stage];
        for(unsigned i=0;i<stats_.differences;++i) {
            stats_.changedWords[stage]+=stats_.difference[i].changedWords;
            stats_.changedBytes[stage]+=stats_.difference[i].changedBytes;
        }
    }
    // An all-empty draw validates its args but no actual instance.
    // Leave the view in proof mode until a non-empty prefix matched.
    if(self_->stage!=static_cast<unsigned>(Stage::View)||self_->bridge.validPrefix)
        self_->proven[self_->stage].set(self_->key);
    self_->bridge.Forget();
#ifdef EDF6VehicleCrew_EXPORTS
    if(!self_->loggedProof[self_->stage]) {
        self_->loggedProof.set(self_->stage);
        Log("GPUFX COMPUTE12 verified stage=%u epoch=%u bytes=%llu",self_->stage,stats_.epochs,stats_.verifiedBytes);
    }
    if(stats_.differences) {
        const auto& w=stats_.worst[stage];
        const auto n=stats_.bounded[stage];
        if(stats_.mode==Mode::Native || !(n&(n-1)) || stats_.physics.ratio>=w.ratio)
            Log("GPUFX COMPUTE12 bounded stage=%u epoch=%u n=%llu changedWords=%llu changedBytes=%llu "
                "positionM=%.9g velocityMps=%.9g temperatureK=%.9g potential=%.9g divergence=%.9g "
                "massKg=%.9g heatJ=%.9g kineticJ=%.9g biasMps=%.9g driftM=%.9g "
                "massRatio=%.9g heatRatio=%.9g kineticRatio=%.9g worstRatio=%.9g invalid=0 discrete=0",
                stage,stats_.epochs,n,stats_.changedWords[stage],stats_.changedBytes[stage],w.position,w.velocity,
                w.temperature,w.potential,w.divergence,w.massKg,w.heatJ,w.kineticJ,w.bias,w.drift,
                w.massRatio,w.heatRatio,w.kineticRatio,w.ratio);
    }
#endif
}
#ifndef EDF6VehicleCrew_EXPORTS
void Solver::CorruptNextComparisonForTest(unsigned offset) noexcept {if(self_)self_->inject=offset;}
#endif
} // namespace crew::gpufx::compute12
