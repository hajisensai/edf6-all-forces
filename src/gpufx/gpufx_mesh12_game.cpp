// Capture two indexed call sites in the native model helper and, only
// by explicit request, the verified terrain depth site in the same
// ordered run. No device vtable or foreign draws.
#include "gpufx_mesh12_game.h"
#include "gpufx_mesh12_plan.h"
#include "../continuous_laser_logic.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include "../fp_skin_gpu.h"
#include "../thermal.h"
#include <atomic>
#include <wrl/client.h>
#include <cstring>
#include <cwchar>

namespace crew {bool FirstPersonNativeAnimationDraw(const void* vtable) noexcept;}
namespace crew::mesh12 {
namespace {
using Byte=unsigned char;
constexpr unsigned kLod=0x1103DA0;
using LodFn=void(*)(Byte*,Byte*,int,Byte*,Byte*,std::uint8_t);
std::atomic<bool> installed{false};
bool enabled[2]{},grouped[2]{},proof=false,joint=false,cutout=false,focus=false,dense=false;
// A development-only fingerprint of unhandled materials. Bound objects
// are read before the prefix is returned, without a GPU readback.
bool diagnose=false;
constexpr GUID kDiagnostic={0x7b3bcced,0x8e84,0x4d26,{0xaa,0x27,0x54,0xa9,0xca,0x4e,0xf3,0x6f}};
struct Signature {UINT bytes=0,stamp=0;};
void Remember(ID3D11DeviceChild* shader,const void* data,SIZE_T length) noexcept {
    if(!diagnose || !shader || !data || !length || length>UINT_MAX)return;
    const Signature code{UINT(length),Stamp(data,length)};
    shader->SetPrivateData(kDiagnostic,sizeof(code),&code);
}
Signature Identity(ID3D11DeviceChild* shader) noexcept {
    Signature id{};
    UINT bytes=sizeof(id);
    if(shader)shader->GetPrivateData(kDiagnostic,&bytes,&id);
    return id;
}
void Material(ID3D11DeviceContext* dc,int pass) noexcept {
    using Microsoft::WRL::ComPtr;
    static thread_local UINT64 signatures[32]{};
    static thread_local UINT count=0;
    if(!dc || count>=32)return;
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
    dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
    const auto v=Identity(vs.Get()),p=Identity(ps.Get());
    const auto key=(UINT64(v.stamp)<<32)|p.stamp;
    for(UINT i=0;i<count;++i)if(signatures[i]==key)return;
    signatures[count++]=key;
    ComPtr<ID3D11ShaderResourceView> tex,extra;
    dc->PSGetShaderResources(0,1,&tex);dc->PSGetShaderResources(1,1,&extra);
    D3D11_TEXTURE2D_DESC t{};D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    if(tex) {
        ComPtr<ID3D11Resource> resource;
        ComPtr<ID3D11Texture2D> image2d;
        tex->GetDesc(&view);tex->GetResource(&resource);
        if(resource && SUCCEEDED(resource.As(&image2d)))image2d->GetDesc(&t);
    }
    ComPtr<ID3D11Buffer> vertex,vcb,pcb;
    UINT stride=0,offset=0;
    dc->IAGetVertexBuffers(0,1,&vertex,&stride,&offset);
    dc->VSGetConstantBuffers(2,1,&vcb);dc->PSGetConstantBuffers(2,1,&pcb);
    D3D11_BUFFER_DESC a{},b{};if(vcb)vcb->GetDesc(&a);if(pcb)pcb->GetDesc(&b);
    ComPtr<ID3D11SamplerState> sampler;dc->PSGetSamplers(0,1,&sampler);
    D3D11_SAMPLER_DESC sample{};if(sampler)sampler->GetDesc(&sample);
    Log("MESH12 material pass=%d vs=%08X/%u ps=%08X/%u stride=%u cb2=%u/%u same=%d "
        "t0=%u/%u extent=%ux%u mips=%u usage=%u flags=%X/%X t1=%d sampler=%u anisotropy=%u",
        pass,v.stamp,v.bytes,p.stamp,p.bytes,stride,a.ByteWidth,b.ByteWidth,vcb && vcb.Get()==pcb.Get(),
        unsigned(view.Format),unsigned(t.Format),t.Width,t.Height,t.MipLevels,unsigned(t.Usage),t.BindFlags,
        t.MiscFlags,extra!=nullptr,unsigned(sample.Filter),sample.MaxAnisotropy);
}
struct Totals {
    std::uint64_t models=0,seen=0,indices=0,eligible=0,batches=0,native=0,nativeIndices=0,fallback=0;
    unsigned viewModels=0,previous=0,skip=0,tests=0,exact=0,rejects=0;
    bool used=false,failed=false;
    std::uint64_t owners=0,joined=0,depthBytes=0;
    unsigned longest=0,reused=0,mixedExact=0;
    std::uint64_t lists=0,saved=0,fieldReplay=0,cutoutDraws=0,cutoutNative=0,cutoutExact=0,textures=0;
    std::uint64_t fieldSeen=0,fieldIndices=0,fieldAccepted=0,fieldNative=0,fieldNativeIndices=0,mixed=0;
    bool Choose(unsigned view,bool possible) noexcept {
        if(possible)++viewModels;
        if(used || failed || !possible)return false;
        if(!proof)return true;
        return viewModels>skip && tests<12 && (exact<4 || (joint && !focus && mixedExact<2)) && view>=4 && (view-4)%17==0;
    }
};
struct Scene {
    Renderer renderer;
    field12::SpanHistory<continuous::ViewKey,Weights> history;
    DensePlan plan;
    const void* commander=nullptr;
    const Byte* const* list=nullptr;
    std::size_t length=0;
    std::uint64_t planned=0,missed=0;
    Totals pass[2];
    unsigned views=0;
};
thread_local Scene scene;
struct Run {
    Totals* total;
    ID3D11DeviceContext* context;
    int pass;
    bool candidate,open,first;
    unsigned count,owners;
    Stats result;
    unsigned fields=0,fieldIndices=0;
    std::size_t firstField=0;
    MarkDepth mark=nullptr;
    bool ordered=false;

