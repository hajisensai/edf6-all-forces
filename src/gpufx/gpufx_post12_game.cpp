#include "../render_transfer11.h"
#include "gpufx_post12.h"
#include "gpufx_retire12.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include "../render_coverage.h"
#include <d3d11.h>
#include <cstring>

namespace crew {
namespace {
using Byte=unsigned char;
using PostFn=void(*)(Byte*,Byte*,Byte*,Byte*);
constexpr unsigned kFullCall=0x1126C07,kFull=0x1131660;
constexpr unsigned kPlainCall=0x1126CB6,kPlain=0x1175A50;
// Check the executing callbacks, not the scope's recording hooks.
// This includes the source settings and binding layouts of all six
// helpers and the constructor that associates them with the DXBC table.
constexpr post12::Location checks[]={
    {0x1126BF5,0x17,0x6721DD7A},{0x1126CA0,0x1B,0xC22CC3BE},
    {kFull,0x8CC,0xC9B95502},{kPlain,0x1A0,0xA10F1376},
    {0x1175250,0x410,0x6779FC5C},{0x1175BF0,0x280,0x4EDA2EDD},
    {0x1176410,0x4A0,0x42382DB5},{0x11768B0,0x2E0,0x48F97F70},
    {0x1176E70,0x290,0x40476680},{0x1177100,0x230,0x1D9D73F3}
};
post12::Programs programs;
bool active=false;
bool shared=false;
constexpr unsigned kNewTarget=0x1121F70;
constexpr unsigned kCreateSites[]={
    // Leave the game's four half-resolution scratch factories alone.
    0x1199889,0x11998AD,0x11998D1,0x119990B,0x119992F // viewport colours and history
};
constexpr post12::Location textureChecks[]={
    {0x1129AA0,0x170,0xF14D8FE2},{0x119982F,0x105,0xA79F8ADB},
    {kNewTarget,0x1D0,0xF821A16B},{0x1120FD0,0x1F0,0x484AC034}
};
// Both full and plain are available in every mode. The low bit stays
// enabled across scenes. Only the private resources change generations.
std::atomic<UINT64> postGeneration{1};
struct Pass {
    retire12::SessionOwner<post12::Renderer,4> renderer{"post"};
    unsigned frames=0,drawn=0,failed=0;
    unsigned exports=0,imports=0;
};
thread_local Pass fullPass,plainPass;
void Collect(ID3D11DeviceContext* dc) noexcept {
    const auto id=postGeneration.load(std::memory_order_acquire);
    fullPass.renderer.Collect(dc,id);
    plainPass.renderer.Collect(dc,id);
}

template<class T> T* Field(const Byte* p,unsigned offset) noexcept {
    if(!p || !Readable(p+offset,sizeof(T*)))return nullptr;
    auto* value=At<T*>(p,offset);
    return value && Readable(value,sizeof(void*)) ? value : nullptr;
}

using Factory=bool(*)(Byte*,Byte*,const D3D11_TEXTURE2D_DESC*,const D3D11_SHADER_RESOURCE_VIEW_DESC*,
                      const D3D11_RENDER_TARGET_VIEW_DESC*,const D3D11_UNORDERED_ACCESS_VIEW_DESC*);
bool NewTarget(Byte* target,Byte* renderer,const D3D11_TEXTURE2D_DESC* desc,
               const D3D11_SHADER_RESOURCE_VIEW_DESC* srv,const D3D11_RENDER_TARGET_VIEW_DESC* rtv,
               const D3D11_UNORDERED_ACCESS_VIEW_DESC* uav) {
    const auto make=reinterpret_cast<Factory>(image+kNewTarget);
    // Retain the native constructor and the original 0x28-byte shared
    // owner, including its views, reference counts and destruction.
    if(shared && desc && !srv && !rtv && !uav && !desc->MiscFlags && !desc->CPUAccessFlags &&
       desc->Format==DXGI_FORMAT_R16G16B16A16_FLOAT && desc->BindFlags==0xA8 &&
       desc->MipLevels==1 && desc->ArraySize==1 && desc->SampleDesc.Count==1 &&
       desc->Usage==D3D11_USAGE_DEFAULT) {
        auto d=*desc;
        d.MiscFlags=D3D11_RESOURCE_MISC_SHARED|D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        if(make(target,renderer,&d,srv,rtv,uav)) {
            const auto* p=Field<Byte>(target,0x10);
            // The original factory does not propagate CreateUAV failure.
            if(p && Field<ID3D11UnorderedAccessView>(p,0x18)) {
                const bool imported=post12::AttachShared(Field<ID3D11Texture2D>(p,0));
                Log("RENDER DX12 post texture %ux%u imported=%d",d.Width,d.Height,imported);
                return true;
            }
        }
    }
    return make(target,renderer,desc,srv,rtv,uav);
}

struct Command {
    ID3D11DeviceContext* context=nullptr;
    ID3D11Buffer* finalCB=nullptr;
    post12::Settings settings{};
    post12::Frame frame{};
    const char* stage="post arguments";
    bool Resolve(bool full,Byte* r,Byte* native,Byte* target,Byte* source) noexcept {
        if(!r || !source || !target || !native || !Readable(native,0x2388,true))return false;
        stage="post input/output views";
        context=Field<ID3D11DeviceContext>(native,8);
        const auto* input=Field<Byte>(full ? r+0x698 : source,0x10);
        const auto* output=Field<Byte>(target,0x10);
        frame.scene=Field<ID3D11ShaderResourceView>(input,0x10);
        frame.result=Field<ID3D11UnorderedAccessView>(output,0x18);
        frame.useShared=shared;
        if(!context || !frame.scene || !frame.result)return false;
        if(!full)return true;
        stage="post settings";
        if(!Readable(source,0x48) || !Readable(r,0xC58))return false;
        // The seven ring units have already been copied and released by
        // 0x1126AE0. Read only the live per-view copy on this call's stack.
        static_assert(sizeof(settings.bloom)==0x20);
        std::memcpy(settings.bloom,source,sizeof(settings.bloom));
        std::memcpy(&settings.maximum,source+0x28,4);
        std::memcpy(settings.tone,source+0x2C,sizeof(settings.tone));
        frame.settings=&settings;
        const auto* exposure=Field<Byte>(Field<Byte>(source,0x20),0x20);
        frame.exposureIn=Field<ID3D11ShaderResourceView>(exposure,8);
        frame.exposureOut=Field<ID3D11UnorderedAccessView>(exposure,0x10);
        frame.sampler=Field<ID3D11SamplerState>(Field<Byte>(r,0x960),0);
        stage="post exposure/sampler";
        if(!frame.exposureIn || !frame.exposureOut || !frame.sampler)return false;
        stage="post b2";
        const auto* cb=Field<Byte>(r,0xBD0);
        if(!cb || cb!=At<Byte*>(r,0xBB8))return false;
        finalCB=Field<ID3D11Buffer>(cb,0);
        if(!finalCB)return false;
        D3D11_BUFFER_DESC desc{};finalCB->GetDesc(&desc);
        if(desc.ByteWidth!=64 || desc.Usage!=D3D11_USAGE_DEFAULT || !(desc.BindFlags&D3D11_BIND_CONSTANT_BUFFER))return false;
        // 0x1129AA0 allocates four half-size RGBA16F scratch images.
        // The post shader normalizes bloom UVs to these physical sizes.
        stage="post scratch dimensions";
        for(unsigned offset:{0xBE8u,0xC08u,0xC28u,0xC48u}) {
            const auto* p=Field<Byte>(r,offset);
            if(!p || !Readable(p,0x28))return false;
            const auto width=At<unsigned>(p,0x20),height=At<unsigned>(p,0x24);
            if(shared)frame.scratch[(offset-0xBE8)/0x20]=Field<ID3D11Texture2D>(p,0);
            if(!width || !height || (frame.scratchWidth && (frame.scratchWidth!=width || frame.scratchHeight!=height)))
                return false;
            frame.scratchWidth=width;frame.scratchHeight=height;
        }
        return true;
    }
    void Finish(Byte* native,const post12::Stats& stats) const noexcept {
        // Match the actual postconditions of the two native functions.
        // In particular 0x1131660 leaves b2 and the updated t3 bound.
        ID3D11UnorderedAccessView* off=nullptr;
        context->CSSetUnorderedAccessViews(0,1,&off,nullptr);
        context->CSSetShader(nullptr,nullptr,0);
        Put<void*>(native,0x690,nullptr);Put<void*>(native,0x9B8,nullptr);
        ID3D11ShaderResourceView* views[4]={nullptr,nullptr,nullptr,frame.exposureIn};
        const unsigned count=frame.settings ? 4u : 1u;
        context->CSSetShaderResources(0,count,views);
        for(unsigned i=0;i<count;++i)Put(native,0x2368+8*i,views[i]);
        if(!frame.settings)return;
        context->IASetInputLayout(nullptr);
        context->VSSetShader(nullptr,nullptr,0);
        ID3D11SamplerState* sampler=nullptr;
        context->CSSetSamplers(0,1,&sampler);
        crew::coverage::Host11(crew::coverage::HostStage::post,context).UpdateSubresource(finalCB,0,nullptr,stats.finalConstants,0,0);
        context->CSSetConstantBuffers(2,1,&finalCB);
        Put<void*>(native,0x9C0,nullptr);Put<void*>(native,0x990,nullptr);
        Put<void*>(native,0xC48,nullptr);Put(native,0xF08,finalCB);
    }
};

template<bool Full>
void Post(Byte* r,Byte* native,Byte* target,Byte* source) {
    if(active) {
        auto& pass=Full ? fullPass : plainPass;
        Command c{};
        post12::Stats stats{};
        const bool resolved=c.Resolve(Full,r,native,target,source);
        const bool ok=resolved && pass.renderer.Use(c.context,postGeneration.load(std::memory_order_acquire),
            [&](post12::Renderer& run){return run.Run(c.context,programs,c.frame,stats);});
        if(ok) {
            c.Finish(native,stats);
            ++pass.drawn;
        } else ++pass.failed;
        if(stats.draws) {
            const auto path=ok ? coverage::Path::Native12 : coverage::Path::Extra12;
            // A full chain can execute a blur kernel repeatedly. These are actual
            // command counts for the holder, not inferred calls at a single site.
            coverage::Count(Full?kFull:kPlain,coverage::Op::Dispatch,path,stats.dispatches);
            coverage::Count(Full?kFull:kPlain,coverage::Op::DrawInstanced,path,stats.draws);
        }
        if constexpr(Full) {
            pass.exports+=stats.exposureExports;
            pass.imports+=stats.exposureImports;
        }
        if(++pass.frames%600==0 || (ok ? pass.drawn==1 : pass.failed==1)) {
            D3D11_SHADER_RESOURCE_VIEW_DESC src{};D3D11_UNORDERED_ACCESS_VIEW_DESC dst{};
            if(resolved){c.frame.scene->GetDesc(&src);c.frame.result->GetDesc(&dst);}
            Log("RENDER DX12 post %s frames=%u native=%u fallback=%u dispatches=%u scratch=%ux%u fmt=%u/%u "
                "status=%s hr=%08lX direct=%u/%u/%u draws=%u privateScratch=%u scratchBytes=%llu extent=%ux%u",
                Full ? "full" : "plain",pass.frames,pass.drawn,pass.failed,stats.dispatches,
                c.frame.scratchWidth,c.frame.scratchHeight,unsigned(src.Format),unsigned(dst.Format),
                ok ? "active" : stats.failure ? stats.failure : c.stage,stats.error,
                stats.directInputs,stats.directOutputs,stats.directScratch,stats.draws,stats.privateScratch,
                static_cast<unsigned long long>(stats.scratchBytes),stats.width,stats.height);
            if constexpr(Full)Log("POST12 exposure frames=%u native=%u fallback=%u exports=%u imports=%u copies11=%llu",
                pass.frames,pass.drawn,pass.failed,pass.exports,pass.imports,3ull*pass.exports+3ull*pass.imports);
        }
        if(ok)return;
    }
    reinterpret_cast<PostFn>(image+(Full ? kFull : kPlain))(r,native,target,source);
}
bool SameCode(const post12::Location& c) noexcept {
    if(!Readable(image+c.rva,c.length))return false;
    unsigned h=2166136261u;
    for(unsigned j=0;j<c.length;++j)h=(h^image[c.rva+j])*16777619u;
    return h==c.signature;
}
bool InstallSharedTargets() noexcept {
    for(const auto& c:textureChecks)if(!SameCode(c))return false;
    for(auto site:kCreateSites) {
        bool changed=false;
        if(!RedirectCall(image+site,image+kNewTarget,reinterpret_cast<void*>(&NewTarget),changed) || !changed)return false;
    }
    return true;
}
}

bool InstallNativePost12(bool enabled,bool share) noexcept {
    if(!enabled || !image)return false;
    for(const auto& c:checks) {
        if(!SameCode(c)){Log("RENDER DX12 post unrecognized code %X",c.rva);return false;}
    }
    for(unsigned i=0;i<post12::kKernels;++i)programs.bytes[i]=image+post12::locations[i].rva;
    if(!programs.Valid()){Log("RENDER DX12 post unrecognized shader data");return false;}
    bool full=false,plain=false;
    active=retire12::Listen(&Collect) && RedirectCall(image+kFullCall,image+kFull,reinterpret_cast<void*>(&Post<true>),full) && full &&
           RedirectCall(image+kPlainCall,image+kPlain,reinterpret_cast<void*>(&Post<false>),plain) && plain;
    shared=active && share && InstallSharedTargets();
    Log("RENDER DX12 post sites full=%d plain=%d enabled=%d shared=%d",full,plain,active,shared);
    return active;
}
void ResetNativePost12() noexcept {
    postGeneration.fetch_add(2,std::memory_order_release);
}
}
