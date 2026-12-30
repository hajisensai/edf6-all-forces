// Included after gpufx_ui12_ms.inc. Ribbon and billboard draws use HDR
// blending with the game's depth test. Only a private read-only DSV copy
// enters D3D12. Reject any operation that could write depth or stencil.
#include "gpufx_ui12_trails.h"

namespace crew::ui12 {
bool Trail::Valid() const noexcept {
    if(!vertices || count<3 || (stride!=52 && stride!=40) || count>4096 || elements>8192 ||
       (Particle() && !Indexed()) || (!Indexed() && elements) ||
       (Lit() && (Particle() || !Indexed() || (count&3u) || elements!=count/4*6-2 ||
                  (lighting!=TrailLighting::Pixel && lighting!=TrailLighting::Vertex))))return false;
    if(Indexed()) {
        if(elements<3)return false;
        for(UINT i=0;i<elements;++i)if(indices[i]!=0xffffu && indices[i]>=count)return false;
    }
    return true;
}
namespace trails {
using Blob=ComPtr<ID3DBlob>;
using Srv=ComPtr<ID3D11ShaderResourceView>;
constexpr UINT variants=materialSlots,sources=16,flights=32;
constexpr UINT capacity=UploadPage::capacity;
bool Fail(TrailEvidence& e,const char* reason,HRESULT hr=E_INVALIDARG) noexcept {
    e.failure=reason;e.hr=hr;return false;
}
bool Compile(const char* src,Blob& out,TrailEvidence& e) noexcept {
    SampleEvidence status;
    return ms::Compile(src,"cs_5_0",out,status) || Fail(e,"compute program",status.hr);
}
// The 11 and 12 software BC samplers can disagree on trilinear
// interpolation. Preserve each decoded UNORM8 component in every level,
// without filtering or rebuilding mips. The original shader and sampler
// still perform all filtering in 12, checked against the original HDR footprint.
constexpr char unpack[]=R"(
Texture2D<float4> source:register(t0);
RWTexture2D<float4> target[8]:register(u0);
[numthreads(8,8,1)] void main(uint2 p:SV_DispatchThreadID) {
 uint w,h,sw,sh,count;target[0].GetDimensions(w,h);source.GetDimensions(0,sw,sh,count);
 uint first=firstbithigh(max(sw,sh))-firstbithigh(max(w,h));
 [unroll]for(uint i=0;i<8;++i) {
  uint2 size=max(uint2(w,h)>>i,1u);
  if(first+i<count && all(p<size))target[i][p]=source.Load(int3(p,first+i));
 }
})";
struct Source {
    UINT w=0,h=0,mips=0;
    DXGI_FORMAT format{};
    bool operator==(const Source& b) const noexcept {return w==b.w && h==b.h && mips==b.mips && format==b.format;}
    UINT Cols(UINT level) const noexcept {return (std::max)(1u,((w>>level)+3u)/4u);}
    UINT Rows(UINT level) const noexcept {return (std::max)(1u,((h>>level)+3u)/4u);}
    UINT AtlasHeight() const noexcept {
        UINT rows=0;
        for(UINT i=0;i<mips;++i)rows+=Rows(i);
        return rows;
    }
    DXGI_FORMAT BlockFormat() const noexcept {
        // D3D11 block reinterpretation permits RGBA16 for BC1, not RG32.
        return format==DXGI_FORMAT_BC1_UNORM?DXGI_FORMAT_R16G16B16A16_UINT:DXGI_FORMAT_R32G32B32A32_UINT;
    }
    bool Compressed() const noexcept {
        return format==DXGI_FORMAT_BC1_UNORM || format==DXGI_FORMAT_BC3_UNORM || format==DXGI_FORMAT_BC7_UNORM;
    }
    bool Format(DXGI_FORMAT resource) const noexcept {
        switch(format) {
        case DXGI_FORMAT_B8G8R8A8_UNORM:return resource==format || resource==DXGI_FORMAT_B8G8R8A8_TYPELESS;
        case DXGI_FORMAT_B8G8R8X8_UNORM:return resource==format || resource==DXGI_FORMAT_B8G8R8X8_TYPELESS;
        case DXGI_FORMAT_BC1_UNORM:return resource==format || resource==DXGI_FORMAT_BC1_TYPELESS;
        case DXGI_FORMAT_BC3_UNORM:return resource==format || resource==DXGI_FORMAT_BC3_TYPELESS;
        case DXGI_FORMAT_BC7_UNORM:return resource==format || resource==DXGI_FORMAT_BC7_TYPELESS;
        default:return false;
        }
    }
};
struct Material {
    Source source{};
    D3D11_RENDER_TARGET_BLEND_DESC blend{};
    D3D11_RASTERIZER_DESC raster{};
    D3D11_SAMPLER_DESC sampler{};
    D3D11_COMPARISON_FUNC depth{};
    UINT indexed=0,particle=0,direct=0;
    TrailLighting lighting=TrailLighting::None;
    Inputs::Streams streams{};
};
struct Draw {
    Material material{};
    Texture source,dest,z,shadow;
    bool immutable=false;
    Permit permit{};
    Resource direct,borrowedShadow;
    lighting12::ShadowRequest request{};
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11DeviceContext4> dc;
    Inputs input;
    ComPtr<ID3D11Buffer> cb[6],lights[4];
    D3D11_VIEWPORT vp{};
    D3D11_RECT clip{};
    float factors[4]{};
    bool LightInputs(const Trail& t,TrailEvidence& e) noexcept {
        auto& streams=material.streams;
        const bool vertex=t.lighting==TrailLighting::Vertex;
        for(UINT i=0;i<5;++i) {
            Srv srv;
            if(vertex)dc->VSGetShaderResources(i,1,&srv);
            else dc->PSGetShaderResources(i+1,1,&srv);
            // Preserve genuinely unbound lights as null SRVs, not stale
            // views from the preceding emitter or a fabricated dummy.
            if(!srv)continue;
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};srv->GetDesc(&view);
            ComPtr<ID3D11Resource> raw;srv->GetResource(&raw);
            if(!raw)return Fail(e,"light resource");
            if(!i) {
                if(view.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2DARRAY ||
                   (view.Format!=DXGI_FORMAT_R32_FLOAT && view.Format!=DXGI_FORMAT_R16_UNORM) ||
                   FAILED(raw.As(&shadow)))return Fail(e,"shadow view");
                const auto& a=view.Texture2DArray;
                D3D11_TEXTURE2D_DESC d{};shadow->GetDesc(&d);
                if(!d.Width || !d.Height || d.ArraySize>2048 || d.MipLevels!=1 ||
                   d.SampleDesc.Count!=1 || d.SampleDesc.Quality || d.Usage!=D3D11_USAGE_DEFAULT ||
                   a.MostDetailedMip || (a.MipLevels!=1 && a.MipLevels!=UINT_MAX) ||
                   a.FirstArraySlice>=d.ArraySize || !a.ArraySize || a.ArraySize>d.ArraySize-a.FirstArraySlice)
                    return Fail(e,"shadow shape");
                streams.shadowWidth=d.Width;streams.shadowHeight=d.Height;
                streams.layers=a.ArraySize;streams.first=a.FirstArraySlice;streams.format=view.Format;
            } else {
                const bool extended=view.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX;
                auto& buffer=lights[i-1];
                if(view.Format!=DXGI_FORMAT_UNKNOWN ||
                   (extended ? view.BufferEx.Flags!=0 : view.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER) ||
                   FAILED(raw.As(&buffer)))return Fail(e,"cluster view");
                D3D11_BUFFER_DESC b{};buffer->GetDesc(&b);
                const UINT first=extended?view.BufferEx.FirstElement:view.Buffer.FirstElement;
                const UINT n=extended?view.BufferEx.NumElements:view.Buffer.NumElements;
                if(!(b.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) ||
                   !input.Structured(i-1,b.ByteWidth,first,n,b.StructureByteStride))
                    return Fail(e,"cluster range");
                streams.count[i-1]=n;
            }
            e.lightMask|=1u<<i;
        }
        return true;
    }
    bool Streams(const Trail& t,TrailEvidence& e,bool beforeUpload) noexcept {
        ComPtr<ID3D11Buffer> vb;
        D3D11_PRIMITIVE_TOPOLOGY topology{};
        UINT stride=0,start=0;
        dc->IAGetInputLayout(&layout);
        dc->IAGetPrimitiveTopology(&topology);
        if(!layout || topology!=D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP)return Fail(e,"strip topology");
        D3D11_BUFFER_DESC b{};
        if(!beforeUpload) {
            dc->IAGetVertexBuffers(0,1,&vb,&stride,&start);
            if(!vb || stride!=t.stride)return Fail(e,"strip layout");
            vb->GetDesc(&b);
            if(b.ByteWidth<stride*t.count || start>b.ByteWidth-stride*t.count)return Fail(e,"strip range");
        }
        if(!beforeUpload && t.Indexed()) {
            ComPtr<ID3D11Buffer> ib;DXGI_FORMAT f{};
            dc->IAGetIndexBuffer(&ib,&f,&start);
            if(!ib || f!=DXGI_FORMAT_R16_UINT)return Fail(e,"index format");
            ib->GetDesc(&b);
            if(b.ByteWidth<2*t.elements || start>b.ByteWidth-2*t.elements)return Fail(e,"index range");
        }
        material.indexed=t.Indexed();material.particle=t.Particle();
        ComPtr<ID3D11GeometryShader> gs;
        ComPtr<ID3D11HullShader> hs;
        ComPtr<ID3D11DomainShader> ds;
        ComPtr<ID3D11Predicate> pred;
        BOOL value=FALSE;
        dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
        dc->GSGetShader(&gs,nullptr,nullptr);dc->HSGetShader(&hs,nullptr,nullptr);
        dc->DSGetShader(&ds,nullptr,nullptr);dc->GetPredication(&pred,&value);
        if(!vs || !ps || pred || gs || hs || ds)return Fail(e,"predicate or program");
        material.lighting=t.lighting;
        const bool pixel=t.lighting==TrailLighting::Pixel;
        const bool vertex=t.lighting==TrailLighting::Vertex;
        const UINT sizes[]={608,64,vertex?96u:t.Particle() || pixel?32u:16u,vertex?96u:32u,608,400};
        constexpr UINT reg[]={0,1,2,2,0,3};
        for(UINT i=0;i<(t.Lit()?6u:4u);++i) {
            if((i==3 && !t.Particle() && !t.Lit()) || (i==4 && !pixel))continue;
            UINT first=0,length=0;
            if(i==2 || i==4 || (i==5 && pixel))dc->PSGetConstantBuffers1(reg[i],1,&cb[i],&first,&length);
            else dc->VSGetConstantBuffers1(reg[i],1,&cb[i],&first,&length);
            if(!cb[i])return Fail(e,"constant binding");
            cb[i]->GetDesc(&b);
            if(!(b.BindFlags&D3D11_BIND_CONSTANT_BUFFER) ||
               (!t.Lit() && b.ByteWidth!=sizes[i]) ||
               !input.Constant(i,b.ByteWidth,first,length,sizes[i]/16))return Fail(e,"constant extent");
        }
        return !t.Lit() || LightInputs(t,e);
    }
    bool SourceView(TrailEvidence& e) noexcept {
        ComPtr<ID3D11SamplerState> sampler;
        Srv view;
        dc->PSGetShaderResources(0,1,&view);
        dc->PSGetSamplers(0,1,&sampler);
        if(!view || !sampler)return Fail(e,"texture input");
        sampler->GetDesc(&material.sampler);
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};view->GetDesc(&v);
        ComPtr<ID3D11Resource> r;view->GetResource(&r);
        if(!r || FAILED(r.As(&source)))return Fail(e,"texture type");
        D3D11_TEXTURE2D_DESC d{};source->GetDesc(&d);
        material.source={d.Width,d.Height,d.MipLevels,v.Format};
        immutable=d.Usage==D3D11_USAGE_IMMUTABLE;
        e.texture=v.Format;e.mips=d.MipLevels;
        if(!material.source.Format(d.Format) || (material.source.Compressed() && (d.Width%4 || d.Height%4)) ||
           !d.Width || d.Width>1024 || !d.Height || d.Height>4096 || !d.MipLevels || d.MipLevels>13 ||
           d.ArraySize!=1 || d.SampleDesc.Count!=1 || d.SampleDesc.Quality ||
           d.MiscFlags || (d.Usage!=D3D11_USAGE_IMMUTABLE && d.Usage!=D3D11_USAGE_DEFAULT) ||
           v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || v.Texture2D.MostDetailedMip ||
           (v.Texture2D.MipLevels!=UINT_MAX && v.Texture2D.MipLevels!=d.MipLevels))return Fail(e,"texture format or mips");
        return true;
    }
    bool Targets(TrailEvidence& e) noexcept {
        ComPtr<ID3D11DepthStencilView> depth;
        ID3D11RenderTargetView* views[8]{};
        dc->OMGetRenderTargets(8,views,&depth);
        ComPtr<ID3D11RenderTargetView> rt;rt.Attach(views[0]);
        bool extra=false;
        for(UINT i=1;i<8;++i)if(views[i]){extra=true;views[i]->Release();}
        if(extra || !rt || !depth)return Fail(e,"attachments");
        ID3D11UnorderedAccessView* u[D3D11_1_UAV_SLOT_COUNT]{};
        ComPtr<ID3D11Device> d;dc->GetDevice(&d);
        const UINT slots=d->GetFeatureLevel()>=D3D_FEATURE_LEVEL_11_1 ?
            D3D11_1_UAV_SLOT_COUNT : D3D11_PS_CS_UAV_REGISTER_COUNT;
        dc->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,slots,u);
        for(auto* item:u)if(item){extra=true;item->Release();}
        if(extra)return Fail(e,"output UAV");
        D3D11_RENDER_TARGET_VIEW_DESC rtv{};rt->GetDesc(&rtv);
        D3D11_TEXTURE2D_DESC shape{};
        if(rtv.ViewDimension!=D3D11_RTV_DIMENSION_TEXTURE2D || rtv.Format!=ms::hdr ||
           !TextureOf(rt.Get(),dest,shape) || !Compatible(shape.Format,ms::hdr))return Fail(e,"HDR target");
        e.width=shape.Width;e.height=shape.Height;
        D3D11_DEPTH_STENCIL_VIEW_DESC ds{};depth->GetDesc(&ds);
        if(ds.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D || ds.Format!=DXGI_FORMAT_D32_FLOAT ||
           !TextureOf(depth.Get(),z,shape) || !Compatible(shape.Format,ds.Format) ||
           shape.Width!=e.width || shape.Height!=e.height)return Fail(e,"depth format");
        ComPtr<ID3D11DepthStencilState> test;UINT ref=0;
        dc->OMGetDepthStencilState(&test,&ref);
        if(!test)return Fail(e,"default depth writes");
        D3D11_DEPTH_STENCIL_DESC depthState{};test->GetDesc(&depthState);
        if(depthState.StencilEnable || (depthState.DepthEnable && depthState.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ZERO))
            return Fail(e,"stencil or depth writes");
        if(depthState.DepthEnable)material.depth=depthState.DepthFunc;
        e.depth=material.depth;
        UINT mask=0;ComPtr<ID3D11BlendState> mix;
        dc->OMGetBlendState(&mix,factors,&mask);
        if(!mix || mask!=UINT_MAX)return Fail(e,"sample mask");
        D3D11_BLEND_DESC bd{};mix->GetDesc(&bd);
        const auto& b=bd.RenderTarget[0];e.src=b.SrcBlend;e.dst=b.DestBlend;
        if(bd.AlphaToCoverageEnable || !b.BlendEnable || b.RenderTargetWriteMask!=15 ||
           !((b.SrcBlend==D3D11_BLEND_ONE && b.DestBlend==D3D11_BLEND_ONE) ||
             (b.SrcBlend==D3D11_BLEND_SRC_ALPHA && b.DestBlend==D3D11_BLEND_INV_SRC_ALPHA)))
            return Fail(e,"unsupported blend");
        ComPtr<ID3D11BlendState1> blend1;
        if(SUCCEEDED(mix.As(&blend1))) {
            D3D11_BLEND_DESC1 desc{};blend1->GetDesc1(&desc);
            if(desc.RenderTarget[0].LogicOpEnable)return Fail(e,"logic operation");
        }
        material.blend=b;
        return true;
    }
    bool Capture(ID3D11DeviceContext* c,const Trail& t,TrailEvidence& e,bool beforeUpload) noexcept {
        if(!c || c->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || FAILED(c->QueryInterface(IID_PPV_ARGS(&dc))))
            return Fail(e,"immediate");
        if(!Streams(t,e,beforeUpload) || !Targets(e) || !SourceView(e))return false;
        ComPtr<ID3D11RasterizerState> rs;
        dc->RSGetState(&rs);
        auto& raster=material.raster;
        if(rs) {
            rs->GetDesc(&raster);
            ComPtr<ID3D11RasterizerState1> a;
            ComPtr<ID3D11RasterizerState2> b;
            if(SUCCEEDED(rs.As(&a))) {
                D3D11_RASTERIZER_DESC1 desc{};a->GetDesc1(&desc);
                if(desc.ForcedSampleCount)return Fail(e,"forced samples");
            }
            if(SUCCEEDED(rs.As(&b))) {
                D3D11_RASTERIZER_DESC2 desc{};b->GetDesc2(&desc);
                if(desc.ConservativeRaster!=D3D11_CONSERVATIVE_RASTERIZATION_MODE_OFF)return Fail(e,"conservative");
            }
        } else {
            raster.FillMode=D3D11_FILL_SOLID;raster.CullMode=D3D11_CULL_BACK;raster.DepthClipEnable=TRUE;
        }
        UINT n=0;dc->RSGetViewports(&n,nullptr);
        if(n!=1 || raster.FillMode!=D3D11_FILL_SOLID)return Fail(e,"viewport");
        dc->RSGetViewports(&n,&vp);
        if(!(vp.Width>0 && vp.Height>0))return Fail(e,"empty viewport");
        clip={0,0,LONG(e.width),LONG(e.height)};
        if(raster.ScissorEnable) {
            dc->RSGetScissorRects(&n,nullptr);
            if(n!=1)return Fail(e,"scissor");
            dc->RSGetScissorRects(&n,&clip);
        }
        return true;
    }
    void Original(const Trail& t) const noexcept {
        if(t.Indexed())dc->DrawIndexed(t.elements,0,0);else dc->Draw(t.count,0);
    }
};

