// ModelDebrisManager gathers visible debris by geometry. Its list call
// follows each 32-byte transform upload. Only this manager and its two
// terminal draw sites are eligible, with order bounded by the callback.
#include "gpufx_extra_instances12_game.h"
#include "gpufx_extra_instances12_logic.h"
#include "gpufx_extra_instances12_effect.h"
#include "gpufx_instance12.h"
#include "gpufx_mesh12_session.h"
#include "gpufx_retire12.h"
#include "../edf_layout.h"
#include "../config.h"
#include "../memory.h"
#include "../frame_pacing.h"
#include "../plugin_log.h"
#include "../render_coverage.h"
#include "edf/patch.h"
#include <atomic>
#include <cstring>
#include <cwchar>
#include <wrl/client.h>

namespace crew::extra_instances12 {
namespace {
using Byte=unsigned char;
using Microsoft::WRL::ComPtr;
using instance12::Evidence;
using instance12::Signature;
using instance12::Stamp;
using OwnerFn=void(__fastcall*)(Byte*,Byte*,UINT);
using ListFn=void(__fastcall*)(Byte*,Byte*,UINT,UINT);
using SurfaceFn=void(__fastcall*)(Byte*,Byte*,UINT64,UINT,void*);
constexpr GUID kShader{0x366c82d6,0x167f,0x4093,{0xa6,0x4b,0x59,0x25,0x44,0xe1,0xe5,0xd8}};
enum class Mode {inspect,proof,native};
std::atomic<bool> ready{};
Mode mode=Mode::inspect;
UINT mask=0;
bool verbose=false;
constexpr UINT shadow0=3,shadow1=4;
constexpr UINT lanes=5;
UINT LaneOf(ID3D11DeviceContext* dc,UINT pass) noexcept {
    if(pass!=3)return pass<3?pass:invalid;
    ComPtr<ID3D11DepthStencilView> z;
    dc->OMGetRenderTargets(0,nullptr,&z);
    if(!z)return invalid;
    D3D11_DEPTH_STENCIL_VIEW_DESC d{};z->GetDesc(&d);
    if(d.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2D)return shadow0;
    if(d.ViewDimension!=D3D11_DSV_DIMENSION_TEXTURE2DARRAY || d.Texture2DArray.ArraySize!=1)return invalid;
    return d.Texture2DArray.FirstArraySlice==0 ? shadow0 :
           d.Texture2DArray.FirstArraySlice==1 ? shadow1 : invalid;
}

Signature Identify(ID3D11DeviceChild* p) noexcept {
    Signature s{};UINT n=sizeof(s);
    return p && SUCCEEDED(p->GetPrivateData(kShader,&n,&s)) && n==sizeof(s)?s:Signature{};
}
UINT Capacity(ID3D11Buffer* b) noexcept {
    D3D11_BUFFER_DESC d{};if(b)b->GetDesc(&d);
    return d.ByteWidth;
}
UINT Constant(ID3D11DeviceContext* dc,bool ps,UINT slot) noexcept {
    ComPtr<ID3D11Buffer> b;
    if(ps)dc->PSGetConstantBuffers(slot,1,&b);else dc->VSGetConstantBuffers(slot,1,&b);
    return Capacity(b.Get());
}
struct Report {
    UINT64 calls=0,groups=0,proof=0,native=0,replayed=0,rejected=0,extra=0;
    UINT64 uploaded=0,busy=0,issued=0,instances=0,indices=0,frames=0,breaks=0;
    UINT64 receipt=0,publishedReceipt=0;
    UINT seen=0,shaders[16][2]{};
    void Inspect(ID3D11DeviceContext* dc,UINT pass,UINT site,UINT n,UINT copies) noexcept {
        if(!verbose || seen==16)return;
        ComPtr<ID3D11VertexShader> v;ComPtr<ID3D11PixelShader> p;
        dc->VSGetShader(&v,nullptr,nullptr);dc->PSGetShader(&p,nullptr,nullptr);
        const auto vs=Identify(v.Get()),ps=Identify(p.Get());
        for(UINT i=0;i<seen;++i)if(shaders[i][0]==vs.stamp && shaders[i][1]==ps.stamp)return;
        shaders[seen][0]=vs.stamp;shaders[seen][1]=ps.stamp;++seen;
        UINT count[2]{},offset[2]{},active=0;
        ID3D11Buffer* streams[2]{};
        dc->IAGetVertexBuffers(0,2,streams,count,offset);
        for(auto* b:streams)if(b)b->Release();
        ID3D11RenderTargetView* rt[8]{};
        ComPtr<ID3D11DepthStencilView> z;
        dc->OMGetRenderTargets(8,rt,&z);
        for(UINT i=0;i<8;++i)if(rt[i]){active|=1u<<i;rt[i]->Release();}
        D3D11_DEPTH_STENCIL_VIEW_DESC vdesc{};
        if(z)z->GetDesc(&vdesc);
        ComPtr<ID3D11DepthStencilState> dz;UINT stencil=0;dc->OMGetDepthStencilState(&dz,&stencil);
        D3D11_DEPTH_STENCIL_DESC depth{};
        if(dz)dz->GetDesc(&depth);
        D3D11_PRIMITIVE_TOPOLOGY topology{};dc->IAGetPrimitiveTopology(&topology);
        Log("DEBRIS12 material pass=%u site=%X vs=%08X/%u ps=%08X/%u topology=%u indices=%u instances=%u "
            "stride=%u/%u offset=%u/%u cb=%u/%u/%u mrt=%02X depth=%u/%u z=%u/%u/%u stencil=%d",
            pass,site,vs.stamp,vs.bytes,ps.stamp,ps.bytes,UINT(topology),n,copies,
            count[0],count[1],offset[0],offset[1],Constant(dc,false,0),Constant(dc,true,0),Constant(dc,true,2),
            active,UINT(vdesc.Format),vdesc.Flags,UINT(depth.DepthEnable),UINT(depth.DepthWriteMask),UINT(depth.DepthFunc),
            depth.StencilEnable);
    }
};
struct Lane {
    instance12::Renderer renderer;
    Plan plan{};
    History history{};
    Report report{};
    UINT last=0,retry=0,failures=0,selectedAt=0;
    bool qualified=false,halted=false,retiring=false;
    void Release() noexcept {qualified=false;retiring=true;}
    bool Retire(ID3D11DeviceContext* dc) noexcept {
        if(retiring && renderer.TryRetire(dc))retiring=false;
        return !retiring;
    }
};
struct Scene {
    Lane lanes_[lanes];
    ID3D11DeviceContext* dc=nullptr;
    UINT64 token=0;
    UINT proofView=0;
    bool TryRetire(ID3D11DeviceContext* current) noexcept {
        bool idle=true;
        for(auto& lane:lanes_)if(!lane.renderer.TryRetire(current))idle=false;
        return idle;
    }
};
using Storage=retire12::ThreadOwner<Scene,2>;
thread_local Storage storage{"debris"};
thread_local UINT view=0;
struct Batch;
thread_local Batch* active=nullptr;

bool Permitted() noexcept {
    return ready.load(std::memory_order_acquire) && geometry12::ticket && geometry12::Current();
}
void Collect(ID3D11DeviceContext* dc) noexcept {
    if(!dc || active)return;
    Storage::Collect(dc);
    if(auto* scene=storage.Get()) {
        if(!Permitted() || scene->dc!=dc || scene->token!=geometry12::ticket) {
            if(!storage.Retire(dc))storage.Defer();
            return;
        }
        for(auto& lane:scene->lanes_) {
            if(lane.last && view-lane.last>120 && lane.qualified)lane.Release();
            lane.Retire(dc);
        }
    }
}
struct Batch {
    Range range{};
    Scene* scene=nullptr;
    Lane* lane=nullptr;
    Byte* native=nullptr;
    Byte* surface=nullptr;
    UINT technique=0,id=0;
    Evidence e{};
    bool started=false,failed=false,keep=false;
    bool Enter(Byte* object,Byte* context,UINT pass) noexcept {
        if(!Permitted() || !object || pass>3 || !(mask&(1u<<pass)) || !context || !Readable(context,16))return false;
        auto* dc=At<ID3D11DeviceContext*>(context,8);
        if(!dc || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
        id=LaneOf(dc,pass);
        if(id>=lanes || !range.Start(dc,pass))return false;
        scene=storage.Acquire(dc);
        if(!scene)return false;
        if(!scene->dc){scene->dc=dc;scene->token=geometry12::ticket;}
        if(scene->dc!=dc || scene->token!=geometry12::ticket)return false;
        lane=&scene->lanes_[id];native=context;
        if(lane->halted || !lane->Retire(dc))return false;
        lane->last=view;lane->history.Begin(lane->plan,reinterpret_cast<std::uintptr_t>(object),view);++lane->report.frames;
        return true;
    }
    void Record() noexcept {
        auto& r=lane->report;
        const bool busy=e.hr==DXGI_ERROR_WAS_STILL_DRAWING;
        r.busy+=busy;
        if(e.proof)r.proof+=e.draws;
        r.replayed+=e.replayed;
        if(e.published) {
            r.native+=e.submitted;++r.issued;
            r.instances+=e.instances;r.indices+=e.indices;r.uploaded+=e.uploads;
        } else if(!e.proof)r.extra+=e.submitted;
        const bool first=e.published && r.publishedReceipt!=r.receipt;
        if(e.qualified)++r.receipt;
        if(e.published)r.publishedReceipt=r.receipt;
        if(e.qualified || e.published) {
            lane->qualified=true;lane->failures=0;lane->selectedAt=view;
            keep=true;
            if(mode==Mode::proof){lane->halted=true;lane->Release();}
        } else if(busy) {
            keep=true;
        } else {
            ++r.rejected;
            const bool unsafe=e.different && !e.Compatible();
            if(unsafe)lane->halted=true;
            lane->Release();
            if(e.proof) {
                // Never continuously stage a framebuffer to qualify
                // absent coverage, unsupported state or a stale layout.
                if(++lane->failures>=8)lane->halted=true;
                lane->retry=view+(e.failure?15u:5u);
            }
        }
        if(e.proof || first || (!busy && e.failure && r.rejected<=6)) {
            Log("DEBRIS12 batch epoch=%llu lane=%u pass=%u view=%u proof=%d qualified=%d published=%d "
                "draws=%u submitted=%u replayed=%u copies=%llu indices=%llu uploads=%u packed=%u frozen=%u "
                "extent=%ux%u targets=%u slice=%u compared=%llu changed=%llu delta=%llu visibility=%llu alpha=%u "
                "mask=%02X z=%llu/%llu receipt=%llu inputPass=%u unsafe=%llu steps=%u rounded=%llu "
                "bridges=%u/%u status=%s hr=%08X",
                scene->token,id,range.pass,view,e.proof,e.qualified,e.published,e.draws,e.submitted,e.replayed,
                e.instances,e.indices,e.uploads,e.packedBytes,e.frozenBytes,e.width,e.height,e.Colours(),e.slice,
                e.bytes,e.changed,e.different,e.delta.visibilityChanges,e.alphaChanged,e.differentMask,e.originalZ,e.candidateZ,
                r.receipt,MaterialPass(range.pass),e.delta.unsafePixels,e.delta.maxSteps,e.delta.roundedBytes,
                e.seedCopies,e.returnCopies,e.failure?e.failure:e.published?"active":e.qualified?"checked":"empty",UINT(e.hr));
        }
    }
    void Finish(bool cancel) noexcept {
        if(!started)return;
        started=false;
        lane->renderer.End(e,cancel || !Permitted() || scene->token!=geometry12::ticket);
        Record();
    }
    void Abort() noexcept {
        if(failed)return;
        failed=true;lane->plan.Stop();++lane->report.breaks;
        Finish(true);
    }
    void Close(bool ok) noexcept {
        if(!ok || range.inside || surface)Abort();
        else Finish(!lane->plan.Complete());
        auto& plan=lane->plan;
        const bool preserve=plan.Preserve(keep,failed,view,lane->selectedAt);
        if(!preserve && lane->qualified)lane->Release();
        if(mode!=Mode::inspect) {
            plan.Learn(preserve);
            if(!preserve && plan.size)lane->selectedAt=view;
            lane->history.End(plan);
        }
        auto& r=lane->report;
        if(r.frames==1 || r.frames%120==0 || (e.published && r.issued==1)) {
            Log("DEBRIS12 summary epoch=%llu lane=%u pass=%u frames=%llu groups=%llu calls=%llu "
                "proof=%llu native=%llu submitted=%llu replayed=%llu rejected=%llu busy=%llu extra=%llu "
                "interruptions=%llu uploads=%llu instances=%llu indices=%llu choice=%u peak=%u "
                "receipts=%llu publishedReceipt=%llu halted=%d",
                scene->token,id,range.pass,r.frames,r.groups,r.calls,r.proof,r.native,r.issued,r.replayed,
                r.rejected,r.busy,r.extra,r.breaks,r.uploaded,r.instances,r.indices,plan.size,plan.peak,
                r.receipt,r.publishedReceipt,lane->halted);
        }
    }
    bool Capture(ID3D11DeviceContext* dc,UINT site,UINT count,UINT copies,UINT first,INT base,UINT start) noexcept {
        auto& report=lane->report;
        ++report.calls;
        if(failed || !surface || !Permitted() || scene->token!=geometry12::ticket ||
           !range.Allows(dc,site,count,copies,first,base,start)) {
            Abort();return false;
        }
        if(report.frames<=3 || mode==Mode::inspect || e.failure)report.Inspect(dc,range.pass,site,count,copies);
        if(mode==Mode::inspect)return false;
        auto& plan=lane->plan;
        // The owner can release its first instance and choose another
        // representative next frame. Keep the mesh identity, not that
        // representative. Stream, shaders and bindings are sealed below.
        const auto* geometry=At<const Byte*>(surface,0);
        const auto token=geometry?At<std::uintptr_t>(geometry,0x58):0;
        const auto take=plan.Observe({token,technique,site,count});
        if(take==Plan::Action::Cancel){Abort();return false;}
        if(take==Plan::Action::Stock)return false;
        if(take==Plan::Action::Begin) {
            if(!lane->qualified && (scene->proofView==view || view<lane->retry)) {
                keep=true;plan.Stop();return false;
            }
            if(!lane->qualified)scene->proofView=view;
            started=lane->renderer.Begin(dc,Stage(range.pass),!lane->qualified,e,true);
            if(!started){plan.Stop();Record();return false;}
        }
        if(!started)return false;
        const bool accepted=lane->renderer.Capture(site,count,copies,e,range.upload);
        if(!accepted){report.Inspect(dc,range.pass,site,count,copies);Abort();return false;}
        // Publish the last packet before the first command that is
        // outside the chosen interval. Cancellation replays the prefix.
        if(plan.Complete())Finish(false);
        return true;
    }
};
template<UINT Site>
void STDMETHODCALLTYPE Draw(ID3D11DeviceContext* dc,UINT count,UINT copies,UINT first,INT base,UINT start) {
    if(active && active->Capture(dc,Site,count,copies,first,base,start))return;
    dc->DrawIndexedInstanced(count,copies,first,base,start);
    coverage::Count(Site,coverage::Op::DrawIndexedInstanced,coverage::Path::Game11);
}
void __fastcall Surface(Byte* model,Byte* context,UINT64 technique,UINT copies,void* cache) {
    const auto call=reinterpret_cast<SurfaceFn>(image+drawMaterial);
    Batch* const b=active;
    if(!b || b->failed){call(model,context,technique,copies,cache);return;}
    if(!model || b->surface || context!=b->native || !b->range.inside || technique>UINT_MAX || copies!=b->range.copies) {
        b->Abort();call(model,context,technique,copies,cache);return;
    }
    b->surface=model;b->technique=UINT(technique);
    __try {call(model,context,technique,copies,cache);}
    __finally {b->surface=nullptr;if(AbnormalTermination())b->Abort();}
}
void __fastcall List(Byte* owner,Byte* context,UINT pass,UINT copies) {
    const auto call=reinterpret_cast<ListFn>(image+drawList);
    Batch* const b=active;
    if(!b || b->failed){call(owner,context,pass,copies);return;}
    if(!owner || context!=b->native || !b->range.Enter(b->scene->dc,pass,copies)) {
        b->Abort();call(owner,context,pass,copies);return;
    }
    ++b->lane->report.groups;
    __try {call(owner,context,pass,copies);}
    __finally {b->range.Leave();if(AbnormalTermination())b->Abort();}
}
void __fastcall Manager(Byte* object,Byte* context,UINT pass) {
    const auto call=reinterpret_cast<OwnerFn>(image+manager);
    auto* previous=active;
    if(previous)previous->Abort();
    Batch scope{};
    if(previous || !scope.Enter(object,context,pass)){call(object,context,pass);return;}
    active=&scope;
    __try {call(object,context,pass);}
    __finally {
        scope.Close(AbnormalTermination()==FALSE);
        active=nullptr;
    }
}
bool Verified() noexcept {
    if(!image || !Readable(image+table,sizeof(void*)) || At<void*>(image,table)!=image+manager)return false;
    for(const auto& r:regions) {
        if(!Readable(image+r.start,r.bytes) || Stamp(image+r.start,r.bytes)!=r.identity) {
            Log("DEBRIS12 signature mismatch at %X",r.start);return false;
        }
    }
    return (Readable(image+dispatch.start,dispatch.bytes) &&
            Stamp(image+dispatch.start,dispatch.bytes)==dispatch.identity) || FrameMaterialRedirect(dispatch.start);
}
template<UINT Site> bool Hook() noexcept {
    constexpr Byte original[]{0xff,0x90,0xa0,0,0,0};
    Byte entry[]{0x48,0xB8,0,0,0,0,0,0,0,0,0xff,0xe0};
    const auto fn=reinterpret_cast<std::uintptr_t>(&Draw<Site>);
    std::memcpy(entry+2,&fn,sizeof(fn));
    if(!edf::RedirectToCode(image+Site,original,sizeof(original),entry,sizeof(entry)))return false;
    coverage::Owner(Site);
    return true;
}
bool Redirect(UINT site,UINT target,void* hook) noexcept {
    bool changed=false;
    return RedirectCall(image+site,image+target,hook,changed) && changed;
}
#include "gpufx_extra_instances12_effect_game.inc"
} // namespace

void TagShader(ID3D11DeviceChild* shader,const void* bytes,SIZE_T length) noexcept {
    if(quad::installed.load(std::memory_order_acquire))instance12::effect::Tag(shader,bytes,length);
    if(!ready.load(std::memory_order_acquire) || !shader || !bytes || length<32 || length>UINT_MAX)return;
    instance12::KeepProgram(shader,bytes,length);
    if(verbose) {
        const Signature id{UINT(length),Stamp(bytes,length)};
        shader->SetPrivateData(kShader,sizeof(id),&id);
    }
}
void TagLayout(ID3D11InputLayout* layout,const D3D11_INPUT_ELEMENT_DESC* input,UINT n) noexcept {
    if(ready.load(std::memory_order_acquire))instance12::KeepLayout(layout,input,n);
}
void BeginView() noexcept {
    if((ready.load(std::memory_order_acquire) || quad::installed.load(std::memory_order_acquire)) && !active)++view;
}
bool Install(bool diagnostic,bool release) noexcept {
    if(!image || (!diagnostic && !release) || ready.load(std::memory_order_acquire))return false;
    quad::Attach(diagnostic,release);
    wchar_t value[16]{};
    if(release)mode=Mode::native;
    else {
        const auto n=GetEnvironmentVariableW(L"EDF6_DEBRIS12",value,16);
        if(n==7 && !std::wcscmp(value,L"inspect"))mode=Mode::inspect;
        else if(n==5 && !std::wcscmp(value,L"proof"))mode=Mode::proof;
        else if(n==6 && !std::wcscmp(value,L"native"))mode=Mode::native;
        else return false;
    }
    mask=0xF;verbose=diagnostic || Cfg().debug || coverage::Requested();
    if(!release) {
        const auto n=GetEnvironmentVariableW(L"EDF6_DEBRIS12_PASS",value,16);
        if(n) {
            if(n!=1 || value[0]<L'0' || value[0]>L'3')return false;
            mask=1u<<unsigned(value[0]-L'0');
        }
    }
    const bool ok=Verified();
    const bool installed=ok && retire12::Listen(&Collect) &&
        Redirect(materialCall,drawMaterial,reinterpret_cast<void*>(&Surface)) &&
        Redirect(producer,drawList,reinterpret_cast<void*>(&List)) &&
        Hook<cached>() && Hook<uncached>() &&
        edf::PatchVtableSlot(reinterpret_cast<void**>(image+table),image+manager,reinterpret_cast<void*>(&Manager));
    ready.store(installed,std::memory_order_release);
    Log("DEBRIS12 installed=%d verified=%d offlineOnly=1 mode=%s mask=%X",installed,ok,
        mode==Mode::native?"native":mode==Mode::proof?"proof":"inspect",mask);
    return installed;
}
} // namespace crew::extra_instances12
