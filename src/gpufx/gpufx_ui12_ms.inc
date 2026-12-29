// Included by gpufx_ui12.cpp. A fixed 256-row band carries eight
// independent RGBA8 values per pixel. The bridge never averages samples.
// Both the output merger and the original depth allocation remain on 11.
#include "gpufx_ui12_ms.h"
#include <d3dcompiler.h>
#include <dxgi1_4.h>

namespace crew::ui12 {
bool SampleGeometry::Rectangle() const noexcept {
    for(const auto& v:points)if(!std::isfinite(v.x+v.y+v.z+v.u+v.v))return false;
    for(const auto x:world)if(!std::isfinite(x))return false;
    // In this producer the last row contains translation. Reject skew,
    // rotation and perspective. Even subpixel shear can change interpolation
    // rounding when the hardware clips against a different band origin.
    if(!world[0] || !world[5] || world[15]!=1 || world[1] || world[2] || world[3] ||
       world[4] || world[6] || world[7] || world[8] || world[9] || world[11])return false;
    const auto& a=points[0];const auto& b=points[1];const auto& c=points[2];const auto& d=points[3];
    return a.x!=b.x && a.y!=c.y && a.x==c.x && a.y==b.y && d.x==b.x && d.y==c.y &&
           a.u==c.u && a.v==b.v && d.u==b.u && d.v==c.v && a.z==b.z && a.z==c.z && a.z==d.z;
}
namespace ms {
constexpr UINT bandRows=256,words=384,step=words*4;
constexpr DXGI_FORMAT colour=DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr DXGI_FORMAT hdr=DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr DXGI_FORMAT carrier=DXGI_FORMAT_R32G32B32A32_UINT;
constexpr UINT bands=8192/bandRows;
using Blob=ComPtr<ID3DBlob>;
using View=ComPtr<ID3D11ShaderResourceView>;
using Target=ComPtr<ID3D11RenderTargetView>;
bool Fail(SampleEvidence& e,const char* why,HRESULT hr=E_INVALIDARG) noexcept {
    e.failure=why;e.hr=hr;return false;
}
bool Compile(const char* source,const char* profile,Blob& b,SampleEvidence& e,
             const D3D_SHADER_MACRO* macros=nullptr) noexcept {
    const auto hr=D3DCompile(source,std::strlen(source),"ui12_ms",macros,nullptr,"main",profile,
                             D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&b,nullptr);
    return SUCCEEDED(hr) || Fail(e,profile,hr);
}
// b0, b1 and b2 start at 256-byte multiples. All application values are
// copied as bits (also preserves denormals and NaN payloads). Only the
// ranges statically accessed by the verified shaders are required.
constexpr char packShader[]=R"(
cbuffer Camera:register(b0){uint4 camera[36];}
cbuffer Object:register(b1){uint4 object[3];}
cbuffer Color:register(b2){uint4 tint;}
ByteAddressBuffer vertices:register(t0);
RWTexture2D<uint> bits:register(u0);
[numthreads(64,1,1)] void main(uint n:SV_GroupIndex) {
 for(uint i=n;i<144;i+=64)bits[uint2(i,0)]=camera[i/4][i%4];
 if(n<12)bits[uint2(192+n,0)]=object[n/4][n%4];
 if(n<4)bits[uint2(256+n,0)]=tint[n];
 if(n<20)bits[uint2(320+n,0)]=vertices.Load(4*n);
})";
constexpr char coverShader[]=R"(
float4 main(uint i:SV_VertexID):SV_Position {
 return float4(i==2?3:-1,i==1?-3:1,0,1);
})";
constexpr char exportShader[]=R"(
Texture2DMS<float4,8> tile:register(t0);
uint pack(float4 c) {
 uint4 q=uint4(round(saturate(c)*255));
 return q.r|(q.g<<8)|(q.b<<16)|(q.a<<24);
}
uint4 main(float4 pos:SV_Position):SV_Target {
 uint2 p=uint2(pos.xy);
 uint base=(p.x&1)*4;
 p.x>>=1;
 return uint4(pack(tile.Load(p,base)),pack(tile.Load(p,base+1)),
              pack(tile.Load(p,base+2)),pack(tile.Load(p,base+3)));
})";
constexpr char importShader[]=R"(
Texture2D<uint4> tile:register(t0);
float4 main(float4 pos:SV_Position,uint s:SV_SampleIndex):SV_Target {
 uint2 p=uint2(pos.xy);
 uint q=tile.Load(int3(p.x*2+(s>>2),p.y&255,0))[s&3];
 return float4(q&255,(q>>8)&255,(q>>16)&255,q>>24)/255.0;
})";
static_assert(bandRows==256);
#include "gpufx_ui12_ms_batch.inc"
struct Isolation {
    ID3D11DeviceContext4* dc;
    ComPtr<ID3DDeviceContextState> previous;
    Isolation(ID3D11DeviceContext4* c,ID3DDeviceContextState* state) noexcept:dc(c) {
        dc->SwapDeviceContextState(state,&previous);dc->ClearState();
    }
    ~Isolation() noexcept {dc->ClearState();dc->SwapDeviceContextState(previous.Get(),nullptr);}
};
struct Key {
    SampleGeometry geometry{};
    UINT w=0,h=0,sw=0,sh=0;
    D3D11_VIEWPORT vp{};
    D3D11_RECT clip{};
    D3D11_SAMPLER_DESC sampler{};
    D3D11_RASTERIZER_DESC rs{};
};
struct Draw {
    Key key{};
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> vb,constants[3];
    ComPtr<ID3D11RasterizerState> raster;
    Texture dest,source;
    Target output;
    View input;
    UINT offset=0,count=0;
    D3D11_RECT rects[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
    bool Inputs(SampleEvidence& e) noexcept {
        D3D11_PRIMITIVE_TOPOLOGY primitive{};
        ComPtr<ID3D11GeometryShader> gs;
        ComPtr<ID3D11HullShader> hs;
        ComPtr<ID3D11DomainShader> ds;
        ComPtr<ID3D11Predicate> pred;
        BOOL value=FALSE;
        UINT stride=0;
        dc->IAGetInputLayout(&layout);
        dc->IAGetPrimitiveTopology(&primitive);
        dc->IAGetVertexBuffers(0,1,&vb,&stride,&offset);
        dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
        dc->GSGetShader(&gs,nullptr,nullptr);dc->HSGetShader(&hs,nullptr,nullptr);
        dc->DSGetShader(&ds,nullptr,nullptr);dc->GetPredication(&pred,&value);
        if(!vs || !ps || gs || hs || ds || pred || !layout || !vb || stride!=20 || (offset&3) ||
           primitive!=D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP)return Fail(e,"strip");
        D3D11_BUFFER_DESC v{};vb->GetDesc(&v);
        if(v.ByteWidth<80 || offset>v.ByteWidth-80)return Fail(e,"strip range");
        constexpr UINT sizes[]={608,64,16};
        for(UINT i=0;i<3;++i) {
            UINT first=0,length=0;
            if(i==2)dc->PSGetConstantBuffers1(i,1,&constants[i],&first,&length);
            else dc->VSGetConstantBuffers1(i,1,&constants[i],&first,&length);
            if(!constants[i] || first || length<sizes[i]/16)return Fail(e,"constant binding");
            D3D11_BUFFER_DESC d{};constants[i]->GetDesc(&d);
            if(d.ByteWidth!=sizes[i])return Fail(e,"constant extent");
        }
        dc->PSGetShaderResources(0,1,&input);
        ComPtr<ID3D11SamplerState> sampler;
        dc->PSGetSamplers(0,1,&sampler);
        if(!input || !sampler)return Fail(e,"texture");
        sampler->GetDesc(&key.sampler);
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};input->GetDesc(&view);
        D3D11_TEXTURE2D_DESC s{};
        if(view.Format!=hdr || view.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D ||
           view.Texture2D.MostDetailedMip || (view.Texture2D.MipLevels!=1 && view.Texture2D.MipLevels!=UINT_MAX) ||
           !TextureOf(input.Get(),source,s) || !Compatible(s.Format,hdr) ||
           (s.MiscFlags && s.MiscFlags!=post12::kSharedFlags))return Fail(e,"colour source");
        e.sourceWidth=key.sw=s.Width;e.sourceHeight=key.sh=s.Height;
        return true;
    }
    bool Targets(SampleEvidence& e) noexcept {
        ID3D11RenderTargetView* r[8]{};
        ComPtr<ID3D11DepthStencilView> depth;
        dc->OMGetRenderTargets(8,r,&depth);output.Attach(r[0]);
        bool extra=false;
        for(UINT i=1;i<8;++i)if(r[i]){extra=true;r[i]->Release();}
        if(!output || depth || extra)return Fail(e,"attachments");
        ID3D11UnorderedAccessView* u[D3D11_1_UAV_SLOT_COUNT]{};
        ComPtr<ID3D11Device> d;dc->GetDevice(&d);
        const UINT slots=d->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1 ?
            D3D11_1_UAV_SLOT_COUNT : D3D11_PS_CS_UAV_REGISTER_COUNT;
        dc->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,slots,u);
        for(auto* item:u)if(item){extra=true;item->Release();}
        if(extra)return Fail(e,"output UAV");
        D3D11_RENDER_TARGET_VIEW_DESC view{};output->GetDesc(&view);
        ComPtr<ID3D11Resource> rtv;output->GetResource(&rtv);
        if(view.Format!=colour || view.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2DMS ||
           !rtv || FAILED(rtv.As(&dest)))return Fail(e,"8x view");
        D3D11_TEXTURE2D_DESC out{};dest->GetDesc(&out);
        e.width=key.w=out.Width;e.height=key.h=out.Height;
        if(!out.Width || out.Width>8192 || !out.Height || out.Height>8192 ||
           !Compatible(out.Format,colour) || out.ArraySize!=1 || out.MipLevels!=1 ||
           out.Usage!=D3D11_USAGE_DEFAULT || out.CPUAccessFlags || out.SampleDesc.Count!=8 ||
           out.SampleDesc.Quality!=D3D11_STANDARD_MULTISAMPLE_PATTERN)return Fail(e,"8x target");
        ComPtr<ID3D11BlendState> b;
        UINT mask=0;FLOAT factors[4]{};
        dc->OMGetBlendState(&b,factors,&mask);
        if(mask!=UINT_MAX)return Fail(e,"sample mask");
        if(b) {
            D3D11_BLEND_DESC bd{};b->GetDesc(&bd);
            if(bd.AlphaToCoverageEnable || bd.RenderTarget[0].BlendEnable ||
               bd.RenderTarget[0].RenderTargetWriteMask!=D3D11_COLOR_WRITE_ENABLE_ALL)return Fail(e,"blend");
            ComPtr<ID3D11BlendState1> b1;
            if(SUCCEEDED(b.As(&b1))) {
                D3D11_BLEND_DESC1 desc{};b1->GetDesc1(&desc);
                if(desc.RenderTarget[0].LogicOpEnable)return Fail(e,"logic op");
            }
        }
        return true;
    }
    bool Capture(ID3D11DeviceContext* context,SampleEvidence& e) noexcept {
        if(!context || context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE ||
           FAILED(context->QueryInterface(IID_PPV_ARGS(&dc))))return Fail(e,"immediate");
        if(!Inputs(e) || !Targets(e))return false;
        dc->RSGetState(&raster);
        if(raster) {
            raster->GetDesc(&key.rs);
            ComPtr<ID3D11RasterizerState1> rs1;
            if(SUCCEEDED(raster.As(&rs1))) {
                D3D11_RASTERIZER_DESC1 desc{};rs1->GetDesc1(&desc);
                if(desc.ForcedSampleCount)return Fail(e,"forced samples");
            }
            ComPtr<ID3D11RasterizerState2> rs2;
            if(SUCCEEDED(raster.As(&rs2))) {
                D3D11_RASTERIZER_DESC2 desc{};rs2->GetDesc2(&desc);
                if(desc.ConservativeRaster!=D3D11_CONSERVATIVE_RASTERIZATION_MODE_OFF)return Fail(e,"conservative");
            }
        } else {
            key.rs.FillMode=D3D11_FILL_SOLID;key.rs.CullMode=D3D11_CULL_BACK;key.rs.DepthClipEnable=TRUE;
        }
        UINT views=0;dc->RSGetViewports(&views,nullptr);
        if(views!=1 || key.rs.FillMode!=D3D11_FILL_SOLID)return Fail(e,"viewport count");
        dc->RSGetViewports(&views,&key.vp);
        const auto& v=key.vp;
        if(v.TopLeftX!=0 || v.TopLeftY!=0 || v.Width!=float(key.w) || v.Height!=float(key.h))
            return Fail(e,"fullscreen viewport");
        count=UINT(std::size(rects));dc->RSGetScissorRects(&count,rects);
        key.clip={0,0,LONG(key.w),LONG(key.h)};
        if(key.rs.ScissorEnable) {
            if(count!=1 || std::memcmp(rects,&key.clip,sizeof(key.clip)))return Fail(e,"partial clip");
        }
        e.rows=(std::min)(bandRows,key.h);e.tiles=(key.h+bandRows-1)/bandRows;
        return true;
    }
};