#include "gpufx_ui12_trails_atlas.inc"
struct Input {
    Source key{};
    Bridge copy;
    Resource expanded,compressed,linear;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprints[13]{};
    Texture immutableSource;
    ComPtr<ID3D12DescriptorHeap> decode;
    UINT pitch=0;
    ID3D12Resource* Sample() const noexcept {return expanded?expanded.Get():copy.gpu.Get();}
};
struct Program {
    Material key{};
    Pair code{};
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D12PipelineState> pipeline;
    ComPtr<ID3D12DescriptorHeap> filters;
    ComPtr<ID3D12DescriptorHeap> descriptors;
    Resource borrowedShadow;
    UINT source=0,attempts=0,skip=0;
    bool approved=false,failed=false;
    bool Same(const Draw& c,const Pair& p) const noexcept {
        return c.borrowedShadow.Get()==borrowedShadow.Get() &&
               c.vs.Get()==vs.Get() && c.ps.Get()==ps.Get() && c.layout.Get()==layout.Get() &&
               code.vs.data==p.vs.data && code.ps.data==p.ps.data && code.vs.bytes==p.vs.bytes &&
               code.ps.bytes==p.ps.bytes && !std::memcmp(&key,&c.material,sizeof(key));
    }
};
struct Flight {
    Packet packet;
    UploadPage page;
    // An allocator may be appended to, but no queue still executing an
    // earlier slice can see its command-list object recorded again.
    ComPtr<ID3D12GraphicsCommandList> more[UploadPage::limit-1];
    ComPtr<ID3D12GraphicsCommandList>& Commands() noexcept {
        return page.draws>1?more[page.draws-2]:packet.list;
    }
    Resource geometry;
    BYTE* mapped=nullptr;
    ~Flight(){if(mapped)geometry->Unmap(0,nullptr);}
};
struct Check {
    Texture before,after;
    Srv prior,stock,candidate;
    ComPtr<ID3D11ComputeShader> cs;
    ComPtr<ID3D11Buffer> counts,staging;
    ComPtr<ID3D11UnorderedAccessView> output;
    bool Init(ID3D11Device* d,ID3D11Texture2D* trial,ID3D11Texture2D* target,TrailEvidence& e) noexcept {
        Blob code;
        if(!Compile(compare,code,e))return false;
        auto hr=d->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&cs);
        D3D11_TEXTURE2D_DESC shape{};trial->GetDesc(&shape);
        shape.MiscFlags=0;shape.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;view.Format=ms::hdr;view.Texture2D.MipLevels=1;
        if(FAILED(hr) || FAILED(hr=d->CreateTexture2D(&shape,nullptr,&before)) ||
           FAILED(hr=d->CreateShaderResourceView(before.Get(),&view,&prior)) ||
           FAILED(hr=d->CreateShaderResourceView(trial,&view,&candidate)))return Fail(e,"proof image",hr);
        D3D11_TEXTURE2D_DESC actual{};target->GetDesc(&actual);
        if(!(actual.BindFlags&D3D11_BIND_SHADER_RESOURCE)){
            MEMORYSTATUSEX m{};m.dwLength=sizeof(m);
            if(!GlobalMemoryStatusEx(&m) || m.ullAvailPageFile<UINT64(e.width)*e.height*8+(128ull<<20))
                return Fail(e,"proof copy budget",E_OUTOFMEMORY);
            if(FAILED(hr=d->CreateTexture2D(&shape,nullptr,&after)))return Fail(e,"proof copy",hr);
            target=after.Get();
        }
        if(FAILED(hr=d->CreateShaderResourceView(target,&view,&stock)))return Fail(e,"proof scene",hr);
        D3D11_BUFFER_DESC b{};b.ByteWidth=16*sizeof(UINT);b.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};u.Format=DXGI_FORMAT_R32_UINT;
        u.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;u.Buffer.NumElements=16;
        if(FAILED(hr=d->CreateBuffer(&b,nullptr,&counts)) ||
           FAILED(hr=d->CreateUnorderedAccessView(counts.Get(),&u,&output)))return Fail(e,"proof counters",hr);
        b.BindFlags=0;b.Usage=D3D11_USAGE_STAGING;b.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        hr=d->CreateBuffer(&b,nullptr,&staging);
        return SUCCEEDED(hr) || Fail(e,"proof readback",hr);
    }
    void Finish(const Draw& c,const Trail& t,ID3DDeviceContextState* scratch,TrailEvidence& e) noexcept {
        auto* dc=c.dc.Get();
        {
            ms::Isolation scope(dc,scratch);
            crew::coverage::Host11(crew::coverage::HostStage::trails,dc).CopyResource(before.Get(),c.dest.Get());
        }
        c.Original(t);e.consumed=true;
        ms::Isolation scope(dc,scratch);
        if(after)crew::coverage::Host11(crew::coverage::HostStage::trails,dc).CopyResource(after.Get(),c.dest.Get());
        const UINT zero[4]{};
        dc->ClearUnorderedAccessViewUint(output.Get(),zero);
        dc->CSSetShader(cs.Get(),nullptr,0);
        ID3D11ShaderResourceView* images[]={prior.Get(),stock.Get(),candidate.Get()};
        dc->CSSetShaderResources(0,3,images);
        dc->CSSetUnorderedAccessViews(0,1,output.GetAddressOf(),nullptr);
        dc->Dispatch((e.width+7)/8,(e.height+7)/8,1);++e.checks;dc->ClearState();
        crew::coverage::Host11(crew::coverage::HostStage::trails,dc).CopyResource(staging.Get(),counts.Get());
        D3D11_MAPPED_SUBRESOURCE result{};
        const auto hr=dc->Map(staging.Get(),0,D3D11_MAP_READ,0,&result);
        if(FAILED(hr)){Fail(e,"readback",hr);return;}
        UINT v[16]{};if(result.pData)std::memcpy(v,result.pData,sizeof(v));dc->Unmap(staging.Get(),0);
        e.pixels=v[0];e.changed=v[1];e.drawn=v[2];e.different=v[3];
        e.missing=v[4];e.extra=v[5];e.alpha=v[6];e.nonfinite=v[7];
        std::memcpy(&e.peakAbs,v+8,4);std::memcpy(&e.peakRel,v+9,4);std::memcpy(&e.peakDisplay,v+10,4);
        e.noticeable=v[11];e.leaks=v[12];e.power=v[13];e.cluster=v[14];e.overflow=v[15];
        if(const auto* why=e.Reject())Fail(e,why,E_FAIL);
        else if(!c.permit.Current())Fail(e,"session",E_ABORT);
    }
};
void Move(ID3D12GraphicsCommandList* list,ID3D12Resource* resource,
          D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after) noexcept {
    D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition={resource,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};list->ResourceBarrier(1,&b);
}
#include "gpufx_ui12_trails_shadow.inc"
#include "gpufx_ui12_trails_decode.inc"
} // namespace trails

