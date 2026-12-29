// Ordered, contiguous, solid strips, icons and lines in the 8x HUD. Neither stock
// control flow nor the renderer's IA uploads and cache are deferred.
// Keep exact snapshots of the vertex range and all used constants. A
// failure replays the retained stock draws before the next consumer.
// D24S8 is never imported, copied or written. A constant read-only stencil
// test, where present, runs unchanged on the final per-sample transfer.
#include "gpufx_ui12_hud.h"

namespace crew::ui12::hud {
namespace {
using Buffer=ComPtr<ID3D11Buffer>;
constexpr UINT pitch=1536,words=pitch/4;
constexpr UINT offsets[]={0,768,1024,1280},lengths[]={608,64,16,48};
constexpr UINT band=ms::bandRows;
#include "gpufx_ui12_hud_regions.inc"
constexpr char packParams[]=R"(
ByteAddressBuffer input:register(t0);
RWTexture2D<uint> data:register(u0);
[numthreads(64,1,1)] void main(uint2 p:SV_DispatchThreadID) {
 data[p]=input.Load(4*(384*p.y+p.x));
})";
constexpr char packSamples[]=R"(
Texture2DMS<float4,8> input:register(t0);
Texture2D<uint> plan:register(t1);
RWTexture2D<uint4> data:register(u0);
cbuffer Slice:register(b0){uint row,width,height,padding;}
uint pack(float4 c) {
 uint4 v=uint4(round(saturate(c)*255));return v.x|(v.y<<8)|(v.z<<16)|(v.w<<24);
}
[numthreads(8,8,1)] void main(uint2 p:SV_DispatchThreadID) {
 if(any(p>=uint2(width,height)))return;
 uint column=p.x>>4;
 if(!(plan.Load(int3(column&127,1+(row>>8)*46+(column>>7),0))&(1u<<(p.y>>4))))return;
 uint2 source=uint2(p.x,p.y+row);
 data[uint2(p.x*2,p.y)]=uint4(pack(input.Load(source,0)),pack(input.Load(source,1)),
                             pack(input.Load(source,2)),pack(input.Load(source,3)));
 data[uint2(p.x*2+1,p.y)]=uint4(pack(input.Load(source,4)),pack(input.Load(source,5)),
                               pack(input.Load(source,6)),pack(input.Load(source,7)));
})";
bool Fail(BatchEvidence& e,const char* reason,HRESULT hr=E_INVALIDARG) noexcept {
    e.error=reason;e.hr=hr;return false;
}
bool Compile(const char* source,const char* profile,ms::Blob& b,BatchEvidence& e) noexcept {
    SampleEvidence status{};
    return ms::Compile(source,profile,b,status) || Fail(e,"program",status.hr);
}
#include "gpufx_ui12_hud_check.inc"
bool NonWriting(const D3D11_DEPTH_STENCIL_DESC& d) noexcept {
    if(d.DepthEnable && (d.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ZERO ||
                         d.DepthFunc!=D3D11_COMPARISON_ALWAYS))return false;
    if(!d.StencilEnable)return true;
    const auto& a=d.FrontFace;const auto& b=d.BackFace;
    const auto keep=[](const auto& x) noexcept {
        return x.StencilFailOp==D3D11_STENCIL_OP_KEEP && x.StencilDepthFailOp==D3D11_STENCIL_OP_KEEP &&
               x.StencilPassOp==D3D11_STENCIL_OP_KEEP;
    };
    return a.StencilFunc==b.StencilFunc && (!d.StencilWriteMask || (keep(a) && keep(b)));
}
UINT Stride(Part p) noexcept {return IsText(p)?28u:p==Part::Icon?20u:12u;}
UINT Count(Part p) noexcept {return p==Part::Line?2u:4u;}
D3D11_PRIMITIVE_TOPOLOGY Topology(Part p) noexcept {
    return IsText(p)?D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST:p==Part::Line?
        D3D11_PRIMITIVE_TOPOLOGY_LINELIST:D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
}
Part Member(bool radar,UINT i) noexcept {return !radar?Part::Panel:i%2?Part::Line:Part::Icon;}
struct Batch {
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11DepthStencilState> test;
    ComPtr<ID3D11RasterizerState> raster;
    D3D11_BLEND_DESC mix{};
    D3D11_RASTERIZER_DESC rs{};
    D3D11_VIEWPORT vp{};
    D3D11_RECT clip{};
    UINT width=0,height=0,ref=0;
    FLOAT factors[4]{};
    bool stencil=false;
    ms::Target rtv;
    ComPtr<ID3D11DepthStencilView> dsv;
    Texture colour;
    Pair code{};
    Permit permit{};
    bool Read(ID3D11DeviceContext* c,const Pair& programs,Permit allowed,BatchEvidence& e,Part part) noexcept {
        if(!c || !allowed.Current() || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE ||
           FAILED(c->QueryInterface(IID_PPV_ARGS(&dc))))return Fail(e,"context");
        code=programs;permit=allowed;
        D3D11_PRIMITIVE_TOPOLOGY topology{};
        ComPtr<ID3D11GeometryShader> gs;
        ComPtr<ID3D11HullShader> hs;
        ComPtr<ID3D11DomainShader> ds;
        ComPtr<ID3D11Predicate> predicate;
        BOOL value=FALSE;
        dc->IAGetPrimitiveTopology(&topology);dc->IAGetInputLayout(&layout);
        dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
        dc->GSGetShader(&gs,nullptr,nullptr);dc->HSGetShader(&hs,nullptr,nullptr);
        dc->DSGetShader(&ds,nullptr,nullptr);dc->GetPredication(&predicate,&value);
        if(topology!=Topology(part) || !vs || !ps || !layout || gs || hs || ds || predicate)
            return Fail(e,"strip or predicate");
        ID3D11RenderTargetView* targets[8]{};
        dc->OMGetRenderTargets(8,targets,&dsv);rtv.Attach(targets[0]);
        bool other=false;
        for(UINT i=1;i<8;++i)if(targets[i]){other=true;targets[i]->Release();}
        if(other || !rtv || !dsv)return Fail(e,"HUD attachments");
        ComPtr<ID3D11Device> host;c->GetDevice(&host);
        ID3D11UnorderedAccessView* uav[D3D11_1_UAV_SLOT_COUNT]{};
        const UINT slots=host->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1 ?
            D3D11_1_UAV_SLOT_COUNT:D3D11_PS_CS_UAV_REGISTER_COUNT;
        dc->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,slots,uav);
        for(auto* item:uav)if(item){other=true;item->Release();}
        ID3D11Buffer* streams[4]{};dc->SOGetTargets(4,streams);
        for(auto* b:streams)if(b){other=true;b->Release();}
        if(other)return Fail(e,"side effects");
        D3D11_RENDER_TARGET_VIEW_DESC target{};rtv->GetDesc(&target);
        D3D11_DEPTH_STENCIL_VIEW_DESC view{};dsv->GetDesc(&view);
        ComPtr<ID3D11Resource> a,z;rtv->GetResource(&a);dsv->GetResource(&z);
        Texture depth;
        if(!a || !z || FAILED(a.As(&colour)) || FAILED(z.As(&depth)))return Fail(e,"resources");
        D3D11_TEXTURE2D_DESC d{},zd{};colour->GetDesc(&d);depth->GetDesc(&zd);
        e.width=width=d.Width;e.height=height=d.Height;
        if(target.Format!=ms::colour || target.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2DMS ||
           view.Format!=DXGI_FORMAT_D24_UNORM_S8_UINT || view.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2DMS ||
           d.Format!=ms::colour || d.ArraySize!=1 || d.MipLevels!=1 || !width || !height || width>8192 || height>8192 ||
           d.SampleDesc.Count!=8 || d.SampleDesc.Quality!=UINT_MAX || !(d.BindFlags&D3D11_BIND_SHADER_RESOURCE) ||
           zd.Width!=width || zd.Height!=height || zd.SampleDesc.Count!=8 || zd.SampleDesc.Quality!=UINT_MAX)
            return Fail(e,"8x pair or source SRV");
        dc->OMGetDepthStencilState(&test,&ref);
        D3D11_DEPTH_STENCIL_DESC state{};
        if(!test)return Fail(e,"default depth writes");
        test->GetDesc(&state);stencil=state.StencilEnable!=FALSE;e.readOnlyStencil=stencil;
        if(!NonWriting(state))return Fail(e,"depth or stencil write");
        UINT mask=0;dc->OMGetBlendState(&blend,factors,&mask);
        if(!blend || mask!=UINT_MAX)return Fail(e,"coverage");
        blend->GetDesc(&mix);
        const auto& b=mix.RenderTarget[0];
        if(mix.AlphaToCoverageEnable || !b.BlendEnable || b.SrcBlend!=D3D11_BLEND_SRC_ALPHA ||
           b.DestBlend!=D3D11_BLEND_INV_SRC_ALPHA || b.BlendOp!=D3D11_BLEND_OP_ADD ||
           b.RenderTargetWriteMask!=15)return Fail(e,"HUD blend");
        ComPtr<ID3D11BlendState1> blend1;
        if(SUCCEEDED(blend.As(&blend1))) {
            D3D11_BLEND_DESC1 desc{};blend1->GetDesc1(&desc);
            if(desc.RenderTarget[0].LogicOpEnable)return Fail(e,"logic operations");
        }
        dc->RSGetState(&raster);
        if(raster) {
            raster->GetDesc(&rs);ComPtr<ID3D11RasterizerState2> extended;
            if(SUCCEEDED(raster.As(&extended))) {
                D3D11_RASTERIZER_DESC2 desc{};extended->GetDesc2(&desc);
                if(desc.ForcedSampleCount || desc.ConservativeRaster!=D3D11_CONSERVATIVE_RASTERIZATION_MODE_OFF)
                    return Fail(e,"raster override");
            } else {
                ComPtr<ID3D11RasterizerState1> first;
                if(SUCCEEDED(raster.As(&first))) {
                    D3D11_RASTERIZER_DESC1 desc{};first->GetDesc1(&desc);
                    if(desc.ForcedSampleCount)return Fail(e,"forced sample count");
                }
            }
        } else {rs.FillMode=D3D11_FILL_SOLID;rs.CullMode=D3D11_CULL_BACK;rs.DepthClipEnable=TRUE;}
        UINT n=0;dc->RSGetViewports(&n,nullptr);
        if(n!=1 || rs.FillMode!=D3D11_FILL_SOLID)return Fail(e,"viewport count");
        dc->RSGetViewports(&n,&vp);
        if(!(vp.Width>0 && vp.Height>0) || vp.TopLeftX<0 || vp.TopLeftY<0 ||
           vp.TopLeftX+vp.Width>float(width) || vp.TopLeftY+vp.Height>float(height))return Fail(e,"viewport");
        clip={0,0,LONG(width),LONG(height)};
        if(rs.ScissorEnable) {
            dc->RSGetScissorRects(&n,nullptr);
            if(n!=1)return Fail(e,"scissor count");
            dc->RSGetScissorRects(&n,&clip);
            if(clip.left<0 || clip.top<0 || clip.right>LONG(width) || clip.bottom>LONG(height) ||
               clip.left>=clip.right || clip.top>=clip.bottom)return Fail(e,"scissor");
        }
        return true;
    }
    bool Same(const Batch& b) const noexcept {
        return dc.Get()==b.dc.Get() && rtv.Get()==b.rtv.Get() && dsv.Get()==b.dsv.Get() &&
               test.Get()==b.test.Get() && (!stencil || ref==b.ref) &&
               raster.Get()==b.raster.Get() &&
               !std::memcmp(factors,b.factors,sizeof(factors)) && !std::memcmp(&vp,&b.vp,sizeof(vp)) &&
               !std::memcmp(&clip,&b.clip,sizeof(clip)) && permit.generation==b.permit.generation &&
               permit.allowed==b.permit.allowed;
    }
};
constexpr UINT icons=limit/2,edge=128;
struct Program {
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D12PipelineState> pso;
    ComPtr<ID3D11BlendState> blend;
    Pair code{};
    bool Same(const Batch& b) const noexcept {
        return vs.Get()==b.vs.Get() && ps.Get()==b.ps.Get() && layout.Get()==b.layout.Get() &&
               blend.Get()==b.blend.Get() &&
               code.vs.data==b.code.vs.data && code.ps.data==b.code.ps.data && code.vs.bytes==b.code.vs.bytes &&
               code.ps.bytes==b.code.ps.bytes;
    }
};
struct Icon {
    bool immutable=false;
    ComPtr<ID3D11SamplerState> filter;
    Texture source;
    bool Read(ID3D11DeviceContext4* dc,BatchEvidence& e,bool text) noexcept {
        ms::View view;dc->PSGetShaderResources(0,1,&view);
        dc->PSGetSamplers(0,1,&filter);
        if(!view || !filter)return Fail(e,"radar image input");
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};view->GetDesc(&v);
        ComPtr<ID3D11Resource> r;view->GetResource(&r);
        if(!r || FAILED(r.As(&source)))return Fail(e,"radar image type");
        D3D11_TEXTURE2D_DESC d{};source->GetDesc(&d);
        if(text) {
            if(v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || v.Format!=DXGI_FORMAT_R8_UNORM ||
               v.Texture2D.MostDetailedMip || (v.Texture2D.MipLevels!=1 && v.Texture2D.MipLevels!=UINT_MAX) ||
               d.Width!=d.Height || d.Width>4096 || d.Width<64 || d.MipLevels!=1 || d.ArraySize!=1 ||
               d.SampleDesc.Count!=1 || d.SampleDesc.Quality || d.MiscFlags || d.CPUAccessFlags ||
               (d.Format!=v.Format && d.Format!=DXGI_FORMAT_R8_TYPELESS) ||
               d.Usage!=D3D11_USAGE_DEFAULT || !(d.BindFlags&D3D11_BIND_SHADER_RESOURCE) ||
               (d.BindFlags&(D3D11_BIND_RENDER_TARGET|D3D11_BIND_UNORDERED_ACCESS)))
                return Fail(e,"font page shape");
            return true;
        }
        if(v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || v.Format!=DXGI_FORMAT_B8G8R8A8_UNORM ||
           v.Texture2D.MostDetailedMip || (v.Texture2D.MipLevels!=1 && v.Texture2D.MipLevels!=UINT_MAX) ||
           d.Width!=edge || d.Height!=edge || d.MipLevels!=1 || d.ArraySize!=1 || d.SampleDesc.Count!=1 ||
           d.SampleDesc.Quality || (d.Format!=v.Format && d.Format!=DXGI_FORMAT_B8G8R8A8_TYPELESS) ||
           d.MiscFlags || d.CPUAccessFlags || (d.Usage!=D3D11_USAGE_DEFAULT && d.Usage!=D3D11_USAGE_IMMUTABLE))
            return Fail(e,"radar image shape");
        immutable=d.Usage==D3D11_USAGE_IMMUTABLE;
        return true;
    }
};
struct Inputs {
    Buffer buffers[4];
    UINT offset=0;
    bool Get(ID3D11DeviceContext4* dc,BatchEvidence& e,Part part,UINT vertices) noexcept {
        UINT stride=0;dc->IAGetVertexBuffers(0,1,&buffers[3],&stride,&offset);
        if(stride!=Stride(part) || (offset&3) || !buffers[3])return Fail(e,"vertex stream");
        for(UINT i=0;i<3;++i) {
            UINT first=0,length=0;
            if(i==2)dc->PSGetConstantBuffers1(i,1,&buffers[i],&first,&length);
            else dc->VSGetConstantBuffers1(i,1,&buffers[i],&first,&length);
            const UINT expected=i==2 && IsText(part)?48u:lengths[i];
            if(!buffers[i] || first || length<expected/16)return Fail(e,"constant range");
            D3D11_BUFFER_DESC d{};buffers[i]->GetDesc(&d);
            if(d.ByteWidth!=expected)return Fail(e,"constant size");
            if(i==2 && IsText(part)) {
                Buffer vertex;
                dc->VSGetConstantBuffers1(2,1,&vertex,&first,&length);
                if(vertex.Get()!=buffers[i].Get() || first || length<expected/16)return Fail(e,"font constants");
            }
        }
        D3D11_BUFFER_DESC d{};buffers[3]->GetDesc(&d);
        const UINT size=Stride(part)*vertices;
        if(d.ByteWidth<size || offset>d.ByteWidth-size)return Fail(e,"vertex bounds");
        return true;
    }
};
struct Flight {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> work[32];
    UINT64 sequence=0;
    UINT recorded=0,report=0;
    Part kind=Part::Panel;
    bool immutable=false;
    Texture counts;
};
} // namespace

