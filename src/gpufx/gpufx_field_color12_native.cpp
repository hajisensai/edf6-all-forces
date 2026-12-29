#include "gpufx_field_color12_batch.h"
#include "gpufx_mesh12_coverage.h"
#include "gpufx_mesh12_session.h"
#include "gpufx_shared12.h"
#include "../plugin_log.h"
#include <atomic>
#include <climits>
#include <cmath>
#include <algorithm>
#include <cstring>
#include <d3dcompiler.h>
#include <new>
#include <vector>
#include <unordered_map>

// Reproduce the immediate field draw from its live buffer ranges and
// unmodified game shader pair. A separate fence chain transports GPU data
// from the stock DX11 device on the same adapter. No 11-on-12 dependency.
namespace crew::fieldcolor {
namespace {
using Microsoft::WRL::ComPtr;
using Byte=unsigned char;
constexpr UINT kWords=1024,kPitch=kWords*4,kSlots=3;
constexpr UINT kStride=24,kTableStrides[]={80,16,80,64};
struct Array {
    D3D11_TEXTURE2D_DESC texture{};
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
};
struct Key {
    UINT width=0,height=0;
    Program shader{};
    DXGI_FORMAT output[7]{};
    Array arrays[2]{};
    D3D11_BLEND_DESC blend{};
    D3D11_DEPTH_STENCIL_DESC depth{};
    D3D11_RASTERIZER_DESC raster{};
    UINT samples=0;
};
struct Data {
    ComPtr<ID3D11Buffer> buffer;
    UINT begin=0,bytes=0;
};
struct Bindings {
    Key key{};
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Texture2D> target[7],depth,textures[2];
    Data vb,ib,cb[4],table[4];
    D3D11_SHADER_RESOURCE_VIEW_DESC views[4]{};
    D3D11_SAMPLER_DESC sampler[2]{};
    D3D11_VIEWPORT viewport{};
    D3D11_RECT scissor{};
    FLOAT factors[4]{};
    UINT count=0,stencil=0,rows=0;
    UINT64 cursor=0;
    bool Place(Data& data,UINT alignment,UINT bind,UINT expected=0,UINT stride=0) noexcept {
        if(!data.buffer)return false;
        D3D11_BUFFER_DESC b{};data.buffer->GetDesc(&b);
        if(!b.ByteWidth || !(b.BindFlags&bind) || (expected && b.ByteWidth!=expected))return false;
        if(stride && (b.StructureByteStride!=stride || !(b.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED)))return false;
        cursor=(cursor+alignment-1)/alignment*alignment;
        data.begin=UINT(cursor);data.bytes=b.ByteWidth;
        cursor+=b.ByteWidth;
        return cursor<=UINT64(kPitch)*16384;
    }
    template<class View>
    static bool Texture(View* view,ComPtr<ID3D11Texture2D>& tex,D3D11_TEXTURE2D_DESC& d) noexcept {
        ComPtr<ID3D11Resource> r;
        if(!view)return false;
        view->GetResource(&r);
        if(!r || FAILED(r.As(&tex)))return false;
        tex->GetDesc(&d);
        return d.SampleDesc.Count==1 && !d.SampleDesc.Quality;
    }
    const char* Capture(ID3D11DeviceContext* c,UINT n) noexcept {
        if(!c || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || !n || n%3)return "primitive count";
        ComPtr<ID3D11Predicate> predicate;BOOL selected=FALSE;
        c->GetPredication(&predicate,&selected);
        if(predicate)return "predication";
        Program vertex{};
        c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);
        if(!Tagged(vs.Get(),vertex) || vertex.signature!=0x7B0F7384 ||
           !Tagged(ps.Get(),key.shader) || key.shader.outputs!=5 ||
           key.shader.arrays<1 || key.shader.arrays>2)return "shader signature";
        ComPtr<ID3D11GeometryShader> gs;ComPtr<ID3D11HullShader> hs;ComPtr<ID3D11DomainShader> ds;
        c->GSGetShader(&gs,nullptr,nullptr);c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&ds,nullptr,nullptr);
        if(gs || hs || ds)return "other stages";
        UINT stride=0,vo=0,io=0;DXGI_FORMAT format{};
        D3D11_PRIMITIVE_TOPOLOGY topology{};
        c->IAGetPrimitiveTopology(&topology);
        c->IAGetVertexBuffers(0,1,&vb.buffer,&stride,&vo);
        c->IAGetIndexBuffer(&ib.buffer,&format,&io);
        if(topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST || stride!=kStride || vo || io ||
           format!=DXGI_FORMAT_R16_UINT || !Place(vb,4,D3D11_BIND_VERTEX_BUFFER) || vb.bytes%kStride ||
           !Place(ib,4,D3D11_BIND_INDEX_BUFFER) || n>ib.bytes/2)return "IA geometry";
        count=n;

        ComPtr<ID3D11DeviceContext1> c1;
        if(FAILED(c->QueryInterface(IID_PPV_ARGS(&c1))))return "CB offsets";
        UINT first[4]{},length[4]{};
        c1->VSGetConstantBuffers1(0,1,&cb[0].buffer,&first[0],&length[0]);
        c1->VSGetConstantBuffers1(1,1,&cb[1].buffer,&first[1],&length[1]);
        c1->PSGetConstantBuffers1(0,1,&cb[2].buffer,&first[2],&length[2]);
        c1->PSGetConstantBuffers1(2,1,&cb[3].buffer,&first[3],&length[3]);
        const UINT expected[]={608,64,key.shader.system,key.shader.user};
        for(UINT i=0;i<4;++i) {
            if(first[i] || length[i]*16u<expected[i] ||
               !Place(cb[i],256,D3D11_BIND_CONSTANT_BUFFER) || cb[i].bytes<expected[i] ||
               cb[i].bytes>65536 || (cb[i].bytes&15))return "CB byte range";
        }

        for(UINT i=0;i<key.shader.arrays+4;++i) {
            ComPtr<ID3D11ShaderResourceView> srv;
            c->PSGetShaderResources(i,1,&srv);
            if(!srv)return "unbound terrain data";
            if(i<key.shader.arrays) {
                auto& a=key.arrays[i];
                srv->GetDesc(&a.view);
                if(a.view.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2DARRAY ||
                   !Texture(srv.Get(),textures[i],a.texture))return "texture array";
            } else {
                const UINT j=i-key.shader.arrays;
                auto& v=views[j];
                srv->GetDesc(&v);
                ComPtr<ID3D11Resource> r;srv->GetResource(&r);
                const UINT row=kTableStrides[j];
                // The shipped view uses BUFFEREX even for structured
                // tables. Preserve its element range, rejecting raw views.
                if(v.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX && !v.BufferEx.Flags) {
                    const auto span=v.BufferEx;
                    v.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
                    v.Buffer.FirstElement=span.FirstElement;v.Buffer.NumElements=span.NumElements;
                }
                if(!r || FAILED(r.As(&table[j].buffer)) || v.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER ||
                   v.Format!=DXGI_FORMAT_UNKNOWN || !Place(table[j],row,D3D11_BIND_SHADER_RESOURCE,0,row) ||
                   UINT64(v.Buffer.FirstElement)+v.Buffer.NumElements>table[j].bytes/row)return "structured range";
            }
        }
        rows=UINT((cursor+kPitch-1)/kPitch);

        for(UINT i=0;i<2;++i) {
            ComPtr<ID3D11SamplerState> s;c->PSGetSamplers(i,1,&s);
            if(!s)return "sampler";
            s->GetDesc(&sampler[i]);
        }
        ComPtr<ID3D11DepthStencilView> dsv;ID3D11RenderTargetView* all[8]{};
        c->OMGetRenderTargets(8,all,&dsv);
        ComPtr<ID3D11RenderTargetView> rtv[8];
        for(UINT i=0;i<8;++i)rtv[i].Attach(all[i]);
        if(rtv[7] || !dsv)return "MRT count or missing DSV";
        D3D11_DEPTH_STENCIL_VIEW_DESC z{};dsv->GetDesc(&z);
        D3D11_TEXTURE2D_DESC d{};
        if(z.Format!=DXGI_FORMAT_D32_FLOAT || z.Flags || z.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D ||
           !Texture(dsv.Get(),depth,d) || d.ArraySize!=1 || d.MipLevels!=1)return "depth surface";
        key.width=d.Width;key.height=d.Height;
        for(UINT i=0;i<7;++i) {
            if(!Texture(rtv[i].Get(),target[i],d) || d.Width!=key.width || d.Height!=key.height ||
               d.MipLevels!=1 || d.ArraySize!=1)return "MRT extent";
            D3D11_RENDER_TARGET_VIEW_DESC v{};rtv[i]->GetDesc(&v);
            if(v.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D || v.Texture2D.MipSlice)return "RTV slice";
            key.output[i]=v.Format;
        }
        ComPtr<ID3D11BlendState> blend;
        c->OMGetBlendState(&blend,factors,&key.samples);
        if(blend) {
            blend->GetDesc(&key.blend);
            ComPtr<ID3D11BlendState1> b;
            if(SUCCEEDED(blend.As(&b))) {
                D3D11_BLEND_DESC1 desc{};b->GetDesc1(&desc);
                for(const auto& slot:desc.RenderTarget)if(slot.LogicOpEnable)return "logic operation";
            }
        } else {
            auto& t=key.blend.RenderTarget[0];
            t.RenderTargetWriteMask=15;t.SrcBlend=t.SrcBlendAlpha=D3D11_BLEND_ONE;
            t.DestBlend=t.DestBlendAlpha=D3D11_BLEND_ZERO;t.BlendOp=t.BlendOpAlpha=D3D11_BLEND_OP_ADD;
        }
        ComPtr<ID3D11DepthStencilState> dsState;
        c->OMGetDepthStencilState(&dsState,&stencil);
        if(dsState)dsState->GetDesc(&key.depth);
        if(!key.depth.DepthEnable || key.depth.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ALL ||
           key.depth.DepthFunc!=D3D11_COMPARISON_LESS_EQUAL || key.depth.StencilEnable)return "depth test";
        ComPtr<ID3D11RasterizerState> raster;c->RSGetState(&raster);
        if(raster) {
            raster->GetDesc(&key.raster);
            ComPtr<ID3D11RasterizerState2> latest;
            if(SUCCEEDED(raster.As(&latest))) {
                D3D11_RASTERIZER_DESC2 desc{};latest->GetDesc2(&desc);
                if(desc.ForcedSampleCount || desc.ConservativeRaster)return "raster extension";
            }
        } else {
            key.raster.FillMode=D3D11_FILL_SOLID;key.raster.CullMode=D3D11_CULL_BACK;
            key.raster.DepthClipEnable=TRUE;
        }
        UINT size=1;c->RSGetViewports(&size,&viewport);
        if(size!=1 || viewport.Width<=0 || viewport.Height<=0)return "viewport";
        scissor={0,0,LONG(key.width),LONG(key.height)};
        if(key.raster.ScissorEnable) {
            size=1;c->RSGetScissorRects(&size,&scissor);
            if(size!=1)return "scissor";
        }
        return nullptr;
    }
};
static_assert(kPitch%D3D12_TEXTURE_DATA_PITCH_ALIGNMENT==0);
// An index buffer is not an NT-shareable DX11 resource. Preserve the
// exact bytes on the GPU, including vertex data, index width and b0.
constexpr char kPack[]=
    "ByteAddressBuffer src:register(t0);RWTexture2D<uint> dst:register(u0);"
    "[numthreads(64,1,1)] void main(uint3 id:SV_DispatchThreadID){"
    "dst[id.xy]=src.Load(4*(id.x+1024*id.y));}";