struct Trails::State {
    UINT width=0,height=0,programs=0,inputs=0;
    UINT64 sequence=0,sourceBytes=0;
    bool blocked=false;
    retire12::ReturnFence retirement;
    ComPtr<ID3D11DeviceContext> owner;
    ComPtr<ID3D11Device5> host;
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3DDeviceContextState> scratch;
    trails::Unpack decoder;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12DescriptorHeap> colours,depths;
    trails::Transfers transfer;
    trails::Shadow shadow;
    Bridge depth,privateTarget;
    Resource direct;
    Link ready,done;
    trails::Input textures[trails::sources];
    trails::Program programsByKey[trails::variants];
    trails::Flight flights[trails::flights];
    bool Complete() const noexcept {
        const auto completed=done.fence?done.fence->GetCompletedValue():0;
        return completed==UINT64_MAX || (!retirement.unconfirmed && completed>=sequence);
    }
    ~State() noexcept {
        if(Complete())return;
        HANDLE event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!event)return;
        if(SUCCEEDED(done.fence->SetEventOnCompletion(sequence,event)))WaitForSingleObject(event,INFINITE);
        CloseHandle(event);
    }
    bool Heap(ComPtr<ID3D12DescriptorHeap>& heap,D3D12_DESCRIPTOR_HEAP_TYPE type,UINT count,bool shader) noexcept {
        D3D12_DESCRIPTOR_HEAP_DESC d{};d.NumDescriptors=count;d.Type=type;
        if(shader)d.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        return SUCCEEDED(device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&heap)));
    }
    bool Buffer(Resource& out,UINT n,D3D12_HEAP_TYPE type,TrailEvidence& e) noexcept {
        D3D12_HEAP_PROPERTIES props{};props.Type=type;props.CreationNodeMask=props.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC b{};b.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;b.Width=n;b.Height=1;
        b.DepthOrArraySize=b.MipLevels=1;b.SampleDesc.Count=1;b.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        const auto state=type==D3D12_HEAP_TYPE_UPLOAD?D3D12_RESOURCE_STATE_GENERIC_READ:D3D12_RESOURCE_STATE_COMMON;
        const auto hr=device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&b,state,nullptr,IID_PPV_ARGS(&out));
        return SUCCEEDED(hr) || trails::Fail(e,"strip storage",hr);
    }
    bool Share(Bridge& b,UINT w,UINT h,UINT mips,DXGI_FORMAT format,UINT flags,TrailEvidence& e) noexcept {
        D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.Format=format;
        d.MipLevels=mips;d.ArraySize=d.SampleDesc.Count=1;d.BindFlags=flags;d.MiscFlags=post12::kSharedFlags;
        const auto hr=host->CreateTexture2D(&d,nullptr,&b.host);
        if(FAILED(hr))return trails::Fail(e,"private input",hr);
        return (post12::AttachShared(b.host.Get()) && post12::BorrowShared(b.host.Get(),device.Get(),&b.gpu)) ||
            trails::Fail(e,"private import");
    }
    bool Signature(TrailEvidence& e) noexcept {
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(post12::Runtime12(),
            "D3D12SerializeRootSignature");
        if(!serialize)return trails::Fail(e,"signature entry");
        D3D12_ROOT_PARAMETER args[10]{};
        for(UINT i=0;i<4;++i) {
            args[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
            args[i].Descriptor.ShaderRegister=i==3?2:i;
            args[i].ShaderVisibility=i==2?D3D12_SHADER_VISIBILITY_PIXEL:D3D12_SHADER_VISIBILITY_VERTEX;
        }
        D3D12_DESCRIPTOR_RANGE ranges[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,1,0,0,0}};
        for(UINT i=0;i<2;++i) {
            args[4+i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            args[4+i].DescriptorTable={1,&ranges[i]};args[4+i].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        }
        // Pixel-lit particles use PS t1..5, vertex-lit particles use
        // VS t0..4 instead. Both read the same four structured formats.
        args[6].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;args[6].Descriptor.ShaderRegister=0;
        args[6].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        args[7].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;args[7].Descriptor.ShaderRegister=3;
        args[7].ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;
        D3D12_DESCRIPTOR_RANGE lights[]={{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,5,1,0,0},
                                         {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,5,0,0,0}};
        for(UINT i=0;i<2;++i) {
            args[8+i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            args[8+i].DescriptorTable={1,lights+i};
            args[8+i].ShaderVisibility=i?D3D12_SHADER_VISIBILITY_VERTEX:D3D12_SHADER_VISIBILITY_PIXEL;
        }
        D3D12_ROOT_SIGNATURE_DESC sig{};sig.NumParameters=10;sig.pParameters=args;
        sig.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        trails::Blob raw;
        auto hr=serialize(&sig,D3D_ROOT_SIGNATURE_VERSION_1,&raw,nullptr);
        if(FAILED(hr) || FAILED(hr=device->CreateRootSignature(0,raw->GetBufferPointer(),raw->GetBufferSize(),
                                                               IID_PPV_ARGS(&root))))return trails::Fail(e,"signature",hr);
        return true;
    }
    bool Init(const trails::Draw& c,TrailEvidence& e) noexcept {
        width=e.width;height=e.height;dc=c.dc;
        ComPtr<ID3D11Device> base;dc->GetDevice(&base);
        ComPtr<IDXGIDevice> dx;ComPtr<IDXGIAdapter> adapter;
        if(!base || FAILED(base.As(&host)) || FAILED(base.As(&dx)) || FAILED(dx->GetAdapter(&adapter)))
            return trails::Fail(e,"adapter");
        const UINT64 budget=UINT64(width)*height*20+(UINT64(160)<<20);
        MEMORYSTATUSEX memory{sizeof(MEMORYSTATUSEX)};
        if(GlobalMemoryStatusEx(&memory) && memory.ullAvailPageFile<budget)
            return trails::Fail(e,"commit budget",E_OUTOFMEMORY);
        ComPtr<IDXGIAdapter3> a;
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if(SUCCEEDED(adapter.As(&a)) &&
           SUCCEEDED(a->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info)) && info.Budget &&
           (info.CurrentUsage>=info.Budget || info.Budget-info.CurrentUsage<budget))
            return trails::Fail(e,"video budget",E_OUTOFMEMORY);
        auto hr=dx12::Hub::Acquire(base.Get(),device,queue);
        if(FAILED(hr))return trails::Fail(e,"graphics queue",hr);
        if(!ready.Create(device.Get(),host.Get()) || !done.Create(device.Get(),host.Get()) ||
           !Heap(colours,D3D12_DESCRIPTOR_HEAP_TYPE_RTV,2,false) || !Heap(depths,D3D12_DESCRIPTOR_HEAP_TYPE_DSV,1,false))
            return trails::Fail(e,"fences or heaps");
        const auto level=host->GetFeatureLevel();
        const UINT flags=(host->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) ?
            D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
        if(!Signature(e))return false;
        if(FAILED(hr=host->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),nullptr,&scratch)))
            return trails::Fail(e,"isolated inputs",hr);
        if(!transfer.Init(host.Get(),dc.Get(),device.Get(),e))return false;
        retirement.touched=true;
        return true;
    }
    bool Source(const trails::Source& key,UINT& id,TrailEvidence& e) noexcept {
        for(UINT i=0;i<inputs;++i)if(textures[i].key==key){id=i;return true;}
        // A BC source needs both its original blocks and a private
        // expanded mip chain. Include allocation rounding in the cap.
        const UINT64 maxBytes=UINT64(key.w)*key.h*(key.Compressed()?8u:6u)+(UINT64(2)<<16);
        if(inputs>=trails::sources || sourceBytes+maxBytes>(UINT64(32)<<20))
            return trails::Fail(e,"texture budget");
        auto& t=textures[inputs];t={};t.key=key;
        if(key.Compressed()) {
            if(!Share(t.copy,key.Cols(0),key.AtlasHeight(),1,key.BlockFormat(),D3D11_BIND_SHADER_RESOURCE,e) ||
               !decoder.Prepare(device.Get(),t,e))return false;
        } else if(!Share(t.copy,key.w,key.h,key.mips,key.format,D3D11_BIND_SHADER_RESOURCE,e))return false;
        sourceBytes+=maxBytes;id=inputs++;
        return true;
    }
    bool Descriptors(trails::Program& p,TrailEvidence& e) noexcept {
        const auto& streams=p.key.streams;
        if(streams.layers && !p.borrowedShadow && !shadow.Init(streams,host.Get(),device.Get(),e))return false;
        if(!Heap(p.descriptors,D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,6,true))
            return trails::Fail(e,"particle descriptor heap");
        const auto step=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto at=p.descriptors->GetCPUDescriptorHandleForHeapStart();
        device->CreateShaderResourceView(textures[p.source].Sample(),nullptr,at);
        at.ptr+=step;
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        view.Format=streams.layers?DXGI_FORMAT(streams.format):DXGI_FORMAT_R32_FLOAT;
        view.Texture2DArray={0,1,p.borrowedShadow?streams.first:0u,streams.layers?streams.layers:1u,0,0};
        device->CreateShaderResourceView(p.borrowedShadow?p.borrowedShadow.Get():streams.layers?shadow.array.Get():nullptr,&view,at);
        for(UINT i=0;i<4;++i) {
            at.ptr+=step;view={};
            view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            view.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
            view.Format=DXGI_FORMAT_UNKNOWN;
            const auto stride=trails::Inputs::stride[i];
            const auto count=streams.count[i];
            view.Buffer.StructureByteStride=stride;
            view.Buffer.FirstElement=count?trails::Inputs::storage[i]/stride:0;
            view.Buffer.NumElements=count?count:1;
            device->CreateShaderResourceView(count?transfer.packed.Get():nullptr,&view,at);
        }
        return true;
    }
    bool Pipeline(trails::Program& out,TrailEvidence& e) noexcept {
        if(!Heap(out.filters,D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,1,true))return trails::Fail(e,"sampler heap");
        const auto& key=out.key;
        const auto& s=key.sampler;
        D3D12_SAMPLER_DESC sampler{};
        sampler.Filter=D3D12_FILTER(s.Filter);sampler.AddressU=D3D12_TEXTURE_ADDRESS_MODE(s.AddressU);
        sampler.AddressV=D3D12_TEXTURE_ADDRESS_MODE(s.AddressV);sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE(s.AddressW);
        sampler.MipLODBias=s.MipLODBias;sampler.MaxAnisotropy=s.MaxAnisotropy;
        sampler.ComparisonFunc=D3D12_COMPARISON_FUNC(s.ComparisonFunc);
        std::memcpy(sampler.BorderColor,s.BorderColor,sizeof(s.BorderColor));
        sampler.MinLOD=s.MinLOD;sampler.MaxLOD=s.MaxLOD;
        device->CreateSampler(&sampler,out.filters->GetCPUDescriptorHandleForHeapStart());
        const D3D12_INPUT_ELEMENT_DESC ribbon[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,12,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"UV_SIZE",0,DXGI_FORMAT_R32G32B32_FLOAT,0,28,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"FRONT",0,DXGI_FORMAT_R32G32B32_FLOAT,0,40,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0}};
        const D3D12_INPUT_ELEMENT_DESC lit[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,12,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,28,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"PARTICLE_PARAM",0,DXGI_FORMAT_R32G32B32_FLOAT,0,40,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0}};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
        p.pRootSignature=root.Get();p.VS={out.code.vs.data,out.code.vs.bytes};p.PS={out.code.ps.data,out.code.ps.bytes};
        p.InputLayout={key.particle?billboardElements:key.lighting!=TrailLighting::None?lit:ribbon,key.particle?3u:4u};
        p.SampleMask=UINT_MAX;p.SampleDesc.Count=1;p.NumRenderTargets=1;p.RTVFormats[0]=ms::hdr;
        p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        if(key.indexed)p.IBStripCutValue=D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFF;
        const auto& r=key.raster;
        auto& raster=p.RasterizerState;
        raster.FillMode=D3D12_FILL_MODE(r.FillMode);raster.CullMode=D3D12_CULL_MODE(r.CullMode);
        raster.FrontCounterClockwise=r.FrontCounterClockwise;raster.DepthBias=r.DepthBias;
        raster.DepthBiasClamp=r.DepthBiasClamp;raster.SlopeScaledDepthBias=r.SlopeScaledDepthBias;
        raster.DepthClipEnable=r.DepthClipEnable;raster.MultisampleEnable=r.MultisampleEnable;
        raster.AntialiasedLineEnable=r.AntialiasedLineEnable;
        auto& ds=p.DepthStencilState;
        ds.DepthEnable=key.depth!=0;ds.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;
        ds.DepthFunc=key.depth?D3D12_COMPARISON_FUNC(key.depth):D3D12_COMPARISON_FUNC_ALWAYS;
        ds.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        ds.BackFace=ds.FrontFace;
        if(key.depth)p.DSVFormat=DXGI_FORMAT_D32_FLOAT;
        const auto& b=key.blend;
        auto& mix=p.BlendState.RenderTarget[0];
        mix.BlendEnable=TRUE;mix.RenderTargetWriteMask=b.RenderTargetWriteMask;
        mix.LogicOp=D3D12_LOGIC_OP_NOOP;
        mix.SrcBlend=D3D12_BLEND(b.SrcBlend);mix.DestBlend=D3D12_BLEND(b.DestBlend);
        mix.BlendOp=D3D12_BLEND_OP(b.BlendOp);mix.SrcBlendAlpha=D3D12_BLEND(b.SrcBlendAlpha);
        mix.DestBlendAlpha=D3D12_BLEND(b.DestBlendAlpha);mix.BlendOpAlpha=D3D12_BLEND_OP(b.BlendOpAlpha);
        const auto hr=device->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&out.pipeline));
        return SUCCEEDED(hr) || trails::Fail(e,"HDR pipeline",hr);
    }
    bool Program(const trails::Draw& c,const Pair& code,trails::Program*& out,TrailEvidence& e) noexcept {
        for(UINT i=0;i<programs;++i)if(programsByKey[i].Same(c,code)) {
            out=&programsByKey[i];e.variant=i+1;return true;
        }
        if(programs>=trails::variants)return trails::Fail(e,"pipeline budget");
        auto& p=programsByKey[programs];
        p={};p.key=c.material;p.vs=c.vs;p.ps=c.ps;p.layout=c.layout;p.code=code;p.borrowedShadow=c.borrowedShadow;
        out=&p;e.variant=++programs;
        if(!Source(c.material.source,p.source,e) || !Descriptors(p,e) || !Pipeline(p,e)){p.failed=true;return false;}
        return true;
    }
    bool Views(const trails::Draw& c,TrailEvidence& e) noexcept {
        if(c.material.depth && !depth.gpu) {
            depth={};
            if(!depth.Create(host.Get(),device.Get(),width,height,DXGI_FORMAT_D32_FLOAT,true))
                return trails::Fail(e,"private DSV");
            D3D12_DEPTH_STENCIL_VIEW_DESC d{};d.Format=DXGI_FORMAT_D32_FLOAT;
            d.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;d.Flags=D3D12_DSV_FLAG_READ_ONLY_DEPTH;
            device->CreateDepthStencilView(depth.gpu.Get(),&d,depths->GetCPUDescriptorHandleForHeapStart());
        }
        D3D12_RENDER_TARGET_VIEW_DESC view{};
        view.Format=ms::hdr;view.ViewDimension=D3D12_RTV_DIMENSION_TEXTURE2D;
        auto target=colours->GetCPUDescriptorHandleForHeapStart();
        if((e.proof || !e.direct) && !privateTarget.gpu) {
            privateTarget={};
            if(!Share(privateTarget,width,height,1,DXGI_FORMAT_R16G16B16A16_TYPELESS,
                      D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,e))return false;
            device->CreateRenderTargetView(privateTarget.gpu.Get(),&view,target);
        }
        if(e.direct && !direct) {
            target.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
            direct=c.direct;
            device->CreateRenderTargetView(direct.Get(),&view,target);
        }
        return true;
    }
    bool Prepare(trails::Flight& flight,const Trail& t,TrailEvidence& e) noexcept {
        if(!flight.geometry) {
            if(!Buffer(flight.geometry,trails::capacity,D3D12_HEAP_TYPE_UPLOAD,e))return false;
            D3D12_RANGE range{};void* data=nullptr;
            const auto hr=flight.geometry->Map(0,&range,&data);
            if(FAILED(hr)){flight.geometry.Reset();return trails::Fail(e,"upload map",hr);}
            flight.mapped=static_cast<BYTE*>(data);
        }
        auto* dst=flight.mapped+e.uploadOffset;
        std::memcpy(dst,t.vertices,t.count*t.stride);
        if(t.Indexed())std::memcpy(dst+t.count*t.stride,t.indices,t.elements*2);
        auto& packet=flight.packet;
        constexpr auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        HRESULT hr=S_OK;
        if(!packet.allocator) {
            hr=device->CreateCommandAllocator(type,IID_PPV_ARGS(&packet.allocator));
            if(FAILED(hr))return trails::Fail(e,"allocator",hr);
        }
        auto& commands=flight.Commands();
        if(e.pageDraws==1 && commands)hr=packet.allocator->Reset();
        if(SUCCEEDED(hr)) {
            if(commands)hr=commands->Reset(packet.allocator.Get(),nullptr);
            else hr=device->CreateCommandList(0,type,packet.allocator.Get(),nullptr,IID_PPV_ARGS(&commands));
        }
        return SUCCEEDED(hr) || trails::Fail(e,"commands",hr);
    }
    bool Record(trails::Flight& f,const trails::Program& p,const trails::Draw& c,const Trail& t,TrailEvidence& e) noexcept {
        using trails::Move;
        if(!Prepare(f,t,e))return false;
        auto* list=f.Commands().Get();
        const auto& texture=textures[p.source];
        const bool borrowed=e.direct && !e.proof;
        auto* target=borrowed?direct.Get():privateTarget.gpu.Get();
        constexpr auto idle=D3D12_RESOURCE_STATE_COMMON,read=D3D12_RESOURCE_STATE_COPY_SOURCE;
        constexpr auto write=D3D12_RESOURCE_STATE_COPY_DEST,vertex=D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        constexpr auto shader=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,rt=D3D12_RESOURCE_STATE_RENDER_TARGET;
        constexpr auto z=D3D12_RESOURCE_STATE_DEPTH_READ;
        const auto lightingState=t.lighting==TrailLighting::Vertex?
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE:D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        const auto packedState=t.Lit()?D3D12_RESOURCE_STATES(vertex|lightingState):vertex;
        auto* camera=transfer.packed.Get();
        Move(list,transfer.shared.gpu.Get(),idle,read);Move(list,camera,idle,write);
        transfer.Copy(list,c.input);
        Move(list,transfer.shared.gpu.Get(),read,idle);Move(list,camera,write,packedState);
        if(p.borrowedShadow)Move(list,p.borrowedShadow.Get(),idle,lightingState);
        else if(p.key.streams.layers)shadow.Record(list,lightingState);
        e.cached=c.immutable && texture.immutableSource.Get()==c.source.Get();
        if(texture.expanded && !e.cached)decoder.Record(list,texture,e);
        Move(list,texture.Sample(),idle,shader);Move(list,target,idle,rt);
        if(p.key.depth)Move(list,depth.gpu.Get(),idle,z);
        list->SetPipelineState(p.pipeline.Get());list->SetGraphicsRootSignature(root.Get());
        ID3D12DescriptorHeap* heaps[]={p.descriptors.Get(),p.filters.Get()};list->SetDescriptorHeaps(2,heaps);
        const auto base=camera->GetGPUVirtualAddress();
        for(UINT i=0;i<4;++i)list->SetGraphicsRootConstantBufferView(i,base+trails::Inputs::constant[i]);
        list->SetGraphicsRootDescriptorTable(4,heaps[0]->GetGPUDescriptorHandleForHeapStart());
        list->SetGraphicsRootDescriptorTable(5,heaps[1]->GetGPUDescriptorHandleForHeapStart());
        list->SetGraphicsRootConstantBufferView(6,base+trails::Inputs::constant[4]);
        list->SetGraphicsRootConstantBufferView(7,base+trails::Inputs::constant[5]);
        auto lights=heaps[0]->GetGPUDescriptorHandleForHeapStart();
        lights.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        list->SetGraphicsRootDescriptorTable(8,lights);
        list->SetGraphicsRootDescriptorTable(9,lights);
        const auto& v=c.vp;
        const D3D12_VIEWPORT vp{v.TopLeftX,v.TopLeftY,v.Width,v.Height,v.MinDepth,v.MaxDepth};
        list->RSSetViewports(1,&vp);list->RSSetScissorRects(1,&c.clip);
        auto rtv=colours->GetCPUDescriptorHandleForHeapStart();
        if(borrowed)rtv.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        const auto dsv=depths->GetCPUDescriptorHandleForHeapStart();
        list->OMSetRenderTargets(1,&rtv,FALSE,p.key.depth?&dsv:nullptr);list->OMSetBlendFactor(c.factors);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        const auto addr=f.geometry->GetGPUVirtualAddress()+e.uploadOffset;
        const D3D12_VERTEX_BUFFER_VIEW vb{addr,t.count*t.stride,t.stride};
        list->IASetVertexBuffers(0,1,&vb);
        if(t.Indexed()) {
            const D3D12_INDEX_BUFFER_VIEW ib{addr+vb.SizeInBytes,t.elements*2,DXGI_FORMAT_R16_UINT};
            list->IASetIndexBuffer(&ib);list->DrawIndexedInstanced(t.elements,1,0,0,0);
        } else list->DrawInstanced(t.count,1,0,0);
        if(p.key.depth)Move(list,depth.gpu.Get(),z,idle);
        if(p.borrowedShadow)Move(list,p.borrowedShadow.Get(),lightingState,idle);
        else if(p.key.streams.layers)Move(list,shadow.array.Get(),lightingState,idle);
        Move(list,target,rt,idle);Move(list,texture.Sample(),shader,idle);Move(list,camera,packedState,idle);
        const auto hr=list->Close();
        return SUCCEEDED(hr) || trails::Fail(e,"close",hr);
    }
    bool Issue(trails::Flight& f,const trails::Program& p,const trails::Draw& c,TrailEvidence& e) noexcept {
        retirement.touched=true;
        ms::Isolation scope(dc.Get(),scratch.Get());
        transfer.Upload(dc.Get(),c,e);
        if(p.key.streams.layers && !p.borrowedShadow)shadow.Upload(dc.Get(),c,e);
        auto& texture=textures[p.source];
        if(!e.cached) {
            if(texture.compressed) {
                UINT y=0;
                for(UINT i=0;i<texture.key.mips;++i) {
                    crew::coverage::Host11(crew::coverage::HostStage::trails,dc).CopySubresourceRegion(texture.copy.host.Get(),0,0,y,0,c.source.Get(),i,nullptr);
                    y+=texture.key.Rows(i);++e.copies11;
                }
            } else {
                crew::coverage::Host11(crew::coverage::HostStage::trails,dc).CopyResource(texture.copy.host.Get(),c.source.Get());++e.copies11;
            }
        }
        // The original depth allocation never crosses the API boundary.
        if(p.key.depth)crew::coverage::Host11(crew::coverage::HostStage::trails,dc).CopyResource(depth.host.Get(),c.z.Get());
        if(e.proof || !e.direct)crew::coverage::Host11(crew::coverage::HostStage::trails,dc).CopyResource(privateTarget.host.Get(),c.dest.Get());
        const auto next=sequence+1;
        auto hr=crew::coverage::Host11(crew::coverage::HostStage::trails,dc).Signal(ready.alias.Get(),next);
        if(FAILED(hr))return trails::Fail(e,"11 signal",hr);
        crew::coverage::Host11(crew::coverage::HostStage::trails,dc).Flush();
        if(FAILED(hr=queue->Wait(ready.fence.Get(),next)))return trails::Fail(e,"12 wait",hr);
        ID3D12CommandList* list=f.Commands().Get();
        if(!c.permit.Current())return trails::Fail(e,"session",E_ABORT);
        queue->ExecuteCommandLists(1,&list);e.submitted=true;retirement.unconfirmed=true;
        // A live blend cannot be undone or run a second time on queue failure.
        if(e.direct && !e.proof)e.consumed=true;
        if(FAILED(hr=queue->Signal(done.fence.Get(),next))) {
            ready.DrainAfterSignalError(device.Get(),queue.Get(),next);
            retirement.unconfirmed=ready.fence->GetCompletedValue()<next+1;
            return trails::Fail(e,"12 signal",hr);
        }
        sequence=f.packet.sequence=next;retirement.unconfirmed=false;
        if(FAILED(hr=done.Wait(device.Get(),dc.Get(),next)))return trails::Fail(e,"11 wait",hr);
        if(!e.cached)texture.immutableSource=c.immutable?c.source.Get():nullptr;
        if(!e.proof) {
            if(!e.direct) {
                if(!c.permit.Current())return trails::Fail(e,"session",E_ABORT);
                crew::coverage::Host11(crew::coverage::HostStage::trails,dc).CopyResource(c.dest.Get(),privateTarget.host.Get());
            }
            e.published=e.consumed=true;
        }
        return true;
    }
    bool Run(trails::Draw& c,const Pair& code,const Trail& t,bool allow,TrailEvidence& e,bool beforeUpload) noexcept {
        if(post12::BorrowShared(c.dest.Get(),device.Get(),&c.direct)) {
            const auto shape=c.direct->GetDesc();
            constexpr auto required=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET|D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
            e.direct=shape.Dimension==D3D12_RESOURCE_DIMENSION_TEXTURE2D && shape.Width==width &&
                shape.Height==height && shape.MipLevels==1 && shape.DepthOrArraySize==1 && !shape.SampleDesc.Quality &&
                shape.SampleDesc.Count==1 && Compatible(shape.Format,ms::hdr) && (shape.Flags&required)==required &&
                (!direct || direct.Get()==c.direct.Get());
        }
        if(beforeUpload && !e.direct)return false;
        c.material.direct=e.direct;
        const auto& data=c.material.streams;
        if(data.layers && t.shadowAccess) {
            c.request={owner.Get(),c.dest.Get(),c.shadow.Get(),device.Get(),queue.Get(),
                       DXGI_FORMAT(data.format),data.shadowWidth,data.shadowHeight,data.first,data.layers};
            Resource alias;
            if(t.shadowAccess(c.request,&alias) && alias && c.request.Covers(alias->GetDesc())) {
                ComPtr<ID3D12Device> producer;
                if(SUCCEEDED(alias->GetDevice(IID_PPV_ARGS(&producer))) && producer.Get()==device.Get()) {
                    c.borrowedShadow=alias;e.borrowedShadow=true;
                }
            }
        }
        trails::Program* p=nullptr;
        if(beforeUpload) {
            for(UINT i=0;i<programs;++i) {
                auto& prior=programsByKey[i];
                if(prior.approved && !prior.failed && prior.Same(c,code)) {
                    p=&prior;e.variant=i+1;break;
                }
            }
            if(!p)return false;
        } else if(!Program(c,code,p,e))return false;
        if(p->failed || (p->approved && !allow)){e.waiting=true;return false;}
        if(p->skip){--p->skip;e.waiting=true;return false;}
        const auto complete=done.fence->GetCompletedValue();
        if(complete==UINT64_MAX)return trails::Fail(e,"device removed",DXGI_ERROR_DEVICE_REMOVED);
        trails::Flight* f=nullptr;
        for(auto& slot:flights)if(slot.page.Reserve(t.Size(),slot.packet.sequence,complete,e.uploadOffset)) {
            f=&slot;e.pageDraws=slot.page.draws;e.uploadBytes=t.Size();break;
        }
        if(!f)return trails::Fail(e,"in flight",DXGI_ERROR_WAS_STILL_DRAWING);
        if(beforeUpload && !p->approved)return false;
        e.proof=!p->approved;
        trails::Check proof;
        if(!Views(c,e) || (e.proof && !proof.Init(host.Get(),privateTarget.host.Get(),c.dest.Get(),e)) || !Record(*f,*p,c,t,e)) {
            p->failed=true;return false;
        }
        if(p->borrowedShadow) {
            Resource still;
            if(!t.shadowAccess || !t.shadowAccess(c.request,&still) || still.Get()!=p->borrowedShadow.Get())
                return trails::Fail(e,"shadow view changed",E_ABORT);
        }
        if(!Issue(*f,*p,c,e)){blocked=true;e.bypassed=beforeUpload && e.consumed;return e.consumed;}
        e.bypassed=beforeUpload && e.consumed;
        if(e.proof) {
            proof.Finish(c,t,scratch.Get(),e);++p->attempts;
            p->approved=e.Accepted();p->failed=e.failure || (p->attempts>=10 && !p->approved);
            if(!p->approved && !p->failed)p->skip=(1u<<p->attempts)-1;
            // A successful readback proves completion of the producing list.
            if(e.direct && Complete())privateTarget={};
        }
        return e.consumed;
    }
};
Trails::Trails() noexcept=default;
Trails::~Trails() noexcept=default;
bool Trails::CanRetire(ID3D11DeviceContext* context) noexcept {
    if(!context || context->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
    if(!state_)return true;
    auto& s=*state_;
    s.blocked=true;
    return s.retirement.Poll(context,s.owner.Get(),s.dc.Get(),s.ready.fence.Get(),s.ready.alias.Get(),
                             s.done.fence.Get(),s.sequence);
}
bool Trails::Reset() noexcept {
    if(!state_)return true;
    state_->blocked=true;
    if(!state_->Complete())return false;
    state_.reset();return true;
}
bool Trails::Take(ID3D11DeviceContext* dc,const Pair& code,const Trail& t,bool allowCommit,TrailEvidence& e,Permit permit) noexcept {
    return Consume(dc,code,t,allowCommit,e,permit,false);
}
bool Trails::BeforeUpload(ID3D11DeviceContext* dc,const Pair& code,const Trail& t,TrailEvidence& e,Permit permit) noexcept {
    return Consume(dc,code,t,true,e,permit,true);
}
bool Trails::Consume(ID3D11DeviceContext* dc,const Pair& code,const Trail& t,bool allowCommit,TrailEvidence& e,Permit permit,bool beforeUpload) noexcept {
    e={};
    if(!code.vs.data || !code.vs.bytes || !code.ps.data || !code.ps.bytes || !t.Valid())
        return trails::Fail(e,"material or stream");
    if(!permit.Current())return trails::Fail(e,"session",E_ABORT);
    trails::Draw current;current.permit=permit;
    if(beforeUpload && (!state_ || state_->blocked || state_->owner.Get()!=dc || !state_->direct))return false;
    if(!current.Capture(dc,t,e,beforeUpload))return false;
    if(beforeUpload && (state_->dc.Get()!=current.dc.Get() || state_->width!=e.width || state_->height!=e.height))return false;
    if(state_ && (state_->blocked || state_->dc.Get()!=current.dc.Get() ||
                  state_->width!=e.width || state_->height!=e.height) && !Reset())
        return trails::Fail(e,"resizing",DXGI_ERROR_WAS_STILL_DRAWING);
    if(!state_) {
        state_.reset(new(std::nothrow) State);
        if(!state_)return trails::Fail(e,"allocation",E_OUTOFMEMORY);
        state_->owner=dc;
        if(!state_->Init(current,e)){state_.reset();return false;}
    }
    return state_->Run(current,code,t,allowCommit,e,beforeUpload);
}
} // namespace crew::ui12
