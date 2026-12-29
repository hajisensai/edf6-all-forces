// The original 0x1177610 CPU program still computes and uploads its exact
// four constant buffers and establishes its normal render-cache state.
// Only its six Dispatch sites can be recorded, never arbitrary CS calls.
#include "gpufx_ao12.h"
#include "gpufx_retire12.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include "../render_coverage.h"
#include <atomic>
#include <cstring>

namespace crew {
namespace {
using namespace ao12;
using Microsoft::WRL::ComPtr;
using Byte=unsigned char;
using Method=void(*)(Byte*,Byte*,Byte*,Byte*,Byte*,Byte*,UINT,UINT);
using Upload=void(*)(Byte*,Byte*,const void*);
constexpr UINT pass=0x1177610,upload=0x113F860;
constexpr UINT calls[]={0x1130A96,0x1126E46,0x112D249,0x1131FC5};
constexpr UINT dispatch[]={0x1177815,0x1177C56,0x1177D7B,0x1177F91,0x1178098,0x11781DC};
constexpr UINT uploads[]={0x11776A7,0x1177921,0x1177B59,0x1177E05};
constexpr UINT targets[]={0,0xD0,0xF0,0x1C8};
constexpr Program checks[]={
    {pass,0xC37,0x532BAD71,0},{0x11774E0,0x130,0x0D8DE474,0},{0x1178250,0x220,0x070C2096,0},
    {0x1130A70,0x2B,0x6C0A5B69,0},{0x1126E25,0x26,0xB372091A,0},
    {0x112D233,0x1B,0x9FC06EA4,0},{0x1131FAF,0x1B,0x928C3957,0}
};
std::atomic<bool> installed{};
std::atomic<UINT64> permission{};
bool Allowed(UINT64 value) noexcept {
    return (value&1) && permission.load(std::memory_order_acquire)==value;
}
template<class T> T* Field(const Byte* base,UINT offset) noexcept {
    if(!base || !Readable(base+offset,sizeof(T*)))return nullptr;
    auto* value=At<T*>(base,offset);
    return value && Readable(value,sizeof(void*))?value:nullptr;
}
struct Arguments {
    Byte *scene,*settings,*ao,*native,*depth,*camera;
    UINT nearZ,farZ;
    static void Stock(void* opaque) {
        auto& a=*static_cast<Arguments*>(opaque);
        reinterpret_cast<Method>(image+pass)(a.scene,a.settings,a.ao,a.native,a.depth,a.camera,a.nearZ,a.farZ);
    }
};
struct Capture;
thread_local Capture* replay=nullptr;
struct Capture {
    Frame frame{};
    Arguments* args=nullptr;
    ID3D11DeviceContext* dc=nullptr;
    ID3D11Buffer* buffers[4]{};
    ID3D11ShaderResourceView* reads[kTextures]{};
    ID3D11UnorderedAccessView* writes[kTextures]{};
    const char* failure=nullptr;
    UINT replayMask=0,changedConstants=0;
    static void Reference(void* object) {
        auto* self=static_cast<Capture*>(object);
        replay=self;
        __try {Arguments::Stock(self->args);}
        __finally {replay=nullptr;}
    }
    bool Seed(Arguments& a,UINT64 id) noexcept {
        args=&a;frame.stock=Reference;frame.argument=this;frame.allowed=Allowed;frame.session=id;
        dc=Field<ID3D11DeviceContext>(a.native,8);
        if(!dc || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || !a.ao || !Readable(a.ao,0x260))return false;
        for(UINT i=0;i<kTextures;++i) {
            const auto* record=Field<Byte>(i?a.ao+targets[i]:a.depth,0x10);
            frame.textures[i]=Field<ID3D11Texture2D>(record,0);
            reads[i]=Field<ID3D11ShaderResourceView>(record,0x10);
            if(!frame.textures[i] || !reads[i])return false;
            D3D11_SHADER_RESOURCE_VIEW_DESC srv{};reads[i]->GetDesc(&srv);
            ComPtr<ID3D11Resource> texture;reads[i]->GetResource(&texture);
            if(texture.Get()!=frame.textures[i] || srv.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D ||
               srv.Format!=formats[i] || srv.Texture2D.MostDetailedMip || srv.Texture2D.MipLevels!=1)return false;
            if(!i)continue;
            writes[i]=Field<ID3D11UnorderedAccessView>(record,0x18);
            if(!writes[i])return false;
            D3D11_UNORDERED_ACCESS_VIEW_DESC uav{};writes[i]->GetDesc(&uav);
            texture.Reset();writes[i]->GetResource(&texture);
            if(texture.Get()!=frame.textures[i] || uav.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D ||
               uav.Format!=formats[i] || uav.Texture2D.MipSlice)return false;
        }
        for(UINT i=0;i<kCount;++i) {
            frame.code[i]=image+programs[i].rva;
            frame.shaders[i]=Field<ID3D11ComputeShader>(Field<Byte>(a.ao,programs[i].offset),0);
        }
        frame.filter=Field<ID3D11SamplerState>(Field<Byte>(a.ao,0x250),0);
        return true;
    }
    bool Constant(UINT i,Byte* cb,Byte* native,const void* value) noexcept {
        if(cb!=args->ao+offsets[i] || native!=args->native || !Readable(value,sizes[i]))return false;
        buffers[i]=Field<ID3D11Buffer>(Field<Byte>(cb,8),0);
        if(!buffers[i] || buffers[i]!=Field<ID3D11Buffer>(Field<Byte>(cb,0x20),0))return false;
        D3D11_BUFFER_DESC desc{};buffers[i]->GetDesc(&desc);
        return desc.ByteWidth==sizes[i] && (desc.BindFlags&D3D11_BIND_CONSTANT_BUFFER) &&
               frame.Update(Constants(i),value,sizes[i]);
    }
    const char* Add(Kernel k,ID3D11DeviceContext* context,UINT x,UINT y,UINT z) noexcept {
        const UINT i=unsigned(k);
        if(dc!=context || !frame.plan.Append(k,x,y,z))return "order";
        const auto& b=bindings[i];
        ComPtr<ID3D11ComputeShader> shader;dc->CSGetShader(&shader,nullptr,nullptr);
        if(!shader || shader.Get()!=frame.shaders[i])return "CS";
        ComPtr<ID3D11UnorderedAccessView> uav;dc->CSGetUnorderedAccessViews(0,1,&uav);
        if(uav.Get()!=writes[unsigned(b.dst)])return "u0";
        if(k==Kernel::clear)return nullptr;
        ComPtr<ID3D11ShaderResourceView> srv;dc->CSGetShaderResources(0,1,&srv);
        if(srv.Get()!=reads[unsigned(b.src)])return "t0";
        ComPtr<ID3D11Buffer> cb;dc->CSGetConstantBuffers(0,1,&cb);
        if(!cb || cb.Get()!=buffers[unsigned(b.cb)])return "b0";
        if(k==Kernel::alongX || k==Kernel::alongY) {
            cb.Reset();dc->CSGetConstantBuffers(1,1,&cb);
            if(!cb || cb.Get()!=buffers[unsigned(Constants::settings)])return "b1";
        }
        if(k==Kernel::alongY) {
            srv.Reset();dc->CSGetShaderResources(2,1,&srv);
            if(srv.Get()!=reads[unsigned(Texture::a)])return "t2";
        }
        if(k==Kernel::blurX || k==Kernel::blurY) {
            ComPtr<ID3D11SamplerState> sampler;dc->CSGetSamplers(0,1,&sampler);
            if(!sampler || sampler.Get()!=frame.filter)return "s0";
        }
        return nullptr;
    }
};
thread_local Capture* pending=nullptr;

template<Constants C>
void UploadConstants(Byte* cb,Byte* native,const void* value) {
    if(auto* p=pending)
        if(!p->failure && !p->Constant(unsigned(C),cb,native,value))p->failure="upload";
    if(auto* p=replay) {
        constexpr UINT used[]={8,32,48,8}; // only shader-visible fields, excluding unused tail bytes
        constexpr auto i=unsigned(C);
        p->replayMask|=1u<<i;
        if(!Readable(value,used[i]) || std::memcmp(value,p->frame.data[i],used[i]))p->changedConstants|=1u<<i;
    }
    reinterpret_cast<Upload>(image+upload)(cb,native,value);
}
template<Kernel K>
void STDMETHODCALLTYPE Dispatch(ID3D11DeviceContext* dc,UINT x,UINT y,UINT z) {
    if(auto* p=pending) {
        if(!p->failure)p->failure=p->Add(K,dc,x,y,z);
        return;
    }
    dc->Dispatch(x,y,z);
    coverage::Count(dispatch[unsigned(K)],coverage::Op::Dispatch,coverage::Path::Game11);
}
void Record(Capture* command,Arguments* args) {
    pending=command;
    __try {Arguments::Stock(args);}
    __finally {pending=nullptr;}
}
struct Totals {
    UINT64 frames=0,proof=0,native=0,fallback=0,approved=0,dispatches=0,reused=0;
};
void Delta(const char* phase,UINT step,UINT plane,const Difference& d) noexcept {
    const auto& a=d.first;
    const auto& b=d.peak;
    Log("AO12 delta phase=%s step=%u plane=%u bytes=%llu pixels=%llu channels=%llu "
        "first=%u,%u,%u/%08X/%08X peak=%u,%u,%u/%08X/%08X max=%.10g ulp=%u nonfinite=%llu",
        phase,step,plane,d.bytes,d.pixels,d.channels,a.x,a.y,a.lane,a.reference,a.candidate,
        b.x,b.y,b.lane,b.reference,b.candidate,d.maxAbsolute,d.maxSteps,d.special);
}
struct Execution {
    Renderer renderer;
    UINT64 epoch=0,calls=0,skipped=0;
    Totals paths[2]{};
    bool TryRetire(ID3D11DeviceContext* dc) noexcept {return renderer.TryRetire(dc);}
    void Run(Arguments& args,UINT64 id) {
        ++calls;
        epoch=id>>1;
        if(!Allowed(id)){++skipped;Arguments::Stock(&args);return;}
        Capture capture;
        if(!capture.Seed(args,id))capture.failure="resources";
        else {
            // The function updates the original constant buffers and its
            // output alias, but has no draw or other dispatch sites. On a
            // failed capture the unrecorded function runs exactly once.
            Record(&capture,&args);
            if(!capture.failure && At<Byte*>(args.ao,0x110)!=args.ao+0xF0)capture.failure="output";
        }
        const auto& f=capture.frame;
        Stats s;
        const bool consumed=!capture.failure && renderer.Run(capture.dc,f,s);
        if(!consumed)Arguments::Stock(&args);
        if(s.issued && coverage::Enabled()) {
            // Stock and fallback already execute through Dispatch<K>. The recording
            // attempt suppressed that call and is never a submission by itself.
            for(UINT step=0;step<f.plan.count;++step) {
                coverage::Count(dispatch[unsigned(f.plan.At(step))],coverage::Op::Dispatch,
                                s.committed?coverage::Path::Native12:s.original?coverage::Path::Proof12:coverage::Path::Extra12);
                if(s.committed)coverage::Published(dispatch[unsigned(f.plan.At(step))],coverage::Op::Dispatch,1,1);
            }
        }
        const auto clear=f.plan.Clear();
        auto& t=paths[unsigned(clear)];
        ++t.frames;
        const char* label=clear?"clear":"filter";
        const char* status=capture.failure?capture.failure:s.failure?s.failure:s.original?"proof":"active";
        if(s.original) {
            ++t.proof;t.approved+=s.approved;
            Log("AO12 proof %s generation=%llu n=%llu extent=%ux%u half=%ux%u dispatches=%u "
                "compared=%llu changedPixels=%llu/%llu/%llu different=%llu approved=%d status=%s hr=%08lX",
                label,epoch,t.proof,s.w,s.h,s.sw,s.sh,s.dispatches,s.compared,
                s.changed[1],s.changed[2],s.changed[3],s.different,s.approved,status,s.hr);
            if(s.different) {
                Log("AO12 trace steps=%u/%u private11=%d constants=%X/%X changed=%X reason=%s hr=%08lX",
                    s.traced,s.dispatches,s.checkedStock,f.updated,capture.replayMask,capture.changedConstants,
                    s.traceFailure?s.traceFailure:"complete",s.traceHR);
                for(UINT j=1;j<kTextures;++j)if(f.plan.Writes(j)) {
                    Delta("published",0,j,s.planes[j]);
                    if(s.checkedStock)Delta("stock",0,j,s.stock[j]);
                }
                for(UINT j=0;j<s.traced;++j)
                    Delta("isolated",j+1,unsigned(bindings[unsigned(f.plan.At(j))].dst),s.isolated[j]);
                for(UINT j=0;j<s.axisTrials;++j) {
                    Delta("table",j+2,j+1,s.table[j]);
                    Delta("inline",j+2,j+1,s.immediate[j]);
                }
            }
        } else if(s.committed) {
            ++t.native;t.dispatches+=s.dispatches;t.reused+=s.reused;
        } else ++t.fallback;
        if(s.original || (s.committed && t.native==1) || (!consumed && t.fallback<=3) || !(t.frames%300))
            Log("AO12 %s generation=%llu frames=%llu native=%llu proof=%llu fallback=%llu approved=%llu "
                "dispatches=%u totalDispatches=%llu reused=%llu extent=%ux%u half=%ux%u copies=%u/%u "
                "status=%s hr=%08lX calls=%llu skipped=%llu filter=%llu clear=%llu",
                label,epoch,t.frames,t.native,t.proof,t.fallback,t.approved,f.plan.count,t.dispatches,t.reused,
                s.w,s.h,s.sw,s.sh,s.copies11,s.copies12,status,s.hr,calls,skipped,paths[0].frames,paths[1].frames);
    }
};
thread_local retire12::SessionOwner<Execution> execution{"ambient-occlusion"};
void Collect(ID3D11DeviceContext* dc) noexcept {
    if(!pending && !replay)execution.Collect(dc,permission.load(std::memory_order_acquire));
}
void AO(Byte* scene,Byte* settings,Byte* ao,Byte* native,Byte* depth,Byte* camera,UINT nearZ,UINT farZ) {
    Arguments args{scene,settings,ao,native,depth,camera,nearZ,farZ};
    const auto id=permission.load(std::memory_order_acquire);
    if(!installed.load(std::memory_order_acquire) || !Allowed(id) ||
       !execution.Use(Field<ID3D11DeviceContext>(native,8),id,
                      [&](Execution& run){run.Run(args,id);return true;}))Arguments::Stock(&args);
}
bool Match() noexcept {
    if(!image)return false;
    for(const auto& e:checks)if(!Readable(image+e.rva,e.size) || Stamp(image+e.rva,e.size)!=e.hash)return false;
    for(const auto& e:programs)if(!Readable(image+e.rva,e.size) || Stamp(image+e.rva,e.size)!=e.hash)return false;
    return true;
}
bool Hook(UINT at,UINT target,void* fn) noexcept {
    bool changed=false;
    return RedirectCall(image+at,image+target,fn,changed) && changed;
}
template<Kernel K> bool Redirect() noexcept {
    constexpr Byte original[]={0xFF,0x90,0x48,0x01,0x00,0x00};
    Byte thunk[]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto fn=reinterpret_cast<std::uintptr_t>(&Dispatch<K>);
    std::memcpy(thunk+2,&fn,sizeof(fn));
    const bool ok=edf::RedirectToCode(image+dispatch[unsigned(K)],original,sizeof(original),thunk,sizeof(thunk))!=nullptr;
    if(ok)coverage::Owner(dispatch[unsigned(K)]);
    return ok;
}
}
bool InstallNativeAO12(bool enabled) noexcept {
    if(!enabled)return false;
    const bool verified=Match();
    const bool constants=verified && retire12::Listen(&Collect) &&
        Hook(uploads[0],upload,reinterpret_cast<void*>(&UploadConstants<Constants::clip>)) &&
        Hook(uploads[1],upload,reinterpret_cast<void*>(&UploadConstants<Constants::camera>)) &&
        Hook(uploads[2],upload,reinterpret_cast<void*>(&UploadConstants<Constants::settings>)) &&
        Hook(uploads[3],upload,reinterpret_cast<void*>(&UploadConstants<Constants::blur>));
    const bool commands=constants && Redirect<Kernel::depth>() && Redirect<Kernel::alongX>() &&
        Redirect<Kernel::alongY>() && Redirect<Kernel::blurX>() && Redirect<Kernel::blurY>() &&
        Redirect<Kernel::clear>();
    bool complete=commands;
    for(auto site:calls)complete=complete && Hook(site,pass,reinterpret_cast<void*>(&AO));
    installed.store(complete,std::memory_order_release);
    Log("AO12 installed=%d verified=%d constants=%d commands=%d offlineOnly=1",complete,verified,constants,commands);
    return complete;
}
void SetNativeAO12Offline(bool offline) noexcept {
    auto old=permission.load(std::memory_order_acquire);
    while(bool(old&1)!=offline && !permission.compare_exchange_weak(old,((old>>1)+1)*2+UINT64(offline),
          std::memory_order_acq_rel,std::memory_order_acquire)) {}
}
void ResetNativeAO12() noexcept {permission.fetch_add(2,std::memory_order_release);}
}
