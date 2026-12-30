// MapRenderer's real instanced terminal. The original function still
// prepares the technique and binds every resource, including the dynamic
// instance stream. No query, copy or readback is needed for the census.
#include "gpufx_instance12_game.h"
#include "gpufx_instance12.h"
#include "gpufx_instance12_plan.h"
#include "gpufx_instance12_chain.h"
#include "gpufx_instance12_logic.h"
#include "gpufx_mesh12_session.h"
#include "gpufx_retire12.h"
#include "../edf_layout.h"
#include "../frame_pacing.h"
#include "../frame_material_redirect.h"
#include "../native_bone_update.h"
#include "../voxel_render.h"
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
using DrawGroup=voxel::InstanceDraw;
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
    unsigned pass=0,flags=0,copies=0,index=0,draws=0,upload=0;
    unsigned lane=0,cached=0,ordinal=0;
    const void* object=nullptr;
    Hint hint{};
    bool running=false;
};
struct Scene {
    Census survey{};
    unsigned view=0,span=0,layouts=0;
    unsigned printed[kMaxRows]{};
    std::uint64_t epoch=0;
    bool proofTaken=false;
};
thread_local Scene scene{};
thread_local Group* group=nullptr;
enum class Mode { inspect,proof,native };
Mode mode=Mode::inspect;
unsigned selectedPass=1,passMask=0;
// Lanes have independent seals. A pending owner may outlive a scene until
// both command queues retire. The pool is shared by every viewport.
using RendererOwner=retire12::ThreadOwner<Renderer,kLanes+1>;
struct Trial {
    Plan plan{};
    Range chosen{},pending{};
    Anchor anchor{};
    ListHistory lists[2]{};
    // A failed segment can be replaced by another run in the *same*
    // loop. In particular a moving prefix is not a failed material.
    void Learn(Hint location,Range range) noexcept {
        anchor.Observe(location,plan,range);
        const auto score=plan.score;
        plan.Learn(location,range.draws);
        if(plan.score>score)pending=range;
    }
    // A TLS destructor may run under the loader lock. The owner can
    // only hand its reserved slot to a later render-thread sweep there.
    RendererOwner renderer{"instances"};
    Evidence result{};
    UINT64 native=0,commands=0,instances=0,replayed=0,busy=0,cached=0;
    bool running=false,mayTry=false;
    void Reset() noexcept {
        renderer.Defer();plan={};chosen={};pending={};anchor={};
        for(auto& list:lists)list.previous.Clear();
        native=commands=instances=replayed=busy=cached=0;mayTry=false;
    }
    bool View(UINT index) noexcept {
        if(running)return false;
        // Proof-only runs and exhausted candidate sets have no further
        // use for the private MRTs, shader objects or texture copies.
        if(plan.halted || (!plan.qualified && plan.trials==Plan::budget)) {
            renderer.Defer();return false;
        }
        const bool previouslyQualified=plan.qualified;
        anchor.Advance(plan,pending);
        const bool selecting=!plan.choice.level;
        plan.Start(index);
        if(selecting && plan.choice.level)chosen=pending;
        pending={};
        // A vanished list loses its qualification. It must not retain
        // a private copy of the previous view indefinitely.
        if(previouslyQualified && !plan.qualified)renderer.Defer();
        return !plan.halted;
    }
    void Complete(const Group& run,bool rejectedTerminal=false) noexcept {
        const auto& e=result;
        const bool unavailable=e.hr==DXGI_ERROR_WAS_STILL_DRAWING;
        replayed+=e.replayed;busy+=unavailable;
        const bool incompatible=(e.different && !e.Compatible()) || (e.direct && e.submitted && !e.published);
        const bool refresh=!e.proof && e.failure && !e.submitted && !unavailable &&
                           geometry12::Current() && plan.qualified;
        const bool approved=e.qualified || e.published;
        if(run.upload && !approved && !incompatible && !unavailable) {
            // A complete, verified sublist still requires a new proof
            // after a binding or grouping change. Leave behind no permit
            // for the preceding order. Only the failed interval expires.
            plan.qualified=false;
            const bool split=rejectedTerminal && e.proof && e.failure && !e.submitted && e.hr!=E_OUTOFMEMORY;
            if(!split || !chosen.Prefix(e.draws)){plan.choice={};chosen={};}
            plan.retry=plan.view+(refresh || split ? 1u:Plan::recheck);
        } else plan.Complete(approved,mode==Mode::native,incompatible,unavailable,refresh);
        if(e.published) {
            ++native;commands+=e.draws;instances+=e.instances;cached+=run.cached;
            // The budget limits consecutive attempts, not the number of
            // times the camera can move through a successfully drawn city.
            if(run.upload)plan.trials=0;
        }
        // The CPU proof already consumed its staging rows. A failed or
        // proof-only run has no production owner for the retained MRTs.
        if(!unavailable && (!plan.qualified || plan.halted))renderer.Defer();
        if((e.published && native>2 && native%120) || (unavailable && busy>2 && busy%120))return;
        const char* status=e.failure?e.failure:e.published?"published":
                           e.qualified?(e.Exact()?"identical":"colour rounding"):
                           e.different?"different":"no coverage";
        Log("INSTANCE12 result view=%u pass=%u width=%u height=%u slice=%u proof=%d attempts=%u "
            "draws=%u instances=%llu indices=%llu issued=%u streams=%u textures=%u packed=%u "
            "compared=%llu changed=%llu depth11=%llu depth12=%llu diff=%llu mask=%02X at=%u,%u "
            "qualified=%d published=%d replay=%u native=%llu nativeDraws=%llu nativeInstances=%llu "
            "replayed=%llu busy=%llu uploads=%u frozen=%u rounded=%llu unsafe=%llu visibility=%llu "
            "maxSteps=%u roundedBytes=%llu epoch=%llu lights=%u faces=%u shadows=%u alphaDiff=%u "
            "hostPass=%u variant=%u status=%s hr=%08lX lane=%u cachedDraws=%llu materialDraws=%llu "
            "sharedMRT=%d direct=%d targetsIn=%u targetsOut=%u omittedPoseBytes=%llu samplerSets=%u samplerWrites=%u samplerSlots=%u vs=%08X ps=%08X",
            plan.view,e.pass,e.width,e.height,e.slice,e.proof,plan.trials,e.draws,e.instances,e.indices,
            e.submitted,e.streams,e.textures,e.packedBytes,e.bytes,e.changed,e.originalZ,e.candidateZ,
            e.different,e.differentMask,e.x,e.y,e.qualified,e.published,e.replayed,native,commands,instances,
            replayed,busy,e.uploads,e.frozenBytes,e.delta.roundingPixels,e.delta.unsafePixels,
            e.delta.visibilityChanges,e.delta.maxSteps,e.delta.roundedBytes,scene.epoch,e.lightBytes,e.cubeFaces,
            e.shadowSlices,e.alphaChanged,e.Forward()?1u:e.pass,e.pass,status,e.hr,run.lane,cached,commands-cached,
            e.aliasReady,e.direct,e.seedCopies,e.returnCopies,e.unusedPoseBytes,e.samplerSets,e.samplerWrites,
            SamplerTables::slots,e.vsId,e.psId);
    }
    bool Start(Group& g) noexcept {
        // All lanes can publish together, but only one lane can initiate
        // a full-image proof during a view. Skip before charging a trial.
        if(!mayTry || (!plan.qualified && scene.proofTaken) || !plan.Select(g.hint))return false;
        if(!plan.qualified)scene.proofTaken=true;
        running=true;
        auto* backend=renderer.Acquire(g.dc);
        if(!backend) {
            result={};result.pass=g.pass;result.proof=!plan.qualified;
            result.failure="retirement pending";result.hr=DXGI_ERROR_WAS_STILL_DRAWING;
        } else if(backend->Begin(g.dc,g.pass,!plan.qualified,result))return true;
        running=false;Complete(g);return false;
    }
    void Finish(Group& g,bool cancel,bool rejectedTerminal=false) noexcept {
        if(!g.running)return;
        g.running=false;
        renderer->End(result,cancel);
        running=false;Complete(g,rejectedTerminal);
    }
    bool Take(Group& g,unsigned site,unsigned count,unsigned copies) noexcept {
        if(!g.running)return false;
        if(renderer->Capture(site,count,copies,result,g.upload)) {
            g.cached+=site==kCached;
            if(g.upload && result.draws==chosen.draws)Finish(g,false);
            return true;
        }
        // Replay the held prefix before the first unsupported command,
        // while the owner still has its original instance data bound.
        Finish(g,true,true);
        return false;
    }
};
thread_local Trial trials[kLanes];
thread_local bool mayTry=false;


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
// The single-target forward path shares the map geometry, but reads
// a different environment and light volume. Only inspect bound metadata
// at its real terminal; never export a shader or map a graphics resource.
void ForwardBindings(ID3D11DeviceContext* dc,UINT id,const D3D11_BLEND_DESC& blend) noexcept {
    for(UINT i=8;i<=10;++i)Resource(dc,true,i,id);
    ComPtr<ID3D11DeviceContext1> context;
    UINT first=0,count=0;
    ComPtr<ID3D11Buffer> constants;
    if(SUCCEEDED(dc->QueryInterface(IID_PPV_ARGS(&context))))
        context->PSGetConstantBuffers1(3,1,&constants,&first,&count);
    const auto cb=Buffer(constants.Get());
    const auto& op=blend.RenderTarget[0];
    Log("INSTANCE12 forward id=%u cb3=%u/%u/%u usage=%u flags=%X src=%u/%u dst=%u/%u op=%u/%u",
        id,cb.ByteWidth,first,count,UINT(cb.Usage),cb.BindFlags,UINT(op.SrcBlend),UINT(op.SrcBlendAlpha),
        UINT(op.DestBlend),UINT(op.DestBlendAlpha),UINT(op.BlendOp),UINT(op.BlendOpAlpha));
    for(UINT i=5;i<=6;++i) {
        ComPtr<ID3D11ShaderResourceView> input;
        dc->PSGetShaderResources(i,1,&input);
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};if(input)input->GetDesc(&view);
        UINT start=0,size=0,mip=0,levels=0;
        if(view.ViewDimension==D3D11_SRV_DIMENSION_TEXTURECUBEARRAY) {
            const auto& range=view.TextureCubeArray;
            start=range.First2DArrayFace;size=range.NumCubes*6;mip=range.MostDetailedMip;levels=range.MipLevels;
        } else if(view.ViewDimension==D3D11_SRV_DIMENSION_TEXTURECUBE) {
            size=6;mip=view.TextureCube.MostDetailedMip;levels=view.TextureCube.MipLevels;
        } else if(view.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2DARRAY) {
            const auto& range=view.Texture2DArray;
            start=range.FirstArraySlice;size=range.ArraySize;mip=range.MostDetailedMip;levels=range.MipLevels;
        }
        Log("INSTANCE12 forwardView id=%u slot=%u dim=%u format=%u slices=%u/%u mips=%u/%u",
            id,i,UINT(view.ViewDimension),UINT(view.Format),start,size,mip,levels);
    }
    for(UINT i=0;i<4;++i) {
        ComPtr<ID3D11SamplerState> sampler;
        dc->PSGetSamplers(i,1,&sampler);
        D3D11_SAMPLER_DESC d{};if(sampler)sampler->GetDesc(&d);
        Log("INSTANCE12 forwardSampler id=%u slot=%u present=%d filter=%X uvw=%u/%u/%u cmp=%u "
            "aniso=%u lod=%g/%g bias=%g",id,i,bool(sampler),UINT(d.Filter),UINT(d.AddressU),
            UINT(d.AddressV),UINT(d.AddressW),UINT(d.ComparisonFunc),d.MaxAnisotropy,
            double(d.MinLOD),double(d.MaxLOD),double(d.MipLODBias));
    }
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
    if(key.pass==1 && key.flags==1 && key.targets==1)ForwardBindings(dc,id,bd);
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
bool Active() noexcept {
    return ready.load(std::memory_order_acquire) && voxel::InstanceDrawReady() && geometry12::ticket &&
           scene.epoch==geometry12::ticket && geometry12::Current();
}
using MapDraw=UINT(*)(Byte*,Byte*,UINT,void*,Byte*,void*,UINT);
constexpr UINT kMapDraw=0x175EE0;
bool wide=false;
enum class Reason : UINT {accepted,nested,arguments,stage,cycle,count,shortList,unknownTable,
                          unknownWriter,longList,unreadable,fractured,total};
