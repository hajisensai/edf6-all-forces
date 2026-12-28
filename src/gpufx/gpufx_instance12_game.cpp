// MapRenderer's real instanced terminal. The original function still
// prepares the technique and binds every resource, including the dynamic
// instance stream. No query, copy or readback is needed for the census.
#include "gpufx_instance12_game.h"
#include "gpufx_instance12_logic.h"
#include "gpufx_mesh12_session.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include "../render_coverage.h"
#include <wrl/client.h>
#include <atomic>
#include <cstring>
#include <cwchar>

namespace crew::instance12 {
namespace {
using Microsoft::WRL::ComPtr;
using Byte=unsigned char;
using DrawGroup=void(*)(Byte*,Byte*,int,UINT,Byte,void*);
std::atomic<bool> ready{false};
constexpr GUID kShader={0x11636631,0x276a,0x4b62,{0xa3,0x73,0xc6,0x87,0x5f,0x05,0xae,0x63}};
constexpr GUID kLayout={0x4f328093,0x74b5,0x40a2,{0xa1,0xe4,0xdf,0x11,0xbc,0xf1,0x68,0xe3}};
struct Element {
    char semantic[48]{};
    UINT index=0,format=0,slot=0,offset=0,rate=0,step=0;
};
struct Layout {
    Element data[D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT]{};
    UINT count=0,stamp=0;
};
struct Group {
    ID3D11DeviceContext* dc=nullptr;
    unsigned pass=0,flags=0,copies=0,index=0,draws=0;
};
struct Scene {
    Census survey{};
    unsigned view=0,span=0,layouts=0;
    unsigned printed[kMaxRows]{};
    std::uint64_t epoch=0;
};
thread_local Scene scene{};
thread_local Group* group=nullptr;

template<class T> bool Get(ID3D11DeviceChild* object,const GUID& key,T& value) noexcept {
    UINT n=sizeof(T);
    return object && SUCCEEDED(object->GetPrivateData(key,&n,&value)) && n==sizeof(T);
}
D3D11_BUFFER_DESC Buffer(ID3D11Buffer* buffer) noexcept {
    D3D11_BUFFER_DESC d{};
    if(buffer)buffer->GetDesc(&d);
    return d;
}
UINT Constant(ID3D11DeviceContext* dc,bool pixel,unsigned index) noexcept {
    ComPtr<ID3D11Buffer> b;
    if(pixel)dc->PSGetConstantBuffers(index,1,&b);
    else dc->VSGetConstantBuffers(index,1,&b);
    return Buffer(b.Get()).ByteWidth;
}
void Resource(ID3D11DeviceContext* dc,bool pixel,unsigned index,unsigned id) noexcept {
    ComPtr<ID3D11ShaderResourceView> v;
    if(pixel)dc->PSGetShaderResources(index,1,&v);
    else dc->VSGetShaderResources(index,1,&v);
    if(!v)return;
    D3D11_SHADER_RESOURCE_VIEW_DESC d{};
    v->GetDesc(&d);
    ComPtr<ID3D11Resource> raw;
    v->GetResource(&raw);
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11Texture2D> texture;
    const char* stage=pixel?"ps":"vs";
    if(raw && SUCCEEDED(raw.As(&buffer))) {
        const auto b=Buffer(buffer.Get());
        Log("INSTANCE12 binding id=%u stage=%s slot=%u type=buffer dim=%u fmt=%u n=%u base=%u "
            "bytes=%u stride=%u usage=%u flags=%X/%X cpu=%X",
            id,stage,index,UINT(d.ViewDimension),UINT(d.Format),d.Buffer.NumElements,d.Buffer.FirstElement,
            b.ByteWidth,b.StructureByteStride,UINT(b.Usage),b.BindFlags,b.MiscFlags,b.CPUAccessFlags);
    } else if(raw && SUCCEEDED(raw.As(&texture))) {
        D3D11_TEXTURE2D_DESC b{};
        texture->GetDesc(&b);
        Log("INSTANCE12 binding id=%u stage=%s slot=%u type=texture dim=%u fmt=%u/%u size=%ux%u "
            "slices=%u mips=%u usage=%u flags=%X/%X",
            id,stage,index,UINT(d.ViewDimension),UINT(d.Format),UINT(b.Format),b.Width,b.Height,
            b.ArraySize,b.MipLevels,UINT(b.Usage),b.BindFlags,b.MiscFlags);
    } else Log("INSTANCE12 binding id=%u stage=%s slot=%u dim=%u fmt=%u",id,stage,index,
               UINT(d.ViewDimension),UINT(d.Format));
}
void Details(ID3D11DeviceContext* dc,const Sample& key,unsigned id,const Layout& layout,
             ID3D11Buffer* const* vertices,const UINT* offsets,ID3D11Buffer* ib,UINT start,
             ID3D11RenderTargetView* const* targets,ID3D11DepthStencilView* depth,UINT n,UINT instances) noexcept {
    D3D11_BUFFER_DESC a=Buffer(vertices[0]),b=Buffer(vertices[1]),c=Buffer(ib);
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    dc->IAGetPrimitiveTopology(&topology);
    Log("INSTANCE12 program view=%u id=%u site=%X pass=%u flags=%u n=%u copies=%u vs=%08X/%u ps=%08X/%u "
        "layout=%08X/%u topo=%u vb=%u+%u/%u/%u vb1=%u+%u/%u/%u ib=%u+%u/%u/%u cbVS=%u/%u/%u/%u cbPS=%u/%u/%u/%u",
        scene.view,id,key.origin,key.pass,key.flags,n,instances,key.vs.stamp,key.vs.bytes,key.ps.stamp,key.ps.bytes,
        key.layout.stamp,key.layout.bytes,UINT(topology),key.stride[0],offsets[0],a.ByteWidth,UINT(a.Usage),
        key.stride[1],offsets[1],b.ByteWidth,UINT(b.Usage),key.indexFormat,start,c.ByteWidth,UINT(c.Usage),
        Constant(dc,false,0),Constant(dc,false,1),Constant(dc,false,2),Constant(dc,false,3),
        Constant(dc,true,0),Constant(dc,true,1),Constant(dc,true,2),Constant(dc,true,3));
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> z;
    ComPtr<ID3D11BlendState> blend;
    D3D11_RASTERIZER_DESC rd{};
    rd.CullMode=D3D11_CULL_BACK;rd.FillMode=D3D11_FILL_SOLID;rd.DepthClipEnable=TRUE;
    D3D11_DEPTH_STENCIL_DESC zd{};
    zd.DepthEnable=TRUE;zd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;zd.DepthFunc=D3D11_COMPARISON_LESS;
    D3D11_BLEND_DESC bd{};
    UINT mask=0,stencil=0;
    dc->RSGetState(&raster);dc->OMGetDepthStencilState(&z,&stencil);dc->OMGetBlendState(&blend,nullptr,&mask);
    if(raster)raster->GetDesc(&rd);
    if(z)z->GetDesc(&zd);
    if(blend)blend->GetDesc(&bd);
    UINT formats[8]{},enables=0,writes=0;
    for(unsigned i=0;i<8;++i) {
        if(targets[i]) {
            D3D11_RENDER_TARGET_VIEW_DESC d{};
            targets[i]->GetDesc(&d);
            formats[i]=UINT(d.Format);
        }
        const auto& state=bd.RenderTarget[bd.IndependentBlendEnable?i:0];
        if(state.BlendEnable)enables|=1u<<i;
        writes|=UINT(blend?state.RenderTargetWriteMask:15)<<(4*i);
    }
    D3D11_TEXTURE2D_DESC dest{};
    if(depth) {
        ComPtr<ID3D11Resource> source;
        ComPtr<ID3D11Texture2D> image2d;
        depth->GetResource(&source);
        if(source && SUCCEEDED(source.As(&image2d)))image2d->GetDesc(&dest);
    }
    Log("INSTANCE12 output id=%u extent=%ux%u samples=%u rt=%u/%u/%u/%u/%u/%u/%u/%u "
        "depth=%u slice=%u z=%d/%u/%u stencil=%d/%u cull=%u bias=%d scissor=%d "
        "mask=%08X blend=%02X writes=%08X",id,dest.Width,dest.Height,dest.SampleDesc.Count,
        formats[0],formats[1],formats[2],formats[3],formats[4],formats[5],formats[6],formats[7],
        key.depth,key.slice,zd.DepthEnable,UINT(zd.DepthWriteMask),UINT(zd.DepthFunc),zd.StencilEnable,
        stencil,UINT(rd.CullMode),rd.DepthBias,rd.ScissorEnable,mask,enables,writes);
    for(unsigned i=0;i<4;++i)Resource(dc,false,i,id);
    for(unsigned i=0;i<8;++i)Resource(dc,true,i,id);
    if(!layout.count || scene.layouts>=kMaxRows)return;
    for(unsigned i=0;i<scene.layouts;++i)if(scene.printed[i]==layout.stamp)return;
    scene.printed[scene.layouts++]=layout.stamp;
    for(unsigned i=0;i<layout.count;++i) {
        const auto& d=layout.data[i];
        Log("INSTANCE12 element layout=%08X id=%u name=%s%u fmt=%u slot=%u offset=%u perInstance=%u step=%u",
            layout.stamp,i,d.semantic,d.index,d.format,d.slot,d.offset,d.rate,d.step);
    }
}

void Observe(ID3D11DeviceContext* dc,unsigned site,unsigned n,unsigned copies,Group& scope) noexcept {
    Sample key{};
    key.origin=site;key.pass=scope.pass;key.flags=scope.flags;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> ia;
    Layout layout{};
    dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);dc->IAGetInputLayout(&ia);
    Get(vs.Get(),kShader,key.vs);Get(ps.Get(),kShader,key.ps);
    if(Get(ia.Get(),kLayout,layout) && layout.count<=D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT)
        key.layout={layout.count,layout.stamp};
    else layout={};
    ID3D11Buffer* vb[2]{};
    UINT offsets[2]{};
    dc->IAGetVertexBuffers(0,2,vb,key.stride,offsets);
    ComPtr<ID3D11Buffer> ib;
    UINT start=0;
    DXGI_FORMAT format{};
    dc->IAGetIndexBuffer(&ib,&format,&start);
    key.indexFormat=UINT(format);
    ID3D11RenderTargetView* rt[8]{};
    ComPtr<ID3D11DepthStencilView> z;
    dc->OMGetRenderTargets(8,rt,&z);
    for(unsigned i=0;i<8;++i)if(rt[i])key.targets|=1u<<i;
    if(z) {
        D3D11_DEPTH_STENCIL_VIEW_DESC d{};z->GetDesc(&d);
        key.depth=UINT(d.Format);
        if(d.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2DARRAY)key.slice=d.Texture2DArray.FirstArraySlice;
    }
    bool first=false;
    auto& survey=scene.survey;
    const auto* row=survey.Add(key,scope.index,n,copies,first);
    if(first && row && scene.span<=120)
        Details(dc,key,UINT(row-survey.rows),layout,vb,offsets,ib.Get(),start,rt,z.Get(),n,copies);
    for(auto* v:rt)if(v)v->Release();
    for(auto* v:vb)if(v)v->Release();
}
void Report() noexcept {
    const auto& c=scene.survey;
    Log("INSTANCE12 span=%u views=%u groups=%u maxGroup=%u draws=%llu copies=%llu indices=%llu "
        "types=%u overflow=%u unbound=%u",scene.span,kSteps,c.groups,c.largest,c.total.calls,
        c.total.instances,c.total.indices,c.used,c.overflow,c.unbound);
    for(unsigned i=0;i<c.used;++i) {
        const auto& r=c.rows[i];
        const auto& k=r.key;
        Log("INSTANCE12 count span=%u id=%u site=%X pass=%u flags=%u vs=%08X ps=%08X layout=%08X "
            "stride=%u/%u outputs=%02X depth=%u slice=%u groups=%u maxPerGroup=%u draws=%llu "
            "copies=%llu peak=%u indices=%llu",scene.span,i,k.origin,k.pass,k.flags,k.vs.stamp,k.ps.stamp,
            k.layout.stamp,k.stride[0],k.stride[1],k.targets,k.depth,k.slice,r.groups,r.longest,
            r.count.calls,r.count.instances,r.count.peak,r.count.indices);
    }
}
bool CanInspect() noexcept {
    return ready.load(std::memory_order_acquire) && geometry12::ticket &&
           scene.epoch==geometry12::ticket && scene.span && geometry12::Current();
}
template<unsigned Site>
void STDMETHODCALLTYPE Draw(ID3D11DeviceContext* dc,UINT count,UINT copies,UINT first,INT base,UINT start) {
    if(CanInspect()) {
        auto* active=group;
        if(active && dc && Eligible(Site,count,copies,first,base,start,active->copies,dc==active->dc)) {
            ++active->draws;
            Observe(dc,Site,count,copies,*active);
        } else ++scene.survey.unbound;
    }
    dc->DrawIndexedInstanced(count,copies,first,base,start);
    coverage::Count(Site,coverage::Op::DrawIndexedInstanced,coverage::Path::Game11);
}
void GroupHook(Byte* level,Byte* context,int pass,UINT copies,Byte flags,void* cache) {
    const auto original=reinterpret_cast<DrawGroup>(image+kLod);
    if(!CanInspect() || !context){original(level,context,pass,copies,flags,cache);return;}
    auto& c=scene.survey;
    Group active{At<ID3D11DeviceContext*>(context,8),unsigned(pass),unsigned(flags),copies,++c.groups};
    auto* previous=group;
    group=&active;
    __try {original(level,context,pass,copies,flags,cache);}
    __finally {
        group=previous;
        if(active.draws>c.largest)c.largest=active.draws;
    }
}
bool MatchesSpan(UINT rva,UINT bytes,UINT expected) noexcept {
    return edf::Readable(image+rva,bytes) && Stamp(image+rva,bytes)==expected;
}
// The frame pacer has already validated and redirected the material
// handler at 0x10FF77C. Verify its claim, near thunk and shared in-module
// callback instead of accepting an arbitrary E8 in this five-byte range.
const void* OwnedCallback(unsigned rva,const char* source) noexcept {
    const auto* site=image+rva;
    if(!edf::Readable(site,5) || site[0]!=0xE8)return nullptr;
    for(UINT i=0;i<5;++i) {
        const auto* owner=edf::CodeOwner(site+i);
        if(!owner || std::strcmp(owner,source))return nullptr;
    }
    std::int32_t delta=0;std::memcpy(&delta,site+1,sizeof(delta));
    const auto* thunk=reinterpret_cast<const Byte*>(reinterpret_cast<std::intptr_t>(site+5)+delta);
    if(!edf::Readable(thunk,12) || thunk[0]!=0x48 || thunk[1]!=0xB8 || thunk[10]!=0xFF || thunk[11]!=0xE0)return nullptr;
    const void* callback=nullptr;std::memcpy(&callback,thunk+2,sizeof(callback));
    MEMORY_BASIC_INFORMATION actual{},ours{};
    return callback && VirtualQuery(callback,&actual,sizeof(actual)) &&
        VirtualQuery(reinterpret_cast<const void*>(&Install),&ours,sizeof(ours)) &&
        actual.AllocationBase==ours.AllocationBase && actual.State==MEM_COMMIT &&
        actual.Protect==PAGE_EXECUTE_READ ? callback : nullptr;
}
bool MaterialsMatch() noexcept {
    if(MatchesSpan(kLod,0x240,0x22C723A8u))return true;
    if(!MatchesSpan(kLod,0x15C,0x73A3B783u) || !MatchesSpan(0x10FF781,0xDF,0xE0D200BDu))return false;
    const auto* material=OwnedCallback(0x10FF77C,"frame_pacing.cpp");
    if(!material || material!=OwnedCallback(0x10FF59C,"frame_pacing.cpp") ||
       material!=OwnedCallback(0x10FF8FE,"frame_pacing.cpp"))return false;
    // Preserve the dispatcher's own signatures too. The palette module
    // can own the one constant upload after InstallMaterials succeeded.
    return MatchesSpan(0x1151330,0x7D,0x30D1530Eu) && MatchesSpan(0x1145000,0x180,0x3FF71187u) &&
           MatchesSpan(0x1145180,0x120,0xFA8715A6u) && MatchesSpan(0x111F3E0,0x18C,0x5C67DF68u) &&
           MatchesSpan(0x1144D80,0x120,0xD2E7F63Au) && MatchesSpan(0x11452A0,0x140,0x9518F9A6u) &&
           (MatchesSpan(0x1144EA0,0x158,0x927D20E0u) ||
            (OwnedCallback(0x1144EDC,"native_bone_update.cpp") &&
             MatchesSpan(0x1144EA0,0x3C,0xE47F4EEEu) && MatchesSpan(0x1144EE1,0x117,0x007C3067u)));
}
template<unsigned Site>
bool InstallDraw() noexcept {
    constexpr Byte before[]={0xFF,0x90,0xA0,0,0,0};
    Byte entry[]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto fn=reinterpret_cast<std::uintptr_t>(&Draw<Site>);
    std::memcpy(entry+2,&fn,sizeof(fn));
    if(!edf::RedirectToCode(image+Site,before,sizeof(before),entry,sizeof(entry)))return false;
    // Even if the other hook fails, the installed forwarding site
    // still owns its single census entry. Do not let RCOV tap it again.
    coverage::Owner(Site);
    return true;
}
} // namespace