struct Collector::State {
    Batch key;
    UINT used=0,rows=0,tiles=0;
    bool approved=false,blocked=false,radar=false,certified[families]{};
    Part kind=Part::Panel;
    Program programs[5];
    D3D12_GRAPHICS_PIPELINE_STATE_DESC basePipeline{};
    struct Snapshot {
        Bridge shared;
        ms::View view;
    };
    // One private alias per mutable texture snapshot, shared by all bands.
    // Immutable repeats from the same marker producer share a single copy.
    Snapshot snapshots[icons];
    ComPtr<ID3D12DescriptorHeap> filters;
    ComPtr<ID3D11SamplerState> sampler,textSampler;
    Snapshot page;
    Texture textSource;
    UINT64 textVersion=0;
    UINT letters=0,copies=0;
    TextRange ranges[maxText]{};
    Buffer textData,textRestore;
    Texture frozen;
    bool immutable=false;
    UINT64 sequence=0;
    ComPtr<ID3D11Device5> host;
    ComPtr<ID3DDeviceContextState> scratch;
    ComPtr<ID3D11ComputeShader> pack,packColour;
    ComPtr<ID3D11VertexShader> cover;
    ComPtr<ID3D11PixelShader> transfer;
    ComPtr<ID3D11RasterizerState> cut,replayClip;
    Buffer stream,restore[3],slice[32],dimensions;
    Bridge commands;
    Resource arguments;
    ms::View planInput;
    ComPtr<ID3D11UnorderedAccessView> planOutput;
    ComPtr<ID3D11ComputeShader> planner;
    ComPtr<ID3D12CommandSignature> indirect;
    ms::View raw,samples,returned;
    ms::Proof proof;
    Controls controls;
    ComPtr<ID3D11UnorderedAccessView> wordsOut,colourOut;
    Bridge constants,carrier;
    Resource native,tile;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> load,save;
    ComPtr<ID3D12DescriptorHeap> textures,targets;
    Link ready,done;
    ComPtr<ID3D11DeviceContext> owner;
    retire12::ReturnFence retirement;
    Flight frames[3];
    bool Complete() const noexcept {return !sequence || (done.fence && done.fence->GetCompletedValue()>=sequence);}
    ~State() noexcept {
        if(Complete())return;
        if(SUCCEEDED(device->GetDeviceRemovedReason()))done.fence->SetEventOnCompletion(sequence,nullptr);
    }
    bool Share(Bridge& b,UINT width,UINT height,DXGI_FORMAT format,UINT flags,BatchEvidence& e) noexcept {
        D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
        d.Format=format;d.BindFlags=flags;d.MiscFlags=post12::kSharedFlags;
        const auto hr=host->CreateTexture2D(&d,nullptr,&b.host);
        if(FAILED(hr))return Fail(e,"bridge image",hr);
        return (post12::AttachShared(b.host.Get()) && post12::BorrowShared(b.host.Get(),device.Get(),&b.gpu)) ||
               Fail(e,"bridge alias");
    }
    bool Host(BatchEvidence& e) noexcept {
        ms::Blob input,copy,vs,ps;
        if(!Compile(packParams,"cs_5_0",input,e) || !Compile(packSamples,"cs_5_0",copy,e) ||
           !Compile(ms::coverShader,"vs_5_0",vs,e) || !Compile(sparseReturn,"ps_5_0",ps,e))return false;
        const auto level=host->GetFeatureLevel();
        const UINT flags=(host->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED)?
            D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED:0;
        auto hr=host->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),nullptr,&scratch);
        if(FAILED(hr) || FAILED(hr=host->CreateComputeShader(input->GetBufferPointer(),input->GetBufferSize(),nullptr,&pack)) ||
           FAILED(hr=host->CreateComputeShader(copy->GetBufferPointer(),copy->GetBufferSize(),nullptr,&packColour)) ||
           FAILED(hr=host->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&cover)) ||
           FAILED(hr=host->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&transfer)))
            return Fail(e,"transport programs",hr);
        D3D11_RASTERIZER_DESC r{};r.FillMode=D3D11_FILL_SOLID;r.CullMode=D3D11_CULL_NONE;
        r.DepthClipEnable=r.MultisampleEnable=r.ScissorEnable=TRUE;
        auto replay=key.rs;replay.ScissorEnable=TRUE;
        if(FAILED(hr=host->CreateRasterizerState(&r,&cut)) || FAILED(hr=host->CreateRasterizerState(&replay,&replayClip)))
            return Fail(e,"transfer clipping",hr);
        D3D11_BUFFER_DESC b{};b.BindFlags=D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_SHADER_RESOURCE;
        b.ByteWidth=limit*pitch;b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};v.Format=DXGI_FORMAT_R32_TYPELESS;
        v.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;v.BufferEx.NumElements=limit*words;v.BufferEx.Flags=D3D11_BUFFEREX_SRV_FLAG_RAW;
        if(FAILED(hr=host->CreateBuffer(&b,nullptr,&stream)) ||
           FAILED(hr=host->CreateShaderResourceView(stream.Get(),&v,&raw)) ||
           FAILED(hr=host->CreateShaderResourceView(key.colour.Get(),nullptr,&samples)))
            return Fail(e,"recording buffer",hr);
        b={};b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        for(UINT i=0;i<3;++i) {
            b.ByteWidth=lengths[i];
            if(FAILED(hr=host->CreateBuffer(&b,nullptr,&restore[i])))return Fail(e,"restore constants",hr);
        }
        b.ByteWidth=16;b.Usage=D3D11_USAGE_IMMUTABLE;
        for(UINT i=0;i<tiles;++i) {
            const UINT data[]={i*band,key.width,(std::min)(band,key.height-i*band),0};
            D3D11_SUBRESOURCE_DATA init{data,0,0};
            if(FAILED(hr=host->CreateBuffer(&b,&init,&slice[i])))return Fail(e,"band constants",hr);
        }
        constexpr UINT share=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        if(!Share(constants,words,limit,DXGI_FORMAT_R32_UINT,share,e) ||
           !Share(carrier,key.width*2,rows,ms::carrier,share|D3D11_BIND_RENDER_TARGET,e))return false;
        if(FAILED(hr=host->CreateUnorderedAccessView(constants.host.Get(),nullptr,&wordsOut)) ||
           FAILED(hr=host->CreateUnorderedAccessView(carrier.host.Get(),nullptr,&colourOut)) ||
           FAILED(hr=host->CreateShaderResourceView(carrier.host.Get(),nullptr,&returned)))
            return Fail(e,"bridge views",hr);
        return true;
    }
    bool Native(BatchEvidence& e) noexcept {
        D3D12_DESCRIPTOR_HEAP_DESC h{};
        h.NumDescriptors=3+icons;h.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;h.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        auto hr=device->CreateDescriptorHeap(&h,IID_PPV_ARGS(&textures));
        h.NumDescriptors=2;h.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;h.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        if(FAILED(hr) || FAILED(hr=device->CreateDescriptorHeap(&h,IID_PPV_ARGS(&targets))))
            return Fail(e,"descriptor heap",hr);
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=limit*pitch;
        d.Height=d.SampleDesc.Count=1;d.DepthOrArraySize=d.MipLevels=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        hr=device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&native));
        if(FAILED(hr))return Fail(e,"native stream",hr);
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=key.width;d.Height=rows;d.Format=ms::colour;
        d.SampleDesc={8,UINT_MAX};d.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        hr=device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&tile));
        if(FAILED(hr))return Fail(e,"native 8x colour",hr);
        auto cpu=textures->GetCPUDescriptorHandleForHeapStart();
        device->CreateShaderResourceView(carrier.gpu.Get(),nullptr,cpu);
        cpu.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        device->CreateShaderResourceView(tile.Get(),nullptr,cpu);
        cpu=targets->GetCPUDescriptorHandleForHeapStart();
        device->CreateRenderTargetView(tile.Get(),nullptr,cpu);
        cpu.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        device->CreateRenderTargetView(carrier.gpu.Get(),nullptr,cpu);
        return true;
    }
    bool Pipeline(BatchEvidence& e) noexcept {
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(post12::Runtime12(),"D3D12SerializeRootSignature");
        if(!serialize)return Fail(e,"root signature entry");
        D3D12_ROOT_PARAMETER args[6]{};
        for(UINT i=0;i<3;++i) {
            args[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;args[i].Descriptor.ShaderRegister=i;
            args[i].ShaderVisibility=i<2?D3D12_SHADER_VISIBILITY_VERTEX:D3D12_SHADER_VISIBILITY_ALL;
        }
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0};
        args[3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;args[3].DescriptorTable={1,&range};
        args[3].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC signature{};
        args[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;args[4].Descriptor.ShaderRegister=1;
        args[4].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_DESCRIPTOR_RANGE sampleRange{D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,1,0,0,0};
        args[5].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        args[5].DescriptorTable={1,&sampleRange};args[5].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        signature.NumParameters=6;signature.pParameters=args;
        signature.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        ms::Blob rawRoot;
        auto hr=serialize(&signature,D3D_ROOT_SIGNATURE_VERSION_1,&rawRoot,nullptr);
        if(FAILED(hr) || FAILED(hr=device->CreateRootSignature(0,rawRoot->GetBufferPointer(),rawRoot->GetBufferSize(),
                                                              IID_PPV_ARGS(&root))))return Fail(e,"signature",hr);
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
        p.pRootSignature=root.Get();p.SampleMask=UINT_MAX;p.SampleDesc={8,UINT_MAX};
        p.NumRenderTargets=1;p.RTVFormats[0]=ms::colour;p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        const auto& r=key.rs;
        auto& raster=p.RasterizerState;
        raster.FillMode=D3D12_FILL_MODE(r.FillMode);raster.CullMode=D3D12_CULL_MODE(r.CullMode);
        raster.FrontCounterClockwise=r.FrontCounterClockwise;raster.DepthBias=r.DepthBias;
        raster.DepthBiasClamp=r.DepthBiasClamp;raster.SlopeScaledDepthBias=r.SlopeScaledDepthBias;
        raster.DepthClipEnable=r.DepthClipEnable;raster.MultisampleEnable=r.MultisampleEnable;
        raster.AntialiasedLineEnable=r.AntialiasedLineEnable;
        auto& ds=p.DepthStencilState;ds.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;
        ds.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        ds.BackFace=ds.FrontFace;
        const auto& b=key.mix.RenderTarget[0];
        auto& mix=p.BlendState.RenderTarget[0];
        mix.BlendEnable=TRUE;mix.RenderTargetWriteMask=b.RenderTargetWriteMask;mix.LogicOp=D3D12_LOGIC_OP_NOOP;
        mix.SrcBlend=D3D12_BLEND(b.SrcBlend);mix.DestBlend=D3D12_BLEND(b.DestBlend);mix.BlendOp=D3D12_BLEND_OP(b.BlendOp);
        mix.SrcBlendAlpha=D3D12_BLEND(b.SrcBlendAlpha);mix.DestBlendAlpha=D3D12_BLEND(b.DestBlendAlpha);
        mix.BlendOpAlpha=D3D12_BLEND_OP(b.BlendOpAlpha);
        basePipeline=p;
        ms::Blob vs,read,write;
        if(!Compile(ms::coverShader,"vs_5_0",vs,e) || !Compile(sparseImport,"ps_5_0",read,e) ||
           !Compile(sparseExport,"ps_5_0",write,e))return false;
        p.InputLayout={};p.VS={vs->GetBufferPointer(),vs->GetBufferSize()};
        raster={};raster.FillMode=D3D12_FILL_MODE_SOLID;raster.CullMode=D3D12_CULL_MODE_NONE;
        raster.DepthClipEnable=TRUE;raster.MultisampleEnable=TRUE;
        mix.BlendEnable=FALSE;mix.SrcBlend=mix.SrcBlendAlpha=D3D12_BLEND_ONE;
        mix.DestBlend=mix.DestBlendAlpha=D3D12_BLEND_ZERO;mix.BlendOp=mix.BlendOpAlpha=D3D12_BLEND_OP_ADD;
        p.PS={read->GetBufferPointer(),read->GetBufferSize()};
        if(FAILED(hr=device->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&load))))return Fail(e,"import program",hr);
        p.SampleDesc={1,0};p.RTVFormats[0]=ms::carrier;raster.MultisampleEnable=FALSE;
        p.PS={write->GetBufferPointer(),write->GetBufferSize()};
        hr=device->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&save));
        return SUCCEEDED(hr) || Fail(e,"export program",hr);
    }
    bool PrepareProgram(const Batch& current,Part type,BatchEvidence& e) noexcept {
        auto& x=programs[unsigned(type)];
        if(x.pso)return x.Same(current) || Fail(e,"program changed");
        D3D12_INPUT_ELEMENT_DESC ia[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,12,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"UV_MIN_MAX",0,DXGI_FORMAT_R16G16B16A16_SINT,0,20,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0}};
        auto p=basePipeline;
        const auto& b=current.mix.RenderTarget[0];
        auto& blend=p.BlendState.RenderTarget[0];
        blend.SrcBlendAlpha=D3D12_BLEND(b.SrcBlendAlpha);blend.DestBlendAlpha=D3D12_BLEND(b.DestBlendAlpha);
        blend.BlendOpAlpha=D3D12_BLEND_OP(b.BlendOpAlpha);
        p.InputLayout={ia,IsText(type)?3u:type==Part::Icon?2u:1u};
        p.VS={current.code.vs.data,current.code.vs.bytes};p.PS={current.code.ps.data,current.code.ps.bytes};
        if(type==Part::Line)p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
        const auto hr=device->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&x.pso));
        if(FAILED(hr))return Fail(e,"HUD program",hr);
        x.vs=current.vs;x.ps=current.ps;x.layout=current.layout;x.code=current.code;x.blend=current.blend;return true;
    }
    bool PrepareFilter(const Icon& input,bool text,BatchEvidence& e) noexcept {
        auto& selected=text?textSampler:sampler;
        if(!filters) {
            D3D12_DESCRIPTOR_HEAP_DESC h{};
            h.Type=D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;h.NumDescriptors=2;h.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            const auto hr=device->CreateDescriptorHeap(&h,IID_PPV_ARGS(&filters));
            if(FAILED(hr))return Fail(e,"HUD sampler",hr);
        }
        if(!selected) {
            D3D11_SAMPLER_DESC s{};input.filter->GetDesc(&s);
            D3D12_SAMPLER_DESC f{};
            f.Filter=D3D12_FILTER(s.Filter);f.AddressU=D3D12_TEXTURE_ADDRESS_MODE(s.AddressU);
            f.AddressV=D3D12_TEXTURE_ADDRESS_MODE(s.AddressV);f.AddressW=D3D12_TEXTURE_ADDRESS_MODE(s.AddressW);
            f.MipLODBias=s.MipLODBias;f.MaxAnisotropy=s.MaxAnisotropy;f.ComparisonFunc=D3D12_COMPARISON_FUNC(s.ComparisonFunc);
            std::memcpy(f.BorderColor,s.BorderColor,sizeof(s.BorderColor));f.MinLOD=s.MinLOD;f.MaxLOD=s.MaxLOD;
            auto slot=filters->GetCPUDescriptorHandleForHeapStart();
            if(text)slot.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
            device->CreateSampler(&f,slot);
            selected=input.filter;
        }
        return selected.Get()==input.filter.Get() || Fail(e,"sampler changed");
    }
    bool PrepareText(const Icon& input,UINT64 version,BatchEvidence& e) noexcept {
        if(!PrepareFilter(input,true,e))return false;
        if(used && (textSource.Get()!=input.source.Get() || textVersion!=version))
            return Fail(e,"font upload boundary",S_FALSE);
        D3D11_TEXTURE2D_DESC d{};input.source->GetDesc(&d);
        if(!page.view) {
            D3D11_BUFFER_DESC b{};b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;b.ByteWidth=48;
            Snapshot next;
            if(!Share(next.shared,d.Width,d.Height,DXGI_FORMAT_R8_UNORM,D3D11_BIND_SHADER_RESOURCE,e))return false;
            auto hr=host->CreateShaderResourceView(next.shared.host.Get(),nullptr,&next.view);
            if(FAILED(hr) || FAILED(hr=host->CreateBuffer(&b,nullptr,&textRestore)))
                return Fail(e,"font snapshot",hr);
            auto cpu=textures->GetCPUDescriptorHandleForHeapStart();
            cpu.ptr+=(icons+2)*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            device->CreateShaderResourceView(next.shared.gpu.Get(),nullptr,cpu);
            page=std::move(next);
        } else {
            D3D11_TEXTURE2D_DESC copy{};page.shared.host->GetDesc(&copy);
            if(copy.Width!=d.Width || copy.Height!=d.Height)return Fail(e,"font page size change");
        }
        return true;
    }
    bool PrepareIcon(const Icon& input,UINT index,BatchEvidence& e) noexcept {
        if(index>=icons)return Fail(e,"icon capacity",S_FALSE);
        if(!PrepareFilter(input,false,e))return false;
        if(!index) {
            immutable=input.immutable;
            frozen=immutable?input.source:Texture{};
        } else if(immutable && frozen.Get()!=input.source.Get())return Fail(e,"immutable image boundary",S_FALSE);
        if(immutable)index=0;
        auto& image=snapshots[index];
        if(!image.view) {
            Snapshot next;
            if(!Share(next.shared,edge,edge,DXGI_FORMAT_B8G8R8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,e))return false;
            const auto hr=host->CreateShaderResourceView(next.shared.host.Get(),nullptr,&next.view);
            if(FAILED(hr))return Fail(e,"snapshot view",hr);
            auto cpu=textures->GetCPUDescriptorHandleForHeapStart();
            cpu.ptr+=(index+2)*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            device->CreateShaderResourceView(next.shared.gpu.Get(),nullptr,cpu);
            image=std::move(next);
        }
        return true;
    }