    void Refusal(const Stats& s) noexcept {
        if(++total->rejects<=4 || total->rejects%4096==0)
            Log("MESH12 refused pass=%d view=%u reason=%s hr=%08lX rejects=%u",
                pass,scene.views,s.failure ? s.failure : "unknown",s.error,total->rejects);
    }
    void Finish() noexcept {
        if(!open)return;
        open=false;candidate=false;
        scene.renderer.End(result);
        if(!count)return;
        auto& t=*total;
        t.used=true;
        if(result.replayed){t.fallback+=count-fields;t.fieldReplay+=fields;}
        if(result.failure)Refusal(result);
        if(result.copiedDepth) {
            if(!pass && ordered && scene.plan.history)scene.plan.Handoff(count,result.indices,owners);
            ++t.batches;t.owners+=owners;t.joined+=owners>1;t.reused+=result.reusedDepth;
            t.depthBytes+=std::uint64_t(result.width)*result.height*8;
            t.lists+=result.reusedCommands;t.saved+=result.savedGeometry;
            t.cutoutDraws+=result.clipped;t.textures+=result.textures;
            if(result.clipped==count && result.Exact())++t.cutoutExact;
            if(owners>t.longest)t.longest=owners;
            if(fields && count>fields){++t.mixed;t.mixedExact+=result.Exact();}
            if(!proof) {
                t.native+=count-fields;t.nativeIndices+=result.indices-fieldIndices;
                t.cutoutNative+=result.clipped;
                t.fieldNative+=fields;t.fieldNativeIndices+=fieldIndices;
                if(fields && mark)mark(firstField,fields);
            }
        }
        if(proof) {
            ++t.tests;
            t.exact+=result.Exact();
            t.failed=result.different || (result.executed && !result.compared);
            Log("MESH12 proof pass=%d view=%u count=%u indices=%u kinds=%02X extent=%ux%u slice=%u "
                "compared=%d changed=%u/%u different=%u first=%u,%u z=%08X/%08X status=%s hr=%08lX "
                "tests=%u exact=%u owners=%u reused=%d field=%u model=%u mixedExact=%u "
                "cutouts=%u textures=%u cutoutExact=%llu",pass,scene.views,count,result.indices,result.kinds,result.width,result.height,
                result.slice,result.compared,result.changed11,result.changed12,result.different,result.x,result.y,
                result.reference,result.candidate,result.failure ? result.failure : result.different ? "different" :
                result.Exact() ? "identical" : "no coverage",result.error,t.tests,t.exact,owners,result.reusedDepth,fields,count-fields,t.mixedExact,
                result.clipped,result.textures,t.cutoutExact);
        } else if(result.copiedDepth && (t.batches<=3 || t.batches%300==0)) {
            Log("MESH12 submitted pass=%d view=%u count=%u indices=%u kinds=%02X extent=%ux%u slice=%u "
                "directDepth=0 copiedDepth=%d bytes=%u owners=%u reused=%d field=%u model=%u cutouts=%u textures=%u",pass,scene.views,count,result.indices,result.kinds,
                result.width,result.height,result.slice,result.copiedDepth,result.bytes,owners,result.reusedDepth,fields,count-fields,result.clipped,result.textures);
        }
    }
    bool Add(ID3D11DeviceContext* dc,UINT n,UINT start,INT base,bool terrain=false,
             std::size_t event=0,MarkDepth commit=nullptr) noexcept {
        auto& t=*total;
        const bool measure=!pass && ordered && scene.plan.history;
        if(terrain){++t.fieldSeen;t.fieldIndices+=n;}
        else {++t.seen;t.indices+=n;}
        if(!candidate){if(measure)scene.plan.Observe(n,terrain);return false;}
        // A visible body elsewhere in a mixed batch is not evidence
        // that an alpha-tested part affected the depth surface.
        if(focus && (terrain || !CutoutBound(dc))){Finish();return false;}
        if(dc!=context || start || base) {Finish();candidate=false;return false;}
        if(!open) {
            if(!scene.renderer.Begin(dc,proof,result,cutout)) {
                Refusal(result);candidate=false;t.used=true;return false;
            }
            open=true;
        }
        Stats why{};
        if(!scene.renderer.Capture(n,why)) {
            // Preserve submission order. Finish the accepted prefix
            // before the original unsupported material can write Z.
            if(diagnose && t.rejects<256)Material(dc,pass);
            if(measure)scene.plan.CloseRun();
            Refusal(why);Finish();return false;
        }
        if(measure)scene.plan.Observe(n,terrain);
        if(first){first=false;++owners;}
        ++count;
        if(terrain) {
            if(!fields){firstField=event;mark=commit;}
            else if(event!=firstField+fields || commit!=mark)mark=nullptr;
            ++fields;fieldIndices+=n;++t.fieldAccepted;
        } else ++t.eligible;
        return true;
    }
};
thread_local Run* current=nullptr;
thread_local Run span{};
thread_local Sequence sequence{};
thread_local const void* fieldOwner=nullptr;
thread_local bool firstFieldDraw=false;
void STDMETHODCALLTYPE Indexed(ID3D11DeviceContext* dc,UINT n,UINT start,INT base) noexcept {
    if(!current || !current->Add(dc,n,start,base))dc->DrawIndexed(n,start,base);
}
void Lod(Byte* level,Byte* ctx,int pass,Byte* skin,Byte* pose,std::uint8_t flag) {
    const auto draw=reinterpret_cast<LodFn>(image+kLod);
    const bool actor=sequence.Consume(pass);
    const auto previous=current;
    if(previous) {
        previous->Finish();previous->candidate=false;
        current=nullptr;
        __try {draw(level,ctx,pass,skin,pose,flag);}
        __finally {current=previous;}
        return;
    }
    if((pass!=0 && pass!=3) || !enabled[pass==3] || !scene.views || !ctx || !level || flag ||
       fpskin::Active() || thermal::WantsCapture()) {
        span.Finish();
        draw(level,ctx,pass,skin,pose,flag);return;
    }
    auto* const dc=At<ID3D11DeviceContext*>(ctx,8);
    if(!actor || span.context!=dc || span.pass!=pass)span.Finish();
    auto& t=scene.pass[pass==3];++t.models;
    const auto meshes=At<std::uint64_t>(level,0xC0);
    const bool scheduled=!pass && scene.plan.history;
    const bool choose=t.Choose(scene.views,meshes>=((focus || scheduled) ? 1u : 2u)) &&
                      (!scheduled || (actor && scene.plan.armed));
    Run one{&t,dc,pass,choose,false,true,0,0,{}};
    if(actor && !span.open){span=one;span.ordered=true;}
    current=actor ? &span : &one;
    current->first=true;
    __try {draw(level,ctx,pass,skin,pose,flag);}
    __finally {
        current=nullptr;
        if(!actor)one.Finish();
    }
}

HRESULT STDMETHODCALLTYPE LayoutHook(ID3D11Device* device,const D3D11_INPUT_ELEMENT_DESC* elements,
                                     UINT count,const void* code,SIZE_T bytes,ID3D11InputLayout** out) noexcept {
    const auto hr=device->CreateInputLayout(elements,count,code,bytes,out);
    if(SUCCEEDED(hr) && out && *out)TagLayout(*out,elements,count);
    return hr;
}

bool Fingerprint(unsigned start,unsigned length,unsigned stamp) noexcept {
    return edf::Readable(image+start,length) && Stamp(image+start,length)==stamp;
}
bool Dispatch(unsigned site,const Byte* expected,std::size_t size,std::size_t preserve,
              std::uintptr_t address,edf::Branch branch=edf::Branch::kCall) noexcept {
    // Preserve the final LEA/MOV of RDX for the two input-layout sites.
    // All other argument registers and stack slots already match the ABI.
    Byte thunk[20]{};
    if(preserve+12>sizeof(thunk))return false;
    std::memcpy(thunk,expected,preserve);
    thunk[preserve]=0x48;thunk[preserve+1]=0xb8;
    std::memcpy(thunk+preserve+2,&address,sizeof(address));
    thunk[preserve+10]=0xff;thunk[preserve+11]=0xe0;
    return edf::RedirectToCode(image+site,expected,size,thunk,preserve+12,branch)!=nullptr;
}
}
void OnVertex(ID3D11VertexShader* vs,const void* data,SIZE_T length) noexcept {
    if(installed.load(std::memory_order_acquire)){TagVertex(vs,data,length);Remember(vs,data,length);}
}
void OnPixel(ID3D11PixelShader* ps,const void* data,SIZE_T length) noexcept {
    if(installed.load(std::memory_order_acquire)){TagPixel(ps,data,length);Remember(ps,data,length);}
}
bool Batching() noexcept {
    return installed.load(std::memory_order_acquire) && (grouped[0] || grouped[1]);
}
bool SelectView(const continuous::ViewKey& key) noexcept {
    if(!Batching() || !joint || !grouped[0])return false;
    if(dense)scene.plan.Start(scene.history.ForView(key));
    // The joint path owns this pass. Do not simultaneously learn an
    // empty standalone view from a block never offered to field12.
    return true;
}
namespace {
DispatchKind Identify(const Byte* obj,Classifier classify) noexcept {
    if(!obj)return DispatchKind::other;
    const auto type=classify(obj);
    if(type==field12::Submission::queued)return DispatchKind::queue;
    if(joint && type==field12::Submission::terrain)return DispatchKind::terrain;
    if(!At<void*>(obj,0x18) && FirstPersonNativeAnimationDraw(At<const void*>(obj,0)))
        return DispatchKind::actor;
    return DispatchKind::other;
}
void AdvancePlan(const Byte* commander,const Byte* object,DispatchKind kind,Classifier classify) noexcept {
    auto& plan=scene.plan;
    if(!plan.open) {
        auto& main=scene.pass[0];
        scene.commander=commander;
        // No additional scan after this viewport's sole transfer, nor
        // on an ordinary (non-sampled) view in proof mode. Actual call
        // counters still observe all subsequent runs without GPU reads.
        const bool consider=commander && !main.used && !main.failed &&
            (!proof || (scene.views>=4 && (scene.views-4)%17==0 && main.tests<12));
        scene.length=consider ? At<std::size_t>(commander,0x70) : 0;
        scene.list=consider ? At<const Byte* const*>(commander,0x60) : nullptr;
        const bool valid=scene.list && scene.length && scene.length<=65536 &&
            Readable(scene.list,scene.length*sizeof(Byte*));
        plan.Block(scene.length,valid,[&](std::size_t i){return Identify(scene.list[i],classify);});
    }
    const bool matched=!plan.rangeValid || (commander && commander==scene.commander && plan.index<scene.length &&
        At<const Byte* const*>(commander,0x60)==scene.list && At<std::size_t>(commander,0x70)==scene.length &&
        scene.list[plan.index]==object);
    if(!matched)span.Finish();
    plan.Enter(kind,matched);
    if(!plan.armed && kind!=DispatchKind::queue)span.Finish();
}
}
bool BeforeSubmit(const void* commander,const void* object,int pass,Classifier classify) noexcept {
    fieldOwner=nullptr;firstFieldDraw=false;
    if(current){current->Finish();current->candidate=false;EndRun();return false;}
    DispatchKind action=DispatchKind::other;
    if(commander && object && classify && (pass==0 || pass==3) && grouped[pass==3]) {
        action=Identify(static_cast<const Byte*>(object),classify);
        if(action==DispatchKind::terrain){fieldOwner=object;firstFieldDraw=true;}
    }
    if(!sequence.Advance(commander,pass,action))span.Finish();
    if(!pass && scene.plan.history && classify)AdvancePlan(static_cast<const Byte*>(commander),
                                                          static_cast<const Byte*>(object),action,classify);
    return joint && (pass==0 || pass==3) && grouped[pass==3];
}
bool Terrain(ID3D11DeviceContext* dc,UINT count,int pass,const void* object,std::size_t event,MarkDepth mark) noexcept {
    if(!joint || (pass!=0 && pass!=3) || !grouped[pass==3] || !scene.views)return false;
    if(!object || object!=fieldOwner || sequence.stage!=pass || current) {
        span.Finish();return false;
    }
    if(span.open && (span.context!=dc || span.pass!=pass))span.Finish();
    if(firstFieldDraw) {
        firstFieldDraw=false;
        auto& t=scene.pass[pass==3];
        const bool choose=t.Choose(scene.views,true) && (pass || !scene.plan.history || scene.plan.armed);
        if(!span.open) {
            span=Run{&t,dc,pass,choose,false,true,0,0,{}};
            span.ordered=true;
        }
        span.first=true;
    }
    return span.Add(dc,count,0,0,true,event,mark);
}
void EndRun() noexcept {
    sequence={};fieldOwner=nullptr;firstFieldDraw=false;
    span.Finish();
    span.context=nullptr;span.candidate=false;
    scene.plan.EndBlock();scene.commander=nullptr;scene.list=nullptr;scene.length=0;
}
void BeginView() noexcept {
    if(!installed.load(std::memory_order_acquire))return;
    EndRun();
    if(scene.plan.history) {
        auto& plan=scene.plan;
        if(plan.active && plan.scans) {
            ++scene.planned;scene.missed+=!plan.chosen;
            if(scene.planned<=3 || scene.planned%127==0)
                Log("MESH12 plan views=%llu blocks=%u active=%u scans=%u passed=%u picked=%u "
                    "target=%u deadline=%u modelCost=%u fieldCost=%u "
                    "best=%llu/%llu taken=%llu/%llu missed=%llu",
                    scene.planned,plan.blocks,plan.active,plan.scans,plan.passed,plan.chosen,
                    plan.history->target,plan.history->deadline,plan.history->model,plan.history->field,
                    plan.peak.draws,plan.peak.indices,plan.picked.draws,plan.picked.indices,scene.missed);
        }
        scene.plan.Learn();
    }
    for(unsigned i=0;i<2;++i)if(enabled[i]) {
        auto& t=scene.pass[i];
        if(scene.views && (scene.views==4 || scene.views%120==0))
            Log("MESH12 coverage pass=%u views=%u models=%llu seenDraws=%llu seenIndices=%llu "
                "accepted=%llu batches=%llu native=%llu nativeIndices=%llu replayed=%llu "
                "refused=%u tests=%u exact=%u proof=%d owners=%llu merged=%llu longest=%u reused=%u depthBytes=%llu "
                "fieldSeen=%llu fieldIndices=%llu fieldAccepted=%llu fieldNative=%llu fieldNativeIndices=%llu "
                "mixed=%llu mixedExact=%u fieldReplayed=%llu reusedLists=%llu savedGeometry=%llu "
                "cutouts=%llu cutoutNative=%llu cutoutExact=%llu textures=%llu",i*3,scene.views,t.models,t.seen,t.indices,
                t.eligible,t.batches,t.native,t.nativeIndices,t.fallback,t.rejects,t.tests,t.exact,proof,
                t.owners,t.joined,t.longest,t.reused,t.depthBytes,t.fieldSeen,t.fieldIndices,t.fieldAccepted,
                t.fieldNative,t.fieldNativeIndices,t.mixed,t.mixedExact,t.fieldReplay,t.lists,t.saved,
                t.cutoutDraws,t.cutoutNative,t.cutoutExact,t.textures);
        t.previous=t.viewModels;t.viewModels=0;t.used=false;
        t.skip=t.previous && !focus && (i || !dense) ? (37*t.tests)%t.previous : 0;
    }
    ++scene.views;
}
void Install(bool probe,bool mainDepth,bool shadowDepth,bool allowDense) noexcept {
    if(!image || installed.load(std::memory_order_acquire))return;
    wchar_t setting[16]{};
    const auto n=GetEnvironmentVariableW(L"EDF6_MESH12",setting,16);
    if(!n || n>=16)return;
    joint=!std::wcscmp(setting,L"jointproof") || !std::wcscmp(setting,L"joint");
    proof=probe && (!std::wcscmp(setting,L"proof") || !std::wcscmp(setting,L"jointproof"));
    if(!proof && std::wcscmp(setting,L"native") && std::wcscmp(setting,L"joint"))return;
    if(!proof && !mainDepth && !shadowDepth)return;
    // The existing palette uploader at 0x1104131, rigid upload at
    // 0x1103F78, first-person/thermal and timing chain at 0x1103FD1,
    // and material dispatcher at 0x10FF59C remain independently owned.
    const bool verified=Fingerprint(0x1104136,0x34,0xEF7F4A92) &&
        Fingerprint(kLod,0x1D8,0x5577B016) && Fingerprint(0x1103F7D,0x54,0x3C7ADD59) &&
        Fingerprint(0x1103FD6,0x28,0x6F2EBC94) && Fingerprint(0x10FFAC0,0xA0,0x8DD21D22) &&
        Fingerprint(0x10FF549,0x13,0xFC04D020) && Fingerprint(0x10FF5B4,0x13,0xFC04D020) &&
        Fingerprint(0x115EF3A,0x2A,0x20927036) && Fingerprint(0x115F514,0x2B,0x16C7B312);
    constexpr Byte first[]={0x48,0x8d,0x55,0xc0,0xff,0x50,0x58};
    constexpr Byte second[]={0x48,0x8b,0xd6,0xff,0x50,0x58};
    constexpr Byte indexed[]={0x48,0x8b,0x01,0xff,0x50,0x60};
    constexpr Byte tail[]={0xe9,0x36,0xfc,0xff,0xff};
    const auto layout=reinterpret_cast<std::uintptr_t>(&LayoutHook);
    const auto index=reinterpret_cast<std::uintptr_t>(&Indexed);
    const bool hooks=verified && Dispatch(0x115EF5D,first,sizeof(first),4,layout) &&
        Dispatch(0x115F539,second,sizeof(second),3,layout) &&
        Dispatch(0x10FF556,indexed,sizeof(indexed),0,index) && Dispatch(0x10FF5C1,indexed,sizeof(indexed),0,index) &&
        Dispatch(0x1104165,tail,sizeof(tail),0,reinterpret_cast<std::uintptr_t>(&Lod),edf::Branch::kJump);
    enabled[0]=hooks && (proof || mainDepth);
    enabled[1]=hooks && (proof || shadowDepth);
    // The verified Z paths of AnimationModel perform exactly one direct
    // LOD call. Foreign wrappers, queued model families and command exits
    // are not permitted to carry a pending direct draw across the boundary.
    const bool sequenceKnown=hooks && Fingerprint(0x6BF9F0,0x180,0xB36315E4) &&
        Fingerprint(0x1104100,0x31,0x6E1C5103) && Fingerprint(0x11E1630,0x146,0xAD11EE92);
    grouped[0]=sequenceKnown && mainDepth;
    grouped[1]=sequenceKnown && shadowDepth;
    wchar_t clipMode[8]{};
    const auto requested=GetEnvironmentVariableW(L"EDF6_MESH12_CLIP",clipMode,8);
    focus=proof && requested==5 && !std::wcscmp(clipMode,L"focus");
    cutout=focus || (requested==1 && clipMode[0]==L'1');
    wchar_t planning[2]{};
    dense=allowDense && grouped[0] && joint && !focus &&
        GetEnvironmentVariableW(L"EDF6_MESH12_DENSE",planning,2)==1 && planning[0]==L'1';
    diagnose=probe;
    installed.store(hooks,std::memory_order_release);
    Log("MESH12 installed=%d verified=%d proof=%d main=%d shadow=%d grouping=%d/%d joint=%d clip=%d focus=%d dense=%d",
        hooks,verified,proof,enabled[0],enabled[1],grouped[0],grouped[1],joint,cutout,focus,dense);
}
} // namespace crew::mesh12
