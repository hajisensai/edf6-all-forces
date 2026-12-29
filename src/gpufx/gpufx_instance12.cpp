// Preserve the original layout, material views and draw order. Map
// instances read two VS buffers; ModelDebrisManager instead supplies a
// rigid 32-byte IA transform and starts its PS texture table at t0.
// After an independent private proof, a complete G-buffer can be
// written through its original shared allocations. D32 stays private.
#include "gpufx_instance12.h"
#include "dx12_hub.h"
#include "gpufx_mesh12_session.h"
#include "gpufx_retire12.h"
#include "gpufx_shared12.h"
#include "../render_coverage.h"
#include <d3dcompiler.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <new>
#include <vector>

namespace crew::instance12 {
namespace {
using Microsoft::WRL::ComPtr;
using Byte=unsigned char;
constexpr GUID kIdentifier={0x1bb7bf57,0x07a2,0x4569,{0x9c,0xdd,0xe2,0x99,0xca,0x5f,0x32,0x60}};
constexpr GUID kCode={0x8a94c55b,0xa217,0x4055,{0x89,0xd8,0xd8,0x55,0x5c,0xf2,0x0d,0xa2}};
constexpr GUID kDeclaration={0xfc50136d,0xe230,0x4d24,{0x9a,0x28,0xde,0x7b,0x64,0xb0,0xf4,0x4d}};
constexpr UINT kWidth=1024,kPitch=kWidth*4,kMaxBytes=kPitch*D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
constexpr UINT kMaxTextures=5,kMaxDraws=256,kFields=14;
constexpr unsigned VB=0,STREAM=1,IB=2,SB=3,CB=5,EXTRA=9,LIGHT=10;
static_assert(LIGHT+forward::lightSlots==kFields);
constexpr UINT kStripe=256;
constexpr DXGI_FORMAT kFormats[]={DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT,
    DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,
    DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_D32_FLOAT};
UINT WidthOf(UINT i,const Evidence& e) noexcept {
    return i==2 || i==4 || (!i && e.Forward()) ? 8 : 4;
}
DXGI_FORMAT OutputFormat(UINT i,const Evidence& e) noexcept {
    return !i && e.Forward()?DXGI_FORMAT_R16G16B16A16_FLOAT:kFormats[i];
}
constexpr char kCopy[]=
    "ByteAddressBuffer bytes:register(t0); RWTexture2D<uint> image:register(u0);"
    "[numthreads(64,1,1)] void main(uint3 p:SV_DispatchThreadID){"
    "image[p.xy]=bytes.Load(4*(p.x+p.y*1024));}";
constexpr auto common=D3D12_RESOURCE_STATE_COMMON;
constexpr auto src=D3D12_RESOURCE_STATE_COPY_SOURCE;
constexpr auto dst=D3D12_RESOURCE_STATE_COPY_DEST;
constexpr auto pixel=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
constexpr auto render=D3D12_RESOURCE_STATE_RENDER_TARGET;
constexpr auto depth=D3D12_RESOURCE_STATE_DEPTH_WRITE;
constexpr auto read=D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_INDEX_BUFFER |
                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
static bool Fail(Evidence& e,const char* reason,HRESULT code=E_INVALIDARG) noexcept {
    if(!e.failure){e.failure=reason;e.hr=code;}
    return false;
}
#define INSTANCE_HR(method,reason) do {HRESULT result_=(method);if(FAILED(result_))return Fail(e,reason,result_);}while(0)
template<class T>
bool Read(ID3D11DeviceChild* object,const GUID& key,T& value) noexcept {
    UINT n=sizeof(value);
    return object && SUCCEEDED(object->GetPrivateData(key,&n,&value)) && n==sizeof(value);
}
struct Attribute {
    char name[48]{};
    UINT index=0,slot=0,offset=0,step=0;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
};
struct Declaration {
    Attribute attributes[32]{};
    UINT count=0;
    bool second=false,map=false,rigid=false;
};
struct Scope {
    ID3D11DeviceContext4* dc;
    ComPtr<ID3DDeviceContextState> restore;
    Scope(ID3D11DeviceContext4* c,ID3DDeviceContextState* isolate) noexcept:dc(c) {
        dc->SwapDeviceContextState(isolate,&restore);dc->ClearState();
    }
    ~Scope() noexcept {dc->ClearState();dc->SwapDeviceContextState(restore.Get(),nullptr);}
};
void Move(ID3D12GraphicsCommandList* list,ID3D12Resource* object,D3D12_RESOURCE_STATES a,
          D3D12_RESOURCE_STATES b) noexcept {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Transition={object,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,a,b};
    list->ResourceBarrier(1,&barrier);
}
D3D11_BUFFER_DESC Describe(ID3D11Buffer* buffer) noexcept {
    D3D11_BUFFER_DESC b{};if(buffer)buffer->GetDesc(&b);return b;
}
struct Link {
    ComPtr<ID3D11Texture2D> host;
    ComPtr<ID3D12Resource> gpu;
    bool Create(ID3D11Device* a,ID3D12Device* b,D3D11_TEXTURE2D_DESC desc,Evidence& e) noexcept {
        desc.MiscFlags=post12::kSharedFlags;
        INSTANCE_HR(a->CreateTexture2D(&desc,nullptr,&host),"create shared texture");
        return (post12::AttachShared(host.Get()) && post12::BorrowShared(host.Get(),b,&gpu)) ||
               Fail(e,"import shared texture");
    }
};
struct Plane {
    Link work;
    ComPtr<ID3D11Texture2D> source;
    UINT slice=0;
};
struct Atlas {
    UINT rows=0;
    ComPtr<ID3D11Buffer> raw;
    ComPtr<ID3D11ShaderResourceView> input;
    Link packed;
    ComPtr<ID3D11UnorderedAccessView> output;
    ComPtr<ID3D12Resource> geometry;
};
struct Image {
    ComPtr<ID3D11Texture2D> source;
    Link copy;
    ComPtr<ID3D12Resource> blocks,linear;
    DXGI_FORMAT block=DXGI_FORMAT_UNKNOWN;
    D3D11_TEXTURE2D_DESC desc{};
    UINT first=0,slices=1;
};
struct ProgramState {
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> input;
    ComPtr<ID3D11DepthStencilState> z;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11BlendState> blend;
    bool Same(const ProgramState& b) const noexcept {
        return vs.Get()==b.vs.Get() && ps.Get()==b.ps.Get() && input.Get()==b.input.Get() &&
               z.Get()==b.z.Get() && raster.Get()==b.raster.Get() && blend.Get()==b.blend.Get();
    }
};
struct Pipeline {
    ProgramState key;
    ComPtr<ID3D12PipelineState> pso;
    const Program* program=nullptr;
    bool second=false,scissor=false,byteIndex=false;
};
struct Data {
    ComPtr<ID3D11Buffer> buffer;
    UINT offset=0,bytes=0,at=0,unused=0;
    bool copy=false;
};
struct Material {
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11SamplerState> sampler;
    D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
    UINT image=0;
};
struct Packet {
    UINT origin=0,count=0,instances=0,program=0,upload=0,firstInstance=0;
    ComPtr<ID3D11ShaderResourceView> owners[2],lights[forward::lightSlots];
    ComPtr<ID3D11Buffer> instanceData;
    UINT stride[2]{};
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    D3D11_VIEWPORT vp{};
    D3D11_RECT rect{};
    FLOAT factors[4]{};
    Data data[kFields];
    ComPtr<ID3D11ShaderResourceView> matrices[2];
    Material material[kMaxTextures];
};
struct Snapshot {
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11ShaderResourceView> view;
    UINT bytes=0,stride=0;
};
struct Frozen {ComPtr<ID3D11Buffer> constants[5];Snapshot dynamic[3];};
struct Seal {
    UINT origin=0,count=0,instances=0,program=0,pass=0,slice=0;
    UINT stride[2]{},bytes[kFields]{},vertexOffset=0,indexOffset=0;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    D3D11_VIEWPORT vp{};
    D3D11_RECT rect{};
    FLOAT factors[4]{};
    ComPtr<ID3D11Buffer> vb,ib,rigidStream;
    ComPtr<ID3D11ShaderResourceView> matrices[2];
    ComPtr<ID3D11ShaderResourceView> textures[kMaxTextures],lights[forward::lightSlots];
    ComPtr<ID3D11SamplerState> samplers[kMaxTextures];
    void Save(const Packet& p,const Evidence& e) noexcept {
        origin=p.origin;count=p.count;instances=p.instances;program=p.program;pass=e.pass;slice=e.slice;
        format=p.format;vp=p.vp;rect=p.rect;
        std::memcpy(stride,p.stride,sizeof(stride));std::memcpy(factors,p.factors,sizeof(factors));
        for(UINT i=0;i<kFields;++i)bytes[i]=p.data[i].bytes;
        vb=p.data[VB].buffer;ib=p.data[IB].buffer;
        if(e.debris)rigidStream=p.instanceData;
        vertexOffset=p.data[VB].offset;indexOffset=p.data[IB].offset;
        for(UINT i=0;i<2;++i)matrices[i]=p.owners[i];
        for(UINT i=0;i<forward::lightSlots;++i)lights[i]=p.lights[i];
        for(UINT i=0;i<kMaxTextures;++i){textures[i]=p.material[i].view;samplers[i]=p.material[i].sampler;}
    }
    bool Matches(const Packet& p,const Evidence& e) const noexcept {
        if(e.debris) {
            if(!rigidStream || !extra_instances12::Reusable(origin,p.upload,rigidStream.Get()==p.instanceData.Get(),
                instances,bytes[STREAM],p.instances,p.data[STREAM].bytes,p.stride[1],p.data[STREAM].offset))return false;
        } else if(instances!=p.instances)return false;
        if(origin!=p.origin || count!=p.count || program!=p.program ||
           pass!=e.pass || slice!=e.slice || format!=p.format || vb.Get()!=p.data[VB].buffer.Get() ||
           ib.Get()!=p.data[IB].buffer.Get() || vertexOffset!=p.data[VB].offset || indexOffset!=p.data[IB].offset ||
           matrices[0].Get()!=p.owners[0].Get() || matrices[1].Get()!=p.owners[1].Get() ||
           std::memcmp(stride,p.stride,sizeof(stride)) ||
           std::memcmp(factors,p.factors,sizeof(factors)) || std::memcmp(&vp,&p.vp,sizeof(vp)) ||
           std::memcmp(&rect,&p.rect,sizeof(rect)))return false;
        for(UINT i=0;i<kFields;++i) {
            if(e.debris && i==STREAM)continue; // Copy count and both lengths checked above.
            if(bytes[i]!=p.data[i].bytes)return false;
        }
        for(UINT i=0;i<forward::lightSlots;++i)if(lights[i].Get()!=p.lights[i].Get())return false;
        for(UINT i=0;i<kMaxTextures;++i)if(textures[i].Get()!=p.material[i].view.Get() ||
            samplers[i].Get()!=p.material[i].sampler.Get())return false;
        return true;
    }
};
} // namespace

void KeepProgram(ID3D11DeviceChild* object,const void* bytes,SIZE_T length) noexcept {
    if(!object || !bytes || length<32 || length>maxPixelBytes)return;
    const Signature id{UINT(length),Stamp(bytes,length)};
    bool allowed=kForward.vs==id || kForward.ps==id;
    if(!allowed)for(const auto& known:rigidPrograms)if(known.vs==id || known.ps==id){allowed=true;break;}
    if(!allowed)for(const auto& known:supported)if(known.vs==id || known.ps==id){allowed=true;break;}
    if(allowed && SUCCEEDED(object->SetPrivateData(kCode,id.bytes,bytes)))
        object->SetPrivateData(kIdentifier,sizeof(id),&id);
}
void KeepLayout(ID3D11InputLayout* object,const D3D11_INPUT_ELEMENT_DESC* input,UINT n) noexcept {
    if(!object || !input || !n || n>32)return;
    Declaration declaration{};
    bool position=false,indices=false;
    UINT rigidElements=0;
    bool transform=true;
    for(UINT i=0;i<n;++i) {
        const auto& d=input[i];auto& a=declaration.attributes[i];
        if(d.InputSlot>1 || !d.SemanticName || d.Format==DXGI_FORMAT_UNKNOWN ||
           UINT(d.InputSlotClass)!=d.InputSlot || d.InstanceDataStepRate!=d.InputSlot)return;
        const auto bytes=strnlen_s(d.SemanticName,sizeof(a.name));
        if(!bytes || bytes>=sizeof(a.name))return;
        std::memcpy(a.name,d.SemanticName,bytes);
        a.index=d.SemanticIndex;a.slot=d.InputSlot;a.offset=d.AlignedByteOffset;
        a.step=d.InstanceDataStepRate;a.format=d.Format;
        if(a.slot) {
            declaration.second=true;
            // These are the two float4 records stored at +0x390/+0x3A0
            // by the debris producer. Do not accept a skinned map stream.
            static constexpr const char* names[]={"INSTANCING_rotation_xyzw","INSTANCING_trans_xyz_scale_w"};
            if(rigidElements>=2 || a.index || a.format!=DXGI_FORMAT_R32G32B32A32_FLOAT ||
               (a.offset!=16*rigidElements && a.offset!=D3D11_APPEND_ALIGNED_ELEMENT) ||
               _stricmp(a.name,names[rigidElements]))transform=false;
            ++rigidElements;
        }
        if(!a.slot && !a.index) {
            position|=!_stricmp(a.name,"POSITION");
            indices|=!_stricmp(a.name,"BLENDINDICES");
        }
    }
    declaration.count=n;
    declaration.map=position && indices;
    declaration.rigid=position && transform && rigidElements==2;
    if(declaration.map || declaration.rigid)object->SetPrivateData(kDeclaration,sizeof(declaration),&declaration);
}

struct Renderer::State {
    ComPtr<ID3D11Device5> host;
    ComPtr<ID3D11DeviceContext> owner;
    retire12::ReturnFence retirement;
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<ID3D11ComputeShader> copy;
    ComPtr<ID3D11Buffer> padding;
    bool lit=false,rigid=false,shared=false;
    UINT descriptors=2+kMaxTextures,acceptedColours=0;
    UINT MaterialSlot(UINT i) const noexcept {return rigid?i:2+i;}
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> start11,end11;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12DescriptorHeap> resources,samplers,rtvs,dsvs;
    ComPtr<ID3D11RenderTargetView> targets[7];
    ComPtr<ID3D11DepthStencilView> dsv;
    Plane planes[8];
    Atlas atlas;
    std::vector<Packet> draws;
    std::vector<Frozen> frozen;
    std::vector<Pipeline> pipelines;
    std::vector<Image> images;
    std::vector<Seal> proof;
    ComPtr<ID3D11Texture2D> before;
    UINT cursor=0,acceptedWidth=0,acceptedHeight=0,viewStep=0,samplerStep=0,rtStep=0;
    UINT64 epoch=0,serial=0,textureBytes=0;
    bool active=false,broken=false,unsignalled=false;
    bool Idle() noexcept {
        if(unsignalled) {
            if(FAILED(device->GetDeviceRemovedReason()))return true;
            if(FAILED(queue->Signal(done.Get(),serial)))return false;
            unsignalled=false;
        }
        return !serial || (done && done->GetCompletedValue()>=serial);
    }
    ~State() noexcept {
        if(!Idle() && !unsignalled && SUCCEEDED(device->GetDeviceRemovedReason()) &&
           SUCCEEDED(host->GetDeviceRemovedReason())) {
            dc->Flush();done->SetEventOnCompletion(serial,nullptr);
        }
    }
    bool Fence(ComPtr<ID3D12Fence>& gpu,ComPtr<ID3D11Fence>& cpu,Evidence& e) noexcept {
        HANDLE handle=nullptr;
        INSTANCE_HR(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&gpu)),"fence");
        INSTANCE_HR(device->CreateSharedHandle(gpu.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"share fence");
        const auto hr=host->OpenSharedFence(handle,IID_PPV_ARGS(&cpu));
        CloseHandle(handle);
        INSTANCE_HR(hr,"open fence");
        return true;
    }
    bool Heap(D3D12_DESCRIPTOR_HEAP_TYPE type,UINT count,bool visible,
              ComPtr<ID3D12DescriptorHeap>& out,Evidence& e) noexcept {
        D3D12_DESCRIPTOR_HEAP_DESC desc{};
        desc.Type=type;desc.NumDescriptors=count;
        if(visible)desc.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        INSTANCE_HR(device->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&out)),"descriptor heap");return true;
    }
    bool Init(ID3D11DeviceContext* context,Evidence& e) noexcept {
        owner=context;
        const auto runtime=post12::Runtime12();
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!serialize)return Fail(e,"DX12 runtime");
        ComPtr<ID3D11Device> base;context->GetDevice(&base);
        INSTANCE_HR(context->QueryInterface(IID_PPV_ARGS(&dc)),"context4");
        INSTANCE_HR(base.As(&host),"device5");
        INSTANCE_HR(dx12::Hub::Acquire(base.Get(),device,queue),"shared hub");
        D3D12_COMMAND_QUEUE_DESC q{};
        q.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(!Fence(ready,start11,e) || !Fence(done,end11,e))return false;
        const auto level=base->GetFeatureLevel();
        const UINT flags=base->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED ?
            D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
        INSTANCE_HR(host->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                                                  nullptr,&isolated),"isolation");
        lit=e.Forward();rigid=e.debris;
        if(lit)descriptors+=forward::lightSlots+1;
        const D3D12_DESCRIPTOR_RANGE ranges[]={
            {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,2,0,0,0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,kMaxTextures+(lit?forward::lightSlots:0u),MaterialSlot(0),0,0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,kMaxTextures,0,0,0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_CBV,1,3,0,0}};
        D3D12_ROOT_PARAMETER params[8]{};
        for(UINT i=0;i<4;++i) {
            params[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
            params[i].Descriptor={2*(i&1),0};
            params[i].ShaderVisibility=i<2 ? D3D12_SHADER_VISIBILITY_VERTEX : D3D12_SHADER_VISIBILITY_PIXEL;
        }
        for(UINT i=0;i<(lit?4u:3u);++i) {
            params[i+4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[i+4].DescriptorTable={1,&ranges[i]};
            params[i+4].ShaderVisibility=i ? D3D12_SHADER_VISIBILITY_PIXEL : D3D12_SHADER_VISIBILITY_VERTEX;
        }
        D3D12_ROOT_SIGNATURE_DESC signature{};
        signature.NumParameters=lit?8:7;signature.pParameters=params;
        signature.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        ComPtr<ID3DBlob> code;
        INSTANCE_HR(serialize(&signature,D3D_ROOT_SIGNATURE_VERSION_1,&code,nullptr),"root serialization");
        INSTANCE_HR(device->CreateRootSignature(0,code->GetBufferPointer(),code->GetBufferSize(),IID_PPV_ARGS(&root)),"root");
        code.Reset();
        INSTANCE_HR(D3DCompile(kCopy,sizeof(kCopy)-1,"instance transfer",nullptr,nullptr,"main","cs_5_0",
            D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,nullptr),"transfer compile");
        INSTANCE_HR(host->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&copy),"transfer");
        INSTANCE_HR(device->CreateCommandAllocator(q.Type,IID_PPV_ARGS(&allocator)),"allocator");
        INSTANCE_HR(device->CreateCommandList(0,q.Type,allocator.Get(),nullptr,IID_PPV_ARGS(&list)),"list");
        INSTANCE_HR(list->Close(),"close initial list");
        viewStep=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        samplerStep=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        rtStep=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        if(lit) {
            static constexpr Byte zero[forward::lightingView-forward::lightingBytes]{};
            const D3D11_SUBRESOURCE_DATA init{zero,0,0};
            D3D11_BUFFER_DESC d{};d.ByteWidth=sizeof(zero);d.BindFlags=D3D11_BIND_VERTEX_BUFFER;
            d.Usage=D3D11_USAGE_IMMUTABLE;
            INSTANCE_HR(host->CreateBuffer(&d,&init,&padding),"CB3 zero tail");
        }
        return Heap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,kMaxDraws*descriptors,true,resources,e) &&
               Heap(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,kMaxDraws*kMaxTextures,true,samplers,e) &&
               Heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV,7,false,rtvs,e) &&
               Heap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV,1,false,dsvs,e);
    }
    bool Build(Packet& p,ProgramState& state,Evidence& e) {
        for(UINT i=0;i<pipelines.size();++i)if(state.Same(pipelines[i].key)) {
            p.program=i;return e.Accepts(*pipelines[i].program) || Fail(e,"wrong pass");
        }
        Signature vs{},ps{};
        Declaration decl{};
        if(!Read(state.vs.Get(),kIdentifier,vs) || !Read(state.ps.Get(),kIdentifier,ps))return Fail(e,"shader id");
        const auto* program=Match(vs,ps,rigid);
        if(!program || !e.Accepts(*program))return Fail(e,"shader pair");
        if(!Read(state.input.Get(),kDeclaration,decl) || !decl.count || decl.count>32)return Fail(e,"vertex declaration");
        if(!(rigid?decl.rigid:decl.map))return Fail(e,"instance layout family");
        Byte vertex[16384]{},fragment[maxPixelBytes]{};
        UINT vb=vs.bytes,pb=ps.bytes;
        if(vb>sizeof(vertex) || pb>sizeof(fragment) || FAILED(state.vs->GetPrivateData(kCode,&vb,vertex)) ||
           FAILED(state.ps->GetPrivateData(kCode,&pb,fragment)) || vb!=vs.bytes || pb!=ps.bytes ||
           Stamp(vertex,vb)!=vs.stamp || Stamp(fragment,pb)!=ps.stamp)return Fail(e,"shader changed");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature=root.Get();d.VS={vertex,vb};d.PS={fragment,pb};
        d.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.SampleMask=UINT_MAX;d.SampleDesc.Count=1;d.DSVFormat=DXGI_FORMAT_D32_FLOAT;
        D3D12_INPUT_ELEMENT_DESC elements[32]{};
        for(UINT i=0;i<decl.count;++i) {
            const auto& a=decl.attributes[i];
            if(a.slot>1 || !a.name[0] || a.name[sizeof(a.name)-1])return Fail(e,"attribute");
            elements[i]={a.name,a.index,a.format,a.slot,a.offset,D3D12_INPUT_CLASSIFICATION(a.slot),a.step};
        }
        d.InputLayout={elements,decl.count};
        D3D11_RASTERIZER_DESC r{};
        r.FillMode=D3D11_FILL_SOLID;r.CullMode=D3D11_CULL_BACK;r.DepthClipEnable=TRUE;
        if(state.raster) {
            state.raster->GetDesc(&r);
            ComPtr<ID3D11RasterizerState2> extended;
            if(SUCCEEDED(state.raster.As(&extended))) {
                D3D11_RASTERIZER_DESC2 desc{};extended->GetDesc2(&desc);
                if(desc.ForcedSampleCount || desc.ConservativeRaster!=D3D11_CONSERVATIVE_RASTERIZATION_MODE_OFF)
                    return Fail(e,"extended raster");
            } else {
                ComPtr<ID3D11RasterizerState1> state1;
                if(SUCCEEDED(state.raster.As(&state1))) {
                    D3D11_RASTERIZER_DESC1 desc{};state1->GetDesc1(&desc);
                    if(desc.ForcedSampleCount)return Fail(e,"sample override");
                }
            }
        }
        if(r.FillMode!=D3D11_FILL_SOLID || r.AntialiasedLineEnable)return Fail(e,"raster state");
        auto& raster=d.RasterizerState;
        raster.FillMode=D3D12_FILL_MODE(r.FillMode);raster.CullMode=D3D12_CULL_MODE(r.CullMode);
        raster.FrontCounterClockwise=r.FrontCounterClockwise;raster.DepthBias=r.DepthBias;
        raster.DepthBiasClamp=r.DepthBiasClamp;raster.SlopeScaledDepthBias=r.SlopeScaledDepthBias;
        raster.DepthClipEnable=r.DepthClipEnable;raster.MultisampleEnable=r.MultisampleEnable;
        D3D11_DEPTH_STENCIL_DESC z{};
        z.DepthEnable=TRUE;z.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;z.DepthFunc=D3D11_COMPARISON_LESS;
        if(state.z)state.z->GetDesc(&z);
        if(!z.DepthEnable || z.StencilEnable || z.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ALL ||
           (z.DepthFunc!=D3D11_COMPARISON_LESS && z.DepthFunc!=D3D11_COMPARISON_LESS_EQUAL))
            return Fail(e,"depth state");
        auto& ds=d.DepthStencilState;
        ds.DepthEnable=TRUE;ds.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc=D3D12_COMPARISON_FUNC(z.DepthFunc);
        ds.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        ds.BackFace=ds.FrontFace;
        D3D11_BLEND_DESC b{};
        if(state.blend) {
            state.blend->GetDesc(&b);
            ComPtr<ID3D11BlendState1> extended;
            if(SUCCEEDED(state.blend.As(&extended))) {
                D3D11_BLEND_DESC1 desc{};extended->GetDesc1(&desc);
                for(const auto& rt:desc.RenderTarget)if(rt.LogicOpEnable)return Fail(e,"logic operation");
            }
        }
        if(b.AlphaToCoverageEnable)return Fail(e,"alpha coverage");
        if(e.Colours()) {
            d.NumRenderTargets=e.Colours();d.BlendState.IndependentBlendEnable=b.IndependentBlendEnable;
            for(UINT i=0;i<e.Colours();++i) {
                d.RTVFormats[i]=OutputFormat(i,e);
                auto& out=d.BlendState.RenderTarget[i];
                const auto& in=b.RenderTarget[b.IndependentBlendEnable?i:0];
                out.RenderTargetWriteMask=state.blend ? in.RenderTargetWriteMask : 15;
                out.BlendEnable=in.BlendEnable;
                out.SrcBlend=in.BlendEnable ? D3D12_BLEND(in.SrcBlend) : D3D12_BLEND_ONE;
                out.DestBlend=in.BlendEnable ? D3D12_BLEND(in.DestBlend) : D3D12_BLEND_ZERO;
                out.BlendOp=in.BlendEnable ? D3D12_BLEND_OP(in.BlendOp) : D3D12_BLEND_OP_ADD;
                out.SrcBlendAlpha=in.BlendEnable ? D3D12_BLEND(in.SrcBlendAlpha) : D3D12_BLEND_ONE;
                out.DestBlendAlpha=in.BlendEnable ? D3D12_BLEND(in.DestBlendAlpha) : D3D12_BLEND_ZERO;
                out.BlendOpAlpha=in.BlendEnable ? D3D12_BLEND_OP(in.BlendOpAlpha) : D3D12_BLEND_OP_ADD;
            }
        }
        Pipeline pipeline{};
        pipeline.key=state;pipeline.program=program;pipeline.second=decl.second;pipeline.scissor=r.ScissorEnable!=FALSE;
        for(UINT i=0;!rigid && i<decl.count;++i) {
            const auto& a=decl.attributes[i];
            if(!a.slot && !a.index && !_stricmp(a.name,"BLENDINDICES"))
                pipeline.byteIndex=a.format==DXGI_FORMAT_R8G8B8A8_UINT;
        }
        INSTANCE_HR(device->CreateGraphicsPipelineState(&d,IID_PPV_ARGS(&pipeline.pso)),"instanced PSO");
        p.program=UINT(pipelines.size());
        pipelines.emplace_back(std::move(pipeline));return true;
    }

    bool Allocate(UINT64 bytes,ComPtr<ID3D12Resource>& result,Evidence& e) noexcept {
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask=heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width=bytes;desc.Height=desc.SampleDesc.Count=1;desc.DepthOrArraySize=desc.MipLevels=1;
        desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        INSTANCE_HR(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,common,nullptr,
                    IID_PPV_ARGS(&result)),"native buffer");return true;
    }
    void DropShared() noexcept {
        if(!shared)return;
        for(UINT i=0;i<7;++i)planes[i].work={};
        shared=false;
    }
    bool ShareValidatedOutputs(const Evidence& e) noexcept {
        // Never mix live and scratch colours. Only the exact seven
        // single-sample map targets from this completed proof qualify.
        if(!e.qualified || !e.proof || e.debris || e.pass!=1 || e.Colours()!=7 || !Idle())return false;
        Link links[7]{};
        for(UINT i=0;i<7;++i) {
            const auto& p=planes[i];
            if(p.slice || !p.source)return false;
            auto& link=links[i];
            link.host=p.source;
            if(!post12::BorrowShared(link.host.Get(),device.Get(),link.gpu.GetAddressOf()))return false;
            const auto desc=link.gpu->GetDesc();
            constexpr auto required=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET |
                                     D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
            if(desc.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.Format!=OutputFormat(i,e) ||
               desc.Width!=e.width || desc.Height!=e.height || desc.SampleDesc.Count!=1 ||
               desc.SampleDesc.Quality || desc.DepthOrArraySize!=1 || desc.MipLevels!=1 ||
               (desc.Flags&required)!=required)return false;
            for(UINT j=0;j<i;++j)
                if(links[j].host.Get()==link.host.Get() || links[j].gpu.Get()==link.gpu.Get())return false;
        }
        // Compare has already mapped every candidate output. No command
        // can still read the old descriptor set or private render targets.
        auto handle=rtvs->GetCPUDescriptorHandleForHeapStart();
        for(UINT i=0;i<7;++i) {
            planes[i].work=std::move(links[i]);
            device->CreateRenderTargetView(planes[i].work.gpu.Get(),nullptr,handle);
            handle.ptr+=rtStep;
        }
        shared=true;return true;
    }
    bool PrepareTargets(Evidence& e) noexcept {
        for(UINT i=e.First();i<8;i=e.Next(i)) {
            auto& p=planes[i];
            ComPtr<ID3D11Resource> resource;
            if(i==7) {
                D3D11_DEPTH_STENCIL_VIEW_DESC v{};dsv->GetDesc(&v);
                const bool array=v.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
                if(v.Format!=OutputFormat(i,e) || v.Flags || (array ? (v.Texture2DArray.ArraySize!=1 ||
                   v.Texture2DArray.MipSlice) : (v.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D || v.Texture2D.MipSlice)))
                    return Fail(e,"D32 view");
                p.slice=e.slice=array ? v.Texture2DArray.FirstArraySlice : 0;
                dsv->GetResource(&resource);
            } else {
                D3D11_RENDER_TARGET_VIEW_DESC v{};targets[i]->GetDesc(&v);
                if(v.Format!=OutputFormat(i,e) || v.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D || v.Texture2D.MipSlice)
                    return Fail(e,"G-buffer view");
                p.slice=0;targets[i]->GetResource(&resource);
            }
            INSTANCE_HR(resource.As(&p.source),"output texture");
            D3D11_TEXTURE2D_DESC d{};p.source->GetDesc(&d);
            if(d.MipLevels!=1 || d.SampleDesc.Count!=1 || d.SampleDesc.Quality || d.ArraySize<=p.slice ||
               d.Usage!=D3D11_USAGE_DEFAULT || d.Format!=(i==7 ? DXGI_FORMAT_R32_TYPELESS : OutputFormat(i,e)))
                return Fail(e,"output shape");
            if(!e.width){e.width=d.Width;e.height=d.Height;}
            if(e.width!=d.Width || e.height!=d.Height)return Fail(e,"output extent");
        }
        if(!e.proof && (acceptedWidth!=e.width || acceptedHeight!=e.height))return Fail(e,"extent changed");
        if(shared) {
            if(e.proof || e.pass!=1 || e.debris || e.Colours()!=7)return Fail(e,"wrong alias pass");
            for(UINT i=0;i<7;++i) {
                auto& p=planes[i];
                ComPtr<ID3D12Resource> alias;
                if(p.source.Get()!=p.work.host.Get() ||
                   !post12::BorrowShared(p.source.Get(),device.Get(),alias.GetAddressOf()) ||
                   alias.Get()!=p.work.gpu.Get())return Fail(e,"MRT identity changed");
            }
            e.direct=true;
        }
        const UINT64 volume=UINT64(e.width)*e.height*(e.direct?4u:e.PixelBytes());
        if(volume>UINT64(384)*1024*1024)return Fail(e,"private target budget");
        MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
        const UINT64 temporary=e.proof ? UINT64(e.width)*e.height*(lit?16u:12u) : 0;
        const auto firstCopy=e.direct ? 7u:e.First();
        if(e.proof && (!GlobalMemoryStatusEx(&memory) ||
            memory.ullAvailPageFile<temporary+volume+(128ull<<20)))
            return Fail(e,"temporary proof memory",E_OUTOFMEMORY);
        for(UINT i=firstCopy;i<8;i=e.Next(i)) {
            auto& p=planes[i];
            if(p.work.host) {
                D3D11_TEXTURE2D_DESC old{};p.work.host->GetDesc(&old);
                if(old.Width==e.width && old.Height==e.height)continue;
                p.work={};
            }
            D3D11_TEXTURE2D_DESC d{};
            d.Width=e.width;d.Height=e.height;
            d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
            d.Format=i==7 ? DXGI_FORMAT_R32_TYPELESS : OutputFormat(i,e);
            d.BindFlags=D3D11_BIND_SHADER_RESOURCE | (i==7 ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_RENDER_TARGET);
            Link work;
            if(!work.Create(host.Get(),device.Get(),d,e))return false;
            if(i==7) {
                D3D12_DEPTH_STENCIL_VIEW_DESC v{};
                v.Format=kFormats[7];v.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
                device->CreateDepthStencilView(work.gpu.Get(),&v,dsvs->GetCPUDescriptorHandleForHeapStart());
            } else {
                auto handle=rtvs->GetCPUDescriptorHandleForHeapStart();handle.ptr+=i*rtStep;
                device->CreateRenderTargetView(work.gpu.Get(),nullptr,handle);
            }
            p.work=std::move(work);
        }
        const UINT first=e.First();
        if(e.proof) {
            D3D11_TEXTURE2D_DESC d{};planes[first].work.host->GetDesc(&d);
            d.BindFlags=d.MiscFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            INSTANCE_HR(host->CreateTexture2D(&d,nullptr,&before),"initial staging");
        }
        Scope scope(dc.Get(),isolated.Get());
        for(UINT i=firstCopy;i<8;i=e.Next(i)) {
            auto& p=planes[i];
            dc->CopySubresourceRegion(p.work.host.Get(),0,0,0,0,p.source.Get(),p.slice,nullptr);
            ++e.seedCopies;
        }
        if(before)dc->CopySubresourceRegion(before.Get(),0,0,0,0,planes[first].source.Get(),planes[first].slice,nullptr);
        return true;
    }
    bool Output(Evidence& e) noexcept {
        ID3D11RenderTargetView* rt[8]{};
        ComPtr<ID3D11DepthStencilView> view;
        dc->OMGetRenderTargets(8,rt,&view);
        bool same=view && (!dsv || dsv.Get()==view.Get());
        for(UINT i=0;i<8;++i) {
            ComPtr<ID3D11RenderTargetView> retained;retained.Attach(rt[i]);
            if(i<e.Colours()) {
                if(!retained || (dsv && targets[i].Get()!=retained.Get()))same=false;
                if(!dsv)targets[i]=retained;
            } else if(retained)same=false;
        }
        if(!same)return Fail(e,"target changed");
        if(dsv)return true;
        dsv=view;
        return PrepareTargets(e);
    }
    // Texture transport retains the actual format, mips and SRV range.
    // Where BC sharing is unavailable, each 4x4 block is moved as an
    // integer texel and reconstituted with the device's exact footprints.
    static DXGI_FORMAT Block(DXGI_FORMAT f) noexcept {
        switch(f) {
        case DXGI_FORMAT_BC1_TYPELESS:case DXGI_FORMAT_BC1_UNORM:case DXGI_FORMAT_BC1_UNORM_SRGB:
        case DXGI_FORMAT_BC4_TYPELESS:case DXGI_FORMAT_BC4_UNORM:case DXGI_FORMAT_BC4_SNORM:
            return DXGI_FORMAT_R16G16B16A16_UINT;
        case DXGI_FORMAT_BC2_TYPELESS:case DXGI_FORMAT_BC2_UNORM:case DXGI_FORMAT_BC2_UNORM_SRGB:
        case DXGI_FORMAT_BC3_TYPELESS:case DXGI_FORMAT_BC3_UNORM:case DXGI_FORMAT_BC3_UNORM_SRGB:
        case DXGI_FORMAT_BC5_TYPELESS:case DXGI_FORMAT_BC5_UNORM:case DXGI_FORMAT_BC5_SNORM:
        case DXGI_FORMAT_BC6H_TYPELESS:case DXGI_FORMAT_BC6H_UF16:case DXGI_FORMAT_BC6H_SF16:
        case DXGI_FORMAT_BC7_TYPELESS:case DXGI_FORMAT_BC7_UNORM:case DXGI_FORMAT_BC7_UNORM_SRGB:
            return DXGI_FORMAT_R32G32B32A32_UINT;
        default:return DXGI_FORMAT_UNKNOWN;
        }
    }
    static UINT Blocks(UINT size,UINT mip) noexcept {return (std::max)(1u,((size>>mip)+3)/4);}
    bool Lighting(Packet& p,Evidence& e) {
        if(!Constant(p,4,forward::lightingBytes,e))return false;
        UINT total=0;
        for(UINT i=0;i<forward::lightSlots;++i) {
            auto& view=p.lights[i];
            dc->PSGetShaderResources(MaterialSlot(kMaxTextures+i),1,&view);
            if(!view)return Fail(e,"missing light grid");
            D3D11_SHADER_RESOURCE_VIEW_DESC d{};view->GetDesc(&d);
            const bool ext=d.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX;
            if(d.Format!=DXGI_FORMAT_UNKNOWN || (ext ? d.BufferEx.Flags!=0 :
               d.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER))return Fail(e,"light view");
            const auto first=ext ? d.BufferEx.FirstElement : d.Buffer.FirstElement;
            const auto elements=ext ? d.BufferEx.NumElements : d.Buffer.NumElements;
            auto& block=p.data[LIGHT+i];
            ComPtr<ID3D11Resource> r;view->GetResource(&r);
            INSTANCE_HR(r.As(&block.buffer),"light storage");
            const auto b=Describe(block.buffer.Get());
            if(!(b.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) ||
               !forward::Structured(i,b.StructureByteStride,first,elements,b.ByteWidth))return Fail(e,"light range");
            // The audited map loop updates instance data only. Crossing
            // a light-grid change ends this run before the new drawing.
            if(!draws.empty() && draws.front().lights[i].Get()!=view.Get())return Fail(e,"light set changed");
            block.offset=first*b.StructureByteStride;block.bytes=elements*b.StructureByteStride;
            total+=block.bytes;
        }
        e.lightBytes=total;
        return true;
    }
    bool ForwardImage(const Material& m,Image& image,bool shadow,Evidence& e) noexcept {
        const auto& d=image.desc;
        const auto& v=m.desc;
        if(shadow) {
            const auto& a=v.Texture2DArray;
            if(v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2DARRAY || v.Format!=DXGI_FORMAT_R32_FLOAT ||
               d.Format!=DXGI_FORMAT_R32_TYPELESS || d.MipLevels!=1 || a.MostDetailedMip || a.MipLevels!=1 ||
               d.BindFlags!=(D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_DEPTH_STENCIL) ||
               !forward::Shadow(a.FirstArraySlice,a.ArraySize,d.ArraySize))
                return Fail(e,"shadow view");
            image.slices=d.ArraySize;e.shadowSlices=a.ArraySize;
            return true;
        }
        const bool array=v.ViewDimension==D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
        if((!array && v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURECUBE) || d.Width!=d.Height ||
           d.Format!=DXGI_FORMAT_BC6H_UF16 || v.Format!=d.Format || !(d.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE) ||
           d.BindFlags!=D3D11_BIND_SHADER_RESOURCE)return Fail(e,"environment cube");
        const auto first=array?v.TextureCubeArray.First2DArrayFace:0u;
        const auto count=array?v.TextureCubeArray.NumCubes:1u;
        const auto mip=array?v.TextureCubeArray.MostDetailedMip:v.TextureCube.MostDetailedMip;
        const auto levels=array?v.TextureCubeArray.MipLevels:v.TextureCube.MipLevels;
        if(!forward::Cube(first,count,d.ArraySize,mip,levels,d.MipLevels))return Fail(e,"environment range");
        image.first=first;image.slices=e.cubeFaces=6*count;
        return true;
    }
    bool PrepareImage(Material& m,UINT slot,Evidence& e) {
        ComPtr<ID3D11Resource> src11;m.view->GetResource(&src11);
        ComPtr<ID3D11Texture2D> source;
        INSTANCE_HR(src11.As(&source),"sampled texture");
        Image a{};a.source=source;
        auto& d=a.desc;source->GetDesc(&d);
        const bool layered=lit && slot>=forward::materialSlots;
        if(d.SampleDesc.Count!=1 || d.SampleDesc.Quality || !d.MipLevels ||
           d.MipLevels>D3D12_REQ_MIP_LEVELS || (d.Usage!=D3D11_USAGE_DEFAULT && d.Usage!=D3D11_USAGE_IMMUTABLE) ||
           d.CPUAccessFlags || (d.MiscFlags&D3D11_RESOURCE_MISC_RESOURCE_CLAMP))return Fail(e,"material image");
        if(layered) {
            if(!ForwardImage(m,a,slot==4,e))return false;
        } else if(m.desc.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || d.ArraySize!=1 ||
                  d.BindFlags!=D3D11_BIND_SHADER_RESOURCE || (d.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE))
            return Fail(e,"material view");
        for(UINT i=0;i<images.size();++i)if(images[i].source.Get()==source.Get() &&
            images[i].first==a.first && images[i].slices==a.slices){m.image=i;return true;}
        if(!e.proof)return Fail(e,"texture generation");
        if(layered || !post12::BorrowShared(source.Get(),device.Get(),&a.copy.gpu)) {
            a.block=Block(d.Format);
            D3D11_TEXTURE2D_DESC link=d;link.Usage=D3D11_USAGE_DEFAULT;
            link.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            if(a.block!=DXGI_FORMAT_UNKNOWN) {
                link.Width=Blocks(d.Width,0);link.Height=0;link.MipLevels=1;link.ArraySize=1;link.Format=a.block;
                for(UINT i=0;i<d.MipLevels;++i)link.Height+=Blocks(d.Height,i)*a.slices;
                if(link.Height>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)return Fail(e,"block extent");
            }
            const UINT64 allowance=UINT64(link.Width)*link.Height*link.ArraySize*
                (a.block==DXGI_FORMAT_UNKNOWN ? (layered?4u:16u) : 48u);
            if(allowance>UINT64(192)*1024*1024-textureBytes)return Fail(e,"texture allocation budget");
            if(!a.copy.Create(host.Get(),device.Get(),link,e))return false;
            if(a.block!=DXGI_FORMAT_UNKNOWN) {
                a.blocks=std::move(a.copy.gpu);
                D3D12_RESOURCE_DESC native{};native.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                native.Width=d.Width;native.Height=d.Height;native.Format=d.Format;
                native.MipLevels=UINT16(d.MipLevels);native.DepthOrArraySize=UINT16(a.slices);native.SampleDesc.Count=1;
                D3D12_HEAP_PROPERTIES props{};props.Type=D3D12_HEAP_TYPE_DEFAULT;
                props.CreationNodeMask=props.VisibleNodeMask=1;
                INSTANCE_HR(device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&native,common,nullptr,
                    IID_PPV_ARGS(&a.copy.gpu)),"BC texture");
                UINT64 bytes=0;
                device->GetCopyableFootprints(&native,0,d.MipLevels*a.slices,0,nullptr,nullptr,nullptr,&bytes);
                if(!bytes || bytes==UINT64_MAX || !Allocate(bytes,a.linear,e))return Fail(e,"BC footprint");
            }
            textureBytes+=allowance;
        }
        m.image=UINT(images.size());images.push_back(std::move(a));return true;
    }
    void RefreshImage(Image& a) noexcept {
        if(!a.copy.host)return;
        if(!a.blocks){dc->CopyResource(a.copy.host.Get(),a.source.Get());return;}
        UINT y=0;
        for(UINT slice=0;slice<a.slices;++slice)for(UINT i=0;i<a.desc.MipLevels;++i) {
            const auto index=D3D11CalcSubresource(i,a.first+slice,a.desc.MipLevels);
            dc->CopySubresourceRegion(a.copy.host.Get(),0,0,y,0,a.source.Get(),index,nullptr);
            y+=Blocks(a.desc.Height,i);
        }
    }
    void RecordImage(Image& a) noexcept {
        auto* cmd=list.Get();
        if(!a.blocks){Move(cmd,a.copy.gpu.Get(),common,pixel);return;}
        const auto desc=a.copy.gpu->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT offsets[D3D12_REQ_MIP_LEVELS*forward::maxSlices];
        const UINT total=UINT(desc.MipLevels)*a.slices;
        device->GetCopyableFootprints(&desc,0,total,0,offsets,nullptr,nullptr,nullptr);
        Move(cmd,a.blocks.Get(),common,src);Move(cmd,a.linear.Get(),common,dst);
        D3D12_TEXTURE_COPY_LOCATION tex{},buf{};
        tex.pResource=a.blocks.Get();tex.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        buf.pResource=a.linear.Get();buf.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        UINT y=0;
        for(UINT i=0;i<total;++i) {
            auto& b=buf.PlacedFootprint;
            b=offsets[i];b.Footprint.Format=a.block;
            const UINT mip=i%desc.MipLevels;
            b.Footprint.Width=Blocks(a.desc.Width,mip);b.Footprint.Height=Blocks(a.desc.Height,mip);
            const D3D12_BOX region{0,y,0,b.Footprint.Width,y+b.Footprint.Height,1};
            cmd->CopyTextureRegion(&buf,0,0,0,&tex,&region);y+=b.Footprint.Height;
        }
        Move(cmd,a.blocks.Get(),src,common);Move(cmd,a.linear.Get(),dst,src);
        Move(cmd,a.copy.gpu.Get(),common,dst);tex.pResource=a.copy.gpu.Get();
        for(UINT i=0;i<total;++i) {
            tex.SubresourceIndex=i;buf.PlacedFootprint=offsets[i];
            cmd->CopyTextureRegion(&tex,0,0,0,&buf,nullptr);
        }
        Move(cmd,a.copy.gpu.Get(),dst,pixel);Move(cmd,a.linear.Get(),src,common);
    }

    bool Constant(Packet& p,UINT i,UINT minimum,Evidence& e) {
        if(!minimum)return true;
        const UINT index=i==4?3u:2*(i&1u);
        ComPtr<ID3D11Buffer> actual;
        UINT first=0,slots=0;
        if(i<2)dc->VSGetConstantBuffers1(index,1,&actual,&first,&slots);
        else dc->PSGetConstantBuffers1(index,1,&actual,&first,&slots);
        const auto b=Describe(actual.Get());
        if(first || slots<minimum/16 || b.ByteWidth<minimum || b.ByteWidth>65536 ||
           (i==4 && b.ByteWidth!=forward::lightingBytes) ||
           b.ByteWidth%16 || b.BindFlags!=D3D11_BIND_CONSTANT_BUFFER)return Fail(e,"constant range");
        if(frozen.size()<=draws.size())frozen.emplace_back();
        auto& snapshot=frozen[draws.size()].constants[i];
        if(!snapshot || Describe(snapshot.Get()).ByteWidth!=b.ByteWidth) {
            snapshot.Reset();
            D3D11_BUFFER_DESC desc{};desc.ByteWidth=b.ByteWidth;desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            INSTANCE_HR(host->CreateBuffer(&desc,nullptr,&snapshot),"constant snapshot");
        }
        // The same b2 storage can be overwritten by a sibling material.
        // Freeze before the next game instruction can update it.
        retirement.touched=true;
        dc->CopyResource(snapshot.Get(),actual.Get());
        p.data[CB+i].buffer=snapshot;p.data[CB+i].bytes=b.ByteWidth;return true;
    }
    bool Geometry(Packet& p,const Pipeline& pipe,Evidence& e) noexcept {
        ID3D11Buffer* streams[2]{};
        UINT offset[2]{};
        dc->IAGetVertexBuffers(0,2,streams,p.stride,offset);
        for(UINT i=0;i<2;++i)p.data[i].buffer.Attach(streams[i]);
        if(!pipe.second){p.stride[1]=0;p.data[STREAM].buffer.Reset();}
        for(UINT i=0;i<(pipe.second ? 2u : 1u);++i) {
            auto& input=p.data[i];
            const auto d=Describe(input.buffer.Get());
            if(!p.stride[i] || p.stride[i]>2048 || !(d.BindFlags&D3D11_BIND_VERTEX_BUFFER) ||
               d.ByteWidth<=offset[i] || offset[i]%4)return Fail(e,"vertex range");
            const auto size=d.ByteWidth-offset[i];
            if(i && UINT64(p.instances)*p.stride[i]>size)return Fail(e,"instance stream");
            input.offset=offset[i];
            input.bytes=i ? p.instances*p.stride[i] : size;
        }
        auto& ib=p.data[IB];
        dc->IAGetIndexBuffer(&ib.buffer,&p.format,&ib.offset);
        const auto desc=Describe(ib.buffer.Get());
        const UINT width=p.format==DXGI_FORMAT_R16_UINT ? 2 : p.format==DXGI_FORMAT_R32_UINT ? 4 : 0;
        if(!width || ib.offset%width || !(desc.BindFlags&D3D11_BIND_INDEX_BUFFER) ||
           UINT64(p.count)*width+ib.offset>desc.ByteWidth)return Fail(e,"index range");
        ib.bytes=p.count*width;
        if(rigid) {
            return (pipe.second && extra_instances12::Copies(p.instances,p.stride[1],p.data[STREAM].bytes)) ||
                   Fail(e,"debris stream");
        }
        for(UINT i=0;i<2;++i) {
            auto& v=p.matrices[i];
            dc->VSGetShaderResources(i,1,&v);
            if(!v)return Fail(e,"instance matrices");
            D3D11_SHADER_RESOURCE_VIEW_DESC d{};v->GetDesc(&d);
            // MapRenderer binds structured BUFFEREX views, with no RAW
            // interpretation. Preserve the original base and validate the
            // complete view even if the proven shader cannot reach its tail.
            const bool extended=d.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX;
            if(d.Format!=DXGI_FORMAT_UNKNOWN || (extended ? d.BufferEx.Flags!=0 :
               d.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER))return Fail(e,"matrix view");
            const auto first=extended ? d.BufferEx.FirstElement : d.Buffer.FirstElement;
            const auto elements=extended ? d.BufferEx.NumElements : d.Buffer.NumElements;
            auto& sb=p.data[SB+i];
            ComPtr<ID3D11Resource> resource;v->GetResource(&resource);
            INSTANCE_HR(resource.As(&sb.buffer),"matrix buffer");
            const auto b=Describe(sb.buffer.Get());
            const UINT stride=i?64:32;
            if(!elements || !(b.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) ||
               b.StructureByteStride!=stride || (UINT64(first)+elements)*stride>b.ByteWidth)
                return Fail(e,"matrix range");
            const auto live=i ? elements : PoseElements(elements,p.instances,pipe.byteIndex,!rigid);
            sb.offset=first*stride;sb.bytes=live*stride;sb.unused=(elements-live)*stride;
        }
        return true;
    }
    bool Freeze(Packet& p,Evidence& e) {
        // MapRenderer replaces VS t0 before the next item, and its IA
        // stream can wrap with WRITE_DISCARD. Freeze each active range
        // once for this upload before any later map update can occur.
        if(!p.upload)return true;
        if(frozen.size()<=draws.size())frozen.emplace_back();
        const auto* previous=draws.empty()?nullptr:&draws.back();
        const bool same=previous && previous->upload==p.upload;
        if(!same)++e.uploads;
        for(UINT i=0;i<3;++i) {
            const UINT field=i==2 ? STREAM : SB+i;
            auto& data=p.data[field];
            if(!data.buffer)continue;
            if(same && previous->data[field].bytes==data.bytes &&
               (i==2 ? previous->instanceData.Get()==p.instanceData.Get() &&
                       previous->firstInstance==p.firstInstance :
                       previous->owners[i].Get()==p.owners[i].Get())) {
                data=previous->data[field];
                if(i<2)p.matrices[i]=previous->matrices[i];
                continue;
            }
            if(data.bytes>kMaxBytes-e.frozenBytes)return Fail(e,"instance snapshot budget");
            const UINT stride=i==2 ? 0u : i ? 64u:32u;
            auto& snapshot=frozen[draws.size()].dynamic[i];
            if(!snapshot.buffer || snapshot.bytes!=data.bytes || snapshot.stride!=stride) {
                snapshot={};
                D3D11_BUFFER_DESC d{};d.ByteWidth=data.bytes;d.StructureByteStride=stride;
                if(stride){d.BindFlags=D3D11_BIND_SHADER_RESOURCE;d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;}
                else d.BindFlags=D3D11_BIND_VERTEX_BUFFER;
                INSTANCE_HR(host->CreateBuffer(&d,nullptr,&snapshot.buffer),"freeze storage");
                if(stride) {
                    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
                    view.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;view.Buffer.NumElements=d.ByteWidth/stride;
                    INSTANCE_HR(host->CreateShaderResourceView(snapshot.buffer.Get(),&view,&snapshot.view),"freeze view");
                }
                snapshot.bytes=data.bytes;snapshot.stride=stride;
            }
            const D3D11_BOX range{data.offset,0,0,data.offset+data.bytes,1,1};
            retirement.touched=true;
            dc->CopySubresourceRegion(snapshot.buffer.Get(),0,0,0,0,data.buffer.Get(),0,&range);
            data.buffer=snapshot.buffer;data.offset=0;
            if(i<2)p.matrices[i]=snapshot.view;
            e.frozenBytes+=data.bytes;
        }
        return true;
    }
    bool Place(Packet& p,Evidence& e) noexcept {
        auto bytes=cursor;
        for(UINT i=0;i<kFields;++i) {
            auto& input=p.data[i];
            if(!input.bytes)continue;
            input.copy=true;
            if(i<CB || i>=LIGHT)for(const auto& earlier:draws) {
                const auto& item=earlier.data[i];
                if(item.buffer.Get()==input.buffer.Get() && item.bytes==input.bytes && item.offset==input.offset) {
                    input.at=item.at;input.copy=false;break;
                }
            }
            if(!input.copy)continue;
            if(i==SB)e.unusedPoseBytes+=input.unused;
            if(i>=LIGHT) {
                const auto pos=forward::Place(bytes,forward::Stride(i-LIGHT),input.bytes,kMaxBytes);
                if(pos==UINT_MAX)return Fail(e,"light descriptor alignment");
                bytes=pos;
            }
            if(input.bytes>kMaxBytes-bytes)return Fail(e,"instance page full");
            input.at=bytes;
            bytes=(bytes+input.bytes+255u)&~255u;
        }
        cursor=bytes;return true;
    }
    bool Capture(UINT origin,UINT count,UINT instances,Evidence& e,UINT upload) {
        if(!active || !count || !instances || count%3 || draws.size()>=kMaxDraws ||
           (rigid ? (!extra_instances12::Terminal(origin) || !upload) : (origin!=kMaterial && origin!=kCached)) ||
           rigid!=e.debris || !geometry12::Current() || epoch!=geometry12::ticket)return Fail(e,"draw scope");
        if(rigid && !dsv && e.pass==1) {
            // Debris uses five outputs. Some views also bind the two
            // untouched auxiliary targets. Preserve the full bound mask.
            ID3D11RenderTargetView* rt[8]{};
            dc->OMGetRenderTargets(8,rt,nullptr);
            UINT mask=0;
            for(UINT i=0;i<8;++i)if(rt[i]){mask|=1u<<i;rt[i]->Release();}
            if(!extra_instances12::Targets(mask))return Fail(e,"debris MRT layout");
            e.rigidTargets=mask==0x1F?5u:7u;
            if(!e.proof && acceptedColours!=e.Colours())return Fail(e,"debris target count changed");
        }
        Packet p{};p.origin=origin;p.count=count;p.instances=instances;
        ProgramState bound;
        dc->VSGetShader(&bound.vs,nullptr,nullptr);dc->PSGetShader(&bound.ps,nullptr,nullptr);
        dc->IAGetInputLayout(&bound.input);dc->RSGetState(&bound.raster);
        UINT stencil=0,mask=0;
        dc->OMGetDepthStencilState(&bound.z,&stencil);
        dc->OMGetBlendState(&bound.blend,p.factors,&mask);
        D3D11_PRIMITIVE_TOPOLOGY topology{};dc->IAGetPrimitiveTopology(&topology);
        if(topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST || mask!=UINT_MAX)return Fail(e,"topology or sample mask");
        ComPtr<ID3D11GeometryShader> gs;ComPtr<ID3D11DomainShader> ds;ComPtr<ID3D11HullShader> hs;
        dc->GSGetShader(&gs,nullptr,nullptr);dc->DSGetShader(&ds,nullptr,nullptr);dc->HSGetShader(&hs,nullptr,nullptr);
        if(gs || ds || hs)return Fail(e,"shader stages");
        BOOL value=FALSE;ComPtr<ID3D11Predicate> pred;dc->GetPredication(&pred,&value);
        if(pred)return Fail(e,"conditional draw");
        ID3D11Buffer* output[D3D11_SO_BUFFER_SLOT_COUNT]{};
        dc->SOGetTargets(D3D11_SO_BUFFER_SLOT_COUNT,output);
        bool so=false;
        for(auto* stream:output)if(stream){stream->Release();so=true;}
        if(so)return Fail(e,"stream output");
        if(!Build(p,bound,e))return false;
        auto& pipe=pipelines[p.program];
        UINT views=1;dc->RSGetViewports(&views,&p.vp);
        if(views!=1 || !(p.vp.Width>0 && p.vp.Height>0))return Fail(e,"viewport");
        if(pipe.scissor) {
            UINT rects=1;dc->RSGetScissorRects(&rects,&p.rect);
            if(rects!=1)return Fail(e,"scissor");
        }
        if(!Geometry(p,pipe,e))return false;
        p.upload=upload;
        p.instanceData=p.data[STREAM].buffer;p.firstInstance=p.data[STREAM].offset;
        for(UINT i=0;i<2;++i)p.owners[i]=p.matrices[i];
        if(!Freeze(p,e))return false;
        for(UINT i=0;i<4;++i)if(!Constant(p,i,pipe.program->constants[i],e))return false;
        if(lit && !Lighting(p,e))return false;
        for(UINT i=0;i<pipe.program->textures;++i) {
            auto& m=p.material[i];
            dc->PSGetShaderResources(MaterialSlot(i),1,&m.view);
            if(i<pipe.program->Samplers())dc->PSGetSamplers(i,1,&m.sampler);
            if(!m.view || (i<pipe.program->Samplers() && !m.sampler))return Fail(e,"material missing");
            if(lit && i>=forward::materialSlots && !draws.empty() &&
               m.view.Get()!=draws.front().material[i].view.Get())return Fail(e,"lighting view changed");
            m.view->GetDesc(&m.desc);
            if(!PrepareImage(m,i,e))return false;
        }
        if(!Output(e))return false;
        if(!e.proof && (draws.size()>=proof.size() || !proof[draws.size()].Matches(p,e)))
            return Fail(e,"binding changed");
        if(!Place(p,e))return false;
        draws.emplace_back(std::move(p));
        e.streams|=pipe.second ? 3u : 1u;
        ++e.draws;e.instances+=instances;e.indices+=UINT64(count)*instances;
        e.peak=(std::max)(e.peak,instances);
        if(e.proof) {
            dc->DrawIndexedInstanced(count,instances,0,0,0);
            coverage::Count(origin,coverage::Op::DrawIndexedInstanced,coverage::Path::Game11);
        }
        return true;
    }
    void Replay(Evidence& e) noexcept {
        if(!dc || draws.empty() || !e.MayReplay())return;
        Scope scope(dc.Get(),isolated.Get());
        ID3D11RenderTargetView* rt[7]{};
        for(UINT i=0;i<7;++i)rt[i]=targets[i].Get();
        dc->OMSetRenderTargets(e.Colours(),e.Colours()?rt:nullptr,dsv.Get());
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        for(auto& p:draws) {
            const auto& pipe=pipelines[p.program];const auto& s=pipe.key;
            dc->VSSetShader(s.vs.Get(),nullptr,0);dc->PSSetShader(s.ps.Get(),nullptr,0);
            dc->IASetInputLayout(s.input.Get());
            ID3D11Buffer* vb[]={p.data[VB].buffer.Get(),p.data[STREAM].buffer.Get()};
            UINT offsets[]={p.data[VB].offset,p.data[STREAM].offset};
            dc->IASetVertexBuffers(0,2,vb,p.stride,offsets);
            dc->IASetIndexBuffer(p.data[IB].buffer.Get(),p.format,p.data[IB].offset);
            dc->RSSetState(s.raster.Get());dc->RSSetViewports(1,&p.vp);
            if(pipe.scissor)dc->RSSetScissorRects(1,&p.rect);
            dc->OMSetDepthStencilState(s.z.Get(),0);dc->OMSetBlendState(s.blend.Get(),p.factors,UINT_MAX);
            for(UINT i=0;i<2;++i) {
                dc->VSSetShaderResources(i,1,p.matrices[i].GetAddressOf());
                dc->VSSetConstantBuffers(2*i,1,p.data[CB+i].buffer.GetAddressOf());
                dc->PSSetConstantBuffers(2*i,1,p.data[CB+2+i].buffer.GetAddressOf());
            }
            if(lit) {
                dc->PSSetConstantBuffers(3,1,p.data[EXTRA].buffer.GetAddressOf());
                for(UINT i=0;i<forward::lightSlots;++i)dc->PSSetShaderResources(MaterialSlot(kMaxTextures+i),1,p.lights[i].GetAddressOf());
            }
            for(UINT i=0;i<pipe.program->textures;++i) {
                dc->PSSetShaderResources(MaterialSlot(i),1,p.material[i].view.GetAddressOf());
                if(i<pipe.program->Samplers())dc->PSSetSamplers(i,1,p.material[i].sampler.GetAddressOf());
            }
            dc->DrawIndexedInstanced(p.count,p.instances,0,0,0);++e.replayed;
            coverage::Count(p.origin,coverage::Op::DrawIndexedInstanced,coverage::Path::Game11);
        }
    }
    bool Grow(Evidence& e) noexcept {
        const auto rows=(cursor+kPitch-1)/kPitch;
        e.packedBytes=rows*kPitch;e.textures=UINT(images.size());
        if(atlas.rows>=rows)return true;
        Atlas a;
        D3D11_BUFFER_DESC b{};b.ByteWidth=e.packedBytes;b.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        INSTANCE_HR(host->CreateBuffer(&b,nullptr,&a.raw),"raw page");
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};
        v.Format=DXGI_FORMAT_R32_TYPELESS;v.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;
        v.BufferEx.NumElements=b.ByteWidth/4;v.BufferEx.Flags=D3D11_BUFFEREX_SRV_FLAG_RAW;
        INSTANCE_HR(host->CreateShaderResourceView(a.raw.Get(),&v,&a.input),"raw view");
        D3D11_TEXTURE2D_DESC t{};
        t.Width=kWidth;t.Height=rows;t.Format=DXGI_FORMAT_R32_UINT;
        t.MipLevels=t.ArraySize=t.SampleDesc.Count=1;
        t.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        if(!a.packed.Create(host.Get(),device.Get(),t,e) || !Allocate(b.ByteWidth,a.geometry,e))return false;
        INSTANCE_HR(host->CreateUnorderedAccessView(a.packed.host.Get(),nullptr,&a.output),"packed UAV");
        a.rows=rows;atlas=std::move(a);return true;
    }
    void Pack(Evidence& e) noexcept {
        for(auto& a:images)RefreshImage(a);
        for(auto& p:draws)for(UINT i=0;i<kFields;++i) {
            auto& data=p.data[i];
            if(!data.copy)continue;
            const D3D11_BOX range{data.offset,0,0,data.offset+data.bytes,1,1};
            dc->CopySubresourceRegion(atlas.raw.Get(),0,data.at,0,0,data.buffer.Get(),0,
                                      i>=CB && i<LIGHT ? nullptr : &range);
            if(i==EXTRA)dc->CopySubresourceRegion(atlas.raw.Get(),0,data.at+data.bytes,0,0,padding.Get(),0,nullptr);
        }
        dc->CSSetShader(copy.Get(),nullptr,0);
        dc->CSSetShaderResources(0,1,atlas.input.GetAddressOf());
        dc->CSSetUnorderedAccessViews(0,1,atlas.output.GetAddressOf(),nullptr);
        dc->Dispatch(kWidth/64,e.packedBytes/kPitch,1);
        coverage::Count(0,coverage::Op::Dispatch,e.proof?coverage::Path::Proof11:coverage::Path::Bridge11);
        dc->ClearState();
    }

    void Emit(UINT id,const Packet& p) noexcept {
        const auto& pipe=pipelines[p.program];
        auto* cmd=list.Get();
        cmd->SetPipelineState(pipe.pso.Get());
        const auto base=atlas.geometry->GetGPUVirtualAddress();
        for(UINT i=0;i<4;++i)if(p.data[CB+i].bytes)
            cmd->SetGraphicsRootConstantBufferView(i,base+p.data[CB+i].at);
        const UINT start=id*descriptors;
        auto cpu=resources->GetCPUDescriptorHandleForHeapStart();cpu.ptr+=start*viewStep;
        auto gpu=resources->GetGPUDescriptorHandleForHeapStart();gpu.ptr+=start*viewStep;
        auto sample=samplers->GetCPUDescriptorHandleForHeapStart();sample.ptr+=id*kMaxTextures*samplerStep;
        auto filters=samplers->GetGPUDescriptorHandleForHeapStart();filters.ptr+=id*kMaxTextures*samplerStep;
        cmd->SetGraphicsRootDescriptorTable(4,gpu);
        for(UINT i=0;i<2;++i) {
            const auto& block=p.data[SB+i];
            const UINT stride=i?64:32;
            D3D12_SHADER_RESOURCE_VIEW_DESC v{};
            v.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;v.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            // The rigid vertex program has no SRVs. Populate explicit
            // null descriptors instead of inheriting the preceding model.
            v.Buffer.FirstElement=block.at/stride;v.Buffer.NumElements=rigid?1u:block.bytes/stride;
            v.Buffer.StructureByteStride=stride;
            device->CreateShaderResourceView(rigid?nullptr:atlas.geometry.Get(),&v,cpu);
            cpu.ptr+=viewStep;gpu.ptr+=viewStep;
        }
        cmd->SetGraphicsRootDescriptorTable(5,gpu);cmd->SetGraphicsRootDescriptorTable(6,filters);
        for(UINT i=0;i<kMaxTextures;++i) {
            D3D12_SHADER_RESOURCE_VIEW_DESC v{};
            v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;v.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
            v.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;v.Texture2D.MipLevels=1;
            D3D12_SAMPLER_DESC desc{};
            desc.AddressU=desc.AddressV=desc.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            desc.MaxAnisotropy=1;desc.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;desc.MaxLOD=D3D12_FLOAT32_MAX;
            ID3D12Resource* input=nullptr;
            if(i<pipe.program->textures) {
                const auto& m=p.material[i];
                input=images[m.image].copy.gpu.Get();
                v.Format=m.desc.Format;
                if(lit && i==3) {
                    // Reflection declares TextureCube, not an array index.
                    // The private resource starts at the original view's
                    // first face and retains every cube and mip in range.
                    const bool array=m.desc.ViewDimension==D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
                    v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURECUBE;
                    v.TextureCube.MipLevels=array?m.desc.TextureCubeArray.MipLevels:m.desc.TextureCube.MipLevels;
                    v.TextureCube.MostDetailedMip=array?m.desc.TextureCubeArray.MostDetailedMip:
                        m.desc.TextureCube.MostDetailedMip;
                    v.TextureCube.ResourceMinLODClamp=0;
                } else if(lit && i==4) {
                    const auto& shadow=m.desc.Texture2DArray;
                    v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                    v.Texture2DArray={shadow.MostDetailedMip,shadow.MipLevels,
                        shadow.FirstArraySlice,shadow.ArraySize,0,0};
                } else {
                    v.Texture2D.MipLevels=m.desc.Texture2D.MipLevels;
                    v.Texture2D.MostDetailedMip=m.desc.Texture2D.MostDetailedMip;
                }
            }
            if(i<pipe.program->Samplers()) {
                D3D11_SAMPLER_DESC a{};p.material[i].sampler->GetDesc(&a);
                desc.Filter=D3D12_FILTER(a.Filter);
                desc.AddressU=D3D12_TEXTURE_ADDRESS_MODE(a.AddressU);desc.AddressV=D3D12_TEXTURE_ADDRESS_MODE(a.AddressV);
                desc.AddressW=D3D12_TEXTURE_ADDRESS_MODE(a.AddressW);
                desc.MipLODBias=a.MipLODBias;desc.MaxAnisotropy=a.MaxAnisotropy;
                desc.ComparisonFunc=D3D12_COMPARISON_FUNC(a.ComparisonFunc);
                std::memcpy(desc.BorderColor,a.BorderColor,sizeof(desc.BorderColor));desc.MinLOD=a.MinLOD;desc.MaxLOD=a.MaxLOD;
            }
            device->CreateShaderResourceView(input,&v,cpu);cpu.ptr+=viewStep;
            device->CreateSampler(&desc,sample);sample.ptr+=samplerStep;
        }
        if(lit) {
            for(UINT i=0;i<forward::lightSlots;++i) {
                const auto& data=p.data[LIGHT+i];
                D3D12_SHADER_RESOURCE_VIEW_DESC view{};
                view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                view.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
                view.Buffer.StructureByteStride=forward::Stride(i);
                view.Buffer.FirstElement=data.at/forward::Stride(i);
                view.Buffer.NumElements=data.bytes/forward::Stride(i);
                device->CreateShaderResourceView(atlas.geometry.Get(),&view,cpu);cpu.ptr+=viewStep;
            }
            const D3D12_CONSTANT_BUFFER_VIEW_DESC cb{base+p.data[EXTRA].at,forward::lightingView};
            device->CreateConstantBufferView(&cb,cpu);
            gpu.ptr+=(kMaxTextures+forward::lightSlots)*viewStep;
            cmd->SetGraphicsRootDescriptorTable(7,gpu);
        }
        const auto& r=p.vp;
        const D3D12_VIEWPORT view{r.TopLeftX,r.TopLeftY,r.Width,r.Height,r.MinDepth,r.MaxDepth};
        D3D12_RECT clip{0,0,LONG(planes[7].work.gpu->GetDesc().Width),LONG(planes[7].work.gpu->GetDesc().Height)};
        if(pipe.scissor)clip=p.rect;
        cmd->RSSetViewports(1,&view);cmd->RSSetScissorRects(1,&clip);cmd->OMSetBlendFactor(p.factors);
        const D3D12_VERTEX_BUFFER_VIEW vb[]={{base+p.data[VB].at,p.data[VB].bytes,p.stride[0]},
            {base+p.data[STREAM].at,p.data[STREAM].bytes,p.stride[1]}};
        cmd->IASetVertexBuffers(0,pipe.second?2u:1u,vb);
        const D3D12_INDEX_BUFFER_VIEW ib{base+p.data[IB].at,p.data[IB].bytes,p.format};
        cmd->IASetIndexBuffer(&ib);
        cmd->DrawIndexedInstanced(p.count,p.instances,0,0,0);
    }
    bool Record(Evidence& e) noexcept {
        INSTANCE_HR(allocator->Reset(),"allocator reset");
        INSTANCE_HR(list->Reset(allocator.Get(),nullptr),"list reset");
        auto* cmd=list.Get();
        Move(cmd,atlas.packed.gpu.Get(),common,src);Move(cmd,atlas.geometry.Get(),common,dst);
        D3D12_TEXTURE_COPY_LOCATION from{},to{};
        from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;from.pResource=atlas.packed.gpu.Get();
        to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;to.pResource=atlas.geometry.Get();
        to.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,kWidth,e.packedBytes/kPitch,1,kPitch};
        const D3D12_BOX box{0,0,0,kWidth,e.packedBytes/kPitch,1};
        cmd->CopyTextureRegion(&to,0,0,0,&from,&box);
        Move(cmd,atlas.packed.gpu.Get(),src,common);Move(cmd,atlas.geometry.Get(),dst,read);
        for(auto& a:images)RecordImage(a);
        for(UINT i=e.First();i<8;i=e.Next(i))Move(cmd,planes[i].work.gpu.Get(),common,i==7?depth:render);
        cmd->SetGraphicsRootSignature(root.Get());
        ID3D12DescriptorHeap* heaps[]={resources.Get(),samplers.Get()};cmd->SetDescriptorHeaps(2,heaps);
        const auto rtv=rtvs->GetCPUDescriptorHandleForHeapStart(),view=dsvs->GetCPUDescriptorHandleForHeapStart();
        cmd->OMSetRenderTargets(e.Colours(),e.Colours()?&rtv:nullptr,TRUE,&view);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        for(UINT i=0;i<draws.size();++i)Emit(i,draws[i]);
        for(UINT i=e.First();i<8;i=e.Next(i))Move(cmd,planes[i].work.gpu.Get(),i==7?depth:render,common);
        for(auto& a:images)Move(cmd,a.copy.gpu.Get(),pixel,common);
        Move(cmd,atlas.geometry.Get(),read,common);
        INSTANCE_HR(cmd->Close(),"close list");return true;
    }
    bool Compare(UINT i,Evidence& e) noexcept {
        auto& target=planes[i];
        D3D11_TEXTURE2D_DESC d{};target.work.host->GetDesc(&d);
        d.BindFlags=d.MiscFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        // Depth copies must cover the complete subresource. Colour may
        // be read a stripe at a time on a bounded proof memory budget.
        if(i!=7)d.Height=(std::min)(d.Height,kStripe);
        ComPtr<ID3D11Texture2D> actual,candidate;
        INSTANCE_HR(host->CreateTexture2D(&d,nullptr,&actual),"original readback");
        INSTANCE_HR(host->CreateTexture2D(&d,nullptr,&candidate),"candidate readback");
        const bool visible=i==e.First();
        for(UINT y=0;y<e.height;y+=d.Height) {
            const auto n=(std::min)(d.Height,e.height-y);
            const D3D11_BOX area{0,y,0,e.width,y+n,1};
            dc->CopySubresourceRegion(actual.Get(),0,0,0,0,target.source.Get(),target.slice,i==7?nullptr:&area);
            dc->CopySubresourceRegion(candidate.Get(),0,0,0,0,target.work.host.Get(),0,i==7?nullptr:&area);
            ID3D11Texture2D* in[]={actual.Get(),candidate.Get(),before.Get()};
            D3D11_MAPPED_SUBRESOURCE m[3]{};
            const UINT count=visible?3:2;
            for(UINT k=0;k<count;++k) {
                const auto hr=dc->Map(in[k],0,D3D11_MAP_READ,0,&m[k]);
                if(FAILED(hr)) {
                    for(UINT j=0;j<k;++j)dc->Unmap(in[j],0);
                    return Fail(e,"proof mapping",hr);
                }
            }
            const UINT width=WidthOf(i,e);
            for(UINT row=0;row<n;++row) {
                auto line=[&](UINT k,UINT offset){return static_cast<const Byte*>(m[k].pData)+SIZE_T(offset)*m[k].RowPitch;};
                const auto* a=line(0,row);const auto* b=line(1,row);
                if(visible) {
                    const auto* original=reinterpret_cast<const UINT*>(a);
                    const auto* replay=reinterpret_cast<const UINT*>(b);
                    const auto* prior=reinterpret_cast<const UINT*>(line(2,y+row));
                    for(UINT x=0;x<e.width;++x) {
                        if(i==7){e.originalZ+=original[x]!=prior[x];e.candidateZ+=replay[x]!=prior[x];}
                        else if(lit) {
                            // RGB visibility and alpha have separate contracts.
                            const auto* baseline=line(2,y+row)+width*x;
                            const bool live=std::memcmp(a+width*x,baseline,6)!=0;
                            const bool candidateChanged=std::memcmp(b+width*x,baseline,6)!=0;
                            e.changed+=live;e.delta.visibilityChanges+=live!=candidateChanged;
                        } else {
                            const bool live=original[x]!=prior[x],candidateChanged=replay[x]!=prior[x];
                            e.changed+=live;e.delta.visibilityChanges+=live!=candidateChanged;
                        }
                    }
                }
                e.bytes+=e.width*width;
                if(!std::memcmp(a,b,e.width*width))continue;
                e.differentMask|=1u<<i;
                for(UINT x=0;x<e.width;++x) {
                    const auto* left=a+x*width;
                    const auto* right=b+x*width;
                    if(!std::memcmp(left,right,width))continue;
                    if(!e.different){e.x=x;e.y=y+row;}
                    UINT changes=0;
                    for(UINT lane=0;lane<width;++lane)changes+=left[lane]!=right[lane];
                    e.different+=changes;
                    if(lit && !i) {
                        e.alphaChanged+=std::memcmp(left+6,right+6,2)!=0;
                        e.delta.Record(4,left,right,changes); // RGBA16F
                    } else {
                        if(i==2 || i==4)e.alphaChanged+=std::memcmp(left+6,right+6,2)!=0;
                        e.delta.Record(i,left,right,changes);
                    }
                }
            }
            for(UINT k=0;k<count;++k)dc->Unmap(in[k],0);
        }
        return true;
    }
    bool Issue(Evidence& e) {
        if(!Grow(e) || !Record(e))return false;
        Scope isolate(dc.Get(),isolated.Get());
        Pack(e);
        const auto next=serial+1;
        INSTANCE_HR(dc->Signal(start11.Get(),next),"producer signal");
        dc->Flush();
        INSTANCE_HR(queue->Wait(ready.Get(),next),"producer wait");
        if(!geometry12::Current() || epoch!=geometry12::ticket)return Fail(e,"session",E_ABORT);
        ID3D12CommandList* commands[]={list.Get()};queue->ExecuteCommandLists(1,commands);
        e.submitted=e.draws;
        auto hr=queue->Signal(done.Get(),next);
        serial=next;
        if(FAILED(hr)) {
            // The seven live colours, if present, cannot be replayed.
            // Re-establish the consumer marker before returning private
            // depth. An unconfirmed submission keeps its owner pinned.
            broken=true;unsignalled=true;
            Idle();
            if(!e.direct || unsignalled || FAILED(device->GetDeviceRemovedReason()))
                return Fail(e,"consumer signal",hr);
        }
        hr=dc->Wait(end11.Get(),next);
        if(FAILED(hr)) {
            broken=true;
            if(!e.direct || FAILED(device->GetDeviceRemovedReason()) ||
               FAILED(done->SetEventOnCompletion(next,nullptr)))return Fail(e,"consumer wait",hr);
        }
        if(e.proof) {
            for(UINT i=e.First();i<8;i=e.Next(i))if(!Compare(i,e))return false;
            if(e.Compatible() && geometry12::Current() && epoch==geometry12::ticket) {
                std::vector<Seal> nextProof(draws.size());
                for(UINT i=0;i<draws.size();++i)nextProof[i].Save(draws[i],e);
                proof.swap(nextProof);acceptedWidth=e.width;acceptedHeight=e.height;
                acceptedColours=e.Colours();e.qualified=true;
                e.aliasReady=ShareValidatedOutputs(e);
            }
            return true;
        }
        // A live list was authorized immediately before execution.
        // Its depth must follow the colours even if a reset arrived
        // during the handoff. A fully private batch remains revocable.
        if(!e.direct && (!geometry12::Current() || epoch!=geometry12::ticket))
            return Fail(e,"stale proof",E_ABORT);
        e.published=true;
        for(UINT i=e.direct?7u:e.First();i<8;i=e.Next(i)) {
            auto& p=planes[i];
            dc->CopySubresourceRegion(p.source.Get(),p.slice,0,0,0,p.work.host.Get(),0,nullptr);
            ++e.returnCopies;
        }
        return true;
    }
    void Clear() noexcept {
        active=false;cursor=0;draws.clear();before.Reset();dsv.Reset();
        for(auto& v:targets)v.Reset();
        for(auto& p:planes)p.source.Reset();
    }
};
#undef INSTANCE_HR