struct Units {
    UINT64 ordinary=0,nodes=0,moving=0;
    UINT64 rejected[UINT(Reason::total)]{};
    UINT lastTable=0,lastMethod=0;
    UINT64 Hits(Reason why) const noexcept {return rejected[UINT(why)];}
};
UINT Relative(const Byte* p) noexcept {
    const auto base=reinterpret_cast<std::uintptr_t>(image),address=reinterpret_cast<std::uintptr_t>(p);
    if(!p)return 0;
    return address>=base && address-base<36495360 ? UINT(address-base) : UINT_MAX;
}
Reason KnownUnits(const Byte* item,const Byte*& after,Units& diag) noexcept {
    __try {
        if(!item)return Reason::arguments;
        after=At<const Byte*>(item,0x18);
        auto* unit=At<const Byte*>(item,0x10);
        const auto count=At<UINT>(item,0x0C);
        if(count>9000)return Reason::count;
        if(after==item)return Reason::cycle;
        for(UINT i=0;i<count;++i) {
            if(!unit)return Reason::shortList;
            const auto* table=At<const Byte*>(unit,0);
            if(table!=image+0x176B9F0 && table!=image+0x178FCC0) {
                diag.lastTable=Relative(table);diag.lastMethod=0;
                return Reason::unknownTable;
            }
            const auto* method=At<const Byte*>(table,8);
            if(KnownUnit(UINT(table-image),Relative(method))) {
                if(table==image+0x176B9F0)++diag.ordinary;
                else ++diag.nodes;
            } else {
                const auto writer=voxel::InspectUnitWriter(table,method,unit);
                if(writer==voxel::UnitWriter::fractured)return Reason::fractured;
                if(writer!=voxel::UnitWriter::original) {
                    diag.lastTable=Relative(table);diag.lastMethod=Relative(method);
                    return Reason::unknownWriter;
                }
                ++diag.moving;
            }
            unit=At<const Byte*>(unit,0x10);
        }
        return unit?Reason::longList:Reason::accepted;
    } __except(EXCEPTION_EXECUTE_HANDLER){return Reason::unreadable;}
}
unsigned LayerKey(ID3D11DeviceContext* dc,int pass) noexcept {
    if(pass!=3)return 1;
    ComPtr<ID3D11DepthStencilView> dsv;
    dc->OMGetRenderTargets(0,nullptr,&dsv);
    if(!dsv)return 0;
    D3D11_DEPTH_STENCIL_VIEW_DESC d{};dsv->GetDesc(&d);
    return d.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2DARRAY ? d.Texture2DArray.FirstArraySlice+1 : 1;
}
struct Survey {
    Units units{};
    UINT64 items=0,refused=0,lists=0,broken=0,draws=0;
    UINT largest=0,stable=0;
    UINT64 truncated=0,stableLists=0;
    bool announced=false;
    void Report(UINT view,unsigned variant) noexcept {
        if(!items || (announced && view%600))return;
        announced=true;
        unsigned proofs=0;
        for(unsigned i=0;i<kLanes;++i)if(PassOf(i)==variant)proofs+=trials[i].plan.trials;
        Log("INSTANCE12 range view=%u pass=%u items=%llu unknown=%llu lists=%llu interrupted=%llu "
            "draws=%llu longest=%u proofs=%u stableLists=%llu stableLongest=%u truncated=%llu",
            view,variant,items,refused,lists,broken,draws,largest,proofs,stableLists,stable,truncated);
        Log("INSTANCE12 units view=%u pass=%u original=%llu motionWriter=%llu nodes=%llu "
            "nested=%llu arguments=%llu stage=%llu cycle=%llu count=%llu shortList=%llu "
            "table=%llu writer=%llu longList=%llu unreadable=%llu lastTable=%X lastMethod=%X fractured=%llu",
            view,variant,units.ordinary,units.moving,units.nodes,units.Hits(Reason::nested),
            units.Hits(Reason::arguments),units.Hits(Reason::stage),units.Hits(Reason::cycle),
            units.Hits(Reason::count),units.Hits(Reason::shortList),units.Hits(Reason::unknownTable),
            units.Hits(Reason::unknownWriter),units.Hits(Reason::longList),units.Hits(Reason::unreadable),
            units.lastTable,units.lastMethod,units.Hits(Reason::fractured));
    }
};
struct Ordered {
    Survey surveys[forward::stage+1]{};
    Chain chain{};
    Group run{};
    MarkList observed;
    const Byte* item=nullptr;
    unsigned stream=0;
    bool Take(unsigned site,unsigned n,unsigned copies) noexcept {
        const Mark mark{reinterpret_cast<std::uintptr_t>(item),reinterpret_cast<std::uintptr_t>(run.object),
                        ++run.ordinal,site,n,copies};
        auto& trial=trials[run.lane];
        if(!run.running && trial.chosen.Starts(mark) && trial.plan.choice==run.hint) {
            trial.anchor.found=true;
            run.running=trial.Start(run);
        }
        const bool selected=run.running;
        const bool consumed=selected && trial.Take(run,site,n,copies);
        // A terminal that could not be captured splits a list. The
        // planner never joins draws across the split, not even if both
        // surrounding objects are unchanged.
        observed.Add(mark,selected && !consumed && trial.result.proof && trial.result.failure);
        return consumed;
    }
    void Close(bool cancel) noexcept {
        auto& trial=trials[run.lane];
        // A run always completes at its last planned terminal. A live
        // run here lost its suffix, so replay any retained prefix now.
        if(run.running)trial.Finish(run,true);
        if(chain.call) {
            auto& survey=surveys[chain.pass];
            ++survey.lists;survey.broken+=cancel;survey.draws+=run.draws;
            if(!cancel && run.draws) {
                if(run.draws>survey.largest)survey.largest=run.draws;
                survey.truncated+=observed.full;
                const auto candidate=trial.lists[stream].Select(observed);
                survey.stableLists+=candidate.draws!=0;
                if(candidate.draws>survey.stable)survey.stable=candidate.draws;
                trial.Learn(run.hint,candidate);
            }
        }
        observed.Clear();item=nullptr;run={};chain={};
    }
    bool Accept(Byte* object,Byte* context,int pass,UINT copies,Byte flags,UINT serial) noexcept {
        if(!chain.Allows(context,pass,flags) || !Active())return false;
        auto* dc=At<ID3D11DeviceContext*>(context,8);
        if(!dc || (run.dc && run.dc!=dc))return false;
        if(!run.dc) {
            const auto layer=LayerKey(dc,pass);
            const auto selected=Lane(chain.pass,layer);
            if(selected==kNoLane)return false;
            run.dc=dc;run.pass=chain.pass;run.flags=flags;run.lane=selected;
            // A site is only a planner key. All real inputs, every
            // material and the target slice are checked in Capture.
            run.hint={image+chain.call,layer};
        }
        run.object=object;run.ordinal=0;run.copies=copies;run.index=serial;
        return true;
    }
};
thread_local Ordered span;
void Drain() noexcept {
    // A replacement part causes additional draws inside the stock list.
    // Do not postpone any earlier mesh past that uncontrolled boundary.
    if(group && group->running)trials[group->lane].Finish(*group,true);
    if(span.chain.call)span.Close(true);
}
void Collect(ID3D11DeviceContext* dc) noexcept {
    if(!dc)return;
    if(!group && !span.chain.call && !Active())
        for(auto& trial:trials)if(!trial.running && trial.renderer)trial.renderer.Defer();
    RendererOwner::Collect(dc);
}
template<unsigned K>
UINT MapLoop(Byte* holder,Byte* item,UINT variant,void* callback,Byte* context,void* palette,UINT pass) {
    const auto invoke=reinterpret_cast<MapDraw>(image+kMapDraw);
    const auto& where=kLoops[K];
    const Byte* next=nullptr;
    auto& order=span.chain;
    const bool selected=wide && mayTry && (passMask&PassBit(where.pass)) && Active();
    bool eligible=false;
    if(selected) {
        auto& stats=span.surveys[where.pass];
        const auto reason=group || order.inside ? Reason::nested :
            !holder || !context || !item ? Reason::arguments :
            !forward::Accept(where.pass,pass,variant,UINT(where.pass==forward::stage)) ?
                Reason::stage : KnownUnits(item,next,stats.units);
        eligible=reason==Reason::accepted;
        ++stats.items;
        if(!eligible){++stats.refused;++stats.units.rejected[UINT(reason)];}
    }
    if(order.call && (!eligible || !order.Follows(where,holder,context,item)))span.Close(true);
    if(!eligible || !order.Start(where,holder,context,item,next))
        return invoke(holder,item,variant,callback,context,palette,pass);
    span.item=item;
    span.stream=K&1u; // each pass has its own lane and up to two original loops
    UINT result=0;
    __try {result=invoke(holder,item,variant,callback,context,palette,pass);}
    __finally {
        const bool normal=!AbnormalTermination() && Active() && order.inside;
        const auto* after=normal ? At<const Byte*>(item,0x18) : nullptr;
        if(!order.Continue(after,normal))span.Close(!normal || after!=next);
    }
    return result;
}
template<unsigned Site>
void STDMETHODCALLTYPE Draw(ID3D11DeviceContext* dc,UINT count,UINT copies,UINT first,INT base,UINT start) {
    if(auto* active=group) {
        if(dc && Active() && Eligible(Site,count,copies,first,base,start,active->copies,dc==active->dc)) {
            ++active->draws;
            if(mode==Mode::inspect)Observe(dc,Site,count,copies,*active);
            else if(wide ? span.Take(Site,count,copies) : trials[active->lane].Take(*active,Site,count,copies))return;
        } else {
            if(active->running)trials[active->lane].Finish(*active,true);
            if(wide)span.observed.Add({},true);
            ++scene.survey.unbound;
        }
    } else if(mode==Mode::inspect && scene.span && Active())++scene.survey.unbound;
    dc->DrawIndexedInstanced(count,copies,first,base,start);
    coverage::Count(Site,coverage::Op::DrawIndexedInstanced,coverage::Path::Game11);
}
void __fastcall GroupHook(Byte* level,Byte* context,UINT pass,UINT copies,Byte flags,void* cache) {
    const auto original=reinterpret_cast<DrawGroup>(image+kLod);
    auto* previous=group;
    if(previous) {
        if(previous->running)trials[previous->lane].Finish(*previous,true);
        group=nullptr;
        __try {original(level,context,pass,copies,flags,cache);}
        __finally {group=previous;}
        return;
    }
    // pass 1 also contains a distinct Forward variant. That shader
    // consumes the full light environment and writes just one colour.
    const auto variant=Variant(pass,unsigned(flags));
    const bool wanted=mode==Mode::inspect ? scene.span!=0 : mayTry && (passMask&PassBit(variant));
    if(!wanted || !context || !Active()) {
        if(wide && span.chain.call)span.Close(true);
        original(level,context,pass,copies,flags,cache);return;
    }
    auto& c=scene.survey;
    if(wide) {
        if(span.Accept(level,context,int(pass),copies,flags,++c.groups)) {
            group=&span.run;
            span.run.upload=c.groups;
            __try {original(level,context,pass,copies,flags,cache);}
            __finally {group=nullptr;}
        } else {span.Close(true);original(level,context,pass,copies,flags,cache);}
        return;
    }
    const UINT effective=mode==Mode::inspect?pass:variant;
    Group active{At<ID3D11DeviceContext*>(context,8),effective,unsigned(flags),copies,++c.groups};
    if(mode!=Mode::inspect) {
        if(!active.dc) {original(level,context,pass,copies,flags,cache);return;}
        active.lane=Lane(effective,LayerKey(active.dc,int(pass)));
        if(active.lane==kNoLane){original(level,context,pass,copies,flags,cache);return;}
    }
    auto& trial=trials[active.lane];
    active.hint={level,copies};
    group=&active;
    if(mode!=Mode::inspect)active.running=trial.Start(active);
    __try {original(level,context,pass,copies,flags,cache);}
    __finally {
        group=previous;
        if(mode!=Mode::inspect) {
            trial.Finish(active,AbnormalTermination()!=FALSE);
            trial.plan.Learn(active.hint,active.draws);
        }
        if(active.draws>c.largest)c.largest=active.draws;
    }
}
bool MatchesSpan(UINT rva,UINT bytes,UINT expected) noexcept {
    return edf::Readable(image+rva,bytes) && Stamp(image+rva,bytes)==expected;
}
// The constant uploader can be installed by the palette owner.
// Verify the claim, near thunk and the actual code module before use.
const void* OwnedCallback(unsigned rva,const char* source,const Byte** registered=nullptr) noexcept {
    const auto* site=image+rva;
    if(!edf::Readable(site,5) || site[0]!=0xE8)return nullptr;
    for(UINT i=0;i<5;++i) {
        const auto* owner=edf::CodeOwner(site+i);
        if(!owner || std::strcmp(owner,source))return nullptr;
    }
    const auto* thunk=pacing::MaterialThunk(site);
    if(!edf::Readable(thunk,12) || thunk[0]!=0x48 || thunk[1]!=0xB8 || thunk[10]!=0xFF || thunk[11]!=0xE0)return nullptr;
    if(registered) {
        MEMORY_BASIC_INFORMATION code{};
        if(!VirtualQuery(thunk,&code,sizeof(code)) || code.State!=MEM_COMMIT ||
           code.Protect!=PAGE_EXECUTE_READ)return nullptr;
        *registered=thunk;
    }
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
    // Ask the owner to verify its successful install, unchanged thunk
    // and exact ApplyMaterial destination at this particular call.
    if(!FrameMaterialRedirect(0x10FF77C))return false;
    // Preserve the dispatcher's own signatures too. The palette module
    // can own the one constant upload after InstallMaterials succeeded.
    return MatchesSpan(0x1151330,0x7D,0x30D1530Eu) && MatchesSpan(0x1145000,0x180,0x3FF71187u) &&
           MatchesSpan(0x1145180,0x120,0xFA8715A6u) && MatchesSpan(0x111F3E0,0x18C,0x5C67DF68u) &&
           MatchesSpan(0x1144D80,0x120,0xD2E7F63Au) && MatchesSpan(0x11452A0,0x140,0x9518F9A6u) &&
           (MatchesSpan(0x1144EA0,0x158,0x927D20E0u) ||
            (OwnedCallback(0x1144EDC,"native_bone_update.cpp") &&
             MatchesSpan(0x1144EA0,0x3C,0xE47F4EEEu) && MatchesSpan(0x1144EE1,0x117,0x007C3067u)));
}
struct ChainAudit {
    UINT mask=0;
    const char* writer="unchecked";
    void Reject(unsigned bit,unsigned address,const char* what) noexcept {
        mask|=1u<<bit;
        Log("INSTANCE12 refused bit=%08X site=%X stage=%s",1u<<bit,address,what);
    }
};
template<unsigned K>
bool InstallLoop(ChainAudit& audit) noexcept {
    bool changed=false;
    if(RedirectCall(image+kLoops[K].call,image+kMapDraw,reinterpret_cast<void*>(&MapLoop<K>),changed) && changed)
        return true;
    audit.Reject(17+K,kLoops[K].call,"loop_redirect");return false;
}
bool InstallLoops(ChainAudit& audit) noexcept {
    // One stable bit per invariant. 0..5 describe the original map
    // selection and CPU pose writers. 6..9 pin the update path. Bits
    // 10..16 describe the seven loops, 17..23 their actual redirects.
    struct Region {UINT start,size,stamp;const char* name;};
    constexpr Region regions[]={
        {kMapDraw,0x88,0xFBEDC073u,"dispatch"}, {0x186FD0,0x20,0xD9D6D424u,"pass"},
        {0x1869E0,0x95,0xEB4AB5A2u,"instance_stream"}, {0x1100270,4,0x898E31E0u,"bone_count"},
        {0x1701D0,0x80,0xFF7DBFACu,"unit"}, {0x170250,0x44,0x9EFC0D1Cu,"nodes"},
        {0x1116A10,0x8E,0x4BFCD819u,"upload_before"}, {0x1116AA3,0x1B,0x2CF07371u,"upload_after"},
        {0x113D240,0x10,0xBB3B31B8u,"update_subresource"}};
    for(UINT i=0;i<sizeof(regions)/sizeof(*regions);++i) {
        const auto& region=regions[i];
        if(!MatchesSpan(region.start,region.size,region.stamp))audit.Reject(i,region.start,region.name);
    }
    constexpr UINT write=0x1116A9E;
    // The original E8 targets the engine's UpdateSubresource wrapper.
    // Its only accepted substitute is the palette owner's registered
    // ObserveWrite. Keep both adjacent byte ranges and the callee intact.
    if(MatchesSpan(write,5,0xD955C681u) && pacing::MaterialThunk(image+write)==image+0x113D240)
        audit.writer="stock";
    else {
        const Byte* thunk=nullptr;
        const auto* callback=OwnedCallback(write,"native_bone_update.cpp",&thunk);
        if(PaletteWriteRedirect(write,thunk,callback))audit.writer="palette";
        else {audit.writer="unknown";audit.Reject(9,write,"upload_owner");}
    }
    if(audit.mask)return false;
    for(UINT i=0;i<sizeof(kLoops)/sizeof(*kLoops);++i) {
        const auto& loop=kLoops[i];
        if((passMask&PassBit(loop.pass)) && !MatchesSpan(loop.start,loop.bytes,loop.stamp)) {
            audit.Reject(10+i,loop.start,"loop_signature");
            passMask&=~PassBit(loop.pass);
        }
    }
    // An unavailable stage stays stock. A partially installed pair of
    // loops also stays stock because each wrapper checks the active mask.
    if((passMask&PassBit(0)) && !(InstallLoop<0>(audit) && InstallLoop<1>(audit)))passMask&=~PassBit(0);
    if((passMask&PassBit(1)) && !(InstallLoop<2>(audit) && InstallLoop<3>(audit)))passMask&=~PassBit(1);
    if((passMask&PassBit(3)) && !(InstallLoop<4>(audit) && InstallLoop<5>(audit)))passMask&=~PassBit(3);
    if((passMask&PassBit(forward::stage)) && !InstallLoop<6>(audit))passMask&=~PassBit(forward::stage);
    return passMask!=0;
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
    if(mode!=Mode::inspect){KeepProgram(shader,data,length);return;}
    const Signature id{UINT(length),Stamp(data,length)};
    shader->SetPrivateData(kShader,sizeof(id),&id);
}
void TagLayout(ID3D11InputLayout* layout,const D3D11_INPUT_ELEMENT_DESC* elements,UINT count) noexcept {
    if(!ready.load(std::memory_order_acquire) || !layout || !elements || !count ||
       count>D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENT_COUNT)return;
    if(mode!=Mode::inspect){KeepLayout(layout,elements,count);return;}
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
bool Install(bool diagnostic,bool release) noexcept {
    if((!diagnostic && !release) || !image || ready.load(std::memory_order_acquire))return false;
    wchar_t value[12]{};
    const auto size=release ? 0u : GetEnvironmentVariableW(L"EDF6_INSTANCE12",value,12);
    if(release)mode=Mode::native;
    else if(size==7 && !std::wcscmp(value,L"inspect"))mode=Mode::inspect;
    else if(size==5 && !std::wcscmp(value,L"proof"))mode=Mode::proof;
    else if(size==6 && !std::wcscmp(value,L"native"))mode=Mode::native;
    else return false;
    if(mode!=Mode::inspect) {
        const auto n=release ? 0u : GetEnvironmentVariableW(L"EDF6_INSTANCE12_PASS",value,12);
        if(release || (n==3 && !std::wcscmp(value,L"all"))) {
            selectedPass=UINT_MAX;passMask=kAllPasses;
        } else {
            if(n!=1 || value[0]<L'0' || value[0]>L'5')return false;
            selectedPass=unsigned(value[0]-L'0');passMask=PassBit(selectedPass);
            if(!passMask)return false;
        }
    }
    const auto chainLength=release ? 0u : GetEnvironmentVariableW(L"EDF6_INSTANCE12_CHAIN",value,12);
    if(chainLength && (chainLength!=1 || (value[0]!=L'0' && value[0]!=L'1')))return false;
    const bool requestWide=mode!=Mode::inspect && (!chainLength || value[0]==L'1');
    if((passMask&PassBit(forward::stage)) && !requestWide)return false;
    const unsigned requestMask=passMask;
    const bool programs=MaterialsMatch();
    const bool caller=MatchesSpan(0x175BF0,0x2E0,0x2D24F60Du) && MatchesSpan(0x175E40,0x32,0x4636139Cu);
    const bool stream=MatchesSpan(0x113D250,0x129,0xA20D8608u) && MatchesSpan(0x113EE40,0x1F,0x9C59FD2Eu);
    const bool verified=programs && caller && stream;
    if(verified && mode!=Mode::inspect && !retire12::Listen(&Collect)) {
        Log("INSTANCE12 unavailable: retirement registry full");return false;
    }
    // 0x175E60 must remain the voxel renderer's one audited call.
    // Register before its setup. Its hook dispatches to us only for
    // ordinary meshes, and drains any held prefix before custom geometry.
    const bool owner=verified && voxel::RegisterInstanceDraw(&GroupHook,&Drain);
    const bool cached=owner && InstallDraw<kCached>();
    const bool material=cached && InstallDraw<kMaterial>();
    ChainAudit audit{};
    wide=material && requestWide && InstallLoops(audit);
    if(requestWide)Log("INSTANCE12 chain=%d pass=%u writer=%s errors=%08X requested=%02X enabled=%02X",
        wide,selectedPass,audit.writer,audit.mask,requestMask,wide?passMask:0u);
    const bool installed=material && (!requestWide || wide);
    ready.store(installed,std::memory_order_release);
    Log("INSTANCE12 inspect=%d verified=%d groups=%d cached=%d material=%d offlineOnly=1 checks=%d/%d/%d "
        "proof=%d native=%d pass=%u wide=%d",installed && mode==Mode::inspect,verified,owner,cached,material,
        programs,caller,stream,installed && mode!=Mode::inspect,installed && mode==Mode::native,selectedPass,wide);
    return installed;
}
void BeginView() noexcept {
    if(!ready.load(std::memory_order_acquire))return;
    if(mode!=Mode::inspect && (group || span.chain.inside))return;
    if(!geometry12::ticket || !geometry12::Current()) {
        // Offline permission is revoked on another thread. Resources
        // are retired only here, on their original render thread. An
        // outstanding submission is retried at the next view, never
        // treated as complete just because the mission has ended.
        mayTry=false;
        if(group || (wide && span.chain.inside))return;
        if(wide && span.chain.call)span.Close(true);
        if(mode!=Mode::inspect && scene.epoch)for(auto& trial:trials)if(!trial.running)trial.Reset();
        scene.epoch=0;
        return;
    }
    if(wide && span.chain.call)span.Close(true);
    if(scene.epoch!=geometry12::ticket) {
        scene.epoch=geometry12::ticket;scene.span=scene.view=scene.layouts=0;
        scene.survey.Start();
        if(mode!=Mode::inspect)for(auto& trial:trials)trial.Reset();
        if(wide)for(auto& survey:span.surveys)survey={};
    }
    if(mode!=Mode::inspect) {
        ++scene.view;scene.proofTaken=false;mayTry=false;
        for(unsigned i=0;i<kLanes;++i) {
            auto& trial=trials[i];
            trial.mayTry=(passMask&PassBit(PassOf(i))) && trial.View(scene.view);
            mayTry|=trial.mayTry;
        }
        if(wide)for(unsigned i=0;i<=forward::stage;++i)span.surveys[i].Report(scene.view,i);
        return;
    }
    const auto next=Window(++scene.view);
    if(next==scene.span)return;
    if(scene.span)Report();
    scene.span=next;
    scene.survey.Start();
}
} // namespace crew::instance12