void TagShader(ID3D11DeviceChild* shader,const void* data,SIZE_T length) noexcept {
    if(!ready.load(std::memory_order_acquire) || !shader || !data || length<32 || length>UINT_MAX)return;
    const Signature id{UINT(length),Stamp(data,length)};
    shader->SetPrivateData(kShader,sizeof(id),&id);
}
void TagLayout(ID3D11InputLayout* layout,const D3D11_INPUT_ELEMENT_DESC* elements,UINT count) noexcept {
    if(!ready.load(std::memory_order_acquire) || !layout || !elements || !count ||
       count>D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT)return;
    Layout result{};
    for(UINT i=0;i<count;++i) {
        const auto& source=elements[i];
        auto& target=result.data[i];
        if(!source.SemanticName)return;
        const auto len=strnlen_s(source.SemanticName,sizeof(target.semantic));
        if(!len || len>=sizeof(target.semantic))return;
        std::memcpy(target.semantic,source.SemanticName,len);
        target.index=source.SemanticIndex;target.format=UINT(source.Format);
        target.offset=source.AlignedByteOffset;target.slot=source.InputSlot;
        target.rate=UINT(source.InputSlotClass);target.step=source.InstanceDataStepRate;
    }
    result.count=count;result.stamp=Stamp(result.data,sizeof(Element)*count);
    layout->SetPrivateData(kLayout,sizeof(result),&result);
}
bool Install(bool diagnostic) noexcept {
    if(!diagnostic || !image || ready.load(std::memory_order_acquire))return false;
    wchar_t value[12]{};
    const auto size=GetEnvironmentVariableW(L"EDF6_INSTANCE12",value,12);
    if(size!=7 || std::wcscmp(value,L"inspect"))return false;
    const bool programs=MaterialsMatch();
    const bool caller=MatchesSpan(0x175BF0,0x2E0,0x2D24F60Du) && MatchesSpan(0x175E40,0x32,0x4636139Cu);
    const bool stream=MatchesSpan(0x113D250,0x129,0xA20D8608u) && MatchesSpan(0x113EE40,0x1F,0x9C59FD2Eu);
    const bool verified=programs && caller && stream;
    bool changed=false;
    const bool owner=verified && RedirectCall(image+kOwnerSite,image+kLod,
        reinterpret_cast<void*>(&GroupHook),changed) && changed;
    const bool cached=owner && InstallDraw<kCached>();
    const bool material=cached && InstallDraw<kMaterial>();
    ready.store(material,std::memory_order_release);
    Log("INSTANCE12 inspect=%d verified=%d groups=%d cached=%d material=%d offlineOnly=1 checks=%d/%d/%d",
        material,verified,owner,cached,material,programs,caller,stream);
    return material;
}
void BeginView() noexcept {
    if(!ready.load(std::memory_order_acquire) || !geometry12::ticket || !geometry12::Current())return;
    if(scene.epoch!=geometry12::ticket) {
        scene.epoch=geometry12::ticket;scene.span=scene.view=scene.layouts=0;
        scene.survey.Start();
    }
    const auto next=Window(++scene.view);
    if(next==scene.span)return;
    if(scene.span)Report();
    scene.span=next;
    scene.survey.Start();
}
} // namespace crew::instance12
