#include "dx12_device.h"
#include "../config.h"
#include "../d3d_calls/record.h"
#include "edf/memory.h"
#include "../edf_layout.h"
#include "../plugin_log.h"

namespace crew {
namespace {
// The only device creation call. Guarded by tests/frame_pacing_sig_audit.py,
// including the import thunk, the renderer layout and the calling context.
constexpr unsigned kCreateSite=0x111B595,kNativeCreate=0x12DAED0;
void RecordCalls(ID3D11Device* device,ID3D11DeviceContext* context) noexcept {
    const int setting=Cfg().d3dCalls;
    if(!setting)return;
    const bool borrowed=context!=nullptr;
    if(!borrowed)device->GetImmediateContext(&context);
    const d3dcalls::Options options{static_cast<d3dcalls::Mode>(setting),image+0x113B000,image+0x1140000};
    const auto result=d3dcalls::Attach(device,context,options);
    if(!borrowed && context)context->Release();
    const auto health=d3dcalls::ReadHealth();
    Log("D3DCALLS attach=%d device=%d context=%d mode=%d",static_cast<int>(result),health.deviceVersion,health.contextVersion,setting);
    if(result==d3dcalls::AttachResult::ok)d3dcalls::StartRecord();
}

HRESULT WINAPI CreateDevice(IDXGIAdapter* adapter,D3D_DRIVER_TYPE type,HMODULE software,UINT flags,
    const D3D_FEATURE_LEVEL* levels,UINT count,UINT sdk,ID3D11Device** out,
    D3D_FEATURE_LEVEL* level,ID3D11DeviceContext** immediate) noexcept {
    HRESULT hr=E_FAIL;
    if(Cfg().frameD3D12 && sdk==D3D11_SDK_VERSION && !software && out &&
       (type==D3D_DRIVER_TYPE_HARDWARE || (adapter && type==D3D_DRIVER_TYPE_UNKNOWN))) {
        hr=dx12::Device(adapter,flags,levels,count,out,level,immediate);
        Log("RENDER DX12 queue via D3D11On12: %s hr=%08lX flags=%X",SUCCEEDED(hr) ? "active" : "using native DX11",hr,flags);
    }
    if(FAILED(hr))hr=reinterpret_cast<decltype(&D3D11CreateDevice)>(image+kNativeCreate)(adapter,type,software,flags,levels,count,sdk,out,level,immediate);
    if(SUCCEEDED(hr) && out && *out)RecordCalls(*out,immediate ? *immediate : nullptr);
    return hr;
}
}
bool InstallDx12Renderer() noexcept {
    if(!image || !Cfg().enabled || !(Cfg().frameD3D12 || Cfg().d3dCalls))return false;
    constexpr unsigned char jump[]={0xff,0x25};
    bool changed=false;
    const bool ok=Matches(kNativeCreate,jump,sizeof(jump)) &&
        edf::RedirectCall(image+kCreateSite,image+kNativeCreate,reinterpret_cast<void*>(&CreateDevice),changed);
    if(ok && Cfg().d3dCalls)d3dcalls::HookPresent();
    Log("RENDER DX12 device creation site=%d",ok);
    return ok;
}
}
