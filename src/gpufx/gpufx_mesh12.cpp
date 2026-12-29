#include "gpufx_mesh12.h"
#include "gpufx_mesh12_session.h"
#include "gpufx_mesh12_coverage.h"
#include "gpufx_mesh12_clip.h"
#include "gpufx_mesh12_paint.h"
#include "gpufx_shared12.h"
#include <d3dcompiler.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <new>
#include <vector>

namespace crew::mesh12 {
namespace {
using Microsoft::WRL::ComPtr;
// Payloads live on the exact COM objects. No pointer-only cache survives
// resource destruction or device replacement.
constexpr GUID kCode={0x55f825e7,0x84ca,0x420f,{0xa6,0xac,0x4f,0x19,0xc0,0x58,0xa5,0xe2}};
constexpr GUID kType={0xc00b35e1,0x0491,0x4d53,{0xad,0xda,0x07,0x63,0xc9,0xf8,0x18,0x38}};
constexpr GUID kLayout={0xa46553c5,0x8d4e,0x46bc,{0xaa,0x47,0x72,0x50,0x02,0xee,0x43,0x1f}};
constexpr GUID kImmutableTexture12={0x7e4c19b2,0x3a64,0x4d8c,{0x92,0x51,0x4a,0x19,0xe6,0x83,0x0c,0xf4}};

template<class T>
bool Read(ID3D11DeviceChild* object,const GUID& key,T& out) noexcept {
    UINT bytes=sizeof(T);
    return object && SUCCEEDED(object->GetPrivateData(key,&bytes,&out)) && bytes==sizeof(T);
}
bool Within(const Element& e,UINT stride) noexcept {
    return e.bytes && e.offset<stride && e.bytes<=stride-e.offset;
}
UINT BytesOf(DXGI_FORMAT format) noexcept {
    switch(format) {
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_SINT:
    case DXGI_FORMAT_R32G32B32A32_UINT:return 16;
    case DXGI_FORMAT_R32G32B32_FLOAT:return 12;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_UNORM:
    case DXGI_FORMAT_R16G16B16A16_SNORM:
    case DXGI_FORMAT_R16G16B16A16_SINT:
    case DXGI_FORMAT_R16G16B16A16_UINT:
    case DXGI_FORMAT_R32G32_FLOAT:return 8;
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_SNORM:
    case DXGI_FORMAT_R8G8B8A8_SINT:
    case DXGI_FORMAT_R8G8B8A8_UINT:
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_R32_FLOAT:return 4;
    default:return 0;
    }
}
}
bool Layout::Valid(Kind kind,UINT stride) const noexcept {
    if(kind>=Kind::count || !Within(position,stride) || stride>D3D11_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES)return false;
    if(position.format!=DXGI_FORMAT_R32G32B32_FLOAT && position.format!=DXGI_FORMAT_R32G32B32A32_FLOAT &&
       position.format!=DXGI_FORMAT_R16G16B16A16_FLOAT)return false;
    if(kind==Kind::rigid)return true;
    if(!Within(weights,stride) || !Within(indices,stride))return false;
    switch(weights.format) {
    case DXGI_FORMAT_R32G32B32A32_FLOAT:case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R10G10B10A2_UNORM:break;
    default:return false;
    }
    switch(indices.format) {
    case DXGI_FORMAT_R32G32B32A32_SINT:case DXGI_FORMAT_R32G32B32A32_UINT:
    case DXGI_FORMAT_R16G16B16A16_SINT:case DXGI_FORMAT_R16G16B16A16_UINT:
    case DXGI_FORMAT_R8G8B8A8_SINT:case DXGI_FORMAT_R8G8B8A8_UINT:return true;
    default:return false;
    }
}
Layout Layout::Read(const D3D11_INPUT_ELEMENT_DESC* elements,UINT count) noexcept {
    if(!elements || !count || count>D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT)return {};
    Layout result{};
    UINT next=0;
    for(UINT i=0;i<count;++i) {
        const auto& d=elements[i];
        if(!d.SemanticName || d.InputSlot || d.InstanceDataStepRate ||
           d.InputSlotClass!=D3D11_INPUT_PER_VERTEX_DATA)return {};
        const UINT bytes=BytesOf(d.Format);
        const UINT offset=d.AlignedByteOffset==D3D11_APPEND_ALIGNED_ELEMENT ? next : d.AlignedByteOffset;
        if(offset>D3D11_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES || !bytes)return {};
        // Supported elements are all naturally aligned up to 4 bytes.
        next=offset+bytes;
        Element* dst=nullptr;
        if(!d.SemanticIndex) {
            if(!_stricmp(d.SemanticName,"POSITION"))dst=&result.position;
            if(!_stricmp(d.SemanticName,"BLENDWEIGHT"))dst=&result.weights;
            if(!_stricmp(d.SemanticName,"BLENDINDICES"))dst=&result.indices;
            if(!_stricmp(d.SemanticName,"NORMAL"))dst=&result.normal;
            if(!_stricmp(d.SemanticName,"BINORMAL"))dst=&result.binormal;
            if(!_stricmp(d.SemanticName,"TANGENT"))dst=&result.tangent;
        }
        if(d.SemanticIndex<=1 && !_stricmp(d.SemanticName,"TEXCOORD"))
            dst=d.SemanticIndex ? &result.uv2 : &result.uv;
        if(dst) {
            if(dst->bytes)return {};
            *dst={d.Format,offset,bytes};
        }
    }
    return result;
}
void TagVertex(ID3D11VertexShader* vs,const void* data,SIZE_T length) noexcept {
    const auto v=clip::IdentifyVS(data,length);
    if(vs && v.kind<Kind::count && SUCCEEDED(vs->SetPrivateData(kCode,v.bytes,data)))
        vs->SetPrivateData(kType,sizeof(v),&v);
}
void TagPixel(ID3D11PixelShader* ps,const void* data,SIZE_T length) noexcept {
    const auto p=clip::IdentifyPS(data,length);
    if(ps && p.family!=clip::Family::unknown && SUCCEEDED(ps->SetPrivateData(kCode,p.bytes,data)))
        ps->SetPrivateData(kType,sizeof(p),&p);
}
void TagLayout(ID3D11InputLayout* ia,const D3D11_INPUT_ELEMENT_DESC* elements,UINT count) noexcept {
    const auto layout=Layout::Read(elements,count);
    if(ia && layout.position.bytes)ia->SetPrivateData(kLayout,sizeof(layout),&layout);
}

bool CutoutBound(ID3D11DeviceContext* dc) noexcept {
    if(!dc)return false;
    ComPtr<ID3D11PixelShader> ps;dc->PSGetShader(&ps,nullptr,nullptr);
    clip::Pixel code{};
    return Read(ps.Get(),kType,code) && code.Clips();
}
namespace paint {
namespace {
constexpr GUID kTypeColour={0x23591a28,0xa29f,0x41d0,{0xb6,0x43,0x7e,0x96,0x36,0x15,0xa1,0x48}};
}
void TagVertex(ID3D11VertexShader* shader,const void* data,SIZE_T length) noexcept {
    const auto v=IdentifyVS(data,length);
    if(shader && v.kind<Kind::count && SUCCEEDED(shader->SetPrivateData(kCode,v.bytes,data)))
        shader->SetPrivateData(kTypeColour,sizeof(v),&v);
}
void TagPixel(ID3D11PixelShader* shader,const void* data,SIZE_T length) noexcept {
    const auto p=IdentifyPS(data,length);
    if(shader && p.textures && SUCCEEDED(shader->SetPrivateData(kCode,p.code.bytes,data)))
        shader->SetPrivateData(kTypeColour,sizeof(p),&p);
}
bool Supported(ID3D11DeviceContext* dc,UINT* id,std::uint64_t* generation) noexcept {
    if(!dc)return false;
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
    clip::Vertex v{};Pixel p{};
    if(!Read(vs.Get(),kTypeColour,v) || !Read(ps.Get(),kTypeColour,p) || v.family!=p.code.family)return false;
    if(id)*id=p.code.hash;
    if(generation) {
        // This is a discovery hint only. A matching hint cannot
        // authorise publication or bypass any seal/byte comparison.
        auto mix=[&](const void* token) {
            *generation=(*generation^reinterpret_cast<std::uintptr_t>(token))*1099511628211ull;
        };
        mix(vs.Get());mix(ps.Get());
        for(UINT i=0;i<p.textures;++i) {
            ComPtr<ID3D11ShaderResourceView> image;ComPtr<ID3D11SamplerState> sample;
            dc->PSGetShaderResources(i,1,&image);dc->PSGetSamplers(i,1,&sample);
            mix(image.Get());mix(sample.Get());
        }
    }
    return true;
}
} // namespace paint

bool FieldLayout(ID3D11InputLayout* ia,UINT stride) noexcept {
    Layout layout{};
    return stride==24 && Read(ia,kLayout,layout) && layout.Valid(Kind::rigid,stride) &&
           layout.position.format==DXGI_FORMAT_R32G32B32_FLOAT && !layout.position.offset;
}

namespace {
constexpr UINT kWidth=1024,kPitch=kWidth*4,kMaxRows=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
static_assert(kAlignment==D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
static_assert(kPageBytes==UINT64(kPitch)*kMaxRows);
constexpr char kPack[]=
    "ByteAddressBuffer src:register(t0); RWTexture2D<uint> dst:register(u0);"
    "[numthreads(64,1,1)] void main(uint3 id:SV_DispatchThreadID){"
    "dst[id.xy]=src.Load(4*(id.x+1024*id.y));}";
struct Scope {
    ID3D11DeviceContext4* dc;
    ComPtr<ID3DDeviceContextState> saved;
    Scope(ID3D11DeviceContext4* c,ID3DDeviceContextState* state) noexcept : dc(c) {
        dc->SwapDeviceContextState(state,&saved);dc->ClearState();
    }
    ~Scope() noexcept {dc->ClearState();dc->SwapDeviceContextState(saved.Get(),nullptr);}
};
struct State {
    Kind kind=Kind::count;
    Layout layout{};
    D3D11_RASTERIZER_DESC raster{};
    D3D11_COMPARISON_FUNC test=D3D11_COMPARISON_NEVER;
    bool Same(const State& other) const noexcept {
        return kind==other.kind && test==other.test && !std::memcmp(&layout,&other.layout,sizeof(layout)) &&
               !std::memcmp(&raster,&other.raster,sizeof(raster));
    }
};
struct Sampled {
    ComPtr<ID3D11Texture2D> transfer;
    ComPtr<ID3D12Resource> texture,blocks,linear;
};
struct Sample {
    ComPtr<ID3D11Texture2D> original;
    Sampled image;
    bool cacheImmutable=false;
};
struct Material {
    D3D11_SHADER_RESOURCE_VIEW_DESC diffuse{},damage{};
    D3D11_SAMPLER_DESC filter{};
    ComPtr<ID3D11ShaderResourceView> colour,parts;
    ComPtr<ID3D11SamplerState> sampler;
    UINT image=0,constantOffset=0,maskOffset=0;
};
struct MaterialBuffers {
    ComPtr<ID3D11Buffer> constants,parts;
    UINT bytes=0,partBytes=0;
};
struct Buffers {
    MaterialBuffers material;
    ComPtr<ID3D11Buffer> b0,b1;
    UINT system=0,palette=0;
};
constexpr DXGI_FORMAT kTargets[7]={
    DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,
    DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT};
constexpr UINT kTargetBytes[7]={4,4,8,4,8,4,4};

struct ColourState {
    D3D11_BLEND_DESC blend{};
    UINT samples=0;
    bool Same(const ColourState& b) const noexcept {
        return samples==b.samples && !std::memcmp(&blend,&b.blend,sizeof(blend));
    }
};
struct ColourBindings {
    ColourState state{};
    ComPtr<ID3D11BlendState> blend;
    FLOAT factors[4]{};
    UINT count=0;
    Material channels[paint::kChannels-1]{};
};
struct Destinations {
    ComPtr<ID3D11RenderTargetView> views[7];
    ComPtr<ID3D11Texture2D> real[7],candidate[7],before,middle;
    ComPtr<ID3D12Resource> output[7];
    UINT width=0,height=0;
    bool bound=false,sampled=false;
};
struct Attachments {
    ComPtr<ID3D12Resource> resources[7];
    D3D12_CPU_DESCRIPTOR_HANDLE views[7]{};
};
struct Pipeline {
    State state;
    ColourState colour;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D12PipelineState> native;
};
struct BatchDraw {
    unsigned origin=0;
    std::unique_ptr<ColourBindings> paint;
    clip::Vertex vertexType{};
    clip::Pixel pixel{};
    std::unique_ptr<Material> material;
    State state;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11DepthStencilState> depth;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11Buffer> vb,ib;
    ID3D12PipelineState* pso=nullptr;
    D3D11_VIEWPORT viewport{};
    DXGI_FORMAT index=DXGI_FORMAT_UNKNOWN;
    UINT count=0,stride=0,vbBytes=0,ibBytes=0,system=0,palette=0,vertex=0,indices=0;
    UINT paletteBytes=0;
    bool newVertex=true,newIndex=true;
};
struct Target {
    ComPtr<ID3D11DepthStencilView> view;
    ComPtr<ID3D11Texture2D> real,copy,returned;
    ComPtr<ID3D12Resource> gpu;
    UINT width=0,height=0,slice=0;
    bool reused=false;
};
// No COM references to source geometry survive End. All captures of
// the exact same buffer in this ordered, immutable geometry interval
// copy its whole size from byte 0. Hash collisions only forgo a copy
// saving. Poses and camera constants deliberately never use this table.
struct Placement {
    struct Entry { ID3D11Buffer* object;UINT offset; };
    std::array<Entry,256> entries{};
    UINT64 cursor=0;
    UINT64 saved=0;
    UINT Put(ID3D11Buffer* object,UINT bytes,bool& copy) noexcept {
        const auto key=UINT((reinterpret_cast<std::uintptr_t>(object)>>4)*0x9E3779B97F4A7C15ull>>56);
        copy=true;
        for(UINT i=0;i<8;++i) {
            auto& entry=entries[(key+i)%entries.size()];
            if(entry.object==object) {
                copy=false;saved+=bytes;return entry.offset;
            }
            if(!entry.object){entry={object,UINT(cursor)};break;}
        }
        const UINT pos=UINT(cursor);cursor=(cursor+bytes+3)&~UINT64(3);
        return pos;
    }
};
// This is the complete set of variable graphics command arguments.
// The PSO is owned by pipelines, and all addresses refer to the same
// GPU atlas generation until Grow invalidates every saved command.
struct Encoded {
    ID3D12PipelineState* pso;
    D3D11_VIEWPORT viewport;
    DXGI_FORMAT index;
    UINT stride,vbBytes,ibBytes,system,palette,paletteBytes,vertex,indices,count;
    FLOAT blend[4]{};
    explicit Encoded(const BatchDraw& d) noexcept :
        pso(d.pso),viewport(d.viewport),index(d.index),stride(d.stride),vbBytes(d.vbBytes),ibBytes(d.ibBytes),
        system(d.system),palette(d.palette),paletteBytes(d.paletteBytes),
        vertex(d.vertex),indices(d.indices),count(d.count) {
        if(d.paint)std::memcpy(blend,d.paint->factors,sizeof(blend));
    }
    bool Same(const Encoded& b) const noexcept {
        return pso==b.pso && !std::memcmp(&viewport,&b.viewport,sizeof(viewport)) && index==b.index &&
               stride==b.stride && vbBytes==b.vbBytes && ibBytes==b.ibBytes && system==b.system &&
               palette==b.palette && paletteBytes==b.paletteBytes && vertex==b.vertex &&
               indices==b.indices && count==b.count && !std::memcmp(blend,b.blend,sizeof(blend));
    }
};
// Descriptors are never overwritten on a list hit. Every binding
// and the ordered set of physical resources must still match. Only
// the copied bytes of the textures, constants and part mask may vary.
struct EncodedMaterial {
    D3D11_SHADER_RESOURCE_VIEW_DESC diffuse,damage;
    D3D11_SAMPLER_DESC filter;
    UINT draw,image,constants,mask;
    bool parts;
    EncodedMaterial(const Material& m,UINT i) noexcept :
        diffuse(m.diffuse),damage(m.damage),filter(m.filter),draw(i),image(m.image),
        constants(m.constantOffset),mask(m.maskOffset),parts(m.parts!=nullptr) {}
    bool Same(const Material& m,UINT i) const noexcept {
        return draw==i && image==m.image && constants==m.constantOffset && mask==m.maskOffset &&
               parts==(m.parts!=nullptr) && !std::memcmp(&diffuse,&m.diffuse,sizeof(diffuse)) &&
               !std::memcmp(&damage,&m.damage,sizeof(damage)) && !std::memcmp(&filter,&m.filter,sizeof(filter));
    }
};
const Material& Channel(const BatchDraw& draw,UINT index) noexcept {
    return index ? draw.paint->channels[index-1] : *draw.material;
}
// Qualification never stores mutable camera or skin constants. The
// current draw supplies fresh snapshots. Keeping a strong reference to
// the exact geometry and views rules out address reuse after replacement.
struct Seal {
    ID3D12PipelineState* pso=nullptr;
    ComPtr<ID3D11Buffer> vb,ib;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11ShaderResourceView> textures[paint::kChannels];
    ComPtr<ID3D11SamplerState> samplers[paint::kChannels];
    D3D11_VIEWPORT viewport{};
    D3D11_SHADER_RESOURCE_VIEW_DESC damage{};
    DXGI_FORMAT index=DXGI_FORMAT_UNKNOWN;
    UINT stride=0,count=0,channels=0,system=0,palette=0,material=0;
    bool parts=false;
    void Save(const BatchDraw& d,const Buffers& b) noexcept {
        pso=d.pso;vb=d.vb;ib=d.ib;layout=d.layout;viewport=d.viewport;index=d.index;
        stride=d.stride;count=d.count;channels=d.paint->count;
        system=b.system;palette=b.palette;material=b.material.bytes;
        damage=d.material->damage;parts=d.material->parts!=nullptr;
        for(UINT i=0;i<channels;++i) {
            const auto& m=Channel(d,i);textures[i]=m.colour;samplers[i]=m.sampler;
        }
    }
    static void Shape(ID3D11ShaderResourceView* view,UINT& w,UINT& h,UINT& mips) noexcept {
        if(!view)return;
        ComPtr<ID3D11Resource> resource;ComPtr<ID3D11Texture2D> texture;
        view->GetResource(&resource);
        if(resource && SUCCEEDED(resource.As(&texture))) {
            D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
            w=d.Width;h=d.Height;mips=d.MipLevels;
        }
    }
    const char* Changed(const BatchDraw& d,const Buffers& b,Stats& s) const noexcept {
        if(d.pso!=pso)return "pipeline";
        if(d.vb.Get()!=vb.Get() || d.ib.Get()!=ib.Get())return "geometry";
        if(d.layout.Get()!=layout.Get() || index!=d.index || count!=d.count || stride!=d.stride)return "layout";
        if(std::memcmp(&viewport,&d.viewport,sizeof(viewport)))return "viewport";
        if(channels!=d.paint->count || system!=b.system || palette!=b.palette || material!=b.material.bytes)
            return "constants";
        if(parts!=(d.material->parts!=nullptr) || std::memcmp(&damage,&d.material->damage,sizeof(damage)))
            return "damage";
        for(UINT i=0;i<channels;++i) {
            const auto& m=Channel(d,i);
            if(textures[i].Get()!=m.colour.Get()) {
                s.changedSlot=i;
                Shape(textures[i].Get(),s.oldWidth,s.oldHeight,s.oldMips);
                Shape(m.colour.Get(),s.newWidth,s.newHeight,s.newMips);
                return "texture";
            }
            if(samplers[i].Get()!=m.sampler.Get()){s.changedSlot=i;return "sampler";}
        }
        return nullptr;
    }
};
struct Page {
    std::size_t first=0,end=0;
    UINT rows=0;
    UINT64 bytes=0,savedGeometry=0,savedPalette=0;
};
struct Sheet {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11UnorderedAccessView> packed;
    ComPtr<ID3D12Resource> shared;
    UINT capacity=0;
};
struct Atlas {
    ComPtr<ID3D11Buffer> raw;
    ComPtr<ID3D11ShaderResourceView> source;
    ComPtr<ID3D12Resource> geometry;
    UINT capacity=0;
};
struct Slot {
    // D3D12 command lists do not own their resource references. These
    // lifetime pins are released only after this slot's completion value.
    Atlas scratch;
    std::vector<Page> pages;
    std::vector<Sheet> sheets;
    void ReleaseTransfer() noexcept {rows=0;scratch={};pages.clear();sheets.clear();}
    Attachments rt;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D11Texture2D> transfer;
    ComPtr<ID3D12Resource> depth;
    D3D12_CPU_DESCRIPTOR_HANDLE view{};
    ComPtr<ID3D12DescriptorHeap> palettes,samplers;
    std::vector<Sampled> materials;
    std::vector<EncodedMaterial> masks;
    UINT samplerCapacity=0;
    UINT capacity=0;
    UINT64 done=0;
    UINT rows=0;
    std::vector<Encoded> commands;
    bool Matches(ID3D12Resource* target,UINT size,const std::vector<BatchDraw>& draws,
                 const std::vector<Sample>& images,const Destinations* outputs,
                 const std::vector<Page>& layout) const noexcept {
        if(pages.size()!=layout.size())return false;
        for(std::size_t i=0;i<pages.size();++i)
            if(pages[i].end!=layout[i].end || pages[i].rows!=layout[i].rows)return false;
        if(outputs)for(UINT i=0;i<7;++i)
            if(rt.resources[i].Get()!=outputs->output[i].Get())return false;
        if(!rows || rows!=size || depth.Get()!=target || commands.size()!=draws.size() ||
           materials.size()!=images.size())return false;
        for(std::size_t i=0;i<images.size();++i)
            if(materials[i].texture.Get()!=images[i].image.texture.Get() ||
               (materials[i].blocks!=nullptr)!=(images[i].image.blocks!=nullptr) ||
               (materials[i].transfer!=nullptr)!=(images[i].image.transfer!=nullptr))return false;
        std::size_t next=0;
        for(std::size_t i=0;i<draws.size();++i) {
            if(!commands[i].Same(Encoded(draws[i])))return false;
            if(draws[i].material) {
                if(next>=masks.size() || !masks[next].Same(*draws[i].material,UINT(i)))return false;
                ++next;
            }
        }
        return next==masks.size();
    }
};
bool Fail(Stats& s,const char* why,HRESULT hr=E_INVALIDARG) noexcept {
    s.failure=why;s.error=hr;return false;
}
#define MESH12_CHECK(expr,why) do {const auto hr_=(expr);if(FAILED(hr_))return Fail(s,why,hr_);}while(0)
} // namespace

struct Renderer::Approved {
    std::vector<Seal> rows;
    // Object identity, retained solely by this renderer generation and
    // its packets. A recycled address cannot resurrect an old receipt.
    std::shared_ptr<const UINT> identity;
    std::weak_ptr<const UINT> lease;
    std::uint64_t epoch=0;
    UINT width=0,height=0;
};
struct Renderer::Impl {
    ComPtr<ID3D11Device5> host;
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<ID3D11ComputeShader> pack;
    ComPtr<ID3D11Buffer> zeros;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> ready11,done11;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12DescriptorHeap> views;
    std::vector<Pipeline> pipelines;
    std::vector<Buffers> constants;
    std::vector<BatchDraw> draws;
    std::vector<Sample> images;
    UINT activeClips=0;
    bool allowClip=false,painting=false,invalidated=false;
    Destinations destinations;
    ComPtr<ID3D12DescriptorHeap> rtHeap;
    std::vector<Seal> approval;
    std::shared_ptr<const UINT> identity;
    std::vector<std::shared_ptr<const Approved>> archive;
    std::shared_ptr<const Approved> currentPacket;
    void Prune() noexcept {
        archive.erase(std::remove_if(archive.begin(),archive.end(),
            [](const auto& p){return p->lease.expired();}),archive.end());
    }
    std::size_t packetOffset=0;
    bool Accepts(const Approved& p) const noexcept {
        return p.identity && p.identity==identity && p.epoch==geometry12::ticket && geometry12::Current() &&
               !p.rows.empty() && p.rows.size()<=D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE/paint::kChannels &&
               p.width && p.height;
    }
    UINT approvedWidth=0,approvedHeight=0,splitAfter=0;
    ComPtr<ID3D11Texture2D> stages[3];
    Target target;
    Atlas atlas;
    std::array<Slot,4> slots{};
    UINT64 serial=0;
    bool proof=false,active=false,broken=false;
    ID3D11DeviceContext* owner=nullptr;
    retire12::ReturnFence retirement;
    bool retiring=false;
    bool TryRetire(ID3D11DeviceContext* current) noexcept {
        if(!current || current!=owner || active)return false;
        retiring=true;
        return retirement.Poll(current,owner,dc.Get(),ready.Get(),ready11.Get(),done.Get(),serial);
    }
    bool Fence(ComPtr<ID3D12Fence>& fence,ComPtr<ID3D11Fence>& alias,Stats& s) noexcept {
        HANDLE handle=nullptr;
        MESH12_CHECK(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&fence)),"fence");
        MESH12_CHECK(device->CreateSharedHandle(fence.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"share fence");
        const auto hr=host->OpenSharedFence(handle,IID_PPV_ARGS(&alias));
        CloseHandle(handle);
        MESH12_CHECK(hr,"import fence");
        return true;
    }
    bool Init(ID3D11DeviceContext* original,Stats& s) noexcept {
        const auto runtime=post12::Runtime12();
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!serialize)return Fail(s,"DX12 runtime",E_NOINTERFACE);
        ComPtr<ID3D11Device> base;original->GetDevice(&base);
        MESH12_CHECK(original->QueryInterface(IID_PPV_ARGS(&dc)),"context4");
        MESH12_CHECK(base.As(&host),"device5");
        MESH12_CHECK(dx12::Hub::Acquire(base.Get(),device,queue),"shared hub");
        if(!Fence(ready,ready11,s) || !Fence(done,done11,s))return false;
        const auto level=base->GetFeatureLevel();
        const UINT flags=(base->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED) ?
            D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
        MESH12_CHECK(host->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                     nullptr,&isolated),"isolation");
        D3D12_ROOT_PARAMETER params[5]{};
        for(UINT i=0;i<2;++i) {
            params[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
            params[i].Descriptor={i,0};
            params[i].ShaderVisibility=D3D12_SHADER_VISIBILITY_VERTEX;
        }
        // Dynamic indexing in b1 must have an explicit hardware bound.
        // The root CBV b0 uses only the fixed first twelve vectors.
        const D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_CBV,1,1,0,0};
        params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable={1,&range};
        if(painting)params[0].ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;
        const D3D12_DESCRIPTOR_RANGE textures{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,painting ? paint::kChannels : 3u,0,0,0};
        const D3D12_DESCRIPTOR_RANGE sampler{D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,painting ? paint::kChannels : 1u,0,0,0};
        params[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[2].Descriptor={2,0};params[2].ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;
        params[3].ParameterType=params[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[3].DescriptorTable={1,&textures};params[4].DescriptorTable={1,&sampler};
        params[3].ShaderVisibility=params[4].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC sig{};
        sig.NumParameters=allowClip ? 5u : 2u;sig.pParameters=params;
        sig.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        ComPtr<ID3DBlob> code;
        MESH12_CHECK(serialize(&sig,D3D_ROOT_SIGNATURE_VERSION_1,&code,nullptr),"serialize");
        MESH12_CHECK(device->CreateRootSignature(0,code->GetBufferPointer(),code->GetBufferSize(),IID_PPV_ARGS(&root)),"root");
        code.Reset();
        MESH12_CHECK(D3DCompile(kPack,sizeof(kPack)-1,"mesh pack",nullptr,nullptr,"main","cs_5_0",
            D3DCOMPILE_WARNINGS_ARE_ERRORS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,nullptr),"pack compile");
        MESH12_CHECK(host->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&pack),"pack");
        D3D11_BUFFER_DESC zero{};zero.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        zero.ByteWidth=kAlignment;zero.Usage=D3D11_USAGE_IMMUTABLE;
        static constexpr unsigned char blank[kAlignment]{};
        const D3D11_SUBRESOURCE_DATA empty{blank,0,0};
        MESH12_CHECK(host->CreateBuffer(&zero,&empty,&zeros),"palette padding");
        D3D12_DESCRIPTOR_HEAP_DESC heap{};heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;heap.NumDescriptors=UINT(slots.size());
        MESH12_CHECK(device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&views)),"depth heaps");
        auto first=views->GetCPUDescriptorHandleForHeapStart();
        for(auto& slot:slots) {
            slot.view=first;
            first.ptr+=device->GetDescriptorHandleIncrementSize(heap.Type);
        }
        return !painting || InitOutputs(s);
    }
    bool MakePipeline(BatchDraw& draw,Stats& s) noexcept {
        for(auto& p:pipelines) {
            if(p.vs.Get()==draw.vs.Get() && p.ps.Get()==draw.ps.Get() && p.state.Same(draw.state) &&
               (!painting || p.colour.Same(draw.paint->state))) {
                draw.pso=p.native.Get();return true;
            }
        }
        const UINT kind=UINT(draw.state.kind);
        unsigned char vs[clip::kMaxVertex]{},ps[paint::kMaxPS]{};
        UINT size=draw.vertexType.bytes,pixelBytes=draw.pixel.bytes;
        if(!size || size>sizeof(vs) || !pixelBytes || pixelBytes>sizeof(ps) ||
           FAILED(draw.vs->GetPrivateData(kCode,&size,vs)) || size!=draw.vertexType.bytes ||
           FAILED(draw.ps->GetPrivateData(kCode,&pixelBytes,ps)) || pixelBytes!=draw.pixel.bytes)
            return Fail(s,"shader bytecode");
        const auto actual=painting ? paint::IdentifyVS(vs,size) : clip::IdentifyVS(vs,size);
        const auto pixel=painting ? paint::IdentifyPS(ps,pixelBytes).code : clip::IdentifyPS(ps,pixelBytes);
        if(actual.kind!=draw.state.kind || actual.family!=draw.pixel.family ||
           pixel.hash!=draw.pixel.hash)return Fail(s,"shader pair");
        Pipeline p{};p.state=draw.state;p.vs=draw.vs;p.ps=draw.ps;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature=root.Get();d.VS={vs,size};d.PS={ps,pixelBytes};
        d.SampleMask=0xffffffffu;d.SampleDesc.Count=1;d.DSVFormat=DXGI_FORMAT_D32_FLOAT;
        d.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        const auto& layout=draw.state.layout;
        D3D12_INPUT_ELEMENT_DESC elements[8]{};
        UINT n=0;
        auto attribute=[&](const char* name,Element value,UINT index=0u) {
            elements[n++]={name,index,value.format,0,value.offset,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0};
        };
        attribute("POSITION",layout.position);
        if(kind){attribute("BLENDWEIGHT",layout.weights);attribute("BLENDINDICES",layout.indices);}
        if(draw.pixel.NeedsNormal())attribute("NORMAL",layout.normal);
        if(draw.pixel.NeedsFrame()){attribute("BINORMAL",layout.binormal);attribute("TANGENT",layout.tangent);}
        if(draw.pixel.Clips())attribute("TEXCOORD",layout.uv);
        if(draw.pixel.ExtraUV())attribute("TEXCOORD",layout.uv2,1);
        d.InputLayout={elements,n};
        if(painting){p.colour=draw.paint->state;ColourPSO(d,p.colour);}
        auto& raster=d.RasterizerState;
        const auto& r=draw.state.raster;
        raster.FillMode=D3D12_FILL_MODE(r.FillMode);raster.CullMode=D3D12_CULL_MODE(r.CullMode);
        raster.FrontCounterClockwise=r.FrontCounterClockwise;raster.DepthBias=r.DepthBias;
        raster.DepthBiasClamp=r.DepthBiasClamp;raster.SlopeScaledDepthBias=r.SlopeScaledDepthBias;
        raster.DepthClipEnable=r.DepthClipEnable;raster.MultisampleEnable=r.MultisampleEnable;
        raster.AntialiasedLineEnable=r.AntialiasedLineEnable;
        auto& ds=d.DepthStencilState;
        ds.DepthEnable=TRUE;ds.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;
        ds.DepthFunc=D3D12_COMPARISON_FUNC(draw.state.test);
        ds.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        ds.BackFace=ds.FrontFace;
        MESH12_CHECK(device->CreateGraphicsPipelineState(&d,IID_PPV_ARGS(&p.native)),"PSO");
        try {pipelines.push_back(std::move(p));}catch(...){return Fail(s,"PSO list",E_OUTOFMEMORY);}
        draw.pso=pipelines.back().native.Get();
        return true;
    }
    bool StartDepth(ID3D11DepthStencilView* view,Stats& s) noexcept {
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};view->GetDesc(&dv);
        const bool array=dv.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
        if(dv.Format!=DXGI_FORMAT_D32_FLOAT || dv.Flags ||
           (array ? (!dv.Texture2DArray.ArraySize || dv.Texture2DArray.MipSlice) :
                    (dv.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2D || dv.Texture2D.MipSlice)))
            return Fail(s,"depth view");
        target.view=view;target.slice=array ? dv.Texture2DArray.FirstArraySlice : 0;
        ComPtr<ID3D11Resource> resource;view->GetResource(&resource);
        MESH12_CHECK(resource.As(&target.real),"D32 texture");
        D3D11_TEXTURE2D_DESC desc{};target.real->GetDesc(&desc);
        if(desc.Format!=DXGI_FORMAT_R32_TYPELESS || desc.MipLevels!=1 || desc.SampleDesc.Count!=1 ||
           desc.SampleDesc.Quality || target.slice>=desc.ArraySize)return Fail(s,"depth texture shape");
        target.width=desc.Width;target.height=desc.Height;
        if(proof && painting) {
            // Temporary colour/depth proof allocations plus one staging
            // stripe. Decline only if even those bytes exceed headroom.
            MEMORYSTATUSEX available{};available.dwLength=sizeof(available);
            const bool known=GlobalMemoryStatusEx(&available)!=FALSE;
            if(!ColourProofFits(desc.Width,desc.Height,splitAfter!=0,known,available.ullAvailPageFile))
                return Fail(s,"insufficient temporary proof memory",E_OUTOFMEMORY);
        }
        // A normal staging copy can agree bit-for-bit while a subsequent
        // D3D11 depth test still observes stale depth metadata after a
        // direct D3D12 write. The live DSV is never imported or bound on
        // the D3D12 queue. Only an isolated whole-slice transfer is shared.
        desc.ArraySize=1;desc.MiscFlags=post12::kSharedFlags;
        desc.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        // Slots retire allocator, descriptors and resource *references*.
        // They need not allocate separate copies of the same size. This
        // immediate context queues each return copy after Wait(done[n])
        // and before the next inbound copy and Signal(ready[n+1]).
        for(const auto& slot:slots)if(slot.transfer) {
            D3D11_TEXTURE2D_DESC cached{};slot.transfer->GetDesc(&cached);
            if(cached.Width==desc.Width && cached.Height==desc.Height){target.copy=slot.transfer;break;}
        }
        target.reused=target.copy!=nullptr;
        if(!target.copy) {
            MESH12_CHECK(host->CreateTexture2D(&desc,nullptr,&target.copy),"isolated depth");
            if(!post12::AttachShared(target.copy.Get()))return Fail(s,"isolated share");
        }
        if(!post12::BorrowShared(target.copy.Get(),device.Get(),&target.gpu))return Fail(s,"isolated depth alias");
        const auto d=target.gpu->GetDesc();
        if(d.Width!=desc.Width || d.Height!=desc.Height || d.Format!=desc.Format || d.SampleDesc.Count!=1 ||
           d.DepthOrArraySize!=1 || d.MipLevels!=1 || !(d.Flags&D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL))
            return Fail(s,"depth import");
        if(proof) {
            desc.MiscFlags=0;
            MESH12_CHECK(host->CreateTexture2D(&desc,nullptr,&target.returned),"proof return");
            desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            for(auto& stage:stages)MESH12_CHECK(host->CreateTexture2D(&desc,nullptr,&stage),"proof staging");
        }
        {
            Scope scope(dc.Get(),isolated.Get());
            dc->CopySubresourceRegion(target.copy.Get(),0,0,0,0,target.real.Get(),target.slice,nullptr);
            if(proof)dc->CopySubresourceRegion(stages[0].Get(),0,0,0,0,target.real.Get(),target.slice,nullptr);
        }
        return true;
    }
    bool Freeze(ComPtr<ID3D11Buffer>& copy,UINT& capacity,ID3D11Buffer* source,UINT size,Stats& s) noexcept {
        if(!copy || capacity!=size) {
            copy.Reset();
            D3D11_BUFFER_DESC b{};b.ByteWidth=size;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            MESH12_CHECK(host->CreateBuffer(&b,nullptr,&copy),"constant snapshot");
            capacity=size;
        }
        // Rigid meshes overwrite the same binding between siblings.
        // A retained interface alone does not retain its old contents.
        dc->CopyResource(copy.Get(),source);
        return true;
    }