// Private replay is necessary only until the first non-empty, exact proof.
// If the host has no SRV, first test every sample of the candidate for
// bit equality with its resolve. Only a fully uniform result is allowed
// to use this lossless reference. A single unequal sample requires the
// second full 8x surface. Both paths still check all eight stock samples
// and the real hardware resolve independently before any approval.
constexpr char compareShader[]=R"(
Texture2DMS<float4,8> reference:register(t0);
Texture2DMS<float4,8> candidate:register(t1);
Texture2D<float4> baseline:register(t2);
Texture2D<float4> resolved:register(t3);
RWBuffer<uint> result:register(u0);
groupshared uint n,d,r;
[numthreads(8,8,1)] void main(uint2 p:SV_DispatchThreadID,uint tid:SV_GroupIndex) {
 if(!tid){n=0;d=0;r=0;}
 GroupMemoryBarrierWithGroupSync();
 uint w,h,s;candidate.GetDimensions(w,h,s);
 if(all(p<uint2(w,h))) {
  uint diff=0;
#ifdef UNIFORM_REFERENCE
  float4 value=resolved.Load(int3(p,0));
  [unroll]for(uint i=0;i<8;++i)diff+=any(candidate.Load(p,i)!=value);
#else
  [unroll]for(uint i=0;i<8;++i)diff+=any(candidate.Load(p,i)!=reference.Load(p,i));
#endif
  InterlockedAdd(n,1);
  if(diff)InterlockedAdd(d,diff);
  if(any(resolved.Load(int3(p,0))!=baseline.Load(int3(p,0))))InterlockedAdd(r,1);
 }
 GroupMemoryBarrierWithGroupSync();
 if(!tid){
  InterlockedAdd(result[0],n);
  InterlockedAdd(result[1],n*s);
  InterlockedAdd(result[2],d);
  InterlockedAdd(result[3],r);
 }
})";
struct Proof {
    Texture trial,mirror,resolve[2];
    Target output;
    View inputs[4];
    ComPtr<ID3D11ComputeShader> shader,uniform;
    ComPtr<ID3D11Buffer> counters,readback;
    ComPtr<ID3D11UnorderedAccessView> results;
    bool Init(ID3D11Device* device,const Draw& c,SampleEvidence& e) noexcept {
        Blob bytecode;
        if(!Compile(compareShader,"cs_5_0",bytecode,e))return false;
        auto hr=device->CreateComputeShader(bytecode->GetBufferPointer(),bytecode->GetBufferSize(),nullptr,&shader);
        if(FAILED(hr))return Fail(e,"compare program",hr);
        D3D11_TEXTURE2D_DESC d{};c.dest->GetDesc(&d);
        const bool direct=(d.BindFlags&D3D11_BIND_SHADER_RESOURCE)!=0;
        e.proofBytes=UINT64(d.Width)*d.Height*40;
        if(!direct) {
            const D3D_SHADER_MACRO macros[]={{"UNIFORM_REFERENCE","1"},{nullptr,nullptr}};
            bytecode.Reset();
            if(!Compile(compareShader,"cs_5_0",bytecode,e,macros))return false;
            hr=device->CreateComputeShader(bytecode->GetBufferPointer(),bytecode->GetBufferSize(),nullptr,&uniform);
            if(FAILED(hr))return Fail(e,"uniform comparison",hr);
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=colour;srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2DMS;
        d.Format=colour;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;d.MiscFlags=0;
        if(FAILED(hr=device->CreateTexture2D(&d,nullptr,&trial)) ||
           FAILED(hr=device->CreateRenderTargetView(trial.Get(),nullptr,&output)) ||
           FAILED(hr=device->CreateShaderResourceView(trial.Get(),&srv,&inputs[1])) ||
           (direct && FAILED(hr=device->CreateShaderResourceView(c.dest.Get(),&srv,&inputs[0]))))
            return Fail(e,"proof target",hr);
        d.SampleDesc={1,0};
        for(UINT i=0;i<2;++i) {
            if(FAILED(hr=device->CreateTexture2D(&d,nullptr,&resolve[i])) ||
               FAILED(hr=device->CreateShaderResourceView(resolve[i].Get(),nullptr,&inputs[i+2])))
                return Fail(e,"proof resolve",hr);
        }
        D3D11_BUFFER_DESC b{};b.ByteWidth=16;b.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};u.Format=DXGI_FORMAT_R32_UINT;
        u.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;u.Buffer.NumElements=4;
        if(FAILED(hr=device->CreateBuffer(&b,nullptr,&counters)) ||
           FAILED(hr=device->CreateUnorderedAccessView(counters.Get(),&u,&results)))
            return Fail(e,"proof counts",hr);
        b.ByteWidth=32;b.Usage=D3D11_USAGE_STAGING;b.BindFlags=0;b.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        hr=device->CreateBuffer(&b,nullptr,&readback);
        return SUCCEEDED(hr) || Fail(e,"proof readback",hr);
    }
    void Compare(const Draw& c,ID3DDeviceContextState* scratch,UINT stage,SampleEvidence& e) noexcept {
        auto* dc=c.dc.Get();
        Isolation scope(dc,scratch);
        if(mirror)crew::coverage::Host11(crew::coverage::HostStage::msaa,dc).CopyResource(mirror.Get(),c.dest.Get());
        else if(stage!=2 && uniform)crew::coverage::Host11(crew::coverage::HostStage::msaa,dc).CopyResource(trial.Get(),c.dest.Get());
        if(stage==2 || (!stage && !uniform && !mirror))
            crew::coverage::Host11(crew::coverage::HostStage::msaa,dc).ResolveSubresource(resolve[1].Get(),0,trial.Get(),0,colour);
        if(stage!=2)crew::coverage::Host11(crew::coverage::HostStage::msaa,dc).ResolveSubresource(resolve[0].Get(),0,c.dest.Get(),0,colour);
        const UINT zero[4]{};
        dc->ClearUnorderedAccessViewUint(results.Get(),zero);
        dc->CSSetShader(uniform?uniform.Get():shader.Get(),nullptr,0);
        ID3D11ShaderResourceView* srv[]={inputs[0].Get(),inputs[1].Get(),inputs[stage==2?3:2].Get(),inputs[3].Get()};
        dc->CSSetShaderResources(0,4,srv);
        dc->CSSetUnorderedAccessViews(0,1,results.GetAddressOf(),nullptr);
        dc->Dispatch((c.key.w+7)/8,(c.key.h+7)/8,1);++e.comparisons;
        dc->ClearState();
        crew::coverage::Host11(crew::coverage::HostStage::msaa,dc).CopySubresourceRegion(readback.Get(),0,(stage&1)*16,0,0,counters.Get(),0,nullptr);
    }
    bool Reference(const Draw& c,ID3DDeviceContextState* scratch,SampleEvidence& e) noexcept {
        if(!uniform)return true;
        Compare(c,scratch,2,e);
        D3D11_MAPPED_SUBRESOURCE r{};
        auto hr=c.dc->Map(readback.Get(),0,D3D11_MAP_READ,0,&r);
        if(FAILED(hr))return Fail(e,"uniform counters",hr);
        UINT v[4]{};if(r.pData)std::memcpy(v,r.pData,sizeof(v));
        c.dc->Unmap(readback.Get(),0);
        if(v[0]!=e.width*e.height || v[1]!=v[0]*8 || v[3])return Fail(e,"incomplete uniform check",E_FAIL);
        e.validated=v[1];e.mixed=v[2];
        if(!v[2]){e.proofStorage=1;return true;}
        // At least one mixed pixel. Keep the original trial surface intact
        // and compare against a second true 8x copy, exactly as in the SRV path.
        uniform.Reset();e.proofStorage=2;
        ComPtr<ID3D11Device> host;c.dc->GetDevice(&host);
        ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> adapter;ComPtr<IDXGIAdapter3> a;
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        const UINT64 extra=UINT64(e.width)*e.height*32;
        const UINT64 need=extra+(UINT64(128)<<20);
        MEMORYSTATUSEX memory{sizeof(MEMORYSTATUSEX)};
        if((GlobalMemoryStatusEx(&memory) && memory.ullAvailPageFile<need) ||
           (SUCCEEDED(host.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter.As(&a)) &&
            SUCCEEDED(a->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info)) && info.Budget &&
            (info.CurrentUsage>=info.Budget || info.Budget-info.CurrentUsage<need)))
            return Fail(e,"mixed sample proof budget",E_OUTOFMEMORY);
        D3D11_TEXTURE2D_DESC d{};trial->GetDesc(&d);
        if(FAILED(hr=host->CreateTexture2D(&d,nullptr,&mirror)) ||
           FAILED(hr=host->CreateShaderResourceView(mirror.Get(),nullptr,&inputs[0])))
            return Fail(e,"mixed sample copy",hr);
        e.proofBytes+=extra;
        return true;
    }
    void Finish(const Draw& c,ID3DDeviceContextState* scratch,SampleEvidence& e) noexcept {
        auto* dc=c.dc.Get();
        if(!Reference(c,scratch,e))return;
        Compare(c,scratch,0,e);
        // This is the only reference draw on the live image. After this
        // point even a device/readback failure must be reported consumed.
        dc->Draw(4,0);e.consumed=true;
        Compare(c,scratch,1,e);
        D3D11_MAPPED_SUBRESOURCE r{};
        const auto hr=dc->Map(readback.Get(),0,D3D11_MAP_READ,0,&r);
        if(FAILED(hr)){Fail(e,"readback",hr);return;}
        UINT v[8]{};if(r.pData)std::memcpy(v,r.pData,sizeof(v));
        dc->Unmap(readback.Get(),0);
        e.changed=v[2];e.pixels=v[4];e.samples=v[5];e.different=v[6];e.resolvedDifferent=v[7];
        if(v[0]!=e.pixels || v[1]!=e.samples || e.pixels!=e.width*e.height || e.samples!=e.pixels*8)
            Fail(e,"incomplete proof",E_FAIL);
        else if(e.different || e.resolvedDifferent)Fail(e,"sample mismatch",E_FAIL);
    }
};
struct Frame {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> work[bands];
    UINT64 sequence=0;
};
} // namespace ms