#include "gpufx_ui12_hud_plan.inc"
    bool Init(ID3D11DeviceContext* context,const Batch& b,BatchEvidence& e) noexcept {
        owner=context;
        key=b;rows=(std::min)(band,key.height);tiles=(key.height+band-1)/band;
        ComPtr<ID3D11Device> base;key.dc->GetDevice(&base);
        ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> adapter;
        if(!base || FAILED(base.As(&host)) || FAILED(base.As(&dxgi)) ||
           FAILED(dxgi->GetAdapter(&adapter)))return Fail(e,"adapter");
        const UINT64 need=UINT64(key.width)*(key.height*42+rows*64)+(UINT64(160)<<20);
        MEMORYSTATUSEX memory{sizeof(MEMORYSTATUSEX)};
        if(GlobalMemoryStatusEx(&memory) && memory.ullAvailPageFile<need)return Fail(e,"commit budget",E_OUTOFMEMORY);
        ComPtr<IDXGIAdapter3> a;DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if(SUCCEEDED(adapter.As(&a)) &&
           SUCCEEDED(a->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info)) && info.Budget &&
           (info.CurrentUsage>=info.Budget || info.Budget-info.CurrentUsage<need))
            return Fail(e,"video budget",E_OUTOFMEMORY);
        auto hr=dx12::Hub::Acquire(base.Get(),device,queue);
        if(FAILED(hr))return Fail(e,"shared direct queue",hr);
        if(!ready.Create(device.Get(),host.Get()) || !done.Create(device.Get(),host.Get()))return Fail(e,"fences");
        return Host(e) && Native(e) && Pipeline(e) && Planner(e);
    }

    bool StartProof(BatchEvidence& e) noexcept {
        if(used || approved)return true;
        ms::Draw c;c.key.w=key.width;c.key.h=key.height;c.dc=key.dc;c.dest=key.colour;c.output=key.rtv;
        SampleEvidence result{};
        if(!proof.Init(host.Get(),c,result)){proof={};return Fail(e,result.failure,result.hr);}
        if(!controls.Init(host.Get(),key.width,key.height,e)){proof={};controls={};return false;}
        key.dc->CopyResource(proof.trial.Get(),key.colour.Get());
        return true;
    }
    void Capture(const Inputs& input,Part part,const Icon& icon,UINT vertices,UINT64 version) noexcept {
        retirement.touched=true;
        if(IsText(part)) {
            // Each page update brackets the native copy with a new epoch.
            // A preceding run owns its private version until it has drained.
            if(textSource.Get()!=icon.source.Get() || textVersion!=version) {
                key.dc->CopyResource(page.shared.host.Get(),icon.source.Get());
                textSource=icon.source;textVersion=version;++copies;
            }
            ranges[used]={textStart+letters*28,vertices,{}};
            letters+=vertices;
        }
        if(part==Part::Icon && (!immutable || !used))
            key.dc->CopyResource(snapshots[used/2].shared.host.Get(),icon.source.Get());
        for(UINT i=0;i<4;++i) {
            const UINT start=i==3?input.offset:0;
            const UINT size=i==3?Stride(part)*vertices:i==2 && IsText(part)?48u:lengths[i];
            const D3D11_BOX box{start,0,0,start+size,1,1};
            const UINT where=i==3 && IsText(part)?ranges[used].offset:used*pitch+offsets[i];
            key.dc->CopySubresourceRegion(stream.Get(),0,where,0,0,input.buffers[i].Get(),0,&box);
        }
        // On proof frames the real state, original vertex stream, and
        // original constant bindings produce the authoritative draw now.
        // Captured streams serve the private candidate only.
        if(!approved)key.dc->Draw(vertices,0);
        ++used;
    }
    void Replay(UINT y,BatchEvidence& e) noexcept {
        if(y>=key.height || !used)return;
        auto* dc=key.dc.Get();
        ms::Isolation scope(dc,scratch.Get());
        dc->OMSetRenderTargets(1,key.rtv.GetAddressOf(),key.dsv.Get());
        dc->OMSetBlendState(key.blend.Get(),key.factors,UINT_MAX);
        dc->OMSetDepthStencilState(key.test.Get(),key.ref);
        dc->RSSetState(y?replayClip.Get():key.raster.Get());
        auto clip=key.clip;
        clip.top=(std::max)(LONG(y),clip.top);clip.bottom=(std::max)(clip.top,clip.bottom);
        dc->RSSetViewports(1,&key.vp);dc->RSSetScissorRects(1,&clip);

        dc->VSSetConstantBuffers(0,1,restore[0].GetAddressOf());
        dc->VSSetConstantBuffers(1,1,restore[1].GetAddressOf());
        if(IsText(kind)) {
            dc->VSSetConstantBuffers(2,1,textRestore.GetAddressOf());
            dc->PSSetConstantBuffers(2,1,textRestore.GetAddressOf());
            dc->PSSetShaderResources(0,1,page.view.GetAddressOf());
            dc->PSSetSamplers(0,1,textSampler.GetAddressOf());
        } else dc->PSSetConstantBuffers(2,1,restore[2].GetAddressOf());
        for(UINT row=0;row<used;++row) {
            for(UINT i=0;i<3;++i) {
                const UINT start=row*pitch+offsets[i];
                const bool extra=i==2 && IsText(kind);
                const D3D11_BOX box{start,0,0,start+(extra?48u:lengths[i]),1,1};
                dc->CopySubresourceRegion(extra?textRestore.Get():restore[i].Get(),0,0,0,0,stream.Get(),0,&box);
            }
            const auto part=radar?Member(true,row):kind;
            const auto& x=programs[unsigned(part)];
            if(radar || !row) {
                dc->IASetPrimitiveTopology(Topology(part));dc->IASetInputLayout(x.layout.Get());
                dc->VSSetShader(x.vs.Get(),nullptr,0);dc->PSSetShader(x.ps.Get(),nullptr,0);
            }
            if(part==Part::Icon) {
                dc->PSSetShaderResources(0,1,snapshots[immutable?0:row/2].view.GetAddressOf());
                dc->PSSetSamplers(0,1,sampler.GetAddressOf());
            }
            const UINT stride=Stride(part),offset=IsText(part)?ranges[row].offset:row*pitch+offsets[3];
            dc->IASetVertexBuffers(0,1,stream.GetAddressOf(),&stride,&offset);
            dc->Draw(IsText(part)?ranges[row].count:Count(part),0);++e.reference;
        }
        e.replayed=true;
    }
    bool Record(Flight& f,BatchEvidence& e) noexcept {
        const UINT size=radar?used:1;
        if(f.recorded==size && f.kind==kind && (!radar || f.immutable==immutable))return true;
        constexpr auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        auto hr=f.allocator?f.allocator->Reset():device->CreateCommandAllocator(type,IID_PPV_ARGS(&f.allocator));
        if(FAILED(hr))return Fail(e,"allocator",hr);
        f.recorded=0;
        const auto idle=D3D12_RESOURCE_STATE_COMMON,read=D3D12_RESOURCE_STATE_COPY_SOURCE,
                   write=D3D12_RESOURCE_STATE_COPY_DEST,shader=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                   vertex=D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER,rt=D3D12_RESOURCE_STATE_RENDER_TARGET;
        auto a=targets->GetCPUDescriptorHandleForHeapStart(),b=a;
        b.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        auto loadView=textures->GetGPUDescriptorHandleForHeapStart(),saveView=loadView;
        saveView.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        for(UINT i=0;i<tiles;++i) {
            const UINT y=i*band,h=(std::min)(band,key.height-y);
            auto& entry=f.work[i];
            if(!entry)hr=device->CreateCommandList(0,type,f.allocator.Get(),load.Get(),IID_PPV_ARGS(&entry));
            else hr=entry->Reset(f.allocator.Get(),load.Get());
            if(FAILED(hr))return Fail(e,"command list",hr);
            auto* list=entry.Get();
            const auto move=[&](ID3D12Resource* r,D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after) noexcept {
                D3D12_RESOURCE_BARRIER barrier{};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                barrier.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};list->ResourceBarrier(1,&barrier);
            };
            if(!i) {
                move(constants.gpu.Get(),idle,read);move(native.Get(),idle,write);
                D3D12_TEXTURE_COPY_LOCATION src{},dst{};
                src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;src.pResource=constants.gpu.Get();
                dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.pResource=native.Get();
                dst.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,words,limit,1,pitch};
                list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);move(constants.gpu.Get(),read,idle);
                move(commands.gpu.Get(),idle,read);move(arguments.Get(),idle,write);
                src.pResource=commands.gpu.Get();dst.pResource=arguments.Get();
                dst.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,planWidth,1+tiles*planRows,1,planBytes};
                list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);move(commands.gpu.Get(),read,idle);
            }
            const auto execute=D3D12_RESOURCE_STATES(shader|D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
            move(arguments.Get(),i?idle:write,execute);
            move(native.Get(),i?idle:write,vertex);move(carrier.gpu.Get(),idle,shader);
            ID3D12DescriptorHeap* heaps[]={textures.Get(),filters.Get()};
            list->SetGraphicsRootSignature(root.Get());list->SetDescriptorHeaps(radar || IsText(kind)?2u:1u,heaps);
            if(radar || IsText(kind)) {
                auto filter=filters->GetGPUDescriptorHandleForHeapStart();
                if(IsText(kind))filter.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
                list->SetGraphicsRootDescriptorTable(5,filter);
            }
            const UINT64 section=UINT64(1+i*planRows)*planBytes;
            list->SetGraphicsRootShaderResourceView(4,arguments->GetGPUVirtualAddress()+section);
            list->SetGraphicsRootDescriptorTable(3,loadView);
            D3D12_VIEWPORT viewport{0,0,float(key.width),float(h),0,1};
            D3D12_RECT clip{0,0,LONG(key.width),LONG(h)};
            list->RSSetViewports(1,&viewport);list->RSSetScissorRects(1,&clip);
            list->OMSetRenderTargets(1,&a,FALSE,nullptr);
            list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);list->DrawInstanced(3,1,0,0);
            const auto& v=key.vp;
            viewport={v.TopLeftX,v.TopLeftY-float(y),v.Width,v.Height,v.MinDepth,v.MaxDepth};
            clip=key.clip;
            clip.top=(std::clamp)(clip.top-LONG(y),0L,LONG(h));
            clip.bottom=(std::clamp)(clip.bottom-LONG(y),0L,LONG(h));
            list->RSSetViewports(1,&viewport);list->RSSetScissorRects(1,&clip);
            list->OMSetBlendFactor(key.factors);
            const UINT64 first=section+maskRows*planBytes;
            if(!radar) {
                list->SetPipelineState(programs[unsigned(kind)].pso.Get());
                list->IASetPrimitiveTopology(Topology(kind));
                if(IsText(kind)) {
                    auto glyph=loadView;
                    glyph.ptr+=UINT64(icons+2)*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                    list->SetGraphicsRootDescriptorTable(3,glyph);
                }
                list->ExecuteIndirect(indirect.Get(),limit,arguments.Get(),first,arguments.Get(),UINT64(i)*16);
            } else {
                // Alternating pipeline state cannot live inside the indirect
                // signature. Preserve transparent order exactly. The GPU uses
                // this slot's instance count (0 or 1) as the command count.
                const auto step=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                for(UINT row=0;row<used;++row) {
                    const auto part=Member(true,row);
                    list->SetPipelineState(programs[unsigned(part)].pso.Get());
                    list->IASetPrimitiveTopology(Topology(part));
                    if(part==Part::Icon) {
                        auto view=loadView;
                        view.ptr+=UINT64((immutable?0:row/2)+2)*step;
                        list->SetGraphicsRootDescriptorTable(3,view);
                    }
                    const auto record=first+UINT64(row)*commandWords*4;
                    list->ExecuteIndirect(indirect.Get(),1,arguments.Get(),record,arguments.Get(),record+11*4);
                }
            }
            move(tile.Get(),rt,shader);move(carrier.gpu.Get(),shader,rt);
            list->SetPipelineState(save.Get());list->SetGraphicsRootDescriptorTable(3,saveView);
            list->OMSetRenderTargets(1,&b,FALSE,nullptr);
            viewport={0,0,float(key.width*2),float(h),0,1};clip={0,0,LONG(key.width*2),LONG(h)};
            list->RSSetViewports(1,&viewport);list->RSSetScissorRects(1,&clip);
            list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);list->DrawInstanced(3,1,0,0);
            move(tile.Get(),shader,rt);move(carrier.gpu.Get(),rt,idle);move(native.Get(),vertex,idle);
            move(arguments.Get(),execute,idle);
            if(FAILED(hr=entry->Close()))return Fail(e,"close",hr);
        }
        f.recorded=size;f.kind=kind;f.immutable=immutable;return true;
    }
    bool Transfer(Flight& f,ID3D11RenderTargetView* target,BatchEvidence& e,bool track) noexcept {
        auto* dc=key.dc.Get();ms::Isolation scope(dc,scratch.Get());
        dc->CSSetShader(pack.Get(),nullptr,0);dc->CSSetShaderResources(0,1,raw.GetAddressOf());
        dc->CSSetUnorderedAccessViews(0,1,wordsOut.GetAddressOf(),nullptr);
        // Font triangles follow the constant records in the variable-length
        // arena. Passing only the label count here would omit every vertex.
        const UINT activeRows=IsText(kind)?(textStart+letters*28+pitch-1)/pitch:used;
        dc->Dispatch(words/64,activeRows,1);++e.bridge11;
        dc->ClearState();Build(f,e,track);
        for(UINT i=0;i<tiles;++i) {
            if(!key.permit.Current())return Fail(e,"revoked",E_ABORT);
            dc->CSSetShader(packColour.Get(),nullptr,0);
            dc->CSSetConstantBuffers(0,1,slice[i].GetAddressOf());
            dc->CSSetShaderResources(0,1,e.proof?proof.inputs[1].GetAddressOf():samples.GetAddressOf());
            dc->CSSetShaderResources(1,1,planInput.GetAddressOf());
            dc->CSSetUnorderedAccessViews(0,1,colourOut.GetAddressOf(),nullptr);
            const UINT y=i*band,h=(std::min)(band,key.height-y);
            dc->Dispatch((key.width+7)/8,(h+7)/8,1);++e.bridge11;
            dc->ClearState();
            const auto next=sequence+1;
            auto hr=dc->Signal(ready.alias.Get(),next);
            if(FAILED(hr))return Fail(e,"11 signal",hr);
            dc->Flush();if(FAILED(hr=queue->Wait(ready.fence.Get(),next)))return Fail(e,"12 wait",hr);
            ID3D12CommandList* item=f.work[i].Get();queue->ExecuteCommandLists(1,&item);
            retirement.unconfirmed=true;++e.lists;e.indirect+=radar?used:1;e.bridge12+=2;
            if(FAILED(hr=queue->Signal(done.fence.Get(),next))) {
                ready.DrainAfterSignalError(device.Get(),queue.Get(),next);
                retirement.unconfirmed=ready.fence->GetCompletedValue()<next+1;
                return Fail(e,"12 signal",hr);
            }
            sequence=f.sequence=next;retirement.unconfirmed=false;
            if(FAILED(hr=done.Wait(device.Get(),dc,next)))return Fail(e,"11 wait",hr);
            if(!key.permit.Current())return Fail(e,"revoked",E_ABORT);
            const D3D11_VIEWPORT vp{0,0,float(key.width),float(key.height),0,1};
            const D3D11_RECT rect{0,LONG(y),LONG(key.width),LONG(y+h)};
            dc->RSSetViewports(1,&vp);dc->RSSetScissorRects(1,&rect);dc->RSSetState(cut.Get());
            dc->OMSetRenderTargets(1,&target,key.dsv.Get());dc->OMSetDepthStencilState(key.test.Get(),key.ref);
            dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            dc->VSSetShader(cover.Get(),nullptr,0);dc->PSSetShader(transfer.Get(),nullptr,0);
            dc->PSSetShaderResources(0,1,returned.GetAddressOf());
            dc->PSSetShaderResources(1,1,planInput.GetAddressOf());
            dc->Draw(3,0);++e.returned;dc->ClearState();
        }
        return true;
    }
    void Flush(bool publish,BatchEvidence& e,bool audit) noexcept {
        const auto run=[&]() noexcept -> bool {
            e.family=Family(kind);e.letters=letters;e.copies=copies;
            e.radar=radar;e.captured=used;e.width=key.width;e.height=key.height;e.readOnlyStencil=key.stencil;e.tiles=tiles;
            e.approved=approved;
            if(!approved)e.reference=used;
            if(blocked || !key.permit.Current())return Fail(e,"retired",E_ABORT);
            if(approved && !publish)return Fail(e,"reference mode",S_FALSE);
            if((used<2 && !IsText(kind)) || (radar && used%2))return Fail(e,"incomplete group",S_FALSE);
            const auto complete=done.fence->GetCompletedValue();
            if(complete==UINT64_MAX)return Fail(e,"device removed",DXGI_ERROR_DEVICE_REMOVED);
            Flight* f=nullptr;
            if(audit)for(auto& frame:frames)if(frame.sequence<=complete && frame.report)
                if(!Counts(frame,e,false))return false;
            for(auto& frame:frames)if(frame.sequence<=complete) {
                if(!f)f=&frame;
                if(frame.recorded==(radar?used:1u) && frame.kind==kind &&
                   (!radar || frame.immutable==immutable)){f=&frame;break;}
            }
            if(!f)return Fail(e,"in flight",DXGI_ERROR_WAS_STILL_DRAWING);
            e.proof=!approved;
            if(!Record(*f,e) || ((e.proof || audit) && !Counter(*f,e)))return false;
            ms::Draw c;
            if(e.proof) {
                c.key.w=e.width;c.key.h=e.height;c.dc=key.dc;c.dest=key.colour;c.output=key.rtv;
                // Actual stock output vs the untouched initial image.
                controls.Compare(c,proof,scratch.Get(),0,e);
            }
            if(!Transfer(*f,e.proof?proof.output.Get():key.rtv.Get(),e,e.proof || audit)) {
                f->report=0;return false;
            }
            if(!e.proof){e.published=true;return true;}
            controls.Compare(c,proof,scratch.Get(),1,e);
            if(!Counts(*f,e,true) || !controls.Read(key.dc.Get(),e))return false;
            if(e.changed && e.affected)e.approved=certified[Family(kind)]=approved=true;
            return true;
        };
        if(!run()) {
            if(e.hr!=S_FALSE && e.hr!=DXGI_ERROR_WAS_STILL_DRAWING)blocked=true;
            // Bands already committed are final. Never blend their pixels
            // again. Pending bands are wholly untouched and must use stock.
            if(!e.reference)Replay(e.returned*band,e);
        }
        if(proof.trial){proof={};controls={};}
        frozen.Reset();used=letters=copies=0;
    }
};
Collector::Collector() noexcept=default;
Collector::~Collector() noexcept {
    if(Pending() && state_->approved){BatchEvidence ignored{};state_->Replay(0,ignored);}
}
UINT Collector::Pending() const noexcept {return state_?state_->used:0;}
bool Collector::CanRetire(ID3D11DeviceContext* context) const noexcept {
    if(!context || context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || Pending())return false;
    return !state_ || (context==state_->owner.Get() && state_->Complete());
}
bool Collector::TryRetire(ID3D11DeviceContext* context) noexcept {
    if(!CanRetire(context))return false;
    if(!state_)return true;
    auto& s=*state_;s.blocked=true;
    return s.retirement.Poll(context,s.owner.Get(),s.key.dc.Get(),s.ready.fence.Get(),s.ready.alias.Get(),
                             s.done.fence.Get(),s.sequence);
}
bool Collector::Reset() noexcept {
    if(!state_)return true;
    if(Pending())return false;
    state_->blocked=true;
    // D3D12 only knows the private band and transport images. Release
    // swap-chain and D24 references even if that list is still draining.
    state_->samples.Reset();state_->key.colour.Reset();state_->key.rtv.Reset();state_->key.dsv.Reset();
    if(!state_->Complete())return false;
    state_.reset();return true;
}
bool Collector::Capture(ID3D11DeviceContext* dc,const Pair& code,Permit permit,BatchEvidence& e,Part part,
                        UINT textVertices,UINT64 atlasVersion) noexcept {
    e={};e.pending=Pending();
    const bool radar=IsRadar(part),text=IsText(part);
    const auto mode=radar?Part::Icon:part;
    if((e.pending && state_->kind!=mode) || (radar && part!=Member(true,e.pending)))
        return Fail(e,"order boundary",S_FALSE);
    if(text && (!textVertices || textVertices%6 || textVertices>textLimit || !atlasVersion ||
                (atlasVersion&1)))return Fail(e,"font stream");
    if(!text && (textVertices || atlasVersion))return Fail(e,"unexpected range");
    if(e.pending>=limit || (text && (e.pending>=maxText ||
       textVertices>textLimit-(state_?state_->letters:0))))return Fail(e,"capacity",S_FALSE);
    if(!code.vs.data || !code.ps.data || !code.vs.bytes || !code.ps.bytes)return Fail(e,"shader pair");
    Batch current;
    if(!current.Read(dc,code,permit,e,part))return false;
    const UINT vertices=text?textVertices:Count(part);
    Inputs input;
    if(!input.Get(current.dc.Get(),e,part,vertices))return false;
    Icon icon;
    if((part==Part::Icon || text) && !icon.Read(current.dc.Get(),e,text))return false;
    if(state_ && (state_->blocked || !state_->key.Same(current))) {
        if(e.pending)return Fail(e,"boundary",S_FALSE);
        if(!Reset())return Fail(e,"retiring",DXGI_ERROR_WAS_STILL_DRAWING);
    }
    if(!state_) {
        state_.reset(new(std::nothrow) State);
        if(!state_)return Fail(e,"allocation",E_OUTOFMEMORY);
        if(!state_->Init(dc,current,e)){e.failedInit=true;state_.reset();return false;}
    }
    if(!e.pending) {
        state_->kind=mode;state_->radar=radar;state_->approved=state_->certified[Family(part)];
        state_->key.blend=current.blend;state_->key.ref=current.ref;
    } else if(state_->key.blend.Get()!=current.blend.Get())return Fail(e,"blend boundary",S_FALSE);
    if(!state_->PrepareProgram(current,part,e) ||
       (part==Part::Icon && !state_->PrepareIcon(icon,e.pending/2,e)) ||
       (text && !state_->PrepareText(icon,atlasVersion,e)))return false;
    if(!state_->StartProof(e)){e.failedInit=true;return false;}
    state_->Capture(input,part,icon,vertices,atlasVersion);e.pending=state_->used;
    return true;
}
void Collector::Flush(bool publish,BatchEvidence& e,bool audit) noexcept {
    e={};if(Pending())state_->Flush(publish,e,audit);
}
} // namespace crew::ui12::hud
