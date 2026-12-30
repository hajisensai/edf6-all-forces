#include "gpufx_field12_game.h"
#include "gpufx_mesh12_coverage.h"
#include "gpufx_mesh12_session.h"
#include "gpufx_mesh12_game.h"
#include "gpufx_instance12_game.h"
#include "gpufx_extra_instances12_game.h"
#include "gpufx_plant12_game.h"
#include "gpufx_marks12.h"
#include "gpufx_material12_install.h"
#include "gpufx_ui12_game.h"
#include "gpufx_field12.h"
#include "gpufx_field_color12.h"
#include "gpufx_field_color12_native.h"
#include "gpufx_field_color12_batch.h"
#include "gpufx_field_color12_targets.h"
#include "../continuous_laser_logic.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <charconv>
#include <cstring>

namespace crew {
namespace {
using Byte=unsigned char;
using Microsoft::WRL::ComPtr;
constexpr unsigned kField=0x10EE90,kIndexed=0x10F8CC,kEndCall=0x11E403C,kEnd=0x11E1590;
constexpr unsigned kSubmitCall=0x11E4029,kSubmit=0x11E1630;
constexpr unsigned kShadowSubmitCall=0x11E40BC,kShadowEndCall=0x11E40D2;
constexpr GUID kProgram={0x570d7f67,0xbc07,0x4173,{0xb3,0xe4,0xfd,0x73,0x37,0x09,0x99,0xa8}};
bool enabled[2]{},observe=false,queueOnly=false,releaseColour=false;
bool modelQueue=false,grassQueue=false;
bool requestedMultiple=false,preferDense=false;
field12::SpanHistory<continuous::ViewKey> history;
struct Counts {
    unsigned calls[4]{},triangles[4]{};
    unsigned vbMismatch=0,ibMismatch=0,owners=0;
    Byte* previous=nullptr;
};
thread_local Counts draws{};
thread_local unsigned frames=0;
thread_local bool reported[4]{};
thread_local bool usedView[2]{};

// Tag only the two immutable, byte-checked ZPass shaders. The shader
// object owns the copy, so its lifetime is identical to the native cache.
HRESULT STDMETHODCALLTYPE Vertex(ID3D11Device* device,const void* bytes,SIZE_T length,ID3D11ClassLinkage* classes,
                                 ID3D11VertexShader** out) noexcept {
    const auto hr=device->CreateVertexShader(bytes,length,classes,out);
    if(SUCCEEDED(hr) && out && *out && !classes) {
        mesh12::OnVertex(*out,bytes,length);
        plant12::Tag(*out,bytes,length);
        marks12::Tag(*out,bytes,length);
        instance12::TagShader(*out,bytes,length);
        extra_instances12::TagShader(*out,bytes,length);
        ui12::Tag(*out,bytes,length);
        if(observe || releaseColour)fieldcolor::OnVertex(*out,bytes,length);
        if(field12::MatchesShader(bytes,length,true))(*out)->SetPrivateData(kProgram,UINT(length),bytes);
    }
    return hr;
}
HRESULT STDMETHODCALLTYPE Pixel(ID3D11Device* device,const void* bytes,SIZE_T length,ID3D11ClassLinkage* classes,
                                ID3D11PixelShader** out) noexcept {
    const auto hr=device->CreatePixelShader(bytes,length,classes,out);
    if(SUCCEEDED(hr) && out && *out && !classes) {
        mesh12::OnPixel(*out,bytes,length);
        plant12::Tag(*out,bytes,length);
        marks12::Tag(*out,bytes,length);
        instance12::TagShader(*out,bytes,length);
        extra_instances12::TagShader(*out,bytes,length);
        ui12::Tag(*out,bytes,length);
        if(observe || releaseColour)fieldcolor::OnPixel(*out,bytes,length);
        if(field12::MatchesShader(bytes,length,false))(*out)->SetPrivateData(kProgram,UINT(length),bytes);
    }
    return hr;
}
bool Bytecode(ID3D11DeviceChild* shader,void* code,UINT bytes) noexcept {
    UINT size=bytes;
    return shader && SUCCEEDED(shader->GetPrivateData(kProgram,&size,code)) && size==bytes;
}
field12::Programs diagnosticCode;
bool diagnosticReady=false;
bool trackDepth=false,laterOnly=false;
// Only the explicit colour comparison needs to identify whether the
// exact owner and index buffer previously ran on the native queue.
struct DepthEvent {
    const Byte* owner;
    const ID3D11Buffer* indices;
    UINT count;
    bool native=false;
    unsigned ordinal=0;
};
std::vector<DepthEvent> early;
bool tracked=true;
void TrackDepth(ID3D11DeviceContext* dc,const Byte* self,UINT n) noexcept {
    if(!tracked)return;
    ComPtr<ID3D11Buffer> ib;
    dc->IAGetIndexBuffer(&ib,nullptr,nullptr);
    try {early.push_back({self,ib.Get(),n});}catch(...){tracked=false;}
}
const DepthEvent* PriorDepth(ID3D11DeviceContext* dc,const Byte* self,UINT n) noexcept {
    if(!trackDepth || !tracked || !dc || !self)return nullptr;
    ComPtr<ID3D11Buffer> ib;
    for(auto i=early.rbegin();i!=early.rend();++i) {
        if(i->owner!=self || i->count!=n)continue;
        if(!ib)dc->IAGetIndexBuffer(&ib,nullptr,nullptr);
        if(ib && i->indices==ib.Get())return &*i;
    }
    return nullptr;
}
void RememberDepthPrograms(ID3D11DeviceContext* dc) noexcept {
    if(diagnosticReady)return;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
    diagnosticReady=Bytecode(vs.Get(),diagnosticCode.vertex,sizeof(diagnosticCode.vertex)) &&
        Bytecode(ps.Get(),diagnosticCode.pixel,sizeof(diagnosticCode.pixel)) && diagnosticCode.Valid();
}
void CompareSelectedDepth(ID3D11DeviceContext* dc,UINT n,const unsigned char* self) noexcept {
    field12::Comparison proof{};
    float matrix[16]{};
    if(self)std::memcpy(matrix,self+0xD0,sizeof(matrix));
    const bool complete=diagnosticReady && self && field12::CompareDepth(dc,diagnosticCode,n,matrix,proof);
    const auto* status=!diagnosticReady ? "no ZPass programs" :
        !complete ? (proof.result.failure ? proof.result.failure : "probe failed") :
        !proof.sameWorld ? "matrix differs" : !proof.samples11 && !proof.result.samples ? "no coverage" :
        proof.samples11!=proof.result.samples || proof.different ? "different" :
        proof.Exact() ? "identical" : "covered without depth change";
    const auto* prior=PriorDepth(dc,self,n);
    const auto* source=prior ? (prior->native ? "dx12" : "dx11") : tracked ? "unseen" : "unknown";
    Log("FIELD12 zproof count=%u world=%d direct=%d samples=%llu/%llu changed=%u/%u different=%u "
        "maxUlp=%u first=%u,%u z=%.9g/%.9g status=%s hr=%08lX prior=%s pairedDepth=%d depthCopies=%u "
        "picked=%u laterOnly=%d",n,proof.sameWorld,proof.result.directDepth,
        proof.samples11,proof.result.samples,proof.changed11,proof.changed12,proof.different,proof.maxUlp,
        proof.firstX,proof.firstY,double(proof.reference),double(proof.candidate),status,proof.result.error,
        source,proof.result.pairedDepth,proof.result.depthCopies,prior ? prior->ordinal : 0u,laterOnly);
}
using SubmitFn=void(*)(Byte*,Byte*,int);
bool IsField(const Byte* object) noexcept {
    const auto* vtable=object ? At<Byte*>(object,0) : nullptr;
    return vtable && At<Byte*>(vtable,8)==image+kField && !At<void*>(object,0x18);
}
bool GrassCollector() noexcept {
    // Terrain destruction installs its suppression filter later in the
    // startup sequence. Both routes only queue a card ID. A changed or
    // foreign call target must end the terrain span.
    constexpr unsigned site=0x16778F;
    if(image[site]!=0xe8)return false;
    static const Byte* const expected=[]() noexcept -> const Byte* {
        const auto* fn=image+site+5+At<std::int32_t>(image,site+1);
        if(fn==image+0x168820)return fn;
        const auto* owner=edf::CodeOwner(image+site);
        if(owner && std::strcmp(edf::SourceName(owner),"terrain_destruct.cpp")==0)return fn;
        return nullptr;
    }();
    return expected && image+site+5+At<std::int32_t>(image,site+1)==expected;
}
field12::Submission Classify(const Byte* object) noexcept {
    using field12::Submission;
    if(!object)return Submission::barrier;
    if(At<void*>(object,0x18))return queueOnly ? Submission::queued : Submission::barrier;
    const auto* vt=At<Byte*>(object,0);
    if(!vt)return Submission::barrier;
    const auto* fn=At<Byte*>(vt,8);
    if(fn==image+kField)return Submission::terrain;
    // 0x1711D0 selects map LOD and 0x171C70 links visible instances;
    // 0x170CE0 actually draws the list afterwards. 0x167620 filters
    // grass visibility and appends card IDs. Run both CPU callbacks in
    // place, without ending the single ordered list of field draws.
    if(modelQueue && vt==image+0x176BA08 && fn==image+0x1711D0 && At<Byte*>(vt,16)==image+0x171C70)
        return Submission::queued;
    if(grassQueue && vt==image+0x178CEC8 && fn==image+0x167620 && GrassCollector())
        return Submission::queued;
    return Submission::barrier;
}
struct Capture {
    field12::Renderer renderer;
    field12::Programs code;
    field12::Frame frame;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    ID3D11DeviceContext* context=nullptr;
    Byte* system=nullptr;
    Byte* owner=nullptr;
    Byte** list=nullptr;
    std::size_t first=0,end=0,next=0;
    std::vector<Byte*> direct;
    unsigned runs=0,queued=0,models=0,grass=0;
    const char* rejected=nullptr;
    unsigned attempts=0,submitted=0,failed=0;
    std::uint64_t totalDraws=0,totalIndices=0,totalRuns=0,totalDirect=0;
    std::uint64_t seenDraws=0,seenIndices=0;
    std::uint64_t totalPaired=0,totalDepthBytes=0,reusedLists=0;
    bool replay=false,held=false;
    int pass=0;
    // Sample full view boundaries rather than assuming that an Umbra
    // chunk is a frame. Count owners separately from meshes/indices.
    struct Reach {
        unsigned blocks=0,active=0,first=0,best=0,bestAt=0,all=0,selected=0,available=0,picked=0;
    } reach;
    field12::SpanPreference* preference=nullptr;
    std::uint64_t plannedViews=0,passedBlocks=0,missedViews=0;
    // Preserve the order of eligible spans for offline selection tests.
    // The actual pass continues to draw every block in place.
    static constexpr unsigned kSpanSamples=80;
    unsigned spans[kSpanSamples]{};
    unsigned views=0;
    bool sample=false;
    void NextView() noexcept {
        auto* previous=preference;
        preference=nullptr;
        if(!reach.blocks) {
            if(previous)previous->Observe(0,0);
            return;
        }
        if(sample && reach.active) {
            // At most 65536 entries per block, hence <= 5 digits per count.
            char order[6*kSpanSamples+1]{};
            auto* out=order;
            for(unsigned i=0;i<reach.active && i<kSpanSamples;++i) {
                if(i)*out++=',';
                out=std::to_chars(out,out+5,spans[i]).ptr;
            }
            Log("FIELD12 reach pass=%d view=%u blocks=%u active=%u owners=%u first=%u best=%u at=%u "
                "onePerBlock=%u selected=%u order=%s target=%u deadline=%u picked=%u",pass,views,
                reach.blocks,reach.active,reach.available,reach.first,reach.best,reach.bestAt,reach.all,
                reach.selected,order,previous ? previous->target : 1u,previous ? previous->deadline : 1u,reach.picked);
        }
        if(previous) {
            // A camera cut may end the view before the expected ordinal.
            // With no handoff all blocks ran normally, so this is also
            // a complete observation. Adapt immediately on that view.
            if(reach.active){++plannedViews;missedViews+=reach.picked==0;}
            if(sample || !reach.picked)previous->Observe(reach.active,reach.best);
        }
        ++views;
        sample=(observe || requestedMultiple) && (views<4 || views%127==0);
        reach={};
    }

