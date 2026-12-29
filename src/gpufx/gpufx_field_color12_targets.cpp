// The seven full-resolution deferred surfaces. The separate scratch
// target at 0x112974F is not part of the pass-1 MRT set.
#include "gpufx_shared12.h"
#include "gpufx_field_color12_targets.h"
#include "gpufx_material12_install.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include <atomic>
namespace crew::fieldcolor {
namespace {
using Byte=unsigned char;
constexpr unsigned kFactory=0x1121F70;
constexpr unsigned kSites[]={0x11296EA,0x1129707,0x112972B,0x1129776,0x112979D,0x11297C4,0x11297EB};
using Factory=bool(*)(Byte*,Byte*,const D3D11_TEXTURE2D_DESC*,const D3D11_SHADER_RESOURCE_VIEW_DESC*,
                      const D3D11_RENDER_TARGET_VIEW_DESC*,const D3D11_UNORDERED_ACCESS_VIEW_DESC*);
std::atomic<bool> armed{false};
std::atomic<unsigned> surfacesEnabled{};
bool Code(unsigned offset,unsigned size,unsigned signature) noexcept {
    if(!Readable(image+offset,size))return false;
    unsigned hash=2166136261u;
    for(unsigned i=0;i<size;++i)hash=(hash^image[offset+i])*16777619u;
    return hash==signature;
}
template<unsigned Target>
bool Create(Byte* owner,Byte* renderer,const D3D11_TEXTURE2D_DESC* desc,const D3D11_SHADER_RESOURCE_VIEW_DESC* srv,
            const D3D11_RENDER_TARGET_VIEW_DESC* rtv,const D3D11_UNORDERED_ACCESS_VIEW_DESC* uav) noexcept {
    const auto make=reinterpret_cast<Factory>(image+kFactory);
    if((surfacesEnabled.load(std::memory_order_acquire)&(1u<<Target)) && owner && desc && !srv && !rtv && !uav &&
       surfaces::Target(Target,*desc)) {
        auto d=*desc;
        d.MiscFlags=post12::kSharedFlags;
        if(make(owner,renderer,&d,srv,rtv,uav)) {
            const auto* storage=At<Byte*>(owner,0x10);
            auto* texture=storage ? At<ID3D11Texture2D*>(storage,0) : nullptr;
            const bool accepted=post12::AttachShared(texture);
            Log("FIELDCOLOR12 MRT slot=%u format=%u %ux%u shared=%d",Target,UINT(d.Format),d.Width,d.Height,accepted);
            if(accepted)return true;
        }
    }
    // 0x1121F90 retires prior storage on entry. Use the same native
    // SRV/RTV constructors and refcounts for the non-shared fallback.
    return make(owner,renderer,desc,srv,rtv,uav);
}

// The outer game DDS loader has already checked the header and cleared
// its result slots. Preserve its dimensions, data, mip limits and SRV
// creation. A refused sharing attempt never publishes a partial pair.
constexpr unsigned kArrayCall=0x162F473,kArrayFactory=0x162F7D0;
using ArrayFactory=HRESULT(__fastcall*)(ID3D11Device*,ID3D11DeviceContext*,const Byte*,const Byte*,
    SIZE_T,SIZE_T,D3D11_USAGE,UINT,UINT,UINT,bool,ID3D11Resource**,ID3D11ShaderResourceView**);
HRESULT __fastcall Array(ID3D11Device* device,ID3D11DeviceContext* context,const Byte* header,const Byte* data,
                         SIZE_T bytes,SIZE_T maximum,D3D11_USAGE usage,UINT bind,UINT cpu,UINT misc,bool srgb,
                         ID3D11Resource** texture,ID3D11ShaderResourceView** view) noexcept {
    const auto make=reinterpret_cast<ArrayFactory>(image+kArrayFactory);
    if(armed.load(std::memory_order_acquire) && !context && texture && view && !cpu && !misc && !srgb &&
       bind==D3D11_BIND_SHADER_RESOURCE && usage==D3D11_USAGE_DEFAULT && surfaces::Array(header,data,bytes,maximum)) {
        Microsoft::WRL::ComPtr<ID3D11Resource> trial;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> resource;
        const auto hr=make(device,context,header,data,bytes,maximum,usage,bind,cpu,post12::kSharedFlags,
                           srgb,&trial,&resource);
        Microsoft::WRL::ComPtr<ID3D11Texture2D> array;
        bool accepted=false;
        if(SUCCEEDED(hr) && trial && resource && SUCCEEDED(trial.As(&array))) {
            D3D11_TEXTURE2D_DESC d{};array->GetDesc(&d);
            accepted=d.Width==surfaces::Field(header,12) && d.Height==d.Width &&
                     d.ArraySize==surfaces::Field(header,0x88) && d.MipLevels==surfaces::Field(header,24) &&
                     d.Format==DXGI_FORMAT_BC1_UNORM && d.BindFlags==bind && post12::AttachShared(array.Get());
        }
        Log("FIELDCOLOR12 texture width=%u slices=%u shared=%d hr=%08lX",
            surfaces::Field(header,12),surfaces::Field(header,0x88),accepted ? 1 : 0,hr);
        if(accepted) {
            *texture=trial.Detach();*view=resource.Detach();
            return hr;
        }
    }
    return make(device,context,header,data,bytes,maximum,usage,bind,cpu,misc,srgb,texture,view);
}
bool BindTargets(unsigned mask) noexcept {
    static material12::Targets sites;
    const Factory call[]={&Create<0>,&Create<1>,&Create<2>,&Create<3>,&Create<4>,&Create<5>,&Create<6>};
    return sites.Link(mask,[]() noexcept {
        return Code(0x112969B,0x155,0xA96AFDD0) && Code(kFactory,0x1D0,0xF821A16B) &&
               Code(0x1120FD0,0x1F0,0x484AC034);
    },[&](unsigned i) noexcept {
        bool changed=false;
        return RedirectCall(image+kSites[i],image+kFactory,reinterpret_cast<void*>(call[i]),changed) && changed;
    });
}
}
bool InstallMaterialTargets(unsigned mask) noexcept {
    if(!image || !BindTargets(mask))return false;
    surfacesEnabled.fetch_or(mask,std::memory_order_release);
    return true;
}
bool InstallSharedColours(bool release) noexcept {
    wchar_t flag[2]{};
    if(!image || (!release && (GetEnvironmentVariableW(L"EDF6_FIELD_COLOR12_SHARE",flag,2)!=1 || flag[0]!=L'1')))return false;
    static material12::Once complete;
    return complete.Run([]() noexcept {
        if(!Code(0x162F340,0x150,0x40AEE9C4) || !Code(kArrayFactory,0x150,0x9B1D6AB9) || !BindTargets(0x7f))return false;
        bool linked=false;
        if(!RedirectCall(image+kArrayCall,image+kArrayFactory,reinterpret_cast<void*>(&Array),linked) || !linked)return false;
        surfacesEnabled.store(0x7f,std::memory_order_release);
        armed.store(true,std::memory_order_release);
        return true;
    });
}
}