// Every item has a separate CB range and descriptor offsets. A block
// crosses the API boundary once, even when it switches pixel programs.
struct Work {
    // kMaxMeshes bounds one independently proved leaf. The live
    // aggregate is limited by actual sampler descriptors and byte
    // placement, not the arbitrary number of meshes in one donor.
    static constexpr UINT capacity=D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE/2;
    const Bindings* items[capacity]{};
    ID3D12PipelineState* pipelines[capacity]{};
    UINT count=0,rows=0,indices=0;
    bool submitted=false;
};
struct Shared {
    ComPtr<ID3D12Resource> gpu;
    ComPtr<ID3D11Texture2D> host;
};
struct Slot {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12DescriptorHeap> resources,samplers;
    UINT64 complete=0;
    UINT descriptors=0;
    // Populated only for a frozen batch layout. Its live source buffers
    // are still snapped and transferred every time it is submitted.
    Work recorded{};
    ID3D12Resource* pinned=nullptr;
    bool Matches(const Work& work,ID3D12Resource* target) const noexcept {
        if(!list || !pinned || pinned!=target || recorded.count!=work.count ||
           recorded.indices!=work.indices || recorded.rows!=work.rows)return false;
        for(UINT i=0;i<work.count;++i) {
            if(recorded.items[i]!=work.items[i] || recorded.pipelines[i]!=work.pipelines[i])return false;
        }
        return true;
    }
};

struct Scope {
    ID3D11DeviceContext4* dc;
    ComPtr<ID3DDeviceContextState> old;
    Scope(ID3D11DeviceContext4* c,ID3DDeviceContextState* state) noexcept : dc(c) {
        dc->SwapDeviceContextState(state,&old);dc->ClearState();
    }
    ~Scope() noexcept {dc->ClearState();dc->SwapDeviceContextState(old.Get(),nullptr);}
};
}