struct SampleCompositor::State {
    ms::Key key{};
    Pair code{};
    ComPtr<ID3D11Device5> host;
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps,transport;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3DDeviceContextState> scratch;
    ComPtr<ID3D11RasterizerState> scissor;
    ComPtr<ID3D11ComputeShader> copy;
    ComPtr<ID3D11Buffer> raw;
    ComPtr<ID3D11UnorderedAccessView> bits;
    ms::View dataView,carrierView,sourceView;
    Bridge packed,carrier,sampled;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> draw,send;
    ComPtr<ID3D12DescriptorHeap> inputs,filters,outputs;
    Resource tile,stream;
    ms::Batch batch;
    Link ready,done;
    ComPtr<ID3D11DeviceContext> owner;
    retire12::ReturnFence retirement;
    ms::Frame frames[3];
    UINT64 sequence=0;
    bool approved=false,blocked=false,directSource=false;
    bool Complete() const noexcept {
        return !sequence || (done.fence && done.fence->GetCompletedValue()>=sequence);
    }
    ~State() noexcept {
        if(Complete())return;
        HANDLE event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!event)return;
        if(SUCCEEDED(done.fence->SetEventOnCompletion(sequence,event)))WaitForSingleObject(event,INFINITE);
        CloseHandle(event);
    }
    bool Matches(const ms::Draw& c,const Pair& p) const noexcept {
        Resource current;
        return !blocked && dc.Get()==c.dc.Get() && vs.Get()==c.vs.Get() && ps.Get()==c.ps.Get() &&
               layout.Get()==c.layout.Get() && !std::memcmp(&key,&c.key,sizeof(key)) &&
               code.vs.data==p.vs.data && code.vs.bytes==p.vs.bytes && code.ps.data==p.ps.data &&
               code.ps.bytes==p.ps.bytes && sourceView.Get()==c.input.Get() &&
               (!directSource || (sampled.host.Get()==c.source.Get() &&
                   post12::BorrowShared(c.source.Get(),device.Get(),&current) && current.Get()==sampled.gpu.Get()));
    }
    bool Budget(IDXGIAdapter* adapter,SampleEvidence& e) noexcept {
        const UINT64 reserve=UINT64(128)<<20;
        const UINT64 need=batch.LogicalBytes(key.w,key.h,e.rows)+UINT64(key.w)*key.h*40+
                          (directSource?0:UINT64(key.sw)*key.sh*8)+reserve;
        MEMORYSTATUSEX memory{sizeof(MEMORYSTATUSEX)};
        if(GlobalMemoryStatusEx(&memory) && memory.ullAvailPageFile<need)
            return ms::Fail(e,"proof commit budget",E_OUTOFMEMORY);
        ComPtr<IDXGIAdapter3> a;
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if(SUCCEEDED(adapter->QueryInterface(IID_PPV_ARGS(&a))) &&
           SUCCEEDED(a->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info)) && info.Budget &&
           (info.CurrentUsage>=info.Budget || info.Budget-info.CurrentUsage<need))
            return ms::Fail(e,"proof video budget",E_OUTOFMEMORY);
        return true;
    }
    bool Share(Bridge& b,UINT width,UINT height,DXGI_FORMAT format,UINT binding,SampleEvidence& e) noexcept {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=width;desc.Height=height;desc.Format=format;desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
        desc.BindFlags=binding;desc.MiscFlags=post12::kSharedFlags;
        const auto hr=host->CreateTexture2D(&desc,nullptr,&b.host);
        if(FAILED(hr))return ms::Fail(e,"shared texture",hr);
        return (post12::AttachShared(b.host.Get()) && post12::BorrowShared(b.host.Get(),device.Get(),&b.gpu)) ||
               ms::Fail(e,"shared import");
    }
    bool Host(SampleEvidence& e) noexcept {
        ms::Blob cs,pixel;
        if(!ms::Compile(ms::packShader,"cs_5_0",cs,e) || !ms::Compile(e.batch?ms::compactImport:ms::importShader,"ps_5_0",pixel,e))return false;
        const auto level=host->GetFeatureLevel();
        const UINT flags=(host->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) ?
            D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
        auto hr=host->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),nullptr,&scratch);
        D3D11_RASTERIZER_DESC raster=key.rs;raster.ScissorEnable=TRUE;
        if(FAILED(hr) || FAILED(hr=host->CreateRasterizerState(&raster,&scissor)) ||
           FAILED(hr=host->CreateComputeShader(cs->GetBufferPointer(),cs->GetBufferSize(),nullptr,&copy)) ||
           FAILED(hr=host->CreatePixelShader(pixel->GetBufferPointer(),pixel->GetBufferSize(),nullptr,&transport)))
            return ms::Fail(e,"bridge programs",hr);
        D3D11_BUFFER_DESC b{};b.ByteWidth=80;b.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};v.Format=DXGI_FORMAT_R32_TYPELESS;
        v.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;v.BufferEx.NumElements=20;v.BufferEx.Flags=D3D11_BUFFEREX_SRV_FLAG_RAW;
        if(FAILED(hr=host->CreateBuffer(&b,nullptr,&raw)) ||
           FAILED(hr=host->CreateShaderResourceView(raw.Get(),&v,&dataView)))return ms::Fail(e,"strip copy",hr);
        if(!Share(packed,ms::words,1,DXGI_FORMAT_R32_UINT,D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE,e) ||
           !Share(carrier,e.batch?batch.pitch:key.w*2,e.batch?key.h+batch.metaRows:e.rows,
                  e.batch?DXGI_FORMAT_R32_UINT:ms::carrier,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,e))return false;
        if(FAILED(hr=host->CreateUnorderedAccessView(packed.host.Get(),nullptr,&bits)) ||
           FAILED(hr=host->CreateShaderResourceView(carrier.host.Get(),nullptr,&carrierView)))
            return ms::Fail(e,"bridge views",hr);
        return true;
    }
    bool Heap(ComPtr<ID3D12DescriptorHeap>& out,D3D12_DESCRIPTOR_HEAP_TYPE type,UINT count,bool shader) noexcept {
        D3D12_DESCRIPTOR_HEAP_DESC d{};d.Type=type;d.NumDescriptors=count;
        if(shader)d.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        return SUCCEEDED(device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&out)));
    }
    bool Native(SampleEvidence& e) noexcept {
        if(!Heap(inputs,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,e.batch?3:2,true) ||
           !Heap(filters,D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,1,true) ||
           !Heap(outputs,D3D12_DESCRIPTOR_HEAP_TYPE_RTV,2,false))return ms::Fail(e,"descriptor heaps");
        if(e.batch && !batch.Create(device.Get(),inputs.Get(),e))return false;
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width=ms::step;d.Height=1;d.DepthOrArraySize=d.MipLevels=1;
        d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        auto hr=device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COMMON,
                                                 nullptr,IID_PPV_ARGS(&stream));
        if(FAILED(hr))return ms::Fail(e,"parameter buffer",hr);
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=key.w;d.Height=e.rows;d.Format=ms::colour;
        d.SampleDesc={8,UINT(D3D12_STANDARD_MULTISAMPLE_PATTERN)};d.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE black{};black.Format=ms::colour;
        hr=device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_RENDER_TARGET,
                                            &black,IID_PPV_ARGS(&tile));
        if(FAILED(hr))return ms::Fail(e,"8x band",hr);
        auto target=outputs->GetCPUDescriptorHandleForHeapStart();
        device->CreateRenderTargetView(tile.Get(),nullptr,target);
        target.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        device->CreateRenderTargetView(carrier.gpu.Get(),nullptr,target);
        auto view=inputs->GetCPUDescriptorHandleForHeapStart();
        D3D12_SHADER_RESOURCE_VIEW_DESC source{};
        source.Format=ms::hdr;source.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        source.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;source.Texture2D.MipLevels=1;
        device->CreateShaderResourceView(sampled.gpu.Get(),&source,view);
        view.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        device->CreateShaderResourceView(tile.Get(),nullptr,view);
        const auto& s=key.sampler;
        D3D12_SAMPLER_DESC sampler{};
        sampler.Filter=D3D12_FILTER(s.Filter);sampler.AddressU=D3D12_TEXTURE_ADDRESS_MODE(s.AddressU);
        sampler.AddressV=D3D12_TEXTURE_ADDRESS_MODE(s.AddressV);sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE(s.AddressW);
        sampler.MipLODBias=s.MipLODBias;sampler.MaxAnisotropy=s.MaxAnisotropy;
        sampler.ComparisonFunc=D3D12_COMPARISON_FUNC(s.ComparisonFunc);
        std::memcpy(sampler.BorderColor,s.BorderColor,sizeof(s.BorderColor));
        sampler.MinLOD=s.MinLOD;sampler.MaxLOD=s.MaxLOD;
        device->CreateSampler(&sampler,filters->GetCPUDescriptorHandleForHeapStart());
        return true;
    }
    bool Pipeline(SampleEvidence& e) noexcept {
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(post12::Runtime12(),
            "D3D12SerializeRootSignature");
        if(!serialize)return ms::Fail(e,"root signature entry");
        D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,1,0,0,0}};
        D3D12_ROOT_PARAMETER args[7]{};
        for(UINT i=0;i<3;++i) {
            args[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
            args[i].Descriptor.ShaderRegister=i;
            args[i].ShaderVisibility=i==2?D3D12_SHADER_VISIBILITY_PIXEL:D3D12_SHADER_VISIBILITY_VERTEX;
        }
        for(UINT i=0;i<2;++i) {
            args[i+3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            args[i+3].DescriptorTable={1,&ranges[i]};args[i+3].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        }
        D3D12_ROOT_SIGNATURE_DESC signature{};
        if(e.batch) {
            args[5].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
            args[5].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;args[5].Constants={3,0,4};
            args[6].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
            args[6].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;args[6].Descriptor.ShaderRegister=1;
        }
        signature.NumParameters=e.batch?7:5;signature.pParameters=args;
        signature.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        ms::Blob bytes;
        auto hr=serialize(&signature,D3D_ROOT_SIGNATURE_VERSION_1,&bytes,nullptr);
        if(FAILED(hr) || FAILED(hr=device->CreateRootSignature(0,bytes->GetBufferPointer(),bytes->GetBufferSize(),
                                                               IID_PPV_ARGS(&root))))return ms::Fail(e,"signature",hr);
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
        p.pRootSignature=root.Get();p.VS={code.vs.data,code.vs.bytes};p.PS={code.ps.data,code.ps.bytes};
        p.SampleMask=UINT_MAX;p.SampleDesc={8,UINT(D3D12_STANDARD_MULTISAMPLE_PATTERN)};
        p.NumRenderTargets=1;p.RTVFormats[0]=ms::colour;
        p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        const D3D12_INPUT_ELEMENT_DESC ia[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,12,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0}};
        p.InputLayout={ia,2};
        const auto& r=key.rs;
        auto& raster=p.RasterizerState;
        raster.FillMode=D3D12_FILL_MODE(r.FillMode);raster.CullMode=D3D12_CULL_MODE(r.CullMode);
        raster.FrontCounterClockwise=r.FrontCounterClockwise;raster.DepthBias=r.DepthBias;
        raster.DepthBiasClamp=r.DepthBiasClamp;raster.SlopeScaledDepthBias=r.SlopeScaledDepthBias;
        raster.DepthClipEnable=r.DepthClipEnable;raster.MultisampleEnable=r.MultisampleEnable;
        raster.AntialiasedLineEnable=r.AntialiasedLineEnable;
        auto& ds=p.DepthStencilState;
        ds.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;
        ds.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        ds.BackFace=ds.FrontFace;
        auto& mix=p.BlendState.RenderTarget[0];
        mix.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;mix.LogicOp=D3D12_LOGIC_OP_NOOP;
        mix.SrcBlend=mix.SrcBlendAlpha=D3D12_BLEND_ONE;
        mix.DestBlend=mix.DestBlendAlpha=D3D12_BLEND_ZERO;
        mix.BlendOp=mix.BlendOpAlpha=D3D12_BLEND_OP_ADD;
        hr=device->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&draw));
        if(FAILED(hr))return ms::Fail(e,"8x program",hr);
        ms::Blob v,f;
        if(!ms::Compile(ms::coverShader,"vs_5_0",v,e) || !ms::Compile(e.batch?ms::compactExport:ms::exportShader,"ps_5_0",f,e))return false;
        p.InputLayout={};p.VS={v->GetBufferPointer(),v->GetBufferSize()};p.PS={f->GetBufferPointer(),f->GetBufferSize()};
        p.SampleDesc={1,0};p.RTVFormats[0]=e.batch?DXGI_FORMAT_R32_UINT:ms::carrier;
        raster={};raster.FillMode=D3D12_FILL_MODE_SOLID;raster.CullMode=D3D12_CULL_MODE_NONE;
        raster.DepthClipEnable=TRUE;
        hr=device->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&send));
        return SUCCEEDED(hr) || ms::Fail(e,"transport program",hr);
    }
    bool Init(ID3D11DeviceContext* context,const ms::Draw& c,const Pair& p,SampleEvidence& e) noexcept {
        owner=context;
        key=c.key;dc=c.dc;vs=c.vs;ps=c.ps;layout=c.layout;code=p;
        ComPtr<ID3D11Device> base;dc->GetDevice(&base);
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        if(!base || FAILED(base.As(&host)) || FAILED(base.As(&dxgi)) ||
           FAILED(dxgi->GetAdapter(&adapter)))return ms::Fail(e,"adapter");
        if(e.batch)batch.Plan(key.w,key.h);
        auto hr=dx12::Hub::Acquire(base.Get(),device,queue);
        if(FAILED(hr))return ms::Fail(e,"device",hr);
        directSource=post12::BorrowShared(c.source.Get(),device.Get(),&sampled.gpu);
        if(!Budget(adapter.Get(),e))return false;
        // NativeInterface12 can run independently of any exporting post pass.
        // Keep normal render targets intact and snapshot the current HDR data
        // once on D3D11 when there is no live, same-device shared import.
        if(directSource)sampled.host=c.source;
        else if(!Share(sampled,key.sw,key.sh,ms::hdr,D3D11_BIND_SHADER_RESOURCE,e))return false;
        const auto d=sampled.gpu->GetDesc();
        if(d.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || d.Width!=key.sw || d.Height!=key.sh ||
           d.DepthOrArraySize!=1 || d.MipLevels!=1 || d.SampleDesc.Count!=1 || d.SampleDesc.Quality ||
           !Compatible(d.Format,ms::hdr) || (d.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) ||
           !(d.Flags&D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS))return ms::Fail(e,"alias shape");
        sourceView=c.input;
        if(!ready.Create(device.Get(),host.Get()) || !done.Create(device.Get(),host.Get()))return ms::Fail(e,"fences");
        return Host(e) && Native(e) && Pipeline(e);
    }
    static void Transition(ID3D12GraphicsCommandList* list,ID3D12Resource* resource,
                           D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after) noexcept {
        D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition={resource,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};
        list->ResourceBarrier(1,&b);
    }
    bool Record(ms::Frame& frame,SampleEvidence& e) noexcept {
        if(frame.allocator){e.reused=true;return true;}
        constexpr auto direct=D3D12_COMMAND_LIST_TYPE_DIRECT;
        auto hr=device->CreateCommandAllocator(direct,IID_PPV_ARGS(&frame.allocator));
        if(FAILED(hr))return ms::Fail(e,"allocator",hr);
        constexpr auto idle=D3D12_RESOURCE_STATE_COMMON,shader=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto read=D3D12_RESOURCE_STATE_COPY_SOURCE,write=D3D12_RESOURCE_STATE_COPY_DEST;
        constexpr auto vertex=D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER,rt=D3D12_RESOURCE_STATE_RENDER_TARGET;
        ID3D12DescriptorHeap* heaps[]={inputs.Get(),filters.Get()};
        auto tileTarget=outputs->GetCPUDescriptorHandleForHeapStart(),payloadTarget=tileTarget;
        payloadTarget.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        auto textureView=inputs->GetGPUDescriptorHandleForHeapStart(),sampleView=textureView;
        sampleView.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        for(UINT i=0;i<e.tiles;++i) {
            const UINT y=i*ms::bandRows,height=(std::min)(ms::bandRows,key.h-y);
            if(!e.batch || !i) {
                hr=device->CreateCommandList(0,direct,frame.allocator.Get(),draw.Get(),IID_PPV_ARGS(&frame.work[i]));
                if(FAILED(hr))return ms::Fail(e,"commands",hr);
            }
            auto* list=frame.work[e.batch?0:i].Get();
            if(!i) {
                Transition(list,packed.gpu.Get(),idle,read);
                Transition(list,stream.Get(),idle,write);
                D3D12_TEXTURE_COPY_LOCATION from{},to{};
                from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;from.pResource=packed.gpu.Get();
                to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;to.pResource=stream.Get();
                to.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,ms::words,1,1,ms::step};
                list->CopyTextureRegion(&to,0,0,0,&from,nullptr);
                Transition(list,packed.gpu.Get(),read,idle);
            }
            if(!e.batch || !i) {
                Transition(list,stream.Get(),i?idle:write,vertex);
                Transition(list,sampled.gpu.Get(),idle,shader);
                Transition(list,carrier.gpu.Get(),idle,rt);
                list->SetGraphicsRootSignature(root.Get());list->SetDescriptorHeaps(2,heaps);
                if(e.batch) {
                    Transition(list,batch.additional.Get(),idle,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                    batch.Begin(list,device.Get(),sampleView);
                }
            } else list->SetPipelineState(draw.Get());
            const auto va=stream->GetGPUVirtualAddress();
            list->SetGraphicsRootConstantBufferView(0,va);list->SetGraphicsRootConstantBufferView(1,va+768);
            list->SetGraphicsRootConstantBufferView(2,va+1024);
            list->SetGraphicsRootDescriptorTable(3,textureView);
            list->SetGraphicsRootDescriptorTable(4,filters->GetGPUDescriptorHandleForHeapStart());
            const float black[4]{};
            list->ClearRenderTargetView(tileTarget,black,0,nullptr);
            list->OMSetRenderTargets(1,&tileTarget,FALSE,nullptr);
            const auto& v=key.vp;
            // An even integer translation keeps the original 2x2 derivative
            // groups and all eight standard sample locations in every band.
            D3D12_VIEWPORT viewport{v.TopLeftX,v.TopLeftY-float(y),v.Width,v.Height,v.MinDepth,v.MaxDepth};
            D3D12_RECT clip{0,0,LONG(key.w),LONG(height)};
            list->RSSetViewports(1,&viewport);list->RSSetScissorRects(1,&clip);
            list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
            const D3D12_VERTEX_BUFFER_VIEW vb{va+1280,80,20};
            list->IASetVertexBuffers(0,1,&vb);
            list->DrawInstanced(4,1,0,0);
            Transition(list,tile.Get(),rt,shader);
            list->SetPipelineState(send.Get());
            list->SetGraphicsRootDescriptorTable(3,sampleView);
            list->OMSetRenderTargets(1,&payloadTarget,FALSE,nullptr);
            if(e.batch) {
                viewport={0,float(batch.metaRows+y),float(key.w),float(height),0,1};
                clip.top=LONG(batch.metaRows+y);clip.bottom=LONG(batch.metaRows+y+height);
            } else {viewport={0,0,float(key.w*2),float(height),0,1};clip.right*=2;}
            list->RSSetViewports(1,&viewport);list->RSSetScissorRects(1,&clip);
            list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            list->DrawInstanced(3,1,0,0);
            Transition(list,tile.Get(),shader,rt);
            if(e.batch) {
                if(i+1<e.tiles)continue;
                Transition(list,batch.additional.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,read);
                Transition(list,carrier.gpu.Get(),rt,write);
                batch.Copy(list,carrier.gpu.Get());
                Transition(list,batch.additional.Get(),read,idle);
                Transition(list,carrier.gpu.Get(),write,idle);
            } else Transition(list,carrier.gpu.Get(),rt,idle);
            Transition(list,sampled.gpu.Get(),shader,idle);
            Transition(list,stream.Get(),vertex,idle);
            if(FAILED(hr=list->Close()))return ms::Fail(e,"close",hr);
        }
        return true;
    }
    void Pack(const ms::Draw& c,SampleEvidence& e) noexcept {
        ms::Isolation scope(dc.Get(),scratch.Get());
        if(!directSource)crew::coverage::Host11(crew::coverage::HostStage::msaa,dc).CopyResource(sampled.host.Get(),c.source.Get());
        const D3D11_BOX box{c.offset,0,0,c.offset+80,1,1};
        crew::coverage::Host11(crew::coverage::HostStage::msaa,dc).CopySubresourceRegion(raw.Get(),0,0,0,0,c.vb.Get(),0,&box);
        ID3D11Buffer* cb[]={c.constants[0].Get(),c.constants[1].Get(),c.constants[2].Get()};
        dc->CSSetShader(copy.Get(),nullptr,0);
        dc->CSSetConstantBuffers(0,3,cb);
        dc->CSSetShaderResources(0,1,dataView.GetAddressOf());
        dc->CSSetUnorderedAccessViews(0,1,bits.GetAddressOf(),nullptr);
        dc->Dispatch(1,1,1);++e.packed;
    }
    bool Issue(ms::Frame& f,UINT i,SampleEvidence& e) noexcept {
        const UINT64 next=sequence+1;
        auto hr=crew::coverage::Host11(crew::coverage::HostStage::msaa,dc).Signal(ready.alias.Get(),next);
        if(FAILED(hr))return ms::Fail(e,"11 signal",hr);
        crew::coverage::Host11(crew::coverage::HostStage::msaa,dc).Flush();
        if(FAILED(hr=queue->Wait(ready.fence.Get(),next)))return ms::Fail(e,"12 wait",hr);
        ID3D12CommandList* list=f.work[i].Get();
        queue->ExecuteCommandLists(1,&list);retirement.unconfirmed=true;++e.lists;e.issued+=e.batch?e.tiles:1;
        if(FAILED(hr=queue->Signal(done.fence.Get(),next))) {
            ready.DrainAfterSignalError(device.Get(),queue.Get(),next);
            retirement.unconfirmed=ready.fence->GetCompletedValue()<next+1;
            return ms::Fail(e,"12 signal",hr);
        }
        sequence=f.sequence=next;retirement.unconfirmed=false;
        hr=done.Wait(device.Get(),dc.Get(),next);
        return SUCCEEDED(hr) || ms::Fail(e,"11 wait",hr);
    }
    bool Run(const ms::Draw& c,bool allowCommit,SampleEvidence& e,Permit permit) noexcept {
        if(!permit.Current())return ms::Fail(e,"session",E_ABORT);
        e.maximum=batch.maximum;e.transferBytes=batch.LogicalBytes(key.w,key.h,e.rows);
        e.directSource=directSource;e.sourceBytes=directSource?0:UINT64(key.sw)*key.sh*8;
        e.known=approved;
        if(approved && !allowCommit)return false;
        const auto complete=done.fence->GetCompletedValue();
        if(complete==UINT64_MAX)return ms::Fail(e,"removed",DXGI_ERROR_DEVICE_REMOVED);
        ms::Frame* frame=nullptr;
        for(auto& f:frames)if(f.sequence<=complete){frame=&f;break;}
        if(!frame)return ms::Fail(e,"in flight",DXGI_ERROR_WAS_STILL_DRAWING);
        if(!Record(*frame,e)){blocked=true;return false;}
        e.proof=!approved;
        ms::Proof proof;
        if(e.proof && !proof.Init(host.Get(),c,e))return false;
        retirement.touched=true;
        Pack(c,e);
        if(e.proof) {
            crew::coverage::Host11(crew::coverage::HostStage::msaa,dc).CopyResource(proof.trial.Get(),c.dest.Get());
            dc->OMSetRenderTargets(1,proof.output.GetAddressOf(),nullptr);
        }
        dc->PSSetShader(transport.Get(),nullptr,0);
        if(!e.batch)dc->RSSetState(scissor.Get());
        const UINT lists=e.batch?1:e.tiles;
        for(UINT i=0;i<lists;++i) {
            if(!permit.Current()){ms::Fail(e,"session",E_ABORT);blocked=true;break;}
            if(!Issue(*frame,i,e)){blocked=true;break;}
            if(!permit.Current()){ms::Fail(e,"session",E_ABORT);blocked=true;break;}
            if(!e.batch) {
                const UINT y=i*ms::bandRows;
                const D3D11_RECT rect{0,LONG(y),LONG(key.w),LONG((std::min)(key.h,y+ms::bandRows))};
                dc->RSSetScissorRects(1,&rect);
            }
            dc->PSSetShaderResources(0,1,carrierView.GetAddressOf());
            dc->Draw(4,0);++e.imports;e.returned+=e.batch?e.tiles:1;
            dc->PSSetShaderResources(0,1,c.input.GetAddressOf());
        }
        dc->PSSetShader(c.ps.Get(),nullptr,0);
        if(!e.batch) {
            dc->RSSetScissorRects(c.count,c.count?c.rects:nullptr);
            dc->RSSetState(c.raster.Get());
        }
        if(e.proof)dc->OMSetRenderTargets(1,c.output.GetAddressOf(),nullptr);
        // If a queue failed mid-frame, the original opaque, unpredicated
        // draw overwrites every sample that any earlier band could write.
        if(blocked)return false;
        if(e.proof) {
            proof.Finish(c,scratch.Get(),e);
            if(e.batch)batch.Validate(host.Get(),dc.Get(),carrier.host.Get(),e);
            e.known=approved=e.Exact();
            blocked=e.failure!=nullptr;
        } else e.committed=e.consumed=true;
        return e.consumed;
    }
};
SampleCompositor::SampleCompositor() noexcept=default;
SampleCompositor::~SampleCompositor() noexcept=default;
bool SampleCompositor::CanRetire(ID3D11DeviceContext* context) const noexcept {
    if(!context || context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
    return !state_ || (context==state_->owner.Get() && state_->Complete());
}
bool SampleCompositor::TryRetire(ID3D11DeviceContext* context) noexcept {
    if(!CanRetire(context))return false;
    if(!state_)return true;
    auto& s=*state_;s.blocked=true;
    return s.retirement.Poll(context,s.owner.Get(),s.dc.Get(),s.ready.fence.Get(),s.ready.alias.Get(),
                             s.done.fence.Get(),s.sequence);
}
bool SampleCompositor::Reset() noexcept {
    if(!state_)return true;
    state_->blocked=true;
    state_->sourceView.Reset();
    if(state_->directSource)state_->sampled.host.Reset();
    if(!state_->Complete())return false;
    state_.reset();
    return true;
}
bool SampleCompositor::Take(ID3D11DeviceContext* context,const Pair& p,const SampleGeometry& geometry,
                            bool allowCommit,SampleEvidence& e,Permit permit,bool batch) noexcept {
    e={};e.batch=batch;ms::Draw c;
    if(!permit.Current())return ms::Fail(e,"session",E_ABORT);
    if(!p.vs.data || !p.ps.data || !p.vs.bytes || !p.ps.bytes)return ms::Fail(e,"program bytes");
    if(!geometry.Rectangle())return ms::Fail(e,"rectangular transform");
    c.key.geometry=geometry;
    if(!c.Capture(context,e))return false;
    if(state_ && (state_->batch.Enabled()!=batch || !state_->Matches(c,p)) && !Reset())return ms::Fail(e,"source changed",DXGI_ERROR_WAS_STILL_DRAWING);
    if(!state_) {
        state_.reset(new(std::nothrow) State);
        if(!state_)return ms::Fail(e,"allocation",E_OUTOFMEMORY);
        if(!state_->Init(context,c,p,e)){state_.reset();return false;}
    }
    return state_->Run(c,allowCommit,e,permit);
}
} // namespace crew::ui12