#include "gpufx_mesh12_blocks.inc"
#include "gpufx_mesh12_clip.inc"
#include "gpufx_mesh12_paint.inc"
    bool Capture(UINT count,Stats& s,unsigned origin) noexcept {
        retirement.touched=true;
        BatchDraw d{};d.count=count;d.origin=origin;
        if(!count || count%3)return Fail(s,"index count");
        dc->VSGetShader(&d.vs,nullptr,nullptr);dc->PSGetShader(&d.ps,nullptr,nullptr);
        if(painting) {
            paint::Pixel program{};
            if(!Read(d.vs.Get(),paint::kTypeColour,d.vertexType) || d.vertexType.kind>=Kind::count ||
               !Read(d.ps.Get(),paint::kTypeColour,program) || program.code.family!=d.vertexType.family ||
               !program.textures || program.textures+UINT(program.code.Structured())>paint::kChannels) {
                if(!proof)s.rebind="technique";
                return Fail(s,"deferred technique");
            }
            d.paint.reset(new(std::nothrow) ColourBindings);
            if(!d.paint)return Fail(s,"colour bindings",E_OUTOFMEMORY);
            d.paint->count=program.textures;d.pixel=program.code;
        } else {
            if(!Read(d.vs.Get(),kType,d.vertexType) || d.vertexType.kind>=Kind::count)return Fail(s,"vertex technique");
            if(!Read(d.ps.Get(),kType,d.pixel) || d.pixel.family!=d.vertexType.family)return Fail(s,"pixel technique");
        }
        if(d.pixel.Clips() && !allowClip)return Fail(s,"cutout material");
        d.state.kind=d.vertexType.kind;
        ComPtr<ID3D11GeometryShader> gs;ComPtr<ID3D11DomainShader> ds;ComPtr<ID3D11HullShader> hs;
        dc->GSGetShader(&gs,nullptr,nullptr);dc->DSGetShader(&ds,nullptr,nullptr);dc->HSGetShader(&hs,nullptr,nullptr);
        if(gs || ds || hs)return Fail(s,"extra shader");
        BOOL value=FALSE;ComPtr<ID3D11Predicate> pred;dc->GetPredication(&pred,&value);
        if(pred)return Fail(s,"predication");
        ID3D11Buffer* streams[D3D11_SO_BUFFER_SLOT_COUNT]{};
        dc->SOGetTargets(D3D11_SO_BUFFER_SLOT_COUNT,streams);
        bool stream=false;
        for(auto* buffer:streams)if(buffer){buffer->Release();stream=true;}
        if(stream)return Fail(s,"stream output");
        ID3D11RenderTargetView* rt[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
        ComPtr<ID3D11DepthStencilView> view;
        dc->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT,rt,&view);
        ComPtr<ID3D11RenderTargetView> held[8];
        bool colour=false;
        for(unsigned i=0;i<8;++i)if(rt[i]){held[i].Attach(rt[i]);colour=true;}
        if(colour!=painting || !view || (target.view && view.Get()!=target.view.Get()))return Fail(s,"colour or DSV changed");
        UINT mask=0;ComPtr<ID3D11BlendState> blend;
        FLOAT factors[4]{};
        dc->OMGetBlendState(&blend,painting ? factors : nullptr,&mask);
        D3D11_BLEND_DESC b{};if(blend)blend->GetDesc(&b);
        if(!(mask&1) || b.AlphaToCoverageEnable)return Fail(s,"coverage state");
        if(painting && !ColourStateOf(d,blend.Get(),b,mask,factors,s))return false;
        dc->OMGetDepthStencilState(&d.depth,nullptr);
        D3D11_DEPTH_STENCIL_DESC test{};
        test.DepthEnable=TRUE;test.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;test.DepthFunc=D3D11_COMPARISON_LESS;
        if(d.depth)d.depth->GetDesc(&test);
        if(test.StencilEnable || !test.DepthEnable || test.DepthWriteMask!=D3D11_DEPTH_WRITE_MASK_ALL)
            return Fail(s,"depth write");
        d.state.test=test.DepthFunc;
        dc->RSGetState(&d.raster);
        auto& r=d.state.raster;
        r.CullMode=D3D11_CULL_BACK;r.FillMode=D3D11_FILL_SOLID;r.DepthClipEnable=TRUE;
        if(d.raster) {
            d.raster->GetDesc(&r);
            ComPtr<ID3D11RasterizerState2> more;
            if(SUCCEEDED(d.raster.As(&more))) {
                D3D11_RASTERIZER_DESC2 rd{};more->GetDesc2(&rd);
                if(rd.ForcedSampleCount || rd.ConservativeRaster!=D3D11_CONSERVATIVE_RASTERIZATION_MODE_OFF)
                    return Fail(s,"extended raster");
            }
        }
        UINT viewsCount=1;dc->RSGetViewports(&viewsCount,&d.viewport);
        if(viewsCount!=1 || r.ScissorEnable || !(d.viewport.Width>0) || !(d.viewport.Height>0))
            return Fail(s,"viewport");
        dc->IAGetInputLayout(&d.layout);
        if(!Read(d.layout.Get(),kLayout,d.state.layout))return Fail(s,"untagged layout");
        D3D11_PRIMITIVE_TOPOLOGY topology{};
        dc->IAGetPrimitiveTopology(&topology);
        UINT vo=0,io=0;
        dc->IAGetVertexBuffers(0,1,&d.vb,&d.stride,&vo);dc->IAGetIndexBuffer(&d.ib,&d.index,&io);
        if(topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST || vo || io || !d.vb || !d.ib ||
           (d.index!=DXGI_FORMAT_R16_UINT && d.index!=DXGI_FORMAT_R32_UINT) ||
           !d.state.layout.Valid(d.state.kind,d.stride) ||
           !clip::Valid(d.pixel,d.state.layout,d.stride))return Fail(s,"IA");
        D3D11_BUFFER_DESC vb{},ib{};d.vb->GetDesc(&vb);d.ib->GetDesc(&ib);
        if(vb.BindFlags!=D3D11_BIND_VERTEX_BUFFER || ib.BindFlags!=D3D11_BIND_INDEX_BUFFER ||
           vb.Usage==D3D11_USAGE_DYNAMIC || ib.Usage==D3D11_USAGE_DYNAMIC || vb.ByteWidth<d.stride ||
           count>ib.ByteWidth/(d.index==DXGI_FORMAT_R16_UINT ? 2u : 4u))return Fail(s,"geometry bounds");
        d.vbBytes=vb.ByteWidth;d.ibBytes=ib.ByteWidth;
        ComPtr<ID3D11Buffer> camera,pose;
        UINT start[2]{},lengths[2]{};
        dc->VSGetConstantBuffers1(0,1,&camera,start,lengths);
        dc->VSGetConstantBuffers1(1,1,&pose,start+1,lengths+1);
        if(!camera || !pose || start[0] || start[1])return Fail(s,"constants");
        D3D11_BUFFER_DESC cb{},cb1{};camera->GetDesc(&cb);pose->GetDesc(&cb1);
        if(cb.BindFlags!=D3D11_BIND_CONSTANT_BUFFER || cb1.BindFlags!=D3D11_BIND_CONSTANT_BUFFER ||
           cb.ByteWidth<192 || cb.ByteWidth>65536 || !cb1.ByteWidth || cb1.ByteWidth>kPaletteBytes ||
           (d.state.kind==Kind::rigid && cb1.ByteWidth!=64) || (cb1.ByteWidth&15u) ||
           lengths[0]<cb.ByteWidth/16u || lengths[1]<cb1.ByteWidth/16u)return Fail(s,"constant extent");
        if(painting) {
            ComPtr<ID3D11Buffer> psCamera;
            UINT first=0,length=0;
            dc->PSGetConstantBuffers1(0,1,&psCamera,&first,&length);
            if(psCamera.Get()!=camera.Get() || first || cb.ByteWidth<336 || length<cb.ByteWidth/16)
                return Fail(s,"colour camera");
        }
        if(!MakePipeline(d,s))return false;
        const auto ix=draws.size();
        try {
            if(constants.size()<=ix)constants.resize(ix+1);
        }catch(...){return Fail(s,"constant list",E_OUTOFMEMORY);}
        auto& frozen=constants[ix];
        if(!Freeze(frozen.b0,frozen.system,camera.Get(),cb.ByteWidth,s) ||
           !Freeze(frozen.b1,frozen.palette,pose.Get(),cb1.ByteWidth,s))return false;
        if(!SnapshotMaterial(d,frozen,s))return false;
        if(painting) {
            if(!CaptureColours(d,s))return false;
            if(!proof) {
                const auto& rows=currentPacket ? currentPacket->rows : approval;
                const auto local=ix-packetOffset;
                s.rebind=local>=rows.size() ? "draws" : rows[local].Changed(d,frozen,s);
                if(s.rebind)return Fail(s,"unqualified colour binding");
            }
        }
        if(!Admit(d,frozen,view.Get(),rt,s))return false;
        activeClips+=draws.back().pixel.Clips();
        if(proof) {
            dc->DrawIndexed(count,0,0);
            coverage::geometry::Original(origin);
            if(painting && splitAfter && draws.size()==splitAfter) {
                // The stock draw has executed at its original site.
                // Preserve only RT0 at the verified model boundary.
                Scope scope(dc.Get(),isolated.Get());
                dc->CopyResource(destinations.middle.Get(),destinations.real[0].Get());
                destinations.sampled=true;
            }
        }
        return true;
    }
    // The only deferred writes between these two verified LOD boundaries
    // are constants. Restore the D3D11 pipeline after the exact, ordered
    // run, before any unsupported draw or the next material callback.
    void Replay() noexcept {
        Scope scope(dc.Get(),isolated.Get());
        ID3D11RenderTargetView* outputs[7]{};
        if(painting)for(UINT i=0;i<7;++i)outputs[i]=destinations.views[i].Get();
        dc->OMSetRenderTargets(painting ? 7u : 0u,painting ? outputs : nullptr,target.view.Get());
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const UINT offset=0;
        for(std::size_t i=0;i<draws.size();++i) {
            const auto& d=draws[i];
            dc->OMSetDepthStencilState(d.depth.Get(),0);
            dc->RSSetState(d.raster.Get());dc->RSSetViewports(1,&d.viewport);
            dc->VSSetShader(d.vs.Get(),nullptr,0);dc->PSSetShader(d.ps.Get(),nullptr,0);
            ID3D11Buffer* cb[]{constants[i].b0.Get(),constants[i].b1.Get()};
            dc->VSSetConstantBuffers(0,2,cb);
            if(d.material) {
                const auto& m=*d.material;
                const auto& frozen=constants[i].material;
                if(d.pixel.VertexConstants())dc->VSSetConstantBuffers(2,1,frozen.constants.GetAddressOf());
                dc->PSSetConstantBuffers(2,1,frozen.constants.GetAddressOf());
                dc->PSSetShaderResources(d.pixel.texture,1,m.colour.GetAddressOf());
                if(d.pixel.Structured())dc->PSSetShaderResources(painting ? d.paint->count : 1u,1,m.parts.GetAddressOf());
                dc->PSSetSamplers(0,1,m.sampler.GetAddressOf());
                if(painting) {
                    dc->OMSetBlendState(d.paint->blend.Get(),d.paint->factors,d.paint->state.samples);
                    dc->PSSetConstantBuffers(0,1,cb);
                    for(UINT j=1;j<d.paint->count;++j) {
                        const auto& layer=Channel(d,j);
                        dc->PSSetShaderResources(j,1,layer.colour.GetAddressOf());
                        dc->PSSetSamplers(j,1,layer.sampler.GetAddressOf());
                    }
                }
            }
            dc->IASetInputLayout(d.layout.Get());
            dc->IASetVertexBuffers(0,1,d.vb.GetAddressOf(),&d.stride,&offset);
            dc->IASetIndexBuffer(d.ib.Get(),d.index,0);
            dc->DrawIndexed(d.count,0,0);
            coverage::geometry::Original(d.origin);
        }
    }
    // Reuse one DX11 scratch buffer and one DX12 geometry buffer.
    // Every ordered page has distinct cross-API storage until all pages
    // have been consumed. The whole run needs one pair of fence signals.
    Placement placement;
    std::vector<Page> pages;
    std::vector<Sheet> sheets;
    UINT packedBytes=0;
    bool closed=false;

    void Invalidate(std::size_t page) noexcept {
        const auto completed=done->GetCompletedValue();
        for(auto& slot:slots)if(slot.pages.size()>page) {
            slot.rows=0;
            // The slot pins the old generation if it is still executing.
            // Never resize or release memory that a submitted list names.
            if(slot.done<=completed)slot.ReleaseTransfer();
        }
    }
    bool Grow(std::size_t page,UINT rows,Stats& s) noexcept {
        try {if(sheets.size()<=page)sheets.resize(page+1);}
        catch(...){return Fail(s,"page table",E_OUTOFMEMORY);}
        auto& sheet=sheets[page];
        if(sheet.capacity>=rows && atlas.capacity>=rows)return true;
        UINT amount=1;while(amount<rows)amount*=2;
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};
        d.MipLevels=d.DepthOrArraySize=1;d.SampleDesc.Count=1;
        if(atlas.capacity<rows) {
            Atlas fresh{};
            D3D11_BUFFER_DESC buffer{};
            buffer.ByteWidth=amount*kPitch;buffer.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            buffer.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
            MESH12_CHECK(host->CreateBuffer(&buffer,nullptr,&fresh.raw),"transfer buffer");
            D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format=DXGI_FORMAT_R32_TYPELESS;srv.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;
            srv.BufferEx.NumElements=amount*kWidth;srv.BufferEx.Flags=D3D11_BUFFEREX_SRV_FLAG_RAW;
            MESH12_CHECK(host->CreateShaderResourceView(fresh.raw.Get(),&srv,&fresh.source),"raw SRV");
            d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=buffer.ByteWidth;d.Height=1;
            d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            MESH12_CHECK(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COMMON,
                         nullptr,IID_PPV_ARGS(&fresh.geometry)),"native geometry");
            Invalidate(0);fresh.capacity=amount;atlas=std::move(fresh);
        }
        if(sheet.capacity>=rows)return true;
        Sheet fresh{};
        d.Width=kWidth;d.Height=amount;d.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Format=DXGI_FORMAT_R32_UINT;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS|D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET|
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        MESH12_CHECK(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_SHARED,&d,D3D12_RESOURCE_STATE_COMMON,
                     nullptr,IID_PPV_ARGS(&fresh.shared)),"shared atlas");
        HANDLE handle=nullptr;
        MESH12_CHECK(device->CreateSharedHandle(fresh.shared.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"shared handle");
        const auto hr=host->OpenSharedResource1(handle,IID_PPV_ARGS(&fresh.texture));
        CloseHandle(handle);
        MESH12_CHECK(hr,"atlas import");
        MESH12_CHECK(host->CreateUnorderedAccessView(fresh.texture.Get(),nullptr,&fresh.packed),"atlas UAV");
        Invalidate(page);fresh.capacity=amount;sheet=std::move(fresh);
        return true;
    }
    void Place(BatchDraw& d,const Buffers& cb) noexcept {
        auto& cursor=placement.cursor;
        d.system=UINT(cursor);cursor=(cursor+cb.system+255)&~UINT64(255);
        d.palette=UINT(cursor);cursor+=d.paletteBytes;
        if(d.material) {
            auto& material=*d.material;
            material.constantOffset=UINT(cursor);
            cursor=(cursor+cb.material.bytes+255)&~UINT64(255);
            if(material.parts) {
                material.maskOffset=UINT(cursor);
                cursor=(cursor+cb.material.partBytes+3)&~UINT64(3);
            }
        }
        d.vertex=placement.Put(d.vb.Get(),d.vbBytes,d.newVertex);
        d.indices=placement.Put(d.ib.Get(),d.ibBytes,d.newIndex);
        cursor=(cursor+255)&~UINT64(255);
    }
    bool Admit(BatchDraw& d,const Buffers& cb,ID3D11DepthStencilView* view,
               ID3D11RenderTargetView* const* rt,Stats& s) noexcept {
        d.paletteBytes=PaletteSpan(cb.palette);
        if(!d.paletteBytes)return Fail(s,"palette extent");
        const auto count=draws.size();
        bool next=pages.empty();
        Place(d,cb);
        if(!next && !PageFits(placement.cursor)) {
            // Duplicate geometry from an older page must be emitted
            // again. The next draw must never read a previous page's VA.
            next=true;
            placement={};
            Place(d,cb);
        }
        if(!PageFits(placement.cursor)) {
            s.requiredBytes=placement.cursor;
            return Fail(s,"single mesh exceeds transfer page");
        }
        const UINT rows=UINT((placement.cursor+kPitch-1)/kPitch);
        const UINT64 total=UINT64(packedBytes)-(next ? 0u : pages.back().rows*kPitch)+UINT64(rows)*kPitch;
        if(total>UINT_MAX)return Fail(s,"transfer accounting limit");
        const auto page=next ? pages.size() : pages.size()-1;
        // Reserve before claiming this draw. Any failure leaves previous
        // page endpoints intact, so End can submit the accepted prefix.
        if(!Grow(page,rows,s))return false;
        // No DSV transfer for an unsupported first draw. An already
        // accepted prefix keeps its original, pre-run depth seed.
        if(!target.view && !StartDepth(view,s))return false;
        if(painting && !DestinationsOf(rt,s))return false;
        try {
            if(next)pages.push_back({count,count});
            draws.push_back(std::move(d));
        }catch(...) {
            if(pages.size()>page && pages.back().end==count && pages.back().first==count)pages.pop_back();
            return Fail(s,"page allocation",E_OUTOFMEMORY);
        }
        auto& data=pages.back();
        data.end=count+1;data.rows=rows;data.bytes=placement.cursor;
        data.savedGeometry=placement.saved;
        if(draws.back().state.kind!=Kind::rigid)data.savedPalette+=kPaletteBytes-draws.back().paletteBytes;
        packedBytes=UINT(total);
        return true;
    }
    void Distribution(Stats& s) const noexcept {
        s.pages=UINT(pages.size());s.bytes=packedBytes;s.textures=UINT(images.size());
        for(const auto& page:pages) {
            s.savedGeometry+=page.savedGeometry;s.savedPalette+=page.savedPalette;
            s.savedTransfer+=((page.bytes+page.savedPalette+kPitch-1)/kPitch-page.rows)*kPitch;
        }
        for(const auto& d:draws) {
            ++s.draws;s.indices+=d.count;s.kinds|=1u<<UINT(d.state.kind);
            if(!painting && d.material)++s.clipped;
        }
    }
    void Pack() noexcept {
        auto copy=[&](UINT offset,ID3D11Buffer* buffer) {
            dc->CopySubresourceRegion(atlas.raw.Get(),0,offset,0,0,buffer,0,nullptr);
        };
        for(const auto& texture:images)CopySample(texture);
        for(std::size_t p=0;p<pages.size();++p) {
            const auto& page=pages[p];
            for(std::size_t i=page.first;i<page.end;++i) {
                const auto& d=draws[i];const auto& cb=constants[i];
                copy(d.system,cb.b0.Get());
                // The dynamic CBV is bounded. Zero only the tail
                // inside the descriptor which precedes the next object.
                if(d.state.kind!=Kind::rigid && cb.palette<d.paletteBytes) {
                    const D3D11_BOX pad{0,0,0,d.paletteBytes-cb.palette,1,1};
                    dc->CopySubresourceRegion(atlas.raw.Get(),0,d.palette+cb.palette,0,0,zeros.Get(),0,&pad);
                }
                copy(d.palette,cb.b1.Get());
                if(d.material) {
                    copy(d.material->constantOffset,cb.material.constants.Get());
                    if(d.material->parts)copy(d.material->maskOffset,cb.material.parts.Get());
                }
                if(d.newVertex)copy(d.vertex,d.vb.Get());
                if(d.newIndex)copy(d.indices,d.ib.Get());
            }
            // ClearState unbinds the SRV before reusing raw for another
            // page. All writes are in one immediate-context stream.
            dc->CSSetShader(pack.Get(),nullptr,0);
            dc->CSSetShaderResources(0,1,atlas.source.GetAddressOf());
            dc->CSSetUnorderedAccessViews(0,1,sheets[p].packed.GetAddressOf(),nullptr);
            dc->Dispatch(kWidth/64,page.rows,1);
            coverage::geometry::Pack(proof);
            dc->ClearState();
        }
    }
    bool Record(Slot& slot,UINT rows,Stats& s) noexcept {
        slot.rows=0;
        slot.commands.clear();slot.masks.clear();
        try {
            slot.scratch=atlas;slot.pages=pages;
            slot.sheets.assign(sheets.begin(),sheets.begin()+pages.size());
            slot.commands.reserve(draws.size());slot.masks.reserve(activeClips);
            for(std::size_t i=0;i<draws.size();++i) {
                const auto& draw=draws[i];
                slot.commands.emplace_back(draw);
                if(draw.material)slot.masks.emplace_back(*draw.material,UINT(i));
            }
        }catch(...){return Fail(s,"binding list",E_OUTOFMEMORY);}
        const UINT width=painting ? paint::kChannels+1 : activeClips ? 4u : 1u;
        const UINT samplers=painting ? paint::kChannels : 1u;
        const UINT descriptors=width*UINT(draws.size());
        if(slot.capacity<descriptors) {
            slot.palettes.Reset();slot.capacity=0;
            D3D12_DESCRIPTOR_HEAP_DESC desc{};
            desc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;desc.NumDescriptors=descriptors;
            desc.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            MESH12_CHECK(device->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&slot.palettes)),"palette heap");
            slot.capacity=desc.NumDescriptors;
        }
        slot.materials.clear();
        if(activeClips) {
            if(slot.samplerCapacity<activeClips*samplers) {
                slot.samplers.Reset();slot.samplerCapacity=0;
                D3D12_DESCRIPTOR_HEAP_DESC desc{};
                desc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;desc.NumDescriptors=activeClips*samplers;
                desc.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                MESH12_CHECK(device->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&slot.samplers)),"sampler heap");
                slot.samplerCapacity=desc.NumDescriptors;
            }
            try {
                slot.materials.reserve(images.size());
                for(const auto& texture:images)slot.materials.push_back(texture.image);
            }catch(...){return Fail(s,"texture lifetime",E_OUTOFMEMORY);}
        }
        constexpr UINT slice=0;
        slot.depth=target.gpu;slot.transfer=target.copy;
        D3D12_DEPTH_STENCIL_VIEW_DESC view{};
        view.Format=DXGI_FORMAT_D32_FLOAT;view.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(slot.depth.Get(),&view,slot.view);
        constexpr auto direct=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(!slot.allocator)MESH12_CHECK(device->CreateCommandAllocator(direct,IID_PPV_ARGS(&slot.allocator)),"allocator");
        else MESH12_CHECK(slot.allocator->Reset(),"allocator reset");
        if(!slot.list) {
            MESH12_CHECK(device->CreateCommandList(0,direct,slot.allocator.Get(),nullptr,IID_PPV_ARGS(&slot.list)),"list");
        } else MESH12_CHECK(slot.list->Reset(slot.allocator.Get(),nullptr),"list reset");
        auto* list=slot.list.Get();
        constexpr auto common=D3D12_RESOURCE_STATE_COMMON,src=D3D12_RESOURCE_STATE_COPY_SOURCE;
        constexpr auto dst=D3D12_RESOURCE_STATE_COPY_DEST,depth=D3D12_RESOURCE_STATE_DEPTH_WRITE;
        const auto read=D3D12_RESOURCE_STATE_INDEX_BUFFER|D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER|
            (activeClips ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COMMON);
        dx12::BarrierBatch<32> barriers;
        auto* geometry=slot.scratch.geometry.Get();
        barriers.Transition(list,slot.depth.Get(),common,depth,slice);
        const auto gpu=geometry->GetGPUVirtualAddress();
        list->SetGraphicsRootSignature(root.Get());
        ID3D12DescriptorHeap* heaps[]{slot.palettes.Get(),slot.samplers.Get()};
        list->SetDescriptorHeaps(activeClips ? 2u : 1u,heaps);
        D3D12_CPU_DESCRIPTOR_HANDLE sampler{};
        D3D12_GPU_DESCRIPTOR_HANDLE sampleTable{};
        const auto sampleIncrement=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        if(painting) {
            for(UINT i=0;i<7;++i) {
                slot.rt.resources[i]=destinations.output[i];
                auto* output=slot.rt.resources[i].Get();
                device->CreateRenderTargetView(output,nullptr,slot.rt.views[i]);
                barriers.Transition(list,output,common,D3D12_RESOURCE_STATE_RENDER_TARGET);
            }
        }
        if(activeClips) {
            sampler=slot.samplers->GetCPUDescriptorHandleForHeapStart();
            sampleTable=slot.samplers->GetGPUDescriptorHandleForHeapStart();
            for(const auto& texture:slot.materials)SampleBarrier(list,texture,barriers);
        }
        barriers.Flush(list);
        auto cb=slot.palettes->GetCPUDescriptorHandleForHeapStart();
        auto table=slot.palettes->GetGPUDescriptorHandleForHeapStart();
        const auto increment=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        if(painting)list->OMSetRenderTargets(7,slot.rt.views,FALSE,&slot.view);
        else list->OMSetRenderTargets(0,nullptr,FALSE,&slot.view);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const D3D12_RECT clip{0,0,LONG(target.width),LONG(target.height)};
        list->RSSetScissorRects(1,&clip);
        ID3D12PipelineState* bound=nullptr;
        std::size_t page=0;
        for(std::size_t i=0;i<slot.commands.size();++i) {
            if(page<slot.pages.size() && i==slot.pages[page].first) {
                // Finish every read of the preceding page before the
                // same GPU addresses are repopulated. The DSV and MRTs
                // remain bound across this transition.
                auto* input=slot.sheets[page].shared.Get();
                const UINT height=slot.pages[page].rows;
                barriers.Transition(list,input,common,src);
                barriers.Transition(list,geometry,page ? read : common,dst);
                barriers.Flush(list);
                D3D12_TEXTURE_COPY_LOCATION from{},to{};
                from.pResource=input;from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                to.pResource=geometry;to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                to.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,kWidth,height,1,kPitch};
                const D3D12_BOX region{0,0,0,kWidth,height,1};
                list->CopyTextureRegion(&to,0,0,0,&from,&region);
                barriers.Transition(list,input,src,common);
                barriers.Transition(list,geometry,dst,read);
                barriers.Flush(list);
                ++page;
            }
            const auto& d=slot.commands[i];
            if(bound!=d.pso){list->SetPipelineState(d.pso);bound=d.pso;}
            const auto& v=d.viewport;
            const D3D12_VIEWPORT vp{v.TopLeftX,v.TopLeftY,v.Width,v.Height,v.MinDepth,v.MaxDepth};
            list->RSSetViewports(1,&vp);
            const D3D12_VERTEX_BUFFER_VIEW vertex{gpu+d.vertex,d.vbBytes,d.stride};
            const D3D12_INDEX_BUFFER_VIEW index{gpu+d.indices,d.ibBytes,d.index};
            list->IASetVertexBuffers(0,1,&vertex);list->IASetIndexBuffer(&index);
            const D3D12_CONSTANT_BUFFER_VIEW_DESC desc{gpu+d.palette,d.paletteBytes};
            device->CreateConstantBufferView(&desc,cb);
            list->SetGraphicsRootConstantBufferView(0,gpu+d.system);
            list->SetGraphicsRootDescriptorTable(1,table);
            if(draws[i].material) {
                if(painting)WriteColours(draws[i],list,gpu,cb,table,sampler,sampleTable,increment,sampleIncrement);
                else WriteMaterial(draws[i],*draws[i].material,list,gpu,cb,table,sampler,sampleTable,increment);
                sampler.ptr+=sampleIncrement*samplers;sampleTable.ptr+=sampleIncrement*samplers;
            }
            cb.ptr+=width*increment;table.ptr+=width*increment;
            list->DrawIndexedInstanced(d.count,1,0,0,0);
        }
        for(const auto& texture:slot.materials)
            barriers.Transition(list,texture.texture.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,common);
        if(painting)for(auto& colour:slot.rt.resources)
            barriers.Transition(list,colour.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,common);
        barriers.Transition(list,slot.depth.Get(),depth,common,slice);
        barriers.Transition(list,geometry,read,common);
        barriers.Flush(list);
        MESH12_CHECK(list->Close(),"close");
        // Private proof targets are released after comparison. Live
        // commands can be reused only while the complete material seal,
        // MRT identities, geometry layout and blend factors all match.
        slot.rows=painting && proof ? 0u : rows;
        return true;
    }
    bool Compare(Stats& s) noexcept {
        dc->CopySubresourceRegion(stages[1].Get(),0,0,0,0,target.real.Get(),target.slice,nullptr);
        dc->CopySubresourceRegion(stages[2].Get(),0,0,0,0,target.returned.Get(),0,nullptr);
        D3D11_MAPPED_SUBRESOURCE maps[3]{};
        for(unsigned i=0;i<3;++i) {
            const auto hr=dc->Map(stages[i].Get(),0,D3D11_MAP_READ,0,&maps[i]);
            if(FAILED(hr)) {
                for(unsigned j=0;j<i;++j)dc->Unmap(stages[j].Get(),0);
                return Fail(s,"proof readback",hr);
            }
        }
        auto row=[&](unsigned i,unsigned y) {
            auto* base=static_cast<const unsigned char*>(maps[i].pData);
            return reinterpret_cast<const UINT*>(base+std::size_t(y)*maps[i].RowPitch);
        };
        for(UINT y=0;y<s.height;++y) {
            const auto* a=row(0,y);const auto* b=row(1,y);const auto* c=row(2,y);
            for(UINT x=0;x<s.width;++x) {
                s.changed11+=a[x]!=b[x];s.changed12+=a[x]!=c[x];
                if(b[x]!=c[x] && !s.different++) {
                    s.x=x;s.y=y;s.reference=b[x];s.candidate=c[x];
                }
            }
        }
        for(auto& stage:stages)dc->Unmap(stage.Get(),0);
        s.compared=true;
        return true;
    }
    bool Submit(Stats& s) noexcept {
        const UINT rows=s.bytes/kPitch;
        const auto completed=done->GetCompletedValue();
        if(completed==UINT64_MAX)return Fail(s,"removed during capture",DXGI_ERROR_DEVICE_REMOVED);
        Slot* choice=nullptr;
        for(auto& candidate:slots) {
            if(candidate.done>completed)continue;
            if(!(painting && proof) &&
               candidate.Matches(target.gpu.Get(),rows,draws,images,painting ? &destinations : nullptr,pages)) {
                choice=&candidate;s.reusedCommands=true;break;
            }
            if(!choice || candidate.done<choice->done)choice=&candidate;
        }
        if(!choice)return Fail(s,"ring busy",DXGI_ERROR_WAS_STILL_DRAWING);
        auto& slot=*choice;
        if(!s.reusedCommands && !Record(slot,rows,s))return false;
        Scope scope(dc.Get(),isolated.Get());
        Pack();
        const auto next=serial+1;
        MESH12_CHECK(dc->Signal(ready11.Get(),next),"producer signal");
        dc->Flush();
        MESH12_CHECK(queue->Wait(ready.Get(),next),"producer wait");
        ID3D12CommandList* lists[]{slot.list.Get()};
        // From ExecuteCommandLists onward the existing consumer must
        // complete its handoff. Before it, cancellation is replayable.
        if(!geometry12::Current()){s.interrupted=true;return false;}
        queue->ExecuteCommandLists(1,lists);
        retirement.unconfirmed=true;
        // The GPU owns an independent DSV. A qualified colour run,
        // however, has already taken ownership of all live MRT writes.
        s.executed=true;
        MESH12_CHECK(queue->Signal(done.Get(),next),"consumer signal");
        serial=slot.done=next;
        retirement.unconfirmed=false;
        // Now that the upload command list is queued on the shared FIFO queue,
        // cache immutable DX12 textures on their source D3D11 textures so
        // subsequent submits skip the D3D11->DX12 multi-hop copy completely.
        for(const auto& item:images) {
            if(item.cacheImmutable && item.original && item.image.texture)
                (void)item.original->SetPrivateDataInterface(kImmutableTexture12,item.image.texture.Get());
        }
        const auto wait=dc->Wait(done11.Get(),next);
        if(FAILED(wait)) {
            // Complete a submitted write before releasing the host
            // surface on the exceptional interop failure path.
            if(SUCCEEDED(device->GetDeviceRemovedReason()))done->SetEventOnCompletion(next,nullptr);
            return Fail(s,"consumer wait",wait);
        }
        // This D3D11 write invalidates the host driver's own hierarchical
        // depth state before the next opaque, far or cutout object.
        dc->CopySubresourceRegion(proof ? target.returned.Get() : target.real.Get(),proof ? 0 : target.slice,
                                  0,0,0,target.copy.Get(),0,nullptr);
        s.copiedDepth=true;
        if(!proof)return true;
        if(!Compare(s))return false;
        if(painting) {
            for(auto& output:slot.rt.resources)output.Reset();
            if(!CompareColours(s))return false;
            Approve(s);
        }
        return true;
    }
    void Clear() noexcept {
        active=false;draws.clear();images.clear();activeClips=splitAfter=0;target=Target{};
        closed=false;pages.clear();packedBytes=0;placement={};
        for(auto& stage:stages)stage.Reset();
        if(painting)destinations=Destinations{};
        currentPacket.reset();packetOffset=0;
    }
};
Renderer::Renderer() noexcept=default;
Renderer::~Renderer() noexcept=default;
bool Renderer::Begin(ID3D11DeviceContext* dc,bool proof,Stats& s,bool allowClip,bool reserve) noexcept {
    return Start(dc,proof,s,allowClip,false,reserve);
}
bool Renderer::BeginColour(ID3D11DeviceContext* dc,bool proof,Stats& s,UINT split) noexcept {
    if(split && (!proof || split>=D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE/paint::kChannels))
        return Fail(s,"invalid proof split");
    if(!Start(dc,proof,s,true,true))return false;
    state_->splitAfter=split;
    return true;
}
bool Renderer::ColourQualified() const noexcept {
    return state_ && state_->painting && !state_->retiring && !state_->invalidated &&
           !state_->broken && !state_->approval.empty();
}
bool Renderer::SaveColour(Certificate& packet) noexcept {
    if(!ColourQualified() || state_->active || !geometry12::Current() || !state_->proof)return false;
    auto& r=*state_.Get();
    try {
        if(!r.identity)r.identity=std::make_shared<UINT>(0u);
        auto result=std::make_shared<Approved>();
        result->identity=r.identity;result->epoch=geometry12::ticket;
        result->width=r.approvedWidth;result->height=r.approvedHeight;
        auto lease=std::make_shared<UINT>(0u);
        result->lease=lease;
        r.Prune();r.archive.push_back(result);
        result->rows.swap(r.approval);
        packet.packet_=result;packet.lease_=std::move(lease);
    }catch(...) {return false;}
    return true;
}
bool Renderer::BeginVerified(ID3D11DeviceContext* dc,const Certificate& packet,Stats& s) noexcept {
    const auto p=packet.packet_.lock();
    if(!p || !packet.lease_ || p->lease.lock()!=packet.lease_) {
        s.rebind="expired";return Fail(s,"empty model certificate");
    }
    if(!Start(dc,false,s,true,true,false,p.get()))return false;
    auto& r=*state_.Get();
    r.approvedWidth=p->width;r.approvedHeight=p->height;
    r.currentPacket=p;r.packetOffset=0;
    return true;
}
bool Renderer::AppendVerified(const Certificate& packet) noexcept {
    const auto stored=packet.packet_.lock();
    if(!stored || !packet.lease_ || stored->lease.lock()!=packet.lease_ || !state_)return false;
    auto& r=*state_.Get();
    const auto& p=*stored;
    if(!r.active || r.proof || r.invalidated || !r.currentPacket || r.closed || !r.Accepts(p) ||
       r.draws.size()!=r.packetOffset+r.currentPacket->rows.size() ||
       r.draws.size()+p.rows.size()>D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE/paint::kChannels ||
       p.width!=r.approvedWidth || p.height!=r.approvedHeight)return false;
    // Every preceding model is complete. Frozen draw references now
    // retain that entire prefix independently of the lookup table.
    r.packetOffset=r.draws.size();r.currentPacket=stored;
    return true;
}
void Renderer::Collect(ID3D11DeviceContext* context) noexcept {
    decltype(state_)::Collect(context);
}
bool Renderer::Retire() noexcept {
    return !state_ || state_.Retire(state_->owner);
}
void Renderer::RetireColour(bool release) noexcept {
    if(!state_ || !state_->painting || state_->active)return;
    if(release || state_->retiring){Retire();return;}
    const auto completed=state_->done->GetCompletedValue();
    state_->Prune();
    if(!state_->approval.empty() || !state_->archive.empty())return;
    for(auto& slot:state_->slots)if(slot.done<=completed) {
        slot.rows=0;
        for(auto& output:slot.rt.resources)output.Reset();
    }
}
bool Renderer::Start(ID3D11DeviceContext* dc,bool proof,Stats& s,bool allowClip,bool colour,bool reserve,
                     const Approved* approved) noexcept {
    s=Stats{};s.painting=colour;
    if(approved) {
        if(!state_ || !colour || proof || !state_->painting || state_->retiring || state_->owner!=dc ||
           !state_->Accepts(*approved)){s.rebind="epoch";return Fail(s,"stale model certificate");}
    } else if(colour && !proof && (!ColourQualified() || state_->dc.Get()!=dc))return Fail(s,"unqualified colour run");
    if(!dc || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return Fail(s,"context");
    if(state_ && state_->active)return Fail(s,"nested LOD");
    if(state_ && dc!=state_->owner)state_.Defer();
    if(state_ && (state_->retiring || allowClip!=state_->allowClip || colour!=state_->painting)) {
        if(!Retire())return Fail(s,"renderer retirement pending",DXGI_ERROR_WAS_STILL_DRAWING);
    }
    if(!state_) {
        if(!state_.Acquire(dc))return Fail(s,"renderer retirement capacity",DXGI_ERROR_WAS_STILL_DRAWING);
        state_->owner=dc;
        state_->allowClip=allowClip;state_->painting=colour;
        if(!state_->Init(dc,s)){Retire();return false;}
    }
    auto& r=*state_.Get();
    if(r.broken)return Fail(s,"disabled after device error",DXGI_ERROR_DEVICE_REMOVED);
    const auto completed=r.done->GetCompletedValue();
    if(completed==UINT64_MAX || FAILED(r.device->GetDeviceRemovedReason()) || FAILED(r.host->GetDeviceRemovedReason()))
        return Fail(s,"device removed",DXGI_ERROR_DEVICE_REMOVED);
    unsigned available=0;
    for(auto& slot:r.slots)if(slot.done<=completed) {
        ++available;
        if(!slot.rows)slot.ReleaseTransfer();
    }
    if(!DepthAdmission::Available(available,reserve))
        return Fail(s,available ? "preferred run reserved" : "ring busy",DXGI_ERROR_WAS_STILL_DRAWING);
    if(colour && proof) {
        r.invalidated=false;r.approval.clear();
        for(auto& slot:r.slots)slot.rows=0;
    }
    if(approved)r.invalidated=false;
    r.active=true;r.proof=proof;
    return true;
}
bool Renderer::Capture(UINT count,Stats& s,unsigned origin) noexcept {
    if(!state_ || !state_->active)return Fail(s,"not in LOD");
    if(state_->closed)return Fail(s,"closed prefix");
    const auto originals=state_->images.size();
    if(state_->Capture(count,s,origin))return true;
    while(state_->images.size()>originals)state_->images.pop_back();
    if(s.rebind)state_->invalidated=true;
    state_->closed=true;
    return false;
}
void Renderer::End(Stats& s,bool cancel) noexcept {
    if(!state_ || !state_->active)return;
    auto& r=*state_.Get();
    if(!r.draws.empty()) {
        if(!cancel && !geometry12::Current()){s.interrupted=true;cancel=true;}
        s.width=r.target.width;s.height=r.target.height;s.slice=r.target.slice;s.reusedDepth=r.target.reused;
        if(r.invalidated)cancel=true;
        const auto expected=r.currentPacket ? r.packetOffset+r.currentPacket->rows.size() : r.approval.size();
        if(!cancel && r.painting && !r.proof && expected!=r.draws.size()) {
            cancel=true;Fail(s,"incomplete qualified colour run");
        }
        r.Distribution(s);
        if(!cancel) {
            const bool ok=r.Submit(s);
            if(s.executed) {
                // Execution owns the live colour writes even on a failure,
                // so never replay them. Publication also requires the
                // depth slice to reach its real host consumer.
                coverage::geometry::MeshSubmitted(r.draws,r.proof,s.copiedDepth);
                if(!ok)r.broken=true;
            }
        }
        if(!s.copiedDepth && !r.proof && !(r.painting && s.executed)){r.Replay();s.replayed=true;}
    }
    r.Clear();
}
#undef MESH12_CHECK
} // namespace crew::mesh12