struct Renderer::State {
    Key key;
    Shared colours[7],arrays[2];
    ComPtr<ID3D12DescriptorHeap> render;
    UINT rtvStep=0,resourceStep=0,samplerStep=0;
    ComPtr<ID3D11VertexShader> vsKey;
    ComPtr<ID3D11PixelShader> psKey;
    // Holding host references prevents recycling while the destination
    // cache is live. These resources never cross an output-set change.
    ComPtr<ID3D11Texture2D> hosts[10];
    bool verification=false;
    UINT sharedTargets=0,sharedTextures=0,availableTargets=0;
    bool Same(const Bindings& b,bool verify) const noexcept {
        if(verification!=verify || std::memcmp(&key,&b.key,sizeof(Key)) ||
           vsKey.Get()!=b.vs.Get() || psKey.Get()!=b.ps.Get())return false;
        for(UINT i=0;i<7;++i)if(hosts[i] && hosts[i].Get()!=b.target[i].Get())return false;
        if(hosts[7] && hosts[7].Get()!=b.depth.Get())return false;
        for(UINT i=0;i<key.shader.arrays;++i)if(hosts[i+8] && hosts[i+8].Get()!=b.textures[i].Get())return false;
        return true;
    }
    bool Borrow(UINT slot,ID3D11Texture2D* texture,DXGI_FORMAT format,D3D12_RESOURCE_FLAGS required,
                ComPtr<ID3D12Resource>& out) noexcept {
        ComPtr<ID3D12Resource> gpu;
        if(!post12::BorrowShared(texture,device.Get(),gpu.GetAddressOf()))return false;
        D3D11_TEXTURE2D_DESC actual{};texture->GetDesc(&actual);
        const auto d=gpu->GetDesc();
        if(d.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || d.Format!=format || d.Width!=actual.Width ||
           d.Height!=actual.Height || d.DepthOrArraySize!=actual.ArraySize || d.MipLevels!=actual.MipLevels ||
           d.SampleDesc.Count!=1 || d.SampleDesc.Quality || (d.Flags&required)!=required)return false;
        if(slot<8) {
            availableTargets|=1u<<slot;
            // A depth allocation may read back correctly and still
            // leave DX11's next hardware test observing older contents.
            // Only DX11 writes its live DSV, including on a shared host.
            if(verification || slot==7)return false;
        }
        hosts[slot]=texture;
        out=std::move(gpu);
        if(slot<8)sharedTargets|=1u<<slot;
        else sharedTextures|=1u<<(slot-8);
        return true;
    }
    ComPtr<ID3D11DeviceContext> owner;
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D11Device5> graphics;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<ID3D11ComputeShader> pack;
    ComPtr<ID3D11Buffer> raw;
    ComPtr<ID3D11ShaderResourceView> source;
    ComPtr<ID3D11UnorderedAccessView> packed;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D12QueryHeap> query;
    ComPtr<ID3D12Resource> readSamples,trace;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT initial{},initialDSV{};
    bool captureDepth=false;
    void InitialDepth(ID3D12GraphicsCommandList* cmd,ID3D12Resource* from,
                      D3D12_PLACED_SUBRESOURCE_FOOTPRINT offset) noexcept {
        D3D12_TEXTURE_COPY_LOCATION dst{},src{};
        dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.pResource=trace.Get();dst.PlacedFootprint=offset;
        src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource=from;
        cmd->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
    }
    ComPtr<ID3D11Fence> ready11,done11;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pso;
    ComPtr<ID3D12DescriptorHeap> views;
    ComPtr<ID3D12Resource> depth,geometry;
    Shared z,atlas;
    Slot slots[kSlots];
    UINT capacity=0;
    UINT64 serial=0;
    HRESULT error=S_OK;
    const char* fault=nullptr;
    retire12::ReturnFence retirement;
    bool recording=false;
    bool TryRetire(ID3D11DeviceContext* current) noexcept {
        return !recording && retirement.Poll(current,owner.Get(),context.Get(),ready.Get(),
                                              ready11.Get(),done.Get(),serial);
    }
    bool Check(HRESULT hr,const char* stage) noexcept {
        if(SUCCEEDED(hr))return true;
        fault=stage;error=hr;return false;
    }
    bool Fence(ComPtr<ID3D12Fence>& fence,ComPtr<ID3D11Fence>& alias) noexcept {
        HANDLE handle=nullptr;
        if(!Check(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence)),"field fence") ||
           !Check(device->CreateSharedHandle(fence.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"field fence handle"))return false;
        const auto hr=graphics->OpenSharedFence(handle,IID_PPV_ARGS(&alias));
        CloseHandle(handle);
        return Check(hr,"field fence import");
    }
    bool Resource(D3D12_RESOURCE_DESC d,ComPtr<ID3D12Resource>& out,bool shared=false) noexcept {
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        if(!d.DepthOrArraySize)d.DepthOrArraySize=1;
        if(!d.MipLevels)d.MipLevels=1;
        d.SampleDesc.Count=1;
        return Check(device->CreateCommittedResource(&hp,shared ? D3D12_HEAP_FLAG_SHARED : D3D12_HEAP_FLAG_NONE,
                     &d,D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&out)),"field allocation");
    }
    bool Share(Shared& out,UINT w,UINT h,DXGI_FORMAT format,bool writable) noexcept {
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=w;d.Height=h;d.Format=format;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET|D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
        if(writable)d.Flags|=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        HANDLE handle=nullptr;
        if(!Resource(d,out.gpu,true) ||
           !Check(device->CreateSharedHandle(out.gpu.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"field texture handle"))return false;
        const auto hr=graphics->OpenSharedResource1(handle,IID_PPV_ARGS(&out.host));
        CloseHandle(handle);
        return Check(hr,"field texture import");
    }
    bool Capacity(UINT rows) noexcept {
        if(rows<=capacity)return true;
        if(serial && done->GetCompletedValue()<serial)return false;
        UINT amount=1;
        while(amount<rows)amount*=2;
        // Neither a reused address nor a new atlas inherits a recorded VA.
        for(auto& slot:slots)slot.pinned=nullptr;
        source.Reset();raw.Reset();packed.Reset();atlas=Shared{};geometry.Reset();
        D3D11_BUFFER_DESC b{};
        b.ByteWidth=amount*kPitch;b.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format=DXGI_FORMAT_R32_TYPELESS;view.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;
        view.BufferEx.NumElements=amount*kWords;view.BufferEx.Flags=D3D11_BUFFEREX_SRV_FLAG_RAW;
        D3D12_RESOURCE_DESC vb{};
        vb.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;vb.Width=b.ByteWidth;vb.Height=1;vb.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if(!Check(graphics->CreateBuffer(&b,nullptr,&raw),"field raw buffer") ||
           !Check(graphics->CreateShaderResourceView(raw.Get(),&view,&source),"field raw SRV") ||
           !Share(atlas,kWords,amount,DXGI_FORMAT_R32_UINT,true) ||
           !Check(graphics->CreateUnorderedAccessView(atlas.host.Get(),nullptr,&packed),"field transfer UAV") ||
           !Resource(vb,geometry))return false;
        capacity=amount;return true;
    }
    bool ArrayLink(Shared& out,D3D11_TEXTURE2D_DESC d) noexcept {
        d.Usage=D3D11_USAGE_DEFAULT;d.CPUAccessFlags=0;
        d.MiscFlags=post12::kSharedFlags;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        // Even compressed arrays keep their native format, slices,
        // mip tail and sRGB interpretation across the API boundary.
        return Check(graphics->CreateTexture2D(&d,nullptr,&out.host),"terrain material array") &&
               post12::AttachShared(out.host.Get()) &&
               post12::BorrowShared(out.host.Get(),device.Get(),out.gpu.GetAddressOf());
    }
    bool Heap(D3D12_DESCRIPTOR_HEAP_TYPE type,UINT n,bool visible,ComPtr<ID3D12DescriptorHeap>& out) noexcept {
        D3D12_DESCRIPTOR_HEAP_DESC h{};
        h.Type=type;h.NumDescriptors=n;
        h.Flags=visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        return Check(device->CreateDescriptorHeap(&h,IID_PPV_ARGS(&out)),"terrain descriptor heap");
    }
    bool Pipeline(HMODULE runtime,const Bindings& b) {
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!serialize)return Check(E_NOINTERFACE,"terrain root serializer");
        D3D12_ROOT_PARAMETER parameters[6]{};
        const UINT regs[]={0,1,0,2};
        for(UINT i=0;i<4;++i) {
            parameters[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
            parameters[i].Descriptor={regs[i],0};
            parameters[i].ShaderVisibility=i<2 ? D3D12_SHADER_VISIBILITY_VERTEX : D3D12_SHADER_VISIBILITY_PIXEL;
        }
        const D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,key.shader.arrays+4,0,0,0},
                                                {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,2,0,0,0}};
        for(UINT i=0;i<2;++i) {
            parameters[i+4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            parameters[i+4].DescriptorTable={1,&ranges[i]};
            parameters[i+4].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        }
        D3D12_ROOT_SIGNATURE_DESC signature{};
        signature.NumParameters=6;signature.pParameters=parameters;
        signature.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        ComPtr<ID3DBlob> blob;
        if(!Check(serialize(&signature,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr),"terrain serialize") ||
           !Check(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root)),
                  "terrain root"))return false;
        return BuildPSO(b,pso);
    }
    bool BuildPSO(const Bindings& b,ComPtr<ID3D12PipelineState>& output) {
        std::vector<Byte> vertex(3748),pixel(b.key.shader.bytes);
        if(!ReadProgram(b.vs.Get(),vertex.data(),UINT(vertex.size())) ||
           !ReadProgram(b.ps.Get(),pixel.data(),UINT(pixel.size())))return Check(E_FAIL,"terrain bytecode");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
        p.pRootSignature=root.Get();p.VS={vertex.data(),vertex.size()};p.PS={pixel.data(),pixel.size()};
        p.SampleMask=key.samples;p.SampleDesc.Count=1;p.DSVFormat=DXGI_FORMAT_D32_FLOAT;
        p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        const D3D12_INPUT_ELEMENT_DESC elements[]={
             {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
             {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0}};
        p.InputLayout={elements,2};
        p.NumRenderTargets=7;
        p.BlendState.IndependentBlendEnable=TRUE;
        p.BlendState.AlphaToCoverageEnable=key.blend.AlphaToCoverageEnable;
        for(UINT i=0;i<7;++i) {
            p.RTVFormats[i]=key.output[i];
            const auto& input=key.blend.RenderTarget[key.blend.IndependentBlendEnable ? i : 0];
            auto& out=p.BlendState.RenderTarget[i];
            out.BlendEnable=input.BlendEnable;out.RenderTargetWriteMask=input.RenderTargetWriteMask;
            out.SrcBlend=D3D12_BLEND(input.SrcBlend);out.DestBlend=D3D12_BLEND(input.DestBlend);
            out.SrcBlendAlpha=D3D12_BLEND(input.SrcBlendAlpha);out.DestBlendAlpha=D3D12_BLEND(input.DestBlendAlpha);
            out.BlendOp=D3D12_BLEND_OP(input.BlendOp);out.BlendOpAlpha=D3D12_BLEND_OP(input.BlendOpAlpha);
        }
        auto& raster=p.RasterizerState;
        const auto& r=key.raster;
        raster.FillMode=D3D12_FILL_MODE(r.FillMode);raster.CullMode=D3D12_CULL_MODE(r.CullMode);
        raster.FrontCounterClockwise=r.FrontCounterClockwise;raster.DepthBias=r.DepthBias;
        raster.DepthBiasClamp=r.DepthBiasClamp;raster.SlopeScaledDepthBias=r.SlopeScaledDepthBias;
        raster.DepthClipEnable=r.DepthClipEnable;raster.MultisampleEnable=r.MultisampleEnable;
        raster.AntialiasedLineEnable=r.AntialiasedLineEnable;
        auto& ds=p.DepthStencilState;
        ds.DepthEnable=TRUE;ds.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;ds.DepthFunc=D3D12_COMPARISON_FUNC(key.depth.DepthFunc);
        ds.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        ds.BackFace=ds.FrontFace;
        return Check(device->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&output)),"field graphics PSO");
    }
    bool Init(const Bindings& binding) {
        const HMODULE runtime=post12::Runtime12();
        ComPtr<ID3D11Device> base;owner->GetDevice(&base);
        const auto level=base->GetFeatureLevel();
        const UINT flags=(base->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED) ?
            D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
        ComPtr<ID3DBlob> bridge;
        if(!Check(owner.As(&context),"field context4") || !Check(base.As(&graphics),"field device5") ||
           !Check(graphics->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                  nullptr,&isolated),"field context state") ||
           !Check(dx12::Hub::Acquire(base.Get(),device,queue),"field DX12 shared hub") ||
           !Fence(ready,ready11) || !Fence(done,done11) || !Pipeline(runtime,binding) ||
           !Check(D3DCompile(kPack,sizeof(kPack)-1,"field pack",nullptr,nullptr,"main","cs_5_0",
                  D3DCOMPILE_WARNINGS_ARE_ERRORS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&bridge,nullptr),"field pack compile") ||
           !Check(graphics->CreateComputeShader(bridge->GetBufferPointer(),bridge->GetBufferSize(),nullptr,&pack),"field pack shader"))return false;
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=key.width;d.Height=key.height;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;d.Format=DXGI_FORMAT_R32_TYPELESS;
        D3D12_DESCRIPTOR_HEAP_DESC heap{};heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;heap.NumDescriptors=1;
        // Report whether the host exposes the resource, but never
        // dispatch a depth write against it. A diagnostic keeps its
        // independent input trace and DSV. A publishing trial can use
        // a dedicated shared D32 reached by two GPU copies from DX11.
        Borrow(7,binding.depth.Get(),DXGI_FORMAT_R32_TYPELESS,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,depth);
        if(!verification) {
            D3D11_TEXTURE2D_DESC privateZ{};
            privateZ.Width=key.width;privateZ.Height=key.height;
            privateZ.ArraySize=privateZ.MipLevels=privateZ.SampleDesc.Count=1;
            privateZ.Format=DXGI_FORMAT_R32_TYPELESS;
            privateZ.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
            privateZ.MiscFlags=post12::kSharedFlags;
            ComPtr<ID3D11Texture2D> target;
            if(SUCCEEDED(graphics->CreateTexture2D(&privateZ,nullptr,&target)) && post12::AttachShared(target.Get()) &&
               post12::BorrowShared(target.Get(),device.Get(),depth.GetAddressOf()))z.host=std::move(target);
        }
        if(!depth && (!Share(z,key.width,key.height,DXGI_FORMAT_R32_FLOAT,false) || !Resource(d,depth)))return false;
        if(!Check(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&views)),"field DSV heap"))return false;
        D3D12_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D32_FLOAT;dv.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(depth.Get(),&dv,views->GetCPUDescriptorHandleForHeapStart());
        if(!Heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV,7,false,render))return false;
        rtvStep=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        resourceStep=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        samplerStep=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        auto handle=render->GetCPUDescriptorHandleForHeapStart();
        for(UINT i=0;i<7;++i) {
            if(!Borrow(i,binding.target[i].Get(),key.output[i],D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,colours[i].gpu) &&
               !Share(colours[i],key.width,key.height,key.output[i],false))return false;
            device->CreateRenderTargetView(colours[i].gpu.Get(),nullptr,handle);
            handle.ptr+=rtvStep;
        }
        for(UINT i=0;i<key.shader.arrays;++i) {
            const auto& tex=key.arrays[i].texture;
            if(!Borrow(i+8,binding.textures[i].Get(),tex.Format,D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS,arrays[i].gpu) &&
               !ArrayLink(arrays[i],tex))return fault ? false : Check(E_FAIL,"terrain material share");
        }
        return true;
    }

    bool Descriptors(Slot& slot,const Bindings& b,UINT ordinal) noexcept {
        if(ordinal>=slot.descriptors)return false;
        auto handle=slot.resources->GetCPUDescriptorHandleForHeapStart();
        handle.ptr+=6*ordinal*resourceStep;
        for(UINT i=0;i<key.shader.arrays;++i) {
            const auto& v=key.arrays[i].view;
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            srv.Format=v.Format;
            const auto& a=v.Texture2DArray;
            srv.Texture2DArray={a.MostDetailedMip,a.MipLevels,a.FirstArraySlice,a.ArraySize,0,0.f};
            device->CreateShaderResourceView(arrays[i].gpu.Get(),&srv,handle);handle.ptr+=resourceStep;
        }
        for(UINT i=0;i<4;++i) {
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
            srv.Buffer.StructureByteStride=kTableStrides[i];
            srv.Buffer.FirstElement=b.table[i].begin/kTableStrides[i]+b.views[i].Buffer.FirstElement;
            srv.Buffer.NumElements=b.views[i].Buffer.NumElements;
            device->CreateShaderResourceView(geometry.Get(),&srv,handle);handle.ptr+=resourceStep;
        }
        handle=slot.samplers->GetCPUDescriptorHandleForHeapStart();
        handle.ptr+=2*ordinal*samplerStep;
        for(const auto& s:b.sampler) {
            D3D12_SAMPLER_DESC d{};
            d.AddressU=D3D12_TEXTURE_ADDRESS_MODE(s.AddressU);d.AddressV=D3D12_TEXTURE_ADDRESS_MODE(s.AddressV);
            d.AddressW=D3D12_TEXTURE_ADDRESS_MODE(s.AddressW);d.Filter=D3D12_FILTER(s.Filter);
            d.MipLODBias=s.MipLODBias;d.MaxAnisotropy=s.MaxAnisotropy;
            d.ComparisonFunc=D3D12_COMPARISON_FUNC(s.ComparisonFunc);
            d.MinLOD=s.MinLOD;d.MaxLOD=s.MaxLOD;
            std::memcpy(d.BorderColor,s.BorderColor,sizeof(d.BorderColor));
            device->CreateSampler(&d,handle);handle.ptr+=samplerStep;
        }
        return true;
    }
    // No query, readback heap or polling in the publishing path.
    // In automatic comparison mode count passing samples on our own
    // command list. Never issue or consume an engine visibility query.
    bool QueryResources() noexcept {
        if(readSamples)return true;
        D3D12_QUERY_HEAP_DESC q{};
        q.Type=D3D12_QUERY_HEAP_TYPE_OCCLUSION;q.Count=kMaxMeshes;
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=sizeof(UINT64)*kMaxMeshes;
        d.Height=1;d.DepthOrArraySize=d.MipLevels=1;d.SampleDesc.Count=1;
        d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type=D3D12_HEAP_TYPE_READBACK;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        return Check(device->CreateQueryHeap(&q,IID_PPV_ARGS(&query)),"terrain coverage query") &&
               Check(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,
                     nullptr,IID_PPV_ARGS(&readSamples)),"terrain coverage counter");
    }
    bool QueryResult(Stats& stats,UINT count=1,UINT64* results=nullptr) noexcept {
        if(done->GetCompletedValue()<serial &&
           !Check(done->SetEventOnCompletion(serial,nullptr),"terrain coverage fence"))return false;
        if(done->GetCompletedValue()==UINT64_MAX)return Check(DXGI_ERROR_DEVICE_REMOVED,"terrain coverage device");
        D3D12_RANGE read{0,sizeof(UINT64)*count},noWrite{0,0};
        void* data=nullptr;
        if(!Check(readSamples->Map(0,&read,&data),"terrain coverage map"))return false;
        stats.samples=0;
        for(UINT i=0;i<count;++i) {
            const auto value=static_cast<const UINT64*>(data)[i];
            stats.samples+=value;
            if(results)results[i]=value;
        }
        readSamples->Unmap(0,&noWrite);
        return true;
    }
    bool Record(Slot& slot,const Work& work,bool findCoverage) noexcept {
        constexpr auto direct=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(!slot.allocator) {
            if(!Check(device->CreateCommandAllocator(direct,IID_PPV_ARGS(&slot.allocator)),"field allocator") ||
               !Check(device->CreateCommandList(0,direct,slot.allocator.Get(),pso.Get(),IID_PPV_ARGS(&slot.list)),"field list"))return false;
        } else if(!Check(slot.allocator->Reset(),"field allocator reset") ||
                  !Check(slot.list->Reset(slot.allocator.Get(),pso.Get()),"field list reset"))return false;
        auto* list=slot.list.Get();
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON;
        constexpr auto src=D3D12_RESOURCE_STATE_COPY_SOURCE,dst=D3D12_RESOURCE_STATE_COPY_DEST;
        constexpr auto draw=D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER|D3D12_RESOURCE_STATE_INDEX_BUFFER|D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto write=D3D12_RESOURCE_STATE_DEPTH_WRITE;
        constexpr auto rt=D3D12_RESOURCE_STATE_RENDER_TARGET;
        constexpr auto texture=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        dx12::BarrierBatch<16> barriers;
        if(z.gpu) {
            barriers.Transition(list,z.gpu.Get(),common,src);
            barriers.Transition(list,depth.Get(),common,dst);
        } else barriers.Transition(list,depth.Get(),common,write);
        barriers.Transition(list,atlas.gpu.Get(),common,src);
        barriers.Transition(list,geometry.Get(),common,dst);
        for(auto& surface:colours)barriers.Transition(list,surface.gpu.Get(),common,rt);
        for(UINT i=0;i<key.shader.arrays;++i)barriers.Transition(list,arrays[i].gpu.Get(),common,texture);
        barriers.Flush(list);
        if(z.gpu) {
            list->CopyResource(depth.Get(),z.gpu.Get());
            if(captureDepth) {
                InitialDepth(list,z.gpu.Get(),initial);
                barriers.Transition(list,depth.Get(),dst,src);
                barriers.Flush(list);
                InitialDepth(list,depth.Get(),initialDSV);
            }
        }
        D3D12_TEXTURE_COPY_LOCATION from{},to{};
        from.pResource=atlas.gpu.Get();from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        to.pResource=geometry.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,kWords,work.rows,1,kPitch};
        const D3D12_BOX region{0,0,0,kWords,work.rows,1};
        list->CopyTextureRegion(&to,0,0,0,&from,&region);
        if(z.gpu)barriers.Transition(list,depth.Get(),captureDepth ? src : dst,write);
        barriers.Transition(list,geometry.Get(),dst,draw);
        barriers.Transition(list,atlas.gpu.Get(),src,common);
        barriers.Flush(list);
        const auto gpu=geometry->GetGPUVirtualAddress();

        list->SetGraphicsRootSignature(root.Get());
        ID3D12DescriptorHeap* heaps[]={slot.resources.Get(),slot.samplers.Get()};
        list->SetDescriptorHeaps(2,heaps);
        const auto dsv=views->GetCPUDescriptorHandleForHeapStart(),rtv=render->GetCPUDescriptorHandleForHeapStart();
        list->OMSetRenderTargets(7,&rtv,TRUE,&dsv);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        auto resources=heaps[0]->GetGPUDescriptorHandleForHeapStart();
        auto samplers=heaps[1]->GetGPUDescriptorHandleForHeapStart();
        for(UINT i=0;i<work.count;++i) {
            const auto& frame=*work.items[i];
            list->SetPipelineState(work.pipelines[i]);
            for(UINT j=0;j<4;++j)list->SetGraphicsRootConstantBufferView(j,gpu+frame.cb[j].begin);
            list->SetGraphicsRootDescriptorTable(4,resources);
            list->SetGraphicsRootDescriptorTable(5,samplers);
            resources.ptr+=6*resourceStep;samplers.ptr+=2*samplerStep;
            const auto& v=frame.viewport;
            const D3D12_VIEWPORT vp{v.TopLeftX,v.TopLeftY,v.Width,v.Height,v.MinDepth,v.MaxDepth};
            list->RSSetViewports(1,&vp);list->RSSetScissorRects(1,&frame.scissor);
            list->OMSetBlendFactor(frame.factors);list->OMSetStencilRef(frame.stencil);
            const D3D12_VERTEX_BUFFER_VIEW vertex{gpu+frame.vb.begin,frame.vb.bytes,kStride};
            const D3D12_INDEX_BUFFER_VIEW index{gpu+frame.ib.begin,frame.ib.bytes,DXGI_FORMAT_R16_UINT};
            list->IASetVertexBuffers(0,1,&vertex);list->IASetIndexBuffer(&index);
            if(findCoverage)list->BeginQuery(query.Get(),D3D12_QUERY_TYPE_OCCLUSION,i);
            list->DrawIndexedInstanced(frame.count,1,0,0,0);
            if(findCoverage)list->EndQuery(query.Get(),D3D12_QUERY_TYPE_OCCLUSION,i);
        }
        if(findCoverage) {
            list->ResolveQueryData(query.Get(),D3D12_QUERY_TYPE_OCCLUSION,0,work.count,readSamples.Get(),0);
        }
        for(auto& surface:colours)barriers.Transition(list,surface.gpu.Get(),rt,common);
        for(UINT i=0;i<key.shader.arrays;++i)barriers.Transition(list,arrays[i].gpu.Get(),texture,common);
        if(z.gpu) {
            barriers.Transition(list,depth.Get(),write,src);
            barriers.Transition(list,z.gpu.Get(),src,dst);
        } else barriers.Transition(list,depth.Get(),write,common);
        if(verification)barriers.Transition(list,geometry.Get(),draw,src);
        else barriers.Transition(list,geometry.Get(),draw,common);
        barriers.Flush(list);
        if(z.gpu)list->CopyResource(z.gpu.Get(),depth.Get());
        if(verification)list->CopyBufferRegion(trace.Get(),0,geometry.Get(),0,UINT64(work.rows)*kPitch);
        if(z.gpu) {
            barriers.Transition(list,z.gpu.Get(),dst,common);
            barriers.Transition(list,depth.Get(),src,common);
        }
        if(verification)barriers.Transition(list,geometry.Get(),src,common);
        barriers.Flush(list);
        return Check(list->Close(),"terrain list close");
    }
    // A one-shot diagnostic only. Snapshot both resources with the same
    // typed staging description and compare active bytes, excluding pitch.
    bool Compare(ID3D11Texture2D* original,Shared& native,UINT64& total,UINT64& changed) noexcept {
        D3D11_TEXTURE2D_DESC d{};native.host->GetDesc(&d);
        d.BindFlags=d.MiscFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> a,b;
        if(!Check(graphics->CreateTexture2D(&d,nullptr,&a),"terrain staging A") ||
           !Check(graphics->CreateTexture2D(&d,nullptr,&b),"terrain staging B"))return false;
        const auto desc=native.gpu->GetDesc();
        UINT rows=0;UINT64 width=0;
        device->GetCopyableFootprints(&desc,0,1,0,nullptr,&rows,&width,nullptr);
        if(!width || rows!=key.height)return Check(E_FAIL,"terrain staging extent");
        context->CopyResource(a.Get(),original);
        context->CopyResource(b.Get(),native.host.Get());
        D3D11_MAPPED_SUBRESOURCE first{},second{};
        if(!Check(context->Map(a.Get(),0,D3D11_MAP_READ,0,&first),"terrain staging map A"))return false;
        if(!Check(context->Map(b.Get(),0,D3D11_MAP_READ,0,&second),"terrain staging map B")) {
            context->Unmap(a.Get(),0);return false;
        }
        const bool ok=first.RowPitch>=width && second.RowPitch>=width;
        if(ok) {
            const auto* left=static_cast<const Byte*>(first.pData);
            const auto* right=static_cast<const Byte*>(second.pData);
            for(UINT y=0;y<rows;++y) {
                if(std::memcmp(left,right,SIZE_T(width)))
                    for(UINT64 x=0;x<width;++x)changed+=left[x]!=right[x];
                left+=first.RowPitch;right+=second.RowPitch;
            }
            total+=width*rows;
        }
        context->Unmap(a.Get(),0);context->Unmap(b.Get(),0);
        return ok || Check(E_FAIL,"terrain staging pitch");
    }
    // Private reference draws retain the actual shader, input layout,
    // resources, viewport, rasterizer, samplers, blend and depth state.
    // Only OM destinations differ. Restore them before the game draw.
    struct Reference {
        ComPtr<ID3D11Texture2D> targets[8],priorDepth;
        ComPtr<ID3D11RenderTargetView> views[7];
        ComPtr<ID3D11DepthStencilView> dsv;
        ComPtr<ID3D11Query> privateQuery,liveQuery,sharedQuery;
        ComPtr<ID3D11Texture2D> sharedDepth,pre[3];
        ComPtr<ID3D11DepthStencilView> sharedView;
    };
    bool DepthClones(const Bindings& frame,Reference& r,const D3D11_DEPTH_STENCIL_VIEW_DESC& view) noexcept {
        D3D11_TEXTURE2D_DESC d{};frame.depth->GetDesc(&d);
        const UINT original=d.MiscFlags;
        d.MiscFlags=post12::kSharedFlags;
        D3D11_QUERY_DESC q{};q.Query=D3D11_QUERY_OCCLUSION;
        if(!Check(graphics->CreateQuery(&q,&r.sharedQuery),"terrain shared samples") ||
           !Check(graphics->CreateTexture2D(&d,nullptr,&r.sharedDepth),"terrain shared clone") ||
           !Check(graphics->CreateDepthStencilView(r.sharedDepth.Get(),&view,&r.sharedView),"terrain shared DSV") ||
           !post12::AttachShared(r.sharedDepth.Get()))return Check(E_FAIL,"terrain shared D32");
        context->CopyResource(r.sharedDepth.Get(),frame.depth.Get());
        Log("FIELDCOLOR12 depthLayout tex=%u view=%u misc=%X/%X bind=%X samples=%u quality=%u",
            UINT(d.Format),UINT(view.Format),original,d.MiscFlags,d.BindFlags,d.SampleDesc.Count,d.SampleDesc.Quality);
        d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        d.MiscFlags=d.BindFlags=0;
        for(auto& output:r.pre)if(!Check(graphics->CreateTexture2D(&d,nullptr,&output),"terrain D32 snapshot"))return false;
        context->CopyResource(r.pre[0].Get(),r.targets[7].Get());
        context->CopyResource(r.pre[1].Get(),r.sharedDepth.Get());
        return true;
    }
    bool Replay11(const Bindings& frame,Reference& reference) noexcept {
        D3D11_QUERY_DESC q{};q.Query=D3D11_QUERY_OCCLUSION;
        if(!Check(graphics->CreateQuery(&q,&reference.privateQuery),"terrain private query") ||
           !Check(graphics->CreateQuery(&q,&reference.liveQuery),"terrain original query"))return false;
        ID3D11RenderTargetView* original[7]{};
        ComPtr<ID3D11DepthStencilView> originalDepth;
        context->OMGetRenderTargets(7,original,&originalDepth);
        ComPtr<ID3D11RenderTargetView> owned[7];
        for(UINT i=0;i<7;++i)owned[i].Attach(original[i]);
        if(!originalDepth)return Check(E_FAIL,"lost terrain depth");
        ID3D11RenderTargetView* dest[7]{};
        {
            Scope copy(context.Get(),isolated.Get());
            for(UINT i=0;i<8;++i) {
                auto* const src=i<7 ? frame.target[i].Get() : frame.depth.Get();
                D3D11_TEXTURE2D_DESC d{};src->GetDesc(&d);
                d.MiscFlags=0;
                if(!Check(graphics->CreateTexture2D(&d,nullptr,&reference.targets[i]),"terrain clone"))return false;
                auto* const texture=reference.targets[i].Get();
                context->CopyResource(texture,src);
                if(i<7) {
                    if(!original[i])return Check(E_FAIL,"lost terrain colour");
                    D3D11_RENDER_TARGET_VIEW_DESC v{};original[i]->GetDesc(&v);
                    if(!Check(graphics->CreateRenderTargetView(texture,&v,&reference.views[i]),"terrain clone RTV"))return false;
                    dest[i]=reference.views[i].Get();
                } else {
                    D3D11_DEPTH_STENCIL_VIEW_DESC zview{};originalDepth->GetDesc(&zview);
                    if(!Check(graphics->CreateDepthStencilView(texture,&zview,&reference.dsv),"terrain clone DSV") ||
                       !Check(graphics->CreateTexture2D(&d,nullptr,&reference.priorDepth),"terrain initial D32"))return false;
                    context->CopyResource(reference.priorDepth.Get(),src);
                    if(captureDepth && !DepthClones(frame,reference,zview))return false;
                }
            }
        }
        auto set=[&](ID3D11RenderTargetView* const* targets,ID3D11DepthStencilView* dsv) {
            context->OMSetRenderTargetsAndUnorderedAccessViews(7,targets,dsv,7,
                D3D11_KEEP_UNORDERED_ACCESS_VIEWS,nullptr,nullptr);
        };
        if(captureDepth) {
            set(dest,reference.sharedView.Get());
            context->Begin(reference.sharedQuery.Get());
            context->DrawIndexed(frame.count,0,0);
            coverage::geometry::FieldReference();
            context->End(reference.sharedQuery.Get());
            set(original,originalDepth.Get());
            Scope reset(context.Get(),isolated.Get());
            for(UINT i=0;i<7;++i)context->CopyResource(reference.targets[i].Get(),frame.target[i].Get());
        }
        set(dest,reference.dsv.Get());
        context->Begin(reference.privateQuery.Get());
        context->DrawIndexed(frame.count,0,0);
        coverage::geometry::FieldReference();
        context->End(reference.privateQuery.Get());
        set(original,originalDepth.Get());
        if(captureDepth) {
            Scope copy(context.Get(),isolated.Get());
            context->CopyResource(reference.pre[2].Get(),frame.depth.Get());
        }
        return true;
    }
    struct Map {
        ComPtr<ID3D11Texture2D> staging;
        ID3D11DeviceContext* ctx=nullptr;
        D3D11_MAPPED_SUBRESOURCE data{};
        const Byte* Row(UINT y) const noexcept {
            return static_cast<const Byte*>(data.pData)+SIZE_T(y)*data.RowPitch;
        }
        ~Map() noexcept {if(ctx)ctx->Unmap(staging.Get(),0);}
    };
    struct Difference {
        UINT64 bytes=0;
        UINT pixels=0,minX=UINT_MAX,minY=UINT_MAX,maxX=0,maxY=0;
        UINT firstX=0,firstY=0;
        UINT64 initial=0,expected=0,actual=0;
        UINT maxUlp=0,nearer=0,farther=0,keptRef=0,keptActual=0;
        double maxAbs=0;
        static UINT64 Bits(const Byte* p,UINT length) noexcept {
            UINT64 bits=0;
            if(p)std::memcpy(&bits,p,(std::min)(length,8u));
            return bits;
        }
        void CompareRow(const Byte* a,const Byte* b,const Byte* before,UINT stride,UINT size,UINT y) noexcept {
            if(!std::memcmp(a,b,size))return;
            for(UINT offset=0;offset<size;offset+=stride) {
                if(!std::memcmp(a+offset,b+offset,stride))continue;
                const UINT x=offset/stride;
                if(!pixels) {
                    firstX=x;firstY=y;
                    expected=Bits(a+offset,stride);actual=Bits(b+offset,stride);
                    if(before)initial=Bits(before+offset,stride);
                }
                ++pixels;
                minX=(std::min)(minX,x);minY=(std::min)(minY,y);
                maxX=(std::max)(maxX,x);maxY=(std::max)(maxY,y);
                for(UINT j=0;j<stride;++j)bytes+=a[offset+j]!=b[offset+j];
                if(before) {
                    UINT left=0,right=0;
                    float l=0,r=0;
                    std::memcpy(&left,a+offset,4);std::memcpy(&right,b+offset,4);
                    std::memcpy(&l,&left,4);std::memcpy(&r,&right,4);
                    maxUlp=(std::max)(maxUlp,left>right ? left-right : right-left);
                    maxAbs=(std::max)(maxAbs,std::abs(double(l)-double(r)));
                    nearer+=r<l;farther+=r>l;
                    keptRef+=!std::memcmp(before+offset,a+offset,4);
                    keptActual+=!std::memcmp(before+offset,b+offset,4);
                }
            }
        }
        void Report(const char* pair,UINT slot,UINT fmt) const noexcept {
            if(!pixels)return;
            Log("FIELDCOLOR12 delta pair=%s slot=%u format=%u bytes=%llu pixels=%u bbox=%u,%u,%u,%u first=%u,%u "
                "before=%016llX ref=%016llX actual=%016llX maxULP=%u maxAbs=%.10g nearer=%u farther=%u",
                pair,slot,fmt,bytes,pixels,minX,minY,maxX,maxY,firstX,firstY,initial,expected,actual,
                maxUlp,maxAbs,nearer,farther);
            if(slot==7) {
                float pre=0.f,left=0.f,right=0.f;
                std::memcpy(&pre,&initial,4);
                std::memcpy(&left,&expected,4);
                std::memcpy(&right,&actual,4);
                Log("FIELDCOLOR12 depthDelta pair=%s before=%.9g ref=%.9g actual=%.9g keptRef=%u keptActual=%u bothChanged=%u",
                    pair,double(pre),double(left),double(right),keptRef,keptActual,pixels-keptRef-keptActual);
            }
        }
    };
    bool CompareSlot(const Bindings& frame,const Reference& ref,UINT i,Stats& stats) noexcept {
        const auto& bridge=i<7 ? colours[i] : z;
        const auto desc=bridge.gpu->GetDesc();
        UINT rows=0;
        UINT64 rowBytes=0;
        device->GetCopyableFootprints(&desc,0,1,0,nullptr,&rows,&rowBytes,nullptr);
        if(!rowBytes || rows!=key.height || rowBytes%key.width || rowBytes>UINT_MAX)
            return Check(E_FAIL,"terrain replay shape");
        const auto stride=UINT(rowBytes/key.width);
        const bool depthSlot=i==7;
        if(depthSlot && stride!=4)return Check(E_FAIL,"terrain depth stride");
        D3D11_TEXTURE2D_DESC d{};bridge.host->GetDesc(&d);
        d.BindFlags=d.MiscFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* src[]={depthSlot ? frame.depth.Get() : frame.target[i].Get(),
                                ref.targets[i].Get(),bridge.host.Get(),ref.priorDepth.Get(),ref.sharedDepth.Get()};
        Map mapped[8];
        const UINT count=depthSlot ? (captureDepth ? 5u : 4u) : 3u;
        for(UINT j=0;j<count;++j) {
            if(!Check(graphics->CreateTexture2D(&d,nullptr,&mapped[j].staging),"terrain replay staging"))return false;
            context->CopyResource(mapped[j].staging.Get(),src[j]);
        }
        for(UINT j=0;j<count;++j) {
            if(!Check(context->Map(mapped[j].staging.Get(),0,D3D11_MAP_READ,0,&mapped[j].data),
                      "terrain replay map"))return false;
            mapped[j].ctx=context.Get();
            if(mapped[j].data.RowPitch<rowBytes)return Check(E_FAIL,"terrain replay pitch");
        }
        Difference game12,game11,private12,initialDelta,initialDevice,shared11,pre11[3];
        if(depthSlot && captureDepth)for(UINT j=0;j<3;++j) {
            auto& item=mapped[5+j];
            item.staging=ref.pre[j];
            if(!Check(context->Map(item.staging.Get(),0,D3D11_MAP_READ,0,&item.data),"terrain pre-D32 map"))return false;
            item.ctx=context.Get();
            if(item.data.RowPitch<rowBytes)return Check(E_FAIL,"terrain pre-D32 pitch");
        }
        void* start=nullptr;
        if(depthSlot && captureDepth) {
            D3D12_RANGE range{SIZE_T(initial.Offset),SIZE_T(initialDSV.Offset)+SIZE_T(initialDSV.Footprint.RowPitch)*rows};
            if(!Check(trace->Map(0,&range,&start),"terrain initial depth map"))return false;
        }
        UINT writes[3]{};
        for(UINT y=0;y<rows;++y) {
            const auto* live=mapped[0].Row(y);
            const auto* copy=mapped[1].Row(y);
            const auto* gpu=mapped[2].Row(y);
            const auto* before=depthSlot ? mapped[3].Row(y) : nullptr;
            if(start) {
                const auto* row=static_cast<const Byte*>(start)+initial.Offset+SIZE_T(y)*initial.Footprint.RowPitch;
                initialDelta.CompareRow(before,row,before,stride,UINT(rowBytes),y);
                const auto* initial12=static_cast<const Byte*>(start)+initialDSV.Offset+SIZE_T(y)*initialDSV.Footprint.RowPitch;
                initialDevice.CompareRow(before,initial12,before,stride,UINT(rowBytes),y);
                for(UINT j=0;j<3;++j)pre11[j].CompareRow(before,mapped[5+j].Row(y),before,stride,UINT(rowBytes),y);
                shared11.CompareRow(copy,mapped[4].Row(y),before,stride,UINT(rowBytes),y);
            }
            game12.CompareRow(live,gpu,before,stride,UINT(rowBytes),y);
            game11.CompareRow(live,copy,before,stride,UINT(rowBytes),y);
            if(game11.bytes || game12.bytes)private12.CompareRow(copy,gpu,before,stride,UINT(rowBytes),y);
            if(before)for(UINT j=0;j<3;++j) {
                const auto* updated=mapped[j].Row(y);
                if(!std::memcmp(before,updated,SIZE_T(rowBytes)))continue;
                for(UINT x=0;x<rowBytes;x+=4)writes[j]+=std::memcmp(updated+x,before+x,4)!=0;
            }
        }
        const UINT format=depthSlot ? UINT(DXGI_FORMAT_D32_FLOAT) : UINT(key.output[i]);
        if(start) {
            D3D12_RANGE empty{};
            trace->Unmap(0,&empty);
            if(initialDelta.bytes || initialDevice.bytes)stats.inputs|=1u<<10;
            if(pre11[0].bytes || pre11[1].bytes || pre11[2].bytes)stats.inputs|=1u<<11;
            if(shared11.bytes)stats.inputs|=1u<<12;
            initialDelta.Report("input12",i,format);
            initialDevice.Report("privateDSV12",i,format);
            pre11[0].Report("input11",i,format);
            pre11[1].Report("inputShared11",i,format);
            pre11[2].Report("liveBefore11",i,format);
            shared11.Report("sharedVsPrivate11",i,format);
            Log("FIELDCOLOR12 initial bytes=%llu input12=%llu dsv12=%llu private11=%llu shared11=%llu beforeDraw=%llu "
                "outputSharedVsPrivate=%llu",rowBytes*rows,initialDelta.bytes,initialDevice.bytes,
                pre11[0].bytes,pre11[1].bytes,pre11[2].bytes,shared11.bytes);
        }
        if(depthSlot)Log("FIELDCOLOR12 depth writes live=%u private11=%u private12=%u",writes[0],writes[1],writes[2]);
        game12.Report("game12",i,format);
        game11.Report("game11",i,format);
        private12.Report("private12",i,format);
        stats.compared+=rowBytes*rows;
        if(game12.bytes)stats.differentMask|=1u<<i;
        if(game11.bytes)stats.privateMask|=1u<<i;
        if(private12.bytes)stats.replayMask|=1u<<i;
        stats.differentBytes+=game12.bytes;
        stats.privateBytes+=game11.bytes;
        stats.replayBytes+=private12.bytes;
        return true;
    }
    bool Samples(ID3D11Query* q,UINT64& samples) noexcept {
        const auto hr=context->GetData(q,&samples,sizeof(samples),0);
        return hr==S_OK || Check(FAILED(hr) ? hr : E_PENDING,"terrain replay samples");
    }
    bool TraceSpace(UINT64 bytes) noexcept {
        // An optional copy from the first GPU operand checks the exact
        // depth input without adding any transition to the DSV.
        wchar_t flag[2]{};
        captureDepth=z.gpu && GetEnvironmentVariableW(L"EDF6_FIELD_COLOR12_TRACE_Z",flag,2)==1 && flag[0]==L'1';
        if(captureDepth) {
            const auto d=z.gpu->GetDesc();
            UINT rows=0;UINT64 width=0;
            device->GetCopyableFootprints(&d,0,1,bytes,&initial,&rows,&width,nullptr);
            if(width!=4ull*key.width || rows!=key.height || initial.Offset<bytes)
                return Check(E_FAIL,"terrain initial footprint");
            bytes=(initial.Offset+UINT64(initial.Footprint.RowPitch)*rows+511)&~UINT64(511);
            const auto dsvDesc=depth->GetDesc();
            device->GetCopyableFootprints(&dsvDesc,0,1,bytes,&initialDSV,&rows,&width,nullptr);
            if(width!=4ull*key.width || rows!=key.height || initialDSV.Offset<bytes)
                return Check(E_FAIL,"terrain DSV footprint");
            bytes=initialDSV.Offset+UINT64(initialDSV.Footprint.RowPitch)*rows;
        }
        if(trace && trace->GetDesc().Width>=bytes)return true;
        trace.Reset();
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=bytes;
        d.Height=1;d.DepthOrArraySize=d.MipLevels=1;d.SampleDesc.Count=1;
        d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type=D3D12_HEAP_TYPE_READBACK;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        return Check(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,
                     nullptr,IID_PPV_ARGS(&trace)),"terrain input trace");
    }
    bool Inputs(const Bindings& frame,Stats& stats) noexcept {
        D3D12_RANGE read{0,SIZE_T(trace->GetDesc().Width)};
        void* mapped=nullptr;
        if(!Check(trace->Map(0,&read,&mapped),"terrain packed data"))return false;
        struct Unmap {
            ID3D12Resource* resource;
            ~Unmap() noexcept {D3D12_RANGE none{};resource->Unmap(0,&none);}
        } cleanup{trace.Get()};
        const Data* buffers[]={&frame.vb,&frame.ib,&frame.cb[0],&frame.cb[1],&frame.cb[2],&frame.cb[3],
                               &frame.table[0],&frame.table[1],&frame.table[2],&frame.table[3]};
        constexpr const char* names[]={"vb","ib","vs0","vs1","ps0","ps2","mass","ids","materials","angles"};
        for(UINT i=0;i<10;++i) {
            const auto& data=*buffers[i];
            D3D11_BUFFER_DESC d{};
            d.ByteWidth=data.bytes;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Buffer> tmp;
            if(!Check(graphics->CreateBuffer(&d,nullptr,&tmp),"terrain input staging"))return false;
            context->CopyResource(tmp.Get(),data.buffer.Get());
            D3D11_MAPPED_SUBRESOURCE m{};
            if(!Check(context->Map(tmp.Get(),0,D3D11_MAP_READ,0,&m),"terrain source map"))return false;
            const auto* actual=static_cast<const Byte*>(mapped)+data.begin;
            const auto* sourceBytes=static_cast<const Byte*>(m.pData);
            unsigned signature=2166136261u;
            for(UINT j=0;j<data.bytes;++j)signature=(signature^sourceBytes[j])*16777619u;
            const bool same=std::memcmp(actual,sourceBytes,data.bytes)==0;
            if(!same)stats.inputs|=1u<<i;
            Log("FIELDCOLOR12 input name=%s bytes=%u offset=%u hash=%08X same=%d",
                names[i],data.bytes,data.begin,signature,same ? 1 : 0);
            if((stats.Invalid() || stats.samples==614) && (i==2 || i==3 || i==5)) {
                const UINT rows=i==2 ? 12u : i==3 ? 4u : 7u;
                for(UINT j=0;j<rows && (j+1)*16<=data.bytes;++j) {
                    UINT u[4]{};float v[4]{};
                    std::memcpy(u,sourceBytes+j*16,16);std::memcpy(v,u,16);
                    Log("FIELDCOLOR12 matrix cb=%s row=%u bits=%08X/%08X/%08X/%08X values=%.9g/%.9g/%.9g/%.9g",
                        names[i],j,u[0],u[1],u[2],u[3],double(v[0]),double(v[1]),double(v[2]),double(v[3]));
                }
            }
            context->Unmap(tmp.Get(),0);
        }
        return true;
    }
    bool Verify(const Bindings& frame,Stats& stats,bool findCoverage,UINT64 wanted) noexcept {
        bool ok=QueryResult(stats);
        const bool empty=findCoverage && (!stats.samples || (wanted && stats.samples!=wanted));
        if(ok && !empty) {
            Scope restore(context.Get(),isolated.Get());
            UINT64 ignored=0;
            ok=Compare(frame.target[0].Get(),colours[0],ignored,stats.coverage);
        }
        Reference ref{};
        const bool check=ok && !empty && (!findCoverage || stats.coverage);
        if(check)ok=Replay11(frame,ref);
        const bool measured=check && ok;
        if(measured)context->Begin(ref.liveQuery.Get());
        context->DrawIndexed(frame.count,0,0);
        coverage::geometry::Original(coverage::geometry::field);
        stats.original=true;
        if(measured)context->End(ref.liveQuery.Get());
        if(!measured)return ok;
        Scope restore(context.Get(),isolated.Get());
        for(UINT i=0;i<8;++i)if(!CompareSlot(frame,ref,i,stats))return false;
        if(captureDepth && !Samples(ref.sharedQuery.Get(),stats.sharedSamples))return false;
        if(!Samples(ref.privateQuery.Get(),stats.privateSamples) || !Samples(ref.liveQuery.Get(),stats.liveSamples) ||
           !Inputs(frame,stats))return false;
        if(captureDepth && stats.sharedSamples!=stats.privateSamples)stats.inputs|=1u<<13;
        Log("FIELDCOLOR12 replay ps=%08X count=%u samples11=%llu samplesPrivate11=%llu samples12=%llu "
            "game12=%02X/%llu game11=%02X/%llu private12=%02X/%llu inputs=%03X sharedSamples=%llu",
            stats.program,stats.indices,stats.liveSamples,stats.privateSamples,stats.samples,
            stats.differentMask,stats.differentBytes,stats.privateMask,stats.privateBytes,
            stats.replayMask,stats.replayBytes,stats.inputs,stats.sharedSamples);
        return true;
    }
    bool Execute(const Bindings& frame,Stats& stats,bool verify,Work* batch=nullptr) noexcept {
        Work single{};
        single.items[0]=&frame;single.pipelines[0]=pso.Get();
        single.count=1;single.rows=frame.rows;single.indices=frame.count;
        Work& work=batch ? *batch : single;
        if(!work.count || work.count>(verify ? kMaxMeshes : Work::capacity) || !work.rows ||
           verify!=verification)return false;
        if(done->GetCompletedValue()==UINT64_MAX || FAILED(device->GetDeviceRemovedReason()) ||
           FAILED(graphics->GetDeviceRemovedReason()))return Check(DXGI_ERROR_DEVICE_REMOVED,"terrain device");
        const auto completed=done->GetCompletedValue();
        if(!Capacity(work.rows)){stats.reason="terrain resizing";return false;}
        Slot* available=nullptr;
        for(auto& candidate:slots)if(candidate.complete<=completed) {
            if(batch && !verify && candidate.Matches(work,geometry.Get())) {
                available=&candidate;
                stats.reusedCommands=true;
                break;
            }
            if(!available)available=&candidate;
        }
        if(!available){stats.reason="terrain in flight";return false;}
        auto& slot=*available;
        if(verify && (!TraceSpace(work.rows*kPitch) || !QueryResources()))return false;
        if(batch)captureDepth=false;
        if(!stats.reusedCommands) {
            slot.pinned=nullptr;
            if(slot.descriptors<work.count) {
                ComPtr<ID3D12DescriptorHeap> resources,samplers;
                if(!Heap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,6*work.count,true,resources) ||
                   !Heap(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,2*work.count,true,samplers))return false;
                slot.resources=std::move(resources);slot.samplers=std::move(samplers);
                slot.descriptors=work.count;
            }
            for(UINT i=0;i<work.count;++i)if(!Descriptors(slot,*work.items[i],i))return false;
            if(!Record(slot,work,verify))return false;
            if(batch && !verify){slot.recorded=work;slot.pinned=geometry.Get();}
        }
        Scope restore(context.Get(),isolated.Get());
        // The batch proof already saved all initial surfaces before
        // the engine issued the first reference draw.
        retirement.touched=true;
        if(!batch || !verify) {
            for(UINT i=0;i<7;++i)if(colours[i].host)context->CopyResource(colours[i].host.Get(),frame.target[i].Get());
            if(z.host)context->CopyResource(z.host.Get(),frame.depth.Get());
        }
        for(UINT i=0;i<key.shader.arrays;++i)if(arrays[i].host)
            context->CopyResource(arrays[i].host.Get(),frame.textures[i].Get());
        auto copy=[&](const Data& d){context->CopySubresourceRegion(raw.Get(),0,d.begin,0,0,d.buffer.Get(),0,nullptr);};
        for(UINT i=0;i<work.count;++i) {
            const auto& piece=*work.items[i];
            copy(piece.vb);copy(piece.ib);
            for(const auto& d:piece.cb)copy(d);
            for(const auto& d:piece.table)copy(d);
        }
        context->CSSetShader(pack.Get(),nullptr,0);
        context->CSSetShaderResources(0,1,source.GetAddressOf());
        context->CSSetUnorderedAccessViews(0,1,packed.GetAddressOf(),nullptr);
        context->Dispatch(kWords/64,work.rows,1);
        coverage::geometry::Pack(verify);
        context->ClearState();
        const auto next=serial+1;
        if(!Check(context->Signal(ready11.Get(),next),"field signal"))return false;
        context->Flush();
        if(!Check(queue->Wait(ready.Get(),next),"field producer wait"))return false;
        ID3D12CommandList* lists[]{slot.list.Get()};
        // From this instruction onward no caller may replay a submitted
        // live sequence, including on signal, device or consumer failure.
        if(!geometry12::Current())return false;
        work.submitted=!verify;
        queue->ExecuteCommandLists(1,lists);
        retirement.unconfirmed=true;
        struct Execution {
            UINT draws;bool proof,published=false;
            ~Execution() {coverage::geometry::Submitted(coverage::geometry::field,draws,proof,published);}
        } execution{work.count,verify};
        if(!Check(queue->Signal(done.Get(),next),"field done"))return false;
        slot.complete=serial=next;
        retirement.unconfirmed=false;
        if(!Check(context->Wait(done11.Get(),serial),"field consumer wait")) {
            // Fail closed after submission. Finish the depth handoff on
            // the CPU only if the queue is healthy and the signal exists.
            if(!work.submitted || FAILED(device->GetDeviceRemovedReason()) ||
               FAILED(done->SetEventOnCompletion(serial,nullptr)) || done->GetCompletedValue()==UINT64_MAX)return false;
        }

        if(!verify) {
            for(UINT i=0;i<7;++i)if(colours[i].host)
                context->CopyResource(frame.target[i].Get(),colours[i].host.Get());
            if(z.host)context->CopyResource(frame.depth.Get(),z.host.Get());
        }
        execution.published=!verify && work.submitted;
        stats.sharedTargets=sharedTargets;stats.sharedTextures=sharedTextures;stats.availableTargets=availableTargets;
        // Verification omits only the last copy to the live host.
        stats.depthCopies=(z.gpu ? 4u : 2u)-(verify ? 1u : 0u);
        stats.transferBytes=work.rows*kPitch;stats.indices=work.indices;stats.program=key.shader.signature;
        return true;
    }
};
Renderer::Renderer() noexcept=default;
Renderer::~Renderer() noexcept=default;
void Renderer::Collect(ID3D11DeviceContext* context) noexcept {decltype(state_)::Collect(context);}
void Renderer::Reset() noexcept {
    if(state_ && !state_->recording && !state_.Retire(state_->owner.Get()))state_.Defer();
}
bool Renderer::Run(ID3D11DeviceContext* c,UINT indices,Stats& stats,bool verify,bool findCoverage,UINT64 wanted) noexcept {
    stats={};
    if(findCoverage && !verify){stats.reason="coverage requires isolated targets";return false;}
#if defined(EDF6VehicleCrew_EXPORTS)
    // Single draws remain diagnostic. Only an approved, complete
    // field batch can submit live colour work in the game.
    if(!verify){stats.reason="terrain colour verification only";return false;}
#endif
    Bindings frame;
    if(const char* why=frame.Capture(c,indices)){stats.reason=why;return false;}
    if(state_ && state_->recording){stats.reason="nested terrain colour";return false;}
    if(state_ && state_->owner.Get()!=c)state_.Defer();
    if(state_ && !state_->Same(frame,verify)) {
        if(state_->serial && state_->done->GetCompletedValue()<state_->serial) {
            stats.reason="pending terrain state";return false;
        }
        Reset();
    }
    if(!state_) {
        try {
            if(!state_.Acquire(c)){stats.reason="terrain retirement capacity";return false;}
            state_->owner=c;state_->key=frame.key;state_->verification=verify;
            state_->vsKey=frame.vs.Get();state_->psKey=frame.ps.Get();
            if(!state_->Init(frame) && !state_->fault) {
                Reset();stats.reason="terrain initialisation";return false;
            }
        } catch(...) {Reset();stats.reason="terrain memory";return false;}
    }
    state_->recording=true;
    const bool completed=!state_->fault && state_->Execute(frame,stats,verify) &&
                         (!verify || state_->Verify(frame,stats,findCoverage,wanted));
    state_->recording=false;
    if(completed)return true;
    if(!stats.reason)stats.reason=state_->fault;
    stats.status=state_->error;
    return false;
}