    void Clear() noexcept {
        frame.draws.clear();direct.clear();frame.depth.Reset();frame.system.Reset();
        context=nullptr;owner=nullptr;vertex.Reset();pixel.Reset();
        rejected=nullptr;held=false;
    }
    void Begin(Byte* commander,int stage) noexcept {
        pass=stage;
        system=commander;first=end=next=0;
        ++reach.blocks;
        // One transfer per view. Unsupported later blocks still draw
        // immediately via the original callbacks, in their original order.
        const bool eligible=!usedView[stage==3];
        if(!eligible && !sample)return;
        // Command 4 walks the view list at 0x11E400B, or the shadow
        // list at 0x11E4099. Both use the same FieldRender ZPass.
        list=At<Byte**>(system,pass==3 ? 0x20 : 0x60);
        const auto count=At<std::size_t>(system,pass==3 ? 0x30 : 0x70);
        if(!list || count>65536 || !Readable(list,count*sizeof(Byte*)))return;
        const auto chosen=field12::Select(count,[&](std::size_t i){
            const auto kind=Classify(list[i]);
            if(sample && kind==field12::Submission::terrain)++reach.available;
            return kind;
        });
        if(!chosen.terrain)return;
        if(sample || preference) {
            if(sample && reach.active<kSpanSamples)spans[reach.active]=unsigned(chosen.terrain);
            ++reach.active;
            if(!reach.first)reach.first=unsigned(chosen.terrain);
            if(chosen.terrain>reach.best){reach.best=unsigned(chosen.terrain);reach.bestAt=reach.blocks;}
            reach.all+=unsigned(chosen.terrain);
        }
        if(!eligible)return;
        if(preference && !preference->Accept(reach.active,unsigned(chosen.terrain))) {
            // first=end=0 keeps every original callback, even for a
            // candidate whose material or depth test we have not seen.
            ++passedBlocks;
            return;
        }
        try {direct.reserve(chosen.terrain);}catch(...){return;}
        reach.picked=reach.active;
        first=chosen.first;end=chosen.end;runs=unsigned(chosen.runs);queued=models=grass=0;
    }
    const char* Add(ID3D11DeviceContext* c,UINT n,Byte* self) noexcept {
        if(owner!=self || (context && context!=c))return "field submission changed";
        const bool initial=frame.draws.empty();
        context=c;
        ComPtr<ID3D11Predicate> predicate;
        BOOL testValue=FALSE;c->GetPredication(&predicate,&testValue);
        if(predicate)return "field predication";
        ComPtr<ID3D11VertexShader> vs;
        ComPtr<ID3D11PixelShader> ps;
        c->VSGetShader(&vs,nullptr,nullptr);c->PSGetShader(&ps,nullptr,nullptr);
        if(initial) {
            if(!Bytecode(vs.Get(),code.vertex,sizeof(code.vertex)))return "field vertex shader";
            if(!Bytecode(ps.Get(),code.pixel,sizeof(code.pixel)))return "field pixel shader";
            vertex=vs;pixel=ps;
        } else if(vertex.Get()!=vs.Get() || pixel.Get()!=ps.Get())return "field shaders changed";
        ComPtr<ID3D11GeometryShader> gs;ComPtr<ID3D11HullShader> hs;ComPtr<ID3D11DomainShader> ds;
        c->GSGetShader(&gs,nullptr,nullptr);c->HSGetShader(&hs,nullptr,nullptr);c->DSGetShader(&ds,nullptr,nullptr);
        if(gs || hs || ds)return "field extra shader";
        ComPtr<ID3D11DepthStencilView> depth;
        ID3D11RenderTargetView* colours[8]{};
        c->OMGetRenderTargets(8,colours,&depth);
        bool writes=false;
        for(auto* target:colours)if(target){writes=true;target->Release();}
        if(writes || !depth)return "field colour pass";
        UINT mask=0;c->OMGetBlendState(nullptr,nullptr,&mask);
        if(!(mask&1))return "field sample mask";
        ComPtr<ID3D11DepthStencilState> test;
        c->OMGetDepthStencilState(&test,nullptr);
        D3D11_DEPTH_STENCIL_DESC z{};
        z.DepthEnable=TRUE;z.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;z.DepthFunc=D3D11_COMPARISON_LESS;
        if(test)test->GetDesc(&z);
        ComPtr<ID3D11RasterizerState> state;
        c->RSGetState(&state);
        D3D11_RASTERIZER_DESC rs{};
        rs.CullMode=D3D11_CULL_BACK;rs.FillMode=D3D11_FILL_SOLID;rs.DepthClipEnable=TRUE;
        if(state)state->GetDesc(&rs);
        D3D11_VIEWPORT vp{};UINT viewCount=1;c->RSGetViewports(&viewCount,&vp);
        if(viewCount!=1)return "field viewport count";
        ComPtr<ID3D11Buffer> camera,world;
        c->VSGetConstantBuffers(0,1,&camera);c->VSGetConstantBuffers(1,1,&world);
        if(!camera || !world)return "field transforms";
        if(initial) {
            D3D11_BUFFER_DESC b{};camera->GetDesc(&b);
            if(b.ByteWidth!=608)return "field b0 layout";
            world->GetDesc(&b);
            if(b.ByteWidth!=64)return "field b1 layout";
            frame.depth=depth;frame.system=camera;frame.viewport=vp;frame.raster=rs;frame.test=z;
        } else if(frame.depth.Get()!=depth.Get() || frame.system.Get()!=camera.Get() ||
                  std::memcmp(&frame.viewport,&vp,sizeof(vp)) || std::memcmp(&frame.raster,&rs,sizeof(rs)) ||
                  std::memcmp(&frame.test,&z,sizeof(z)))return "field state changed";
        field12::Draw draw{};
        UINT stride=0,vo=0,io=0;
        c->IAGetVertexBuffers(0,1,&draw.vb,&stride,&vo);
        c->IAGetIndexBuffer(&draw.ib,&draw.format,&io);
        D3D11_PRIMITIVE_TOPOLOGY topology{};c->IAGetPrimitiveTopology(&topology);
        if(topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST || !draw.vb || !draw.ib || stride!=field12::kStride ||
           vo || io || !n || n%3)return "field IA layout";
        float matrix[16];
        std::memcpy(matrix,self+0xD0,sizeof(matrix));
        draw.Transform(matrix);draw.count=n;
        try {frame.draws.push_back(std::move(draw));}catch(...){return "field capture memory";}
        return nullptr;
    }
    void Finish() {
        field12::Stats stats{};
        const bool ok=!rejected && held && geometry12::Current() && renderer.Run(context,code,frame,stats);
        if(ok) {
            ++submitted;totalDraws+=stats.issued;totalIndices+=stats.indices;totalRuns+=runs;
            totalDirect+=stats.directDepth;totalPaired+=stats.pairedDepth;totalDepthBytes+=stats.depthBytes;
            reusedLists+=stats.reusedCommands;
            if(trackDepth && !pass && tracked && early.size()>=frame.draws.size()) {
                const auto offset=early.size()-frame.draws.size();
                for(std::size_t i=0;i<frame.draws.size();++i) {
                    auto& event=early[offset+i];
                    if(event.indices!=frame.draws[i].ib.Get() || event.count!=frame.draws[i].count){tracked=false;break;}
                    event.native=true;event.ordinal=reach.picked;
                }
            }
            if(sample)reach.selected+=unsigned(direct.size());
        } else {
            ++failed;
            if(held) {
                // Nothing was published. The commander's direct objects
                // are still alive and their draw call is no longer held.
                replay=true;
                // Queued non-terrain submissions have already been made
                // once. Never replay them, even on a device failure.
                for(auto* object:direct)reinterpret_cast<SubmitFn>(image+kSubmit)(system,object,pass);
                replay=false;
            }
        }
        if(++attempts%300==0 || (ok ? submitted==1 : failed==1)) {
            const auto* why=rejected ? rejected : stats.failure ? stats.failure : "empty run";
            Log("FIELD12 %s attempts=%u submitted=%u fallback=%u totalDraws=%llu totalIndices=%llu "
                "objects=%zu draws=%u indices=%u bytes=%u status=%s hr=%08lX slice=%u runs=%u queued=%u totalRuns=%llu "
                "directDepth=%d totalDirect=%llu models=%u grass=%u seenDraws=%llu seenIndices=%llu "
                "extraAttempts=0 extraSubmitted=0 busyChecks=0 pairedDepth=%d totalPaired=%llu "
                "depthCopies=%u depthBytes=%llu totalDepthBytes=%llu reusedLists=%llu "
                "plannedViews=%llu passedBlocks=%llu missedViews=%llu",
                pass==3 ? "shadow" : "native",attempts,submitted,failed,
                static_cast<unsigned long long>(totalDraws),static_cast<unsigned long long>(totalIndices),
                direct.size(),stats.issued,stats.indices,stats.bytes,ok ? "active" : why,stats.error,stats.slice,
                runs,queued,static_cast<unsigned long long>(totalRuns),stats.directDepth,
                static_cast<unsigned long long>(totalDirect),models,grass,
                static_cast<unsigned long long>(seenDraws),static_cast<unsigned long long>(seenIndices),
                stats.pairedDepth,static_cast<unsigned long long>(totalPaired),stats.depthCopies,
                static_cast<unsigned long long>(stats.depthBytes),static_cast<unsigned long long>(totalDepthBytes),
                static_cast<unsigned long long>(reusedLists),static_cast<unsigned long long>(plannedViews),
                static_cast<unsigned long long>(passedBlocks),static_cast<unsigned long long>(missedViews));
        }
        Clear();usedView[pass==3]=true;
    }
};
Capture captures[2]; // separate ring, DSV dimensions and counters for each pass
void Submit(Byte* commander,Byte* obj,int pass) {
    const auto original=reinterpret_cast<SubmitFn>(image+kSubmit);
    const unsigned which=pass==3;
    if(!geometry12::Current()) {
        if(mesh12::Batching())mesh12::EndRun();
        auto& pending=captures[which];
        if(pending.held && !pending.owner && !pending.replay) {
            pending.rejected="offline session changed";pending.Finish();
        }
        original(commander,obj,pass);return;
    }
    if(mesh12::Batching()) {
        // Dispatch the block to exactly one renderer. Never steal a
        // replay or a prefix the standalone terrain path already owns.
        const auto& held=captures[which];
        if(held.replay || held.owner || held.held)mesh12::EndRun();
        else {
            if(mesh12::BeforeSubmit(commander,obj,pass,&Classify)) {
                original(commander,obj,pass);return;
            }
        }
    }
    if(!enabled[which] || (usedView[which] && !captures[which].sample) || (pass && pass!=3) || !commander) {
        original(commander,obj,pass);return;
    }
    auto& q=captures[which];
    if(!q.next)q.Begin(commander,pass);
    const auto index=q.next++;
    if(index<q.first || index>=q.end){original(commander,obj,pass);return;}
    const auto action=q.system==commander && q.list[index]==obj ? Classify(obj) : field12::Submission::barrier;
    if(action==field12::Submission::queued) {
        ++q.queued;
        if(!At<void*>(obj,0x18)) {
            if(At<Byte*>(obj,0)==image+0x176BA08)++q.models;
            else ++q.grass;
        }
        original(commander,obj,pass);
        if(index+1==q.end)q.Finish();
        return;
    }
    if(action!=field12::Submission::terrain || q.direct.size()==q.direct.capacity()) {
        if(index>q.first)q.Finish();
        usedView[which]=true;original(commander,obj,pass);return;
    }
    q.direct.push_back(obj);
    q.owner=obj;
    original(commander,obj,pass);
    q.owner=nullptr;
    if(index+1==q.end)q.Finish();
}

void Inspect(ID3D11DeviceContext* c,unsigned pass,Byte* self) noexcept {
    ID3D11RenderTargetView* targets[8]{};
    ComPtr<ID3D11DepthStencilView> dsv;
    c->OMGetRenderTargets(8,targets,&dsv);
    unsigned colours=0,first=0;
    for(auto* target:targets)if(target) {
        D3D11_RENDER_TARGET_VIEW_DESC desc{};target->GetDesc(&desc);
        if(!colours)first=unsigned(desc.Format);
        ++colours;target->Release();
    }
    D3D11_TEXTURE2D_DESC depth{};
    D3D11_DEPTH_STENCIL_VIEW_DESC view{};
    if(dsv) {
        ComPtr<ID3D11Resource> resource;
        ComPtr<ID3D11Texture2D> texture;
        dsv->GetDesc(&view);dsv->GetResource(&resource);
        if(resource && SUCCEEDED(resource.As(&texture)))texture->GetDesc(&depth);
    }
    D3D11_DEPTH_STENCIL_DESC z{};
    z.DepthEnable=TRUE;z.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;z.DepthFunc=D3D11_COMPARISON_LESS;
    ComPtr<ID3D11DepthStencilState> state;
    c->OMGetDepthStencilState(&state,nullptr);
    if(state)state->GetDesc(&z);
    D3D11_RASTERIZER_DESC raster{};
    raster.CullMode=D3D11_CULL_BACK;raster.DepthClipEnable=TRUE;
    ComPtr<ID3D11RasterizerState> rs;
    c->RSGetState(&rs);if(rs)rs->GetDesc(&raster);
    D3D11_VIEWPORT vp{};UINT n=1;c->RSGetViewports(&n,&vp);
    ComPtr<ID3D11Buffer> vb,ib,b0,b1;
    UINT stride=0,vertexOffset=0,indexOffset=0;DXGI_FORMAT format{};
    c->IAGetVertexBuffers(0,1,&vb,&stride,&vertexOffset);
    c->IAGetIndexBuffer(&ib,&format,&indexOffset);
    c->VSGetConstantBuffers(0,1,&b0);c->VSGetConstantBuffers(1,1,&b1);
    D3D11_BUFFER_DESC system{},world{};
    if(b0)b0->GetDesc(&system);
    if(b1)b1->GetDesc(&world);
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    c->IAGetPrimitiveTopology(&topology);
    const auto* vtable=At<Byte*>(self,0);
    const auto fn=At<std::uintptr_t>(vtable,8)-reinterpret_cast<std::uintptr_t>(image);
    Log("FIELD12 pass=%u objectFn=%llX batch=%d rtv=%u/%u dsv=%u/%u/%u %ux%u samples=%u "
        "z=%d/write%u/func%u stencil=%d cull=%u ccw=%d clip=%d bias=%d scissor=%d "
        "vp=%u/%.0f,%.0f,%.0f,%.0f topo=%u vb=%u+%u ib=%u+%u cb=%u/%u",
        pass,static_cast<unsigned long long>(fn),At<void*>(self,0x18)!=nullptr,colours,first,
        unsigned(view.Format),unsigned(view.ViewDimension),view.Flags,depth.Width,depth.Height,depth.SampleDesc.Count,
        z.DepthEnable,unsigned(z.DepthWriteMask),unsigned(z.DepthFunc),z.StencilEnable,unsigned(raster.CullMode),
        raster.FrontCounterClockwise,raster.DepthClipEnable,raster.DepthBias,raster.ScissorEnable,
        n,double(vp.TopLeftX),double(vp.TopLeftY),double(vp.Width),double(vp.Height),unsigned(topology),
        stride,vertexOffset,unsigned(format),indexOffset,system.ByteWidth,world.ByteWidth);
    if(pass==0 || pass==3) {
        D3D11_BUFFER_DESC vertices{},indices{};
        if(vb)vb->GetDesc(&vertices);
        if(ib)ib->GetDesc(&indices);
        ComPtr<ID3D11InputLayout> layout;
        c->IAGetInputLayout(&layout);
        ComPtr<ID3D11BlendState> blend;
        D3D11_BLEND_DESC coverage{};
        UINT sampleMask=0;
        c->OMGetBlendState(&blend,nullptr,&sampleMask);
        if(blend)blend->GetDesc(&coverage);
        Log("FIELD12 buffers pass=%u stride=%u vbBytes=%u ibBytes=%u bind=%X/%X usage=%u/%u "
            "access=%X/%X cbBind=%X/%X coverage=%d mask=%08X meshLayout=%d",pass,stride,vertices.ByteWidth,indices.ByteWidth,
            vertices.BindFlags,indices.BindFlags,unsigned(vertices.Usage),unsigned(indices.Usage),
            vertices.CPUAccessFlags,indices.CPUAccessFlags,system.BindFlags,world.BindFlags,
            coverage.AlphaToCoverageEnable,sampleMask,mesh12::FieldLayout(layout.Get(),stride));
    }
}
void CheckBuffers(ID3D11DeviceContext* c,Byte* self,UINT n) noexcept {
    const auto* donor=At<Byte*>(self,0xC8);
    if(!donor)return;
    const auto* vertex=At<Byte*>(donor,0x160);
    const auto* meshes=At<Byte*>(donor,0x170);
    const auto count=At<std::uint64_t>(donor,0x180);
    ComPtr<ID3D11Buffer> vb,ib;
    c->IAGetVertexBuffers(0,1,&vb,nullptr,nullptr);c->IAGetIndexBuffer(&ib,nullptr,nullptr);
    if(!vertex || At<ID3D11Buffer*>(vertex,0)!=vb.Get())++draws.vbMismatch;
    if(meshes && count<65536)for(std::uint64_t i=0;i<count;++i) {
        const auto* index=At<Byte*>(meshes,i*0xA0+0x28);
        if(index && At<ID3D11Buffer*>(index,0)==ib.Get() && At<UINT>(index,0x28)==n)return;
    }
    ++draws.ibMismatch;
}
void MarkNativeDepth(std::size_t start,unsigned count) noexcept {
    if(!trackDepth || !tracked)return;
    if(start>early.size() || early.size()-start<count){tracked=false;return;}
    for(std::size_t i=start;i<start+count;++i)early[i].native=true;
}
void Indexed(ID3D11DeviceContext* c,UINT n,unsigned pass,Byte* self) noexcept {
    auto& capture=captures[pass==3];
    if(!geometry12::Current()) {
        if(pass==1)fieldcolor::CancelSession();
        if((pass==0 || pass==3) && !capture.replay) {
            if(mesh12::Batching())mesh12::EndRun();
            if(capture.owner) {
                capture.rejected="offline session changed";
                // Finish replays this complete direct owner exactly
                // once. Do not also submit its remaining meshes here.
                if(capture.held)return;
            }
        }
        c->DrawIndexed(n,0,0);
        coverage::geometry::Original(coverage::geometry::field);
        return;
    }
    if((pass==0 || pass==3) && enabled[pass==3] && !capture.replay) {
        ++capture.seenDraws;
        capture.seenIndices+=n;
    }
    if(observe && !capture.replay && pass<4 && self) {
        if(!pass && trackDepth)TrackDepth(c,self,n);
        if(!pass || pass==3)RememberDepthPrograms(c);
        if(pass==1) {
            fieldcolor::Observe(c,n,self);
            const auto* prior=laterOnly && capture.reach.picked>1 ? PriorDepth(c,self,n) : nullptr;
            if(field12::ProbeDraw(laterOnly,prior!=nullptr,prior && prior->native,prior ? prior->ordinal : 0u) &&
               fieldcolor::OriginalCompared(c,n,self,&CompareSelectedDepth))return;
            if(fieldcolor::TakeDraw(c,n,self))return;
        }
        if(!reported[pass]){reported[pass]=true;Inspect(c,pass,self);}
        ++draws.calls[pass];draws.triangles[pass]+=n/3;
        if(!pass) {
            if(self!=draws.previous){++draws.owners;draws.previous=self;}
            if(frames<2 || frames%300==0)CheckBuffers(c,self,n);
        }
    }
    // The diagnostic branch above already offered the draw to the same
    // collector. A declined proof must reach the original exactly once.
    if(!observe && releaseColour && pass==1 && !capture.replay && self && fieldcolor::TakeDraw(c,n,self))return;
    if((!pass || pass==3) && enabled[pass==3] && !capture.owner && !capture.held && !capture.replay &&
       mesh12::Batching()) {
        const bool diagnostic=!pass && trackDepth && tracked && !early.empty();
        if(mesh12::Terrain(c,n,int(pass),self,diagnostic ? early.size()-1 : 0,
                           diagnostic ? &MarkNativeDepth : nullptr))return;
    }
    if(enabled[pass==3] && (!pass || pass==3) && capture.owner && !capture.replay) {
        if(!capture.rejected)capture.rejected=capture.Add(c,n,self);
        if(!capture.rejected)capture.held=true;
        if(capture.held)return;
    }
    // The original call sets StartIndex and BaseVertex to zero.
    c->DrawIndexed(n,0,0);
    coverage::geometry::Original(coverage::geometry::field);
}
// Sample only in the existing developer probe. Identify the actual
// direct callbacks between field runs before considering any new merge.
void Gaps(Byte* const* list,std::size_t count) noexcept {
    if(!list || count>65536)return;
    struct Entry {unsigned rva=0,hits=0;};
    Entry entries[64]{};
    unsigned used=0,queued=0,other=0,animations=0;
    std::size_t first=0,last=count;
    while(first<last && !IsField(list[first]))++first;
    while(last>first && !IsField(list[last-1]))--last;
    if(last<=first+1)return;
    for(auto i=first+1;i<last-1;++i) {
        const auto* obj=list[i];
        if(!obj || IsField(obj))continue;
        if(At<void*>(obj,0x18)){++queued;continue;}
        const auto* vt=At<Byte*>(obj,0);
        if(!vt)continue;
        if(vt==image+0x17C4030)++animations; // firstperson.cpp replaces this vtable's slot 1
        const auto address=At<std::uintptr_t>(vt,8)-reinterpret_cast<std::uintptr_t>(image);
        const auto rva=address<0x2400000 ? unsigned(address) : 0u;
        unsigned k=0;
        while(k<used && entries[k].rva!=rva)++k;
        if(k==64){++other;continue;}
        if(k==used){entries[k].rva=rva;++used;}
        ++entries[k].hits;
    }
    if(!used && !queued)return;
    for(unsigned i=0;i<used;++i)for(unsigned j=i+1;j<used;++j)
        if(entries[j].hits>entries[i].hits)std::swap(entries[i],entries[j]);
    for(unsigned i=4;i<used;++i)other+=entries[i].hits;
    const auto span=field12::Select(count,[&](std::size_t i){return Classify(list[i]);});
    Log("FIELD12 gaps group=%u queued=%u span=%zu runs=%zu callbacks=%X/%u,%X/%u,%X/%u,%X/%u other=%u animation=%u",
        frames,queued,span.terrain,span.runs,entries[0].rva,entries[0].hits,entries[1].rva,entries[1].hits,
        entries[2].rva,entries[2].hits,entries[3].rva,entries[3].hits,other,animations);
}
void End(Byte* commander,int pass) {
    if(mesh12::Batching())mesh12::EndRun();
    auto& pending=captures[pass==3];
    if(!geometry12::Current() && pending.held && !pending.replay) {
        pending.rejected="offline session changed";pending.Finish();
    }
    captures[pass==3].next=0;
    if(pass==3) {
        reinterpret_cast<void(*)(Byte*,int)>(image+kEnd)(commander,pass);
        return;
    }
    const bool sample=observe && geometry12::Current() && (frames<3 || frames%300==0);
    std::uint64_t objects=0;
    unsigned fields=0,direct=0,runs=0,longest=0,run=0;
    if(sample && !pass && commander) {
        const auto* list=At<Byte**>(commander,0x60);
        objects=At<std::uint64_t>(commander,0x70);
        if(list && objects<1000000)for(std::uint64_t i=0;i<objects;++i) {
            const auto* obj=list[i];
            const auto* vt=obj ? At<Byte*>(obj,0) : nullptr;
            const bool field=vt && At<Byte*>(vt,8)==image+kField;
            fields+=field;
            if(field && !At<void*>(obj,0x18)) {
                ++direct;
                if(!run)++runs;
                if(++run>longest)longest=run;
            } else run=0;
        }
        if(runs>1)Gaps(list,objects);
    }
    const auto before=draws.calls[0];
    reinterpret_cast<void(*)(Byte*,int)>(image+kEnd)(commander,pass);
    if(sample) {
        Log("FIELD12 Z group=%u objects=%llu fields=%u direct=%u runs=%u longest=%u draws=%u indices=%u "
            "owners=%u batchDraws=%u mismatch=%u/%u deferred=%u shadow=%u",
            frames,static_cast<unsigned long long>(objects),fields,direct,runs,longest,draws.calls[0],
            draws.triangles[0]*3,draws.owners,draws.calls[0]-before,draws.vbMismatch,draws.ibMismatch,
            draws.calls[1],draws.calls[3]);
    }
    draws=Counts{};++frames;
}
bool Fingerprint(unsigned start,unsigned bytes,unsigned expected) noexcept {
    if(!Readable(image+start,bytes))return false;
    unsigned hash=2166136261u;
    for(unsigned i=0;i<bytes;++i)hash=(hash^image[start+i])*16777619u;
    return hash==expected;
}
bool ShaderSite(unsigned site,Byte slot,std::uintptr_t target) noexcept {
    // These two creation sites pass bytecode in [rbp+6Fh] and the
    // native output pointer in the fifth argument. Preserve both.
    const Byte original[]={0x48,0x8b,0x55,0x6f,0xff,0x50,slot};
    Byte entry[]={0x48,0x8b,0x55,0x6f,0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0};
    std::memcpy(entry+6,&target,sizeof(target));
    return edf::RedirectToCode(image+site,original,sizeof(original),entry,sizeof(entry))!=nullptr;
}
bool InstallShaderSites() noexcept {
    static material12::Once sites;
    return sites.Run([]() noexcept {
        return Fingerprint(0x1161DE9,0x23,0xB90B9FF0) && Fingerprint(0x1162129,0x23,0x44513818) &&
            ShaderSite(0x1161E03,0x78,reinterpret_cast<std::uintptr_t>(&Pixel)) &&
            ShaderSite(0x1162143,0x60,reinterpret_cast<std::uintptr_t>(&Vertex));
    });
}
}

void SetNativeMesh12Offline(bool offline) noexcept {
    // Simulation thread: only the generation changes. Resets, frozen
    // draw replay and resource retirement stay on the render thread.
    geometry12::session.Set(offline);
}
void BeginNativeField12View() noexcept {
    if(geometry12::Refresh()) {
        mesh12::RequestReset();fieldcolor::RequestReset();
        for(auto& capture:captures) {
            capture.preference=nullptr;capture.reach={};
            if(!capture.held && !capture.owner && !capture.replay)capture.renderer.Reset();
        }
        history={};
    }
    mesh12::BeginView();
    fieldcolor::BeginView();
    // A revoked session also visits the render-thread retire path.
    instance12::BeginView();
    extra_instances12::BeginView();
    // A new view starts with the regular single-batch eligibility.
    // Additional batches never initiate a duplicate depth transfer.
    usedView[0]=usedView[1]=false;
    if(trackDepth){early.clear();tracked=true;}
    if(!geometry12::Current())return;
    if(enabled[0])captures[0].NextView();
    if(enabled[1])captures[1].NextView();
}
void SelectNativeField12View(const continuous::ViewKey& key) noexcept {
    if(!geometry12::Current())return;
    if(mesh12::SelectView(key))return;
    if(!preferDense)return;
    auto& main=captures[0];
    main.preference=history.ForView(key);
    if(main.preference && !main.preference->observed)main.sample=true;
}
bool InstallNativeField12(bool probe,bool enable,bool shadow,bool share,bool multi,bool colour,
                          bool meshes,bool interface12,bool materials,bool hud12,bool trails12,bool instances) noexcept {
    if(!image)return false;
    bool materialReady=false;
    if(materials) {
        const auto mask=material12::Mask(plant12::Installed(),marks12::Installed());
        const bool programs=mask && InstallShaderSites();
        const bool layouts=programs && mesh12::InstallLayoutsOnly();
        materialReady=layouts && fieldcolor::InstallMaterialTargets(mask);
        Log("MATERIAL12 shaders=%d layouts=%d requested=%02X surfaces=%d",programs,layouts,mask,materialReady);
    }
    // HUD strips and masks have their own contracts. A user can enable
    // them without enabling the unrelated terrain batch recorder.
    const bool wantUI=interface12 || hud12 || trails12;
    const bool uiReady=wantUI && InstallShaderSites();
    if(uiReady)ui12::Install(interface12,hud12,trails12);
    // Instance layout tagging is independent of opaque ground batching.
    // The session must be guarded even when only this channel is enabled.
    if(instances)geometry12::session.RequireOffline();
    const bool tagged=instances && InstallShaderSites() && mesh12::InstallLayoutsOnly();
    if(tagged)fieldcolor::InstallMaterialTargets(0x7f);
    const bool instanceReady=tagged && instance12::Install(false,true);
    const bool debrisReady=tagged && extra_instances12::Install(false,true);
    if(!probe && !enable && !shadow)return (materialReady || uiReady || instanceReady) &&
        (!materials || materialReady) && (!wantUI || uiReady) && (!instances || (instanceReady && debrisReady));
    if(!retire12::Listen(&field12::Renderer::Collect) || !retire12::Listen(&fieldcolor::Renderer::Collect) ||
       !retire12::Listen(&fieldcolor::Batch::Collect))return false;
    if(meshes || probe)geometry12::session.RequireOffline();
    const bool requested=meshes && geometry12::MeshSettings(enable,shadow,share,multi,colour);
    if(meshes && !requested)Log("MESH12 disabled: requires terrain, shadow, shared targets, multi and colour");
    constexpr Byte passSave[]={0x44,0x89,0x44,0x24,0x28};
    constexpr Byte ownerSave[]={0x48,0x89,0x4c,0x24,0x38};
    constexpr Byte args[]={0x49,0x8b,0x4d,0x08,0x48,0x8b,0x01,0x45,0x33,0xc9,0x45,0x33,0xc0};
    constexpr Byte call[]={0x8B,0xD3,0xFF,0x50,0x60};
    constexpr Byte list[]={0x49,0x8B,0x5D,0x60,0x49,0x8B,0x45,0x70};
    constexpr Byte end[]={0x33,0xD2,0x49,0x8B,0xCD,0xE8,0x4F,0xD5,0xFF,0xFF};
    if(!Matches(0x10EEC3,passSave,sizeof(passSave)) || !Matches(0x10EECE,ownerSave,sizeof(ownerSave)) ||
       !Matches(0x10F8BF,args,sizeof(args)) || !Matches(kIndexed,call,sizeof(call)))return false;
    const bool mainSites=Matches(0x11E400B,list,sizeof(list)) && Matches(0x11E4037,end,sizeof(end));
    const bool depthVerified=enable && Fingerprint(0x11E400B,0x31,0x1F9D628B);
    const bool shadowVerified=shadow && Fingerprint(0x11E4099,0x39,0x98E34515) && Fingerprint(0x11E40CA,0xD,0x81E1F1C0);
    const bool canDraw=(probe || depthVerified || shadowVerified) && Fingerprint(kField,0xAD0,0x739F1133) &&
        Fingerprint(0x11E1776,0x1C,0x31A627BC);
    // At this call only, carry the saved pass and render object in the
    // two zero argument slots. The return address adds eight to both offsets.
    Byte entry[]={0x8b,0xd3,0x44,0x8b,0x44,0x24,0x30,0x4c,0x8b,0x4c,0x24,0x40,
                  0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0};
    const auto address=reinterpret_cast<std::uintptr_t>(&Indexed);
    std::memcpy(entry+14,&address,sizeof(address));
    auto redirect=[](unsigned site,unsigned target,void* hook) noexcept {
        bool changed=false;
        return RedirectCall(image+site,image+target,hook,changed) && changed;
    };
    const bool depthEnd=(probe || depthVerified) && mainSites && redirect(kEndCall,kEnd,reinterpret_cast<void*>(&End));
    const bool shadowEnd=shadowVerified && redirect(kShadowEndCall,kEnd,reinterpret_cast<void*>(&End));
    const bool ok=(depthEnd || shadowEnd) && edf::RedirectToCode(image+kIndexed,call,sizeof(call),entry,sizeof(entry));
    if(ok)coverage::Owner(coverage::geometry::field);
    observe=ok && probe && !meshes && depthEnd;
    trackDepth=observe && GetEnvironmentVariableW(L"EDF6_FIELD_COLOR12_COMPARE",nullptr,0)>1;
    wchar_t prior[2]{};
    const bool legacy=observe && GetEnvironmentVariableW(L"EDF6_FIELD_LEGACY_SPAN",prior,2)==1 && prior[0]==L'1';
    wchar_t dense[2]{},comparison[12]{};
    const bool request=trackDepth && GetEnvironmentVariableW(L"EDF6_FIELD_DENSE_COMPARE",dense,2)==1;
    const auto mode=request ? GetEnvironmentVariableW(L"EDF6_FIELD_COLOR12_COMPARE",comparison,12) : 0u;
    const auto selection=fieldcolor::Selection::Parse(comparison,mode);
    const bool denseSweep=request && dense[0]==L'1' && selection.sweep;
    const bool delayed=request && dense[0]==L'2' && selection.scan && !selection.sweep && !selection.focus;
    const bool shaders=ok && canDraw && InstallShaderSites();
    enabled[0]=shaders && depthEnd && depthVerified && redirect(kSubmitCall,kSubmit,reinterpret_cast<void*>(&Submit));
    enabled[1]=shaders && shadowEnd && redirect(kShadowSubmitCall,kSubmit,reinterpret_cast<void*>(&Submit));
    // 0x11E1630's non-null batch branch only appends to a vector,
    // 0x11E43F0 grows that vector and 0x11E1590 executes it later.
    queueOnly=shaders && Fingerprint(kSubmit,0x146,0xAD11EE92) &&
              Fingerprint(0x11E43F0,0x130,0x557F2096) && Fingerprint(kEnd,0xA0,0x1A256FB9);
    modelQueue=queueOnly && !legacy && Fingerprint(0x1711D0,0x190,0x1D11C98B) &&
               Fingerprint(0x171C70,0xB0,0xEB11178D) && Fingerprint(0x171DD0,0x12,0x81AD5DC7) &&
               At<Byte*>(image,0x178FCB0)==image+0x171DD0;
    grassQueue=queueOnly && !legacy && Fingerprint(0x167620,0x1C0,0xF1E42ECE) &&
               Fingerprint(0x168820,0x80,0xA8F30FD4) && Fingerprint(0x168D60,0x20,0x977AFE25) &&
               Fingerprint(0x58C70,0x60,0x4D4B0ABF);
    // Keep all engine depth creation sites intact. Aliasing an original
    // DSV for external writes invalidates later native occlusion tests.
    const bool release=requested && enabled[0] && enabled[1] && queueOnly;
    bool batches=false;
    if((observe || release) && shaders && share) {
        const bool bindings=fieldcolor::InstallSharedColours(release);
        batches=bindings && colour && !trackDepth && fieldcolor::InstallBatch(release);
        Log("FIELDCOLOR12 resources=%d batches=%d requested=%d",bindings,batches,colour);
    }
    requestedMultiple=multi;
    preferDense=field12::PreferDense(enabled[0],multi,legacy,trackDepth,denseSweep || delayed);
    laterOnly=preferDense && delayed;
    if(shaders && (observe || (release && batches))) {
        const bool ready=mesh12::Install(observe,enabled[0],enabled[1],
            field12::PreferDense(enabled[0],true,legacy,trackDepth,denseSweep),release);
        releaseColour=release && ready;
        if(!instances) {
            instance12::Install(probe && ready);
            extra_instances12::Install(probe && ready);
        }
    }
    // Mesh submission disables the *terrain* observer only. A separate
    // requested UI survey still needs its own indexed terminal.
    if(probe && !wantUI && shaders)ui12::Install();
    if(meshes)Log("MESH12 configured=1 prerequisites=%d installed=%d offlineOnly=1",requested,releaseColour);
    Log("FIELD12 geometry probe installed=%d native=%d verified=%d shadow=%d colourProbe=%d queueOnly=%d shared=0/0 "
        "mapQueue=%d grassQueue=%d multi=0 legacy=%d requestedMulti=%d limit=1 depth=private dense=%d denseSweep=%d laterOnly=%d",
        observe,enabled[0],canDraw,enabled[1],observe && shaders,queueOnly,modelQueue,grassQueue,legacy,multi,
        preferDense,preferDense && denseSweep,laterOnly);
    if(multi)Log("FIELD12 multi: keep host depth on DX11, choose at most one private main batch per view, dense=%d",preferDense);
    return ok && (!enable || enabled[0]) && (!shadow || enabled[1]) && (!probe || observe || meshes) &&
           (!meshes || releaseColour);
}
}