Renderer::Renderer() noexcept=default;
Renderer::~Renderer() noexcept {
    // An exceptional queue with no completion fence must not have its
    // resources freed under outstanding commands at thread teardown.
    if(state && state->unsignalled && !state->Idle() && state->unsignalled)(void)state.release();
}
bool Renderer::Qualified() const noexcept {
    return state && !state->broken && !state->proof.empty() && geometry12::Current() &&
           state->epoch==geometry12::ticket;
}
bool Renderer::TryRetire(ID3D11DeviceContext* current) noexcept {
    if(!state)return true;
    auto& s=*state;
    if(!current || current!=s.owner.Get() || s.active)return false;
    // The consumer fence only closes the DX12 side. Keep the complete
    // object until the original immediate context also finishes the
    // return copies (or the frozen fallback after a rejected run).
    if(s.unsignalled && !s.Idle())return false;
    s.retirement.unconfirmed=s.unsignalled;
    if(!s.retirement.Poll(current,s.owner.Get(),s.dc.Get(),s.ready.Get(),s.start11.Get(),
                          s.done.Get(),s.serial))return false;
    s.serial=0;s.unsignalled=false;
    state.reset();return true;
}
bool Renderer::Retire() noexcept {
    if(!state)return true;
    if(state->active || !state->Idle())return false;
    state.reset();return true;
}
bool Renderer::Begin(ID3D11DeviceContext* dc,UINT pass,bool proof,Evidence& e,bool debris) noexcept {
    e={};e.pass=pass;e.proof=proof;e.debris=debris;
    if(!dc || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || !geometry12::Current() ||
       (pass!=0 && pass!=1 && pass!=3 && !e.Forward()))return Fail(e,"scope");
    if(state && (state->epoch!=geometry12::ticket || state->owner.Get()!=dc ||
                 state->lit!=e.Forward() || state->rigid!=debris || state->retirement.tail))return Fail(e,"owner changed",E_ABORT);
    if(state && (state->active || !state->Idle()))return Fail(e,"busy",DXGI_ERROR_WAS_STILL_DRAWING);
    if(!proof && !Qualified())return Fail(e,"proof required");
    if(!state) {
        std::unique_ptr<State> fresh(new(std::nothrow) State);
        if(!fresh)return Fail(e,"allocation",E_OUTOFMEMORY);
        if(!fresh->Init(dc,e))return false;
        fresh->epoch=geometry12::ticket;
        state=std::move(fresh);
    }
    auto& s=*state;
    if(s.broken)return Fail(e,"retired queue");
    if(proof) {
        s.DropShared();
        s.proof.clear();s.images.clear();s.textureBytes=0;s.pipelines.clear();
        s.acceptedWidth=s.acceptedHeight=0;
    }
    s.active=true;
    return true;
}
bool Renderer::Capture(UINT origin,UINT count,UINT instances,Evidence& e,UINT upload) noexcept {
    try {return state && !e.failure && state->Capture(origin,count,instances,e,upload);}
    catch(...) {return Fail(e,"capture capacity",E_OUTOFMEMORY);}
}
void Renderer::End(Evidence& e,bool cancel) noexcept {
    if(!state || !state->active)return;
    auto& s=*state;
    if(!e.proof && s.draws.size()!=s.proof.size())Fail(e,"run changed");
    if(cancel && !e.failure)Fail(e,"cancelled",E_ABORT);
    if(!e.failure && !s.draws.empty()) {
        try {s.Issue(e);}
        catch(...){Fail(e,"proof capacity",E_OUTOFMEMORY);}
    }
    if(e.submitted)for(const auto& packet:s.draws) {
        coverage::Count(packet.origin,coverage::Op::DrawIndexedInstanced,
            e.proof?coverage::Path::Proof12:e.published?coverage::Path::Native12:coverage::Path::Extra12);
        if(e.published && !e.proof)
            coverage::Published(packet.origin,coverage::Op::DrawIndexedInstanced,1,1);
    }
    s.Replay(e);
    s.Clear();
}
} // namespace crew::instance12