namespace {
Selection SelectedDraw() noexcept {
    wchar_t value[12]{};
    const DWORD n=GetEnvironmentVariableW(L"EDF6_FIELD_COLOR12_COMPARE",value,12);
    return Selection::Parse(value,n);
}
}
bool OriginalCompared(ID3D11DeviceContext* c,UINT count,const unsigned char* self,DepthProbe probe) noexcept {
    static const auto selected=SelectedDraw();
    static std::atomic<bool> finished{false};
    if((!selected.scan && !selected.target) || finished.load(std::memory_order_relaxed))return false;
    static std::atomic<UINT64> visits{};
    const auto draw=visits.fetch_add(1,std::memory_order_relaxed)+1;
    if(!selected.scan && selected.target!=draw)return false;
    static std::atomic_flag busy=ATOMIC_FLAG_INIT;
    if(busy.test_and_set(std::memory_order_acquire))return false;
    struct Leave {~Leave(){busy.clear(std::memory_order_release);}} guard;
    if(finished.load(std::memory_order_acquire))return false;
    static Scan candidates{};
    static const UINT64 first=GetTickCount64();
    const UINT64 elapsed=GetTickCount64()-first;
    // The stock pass can alternate large and tiny materials. First
    // retain the initial visible control draw. Then follow every 6144
    // index submission of the observed shader across a complete cycle.
    static UINT attempts=0,sweepHits=0;
    static bool started=false;
    const bool sweeping=selected.sweep && started;
    if(selected.focus || sweeping) {
        if(elapsed<5000 || count!=6144 || !c)return false;
        Microsoft::WRL::ComPtr<ID3D11PixelShader> ps;
        Program program{};
        c->PSGetShader(&ps,nullptr,nullptr);
        if(!Tagged(ps.Get(),program) || program.signature!=0xB0CB5EE3)return false;
        ++attempts;
    } else if(selected.scan) {
        if(!candidates.Choose(elapsed))return false;
        Program program{};
        if(candidates.confirmed && c) {
            Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel;
            c->PSGetShader(&pixel,nullptr,nullptr);
            Tagged(pixel.Get(),program);
        }
        if(!candidates.Accept(program.signature))return false;
        started=true;
    }
    Stats stats{};
    Renderer comparison;
    if(probe)probe(c,count,self);
    const bool complete=comparison.Run(c,count,stats,true,selected.scan && !selected.sweep,selected.focus ? 614u : 0u);
    if(selected.focus && complete && stats.samples!=614) {
        Log("FIELDCOLOR12 search draw=%llu elapsedMs=%llu ps=%08X count=%u attempt=%u passed=%llu",
            draw,elapsed,stats.program,count,attempts,stats.samples);
        if(attempts>=24)finished.store(true,std::memory_order_release);
        return stats.original;
    }
    const char* result=!complete ? (stats.reason ? stats.reason : "incomplete") :
                       stats.Invalid() ? "different" : !stats.coverage ? "no coverage" : "identical";
    if(selected.sweep && complete && !stats.Invalid() && stats.coverage && stats.compared)++sweepHits;
    const bool last=selected.sweep ? (!complete || !stats.original || stats.Invalid() || attempts>=12) :
                    (!selected.scan || candidates.Stop(complete,stats) || selected.focus);
    if(last)finished.store(true,std::memory_order_release);
    Log("FIELDCOLOR12 proof draw=%llu count=%u ps=%08X original=%d coverage=%llu compared=%llu "
        "mask=%02X different=%llu status=%s hr=%08lX auto=%d elapsedMs=%llu passed=%llu confirmed=%u last=%d ready=%02X input=%02X output=%02X sweep=%d step=%u",
        draw,count,stats.program,stats.original ? 1 : 0,stats.coverage,stats.compared,
        stats.differentMask,stats.differentBytes,result,stats.status,selected.scan ? 1 : 0,elapsed,stats.samples,
        selected.sweep ? sweepHits : candidates.confirmed,last ? 1 : 0,stats.availableTargets,
        stats.sharedTextures,stats.sharedTargets,selected.sweep ? 1 : 0,attempts);
    // Never fall through to a second draw after a failed staging read.
    return stats.original;
}

#include "gpufx_field_color12_batch.inc"
} // namespace crew::fieldcolor
