#include "dx12_device.h"
#include "../config.h"
#include "edf/memory.h"
#include "../edf_layout.h"
#include "../plugin_log.h"

namespace crew {
namespace {
// The only device creation call. Guarded by tests/frame_pacing_sig_audit.py,
// including the import thunk, the renderer layout and the calling context.
constexpr unsigned kCreateSite=0x111B595,kNativeCreate=0x12DAED0;
HRESULT WINAPI CreateDevice(IDXGIAdapter* adapter,D3D_DRIVER_TYPE type,HMODULE software,UINT flags,
    const D3D_FEATURE_LEVEL* levels,UINT count,UINT sdk,ID3D11Device** out,
    D3D_FEATURE_LEVEL* level,ID3D11DeviceContext** immediate) noexcept {
    if(sdk==D3D11_SDK_VERSION && !software && out &&
       (type==D3D_DRIVER_TYPE_HARDWARE || (adapter && type==D3D_DRIVER_TYPE_UNKNOWN))) {
        const HRESULT hr=dx12::Device(adapter,flags,levels,count,out,level,immediate);
        Log("RENDER DX12 queue via D3D11On12: %s hr=%08lX flags=%X",SUCCEEDED(hr) ? "active" : "using native DX11",hr,flags);
        if(SUCCEEDED(hr))return hr;
    }
    return reinterpret_cast<decltype(&D3D11CreateDevice)>(image+kNativeCreate)(adapter,type,software,flags,levels,count,sdk,out,level,immediate);
}
}
bool InstallDx12Renderer() noexcept {
    if(!image || !Cfg().enabled || !Cfg().frameD3D12)return false;
    constexpr unsigned char jump[]={0xff,0x25};
    bool changed=false;
    const bool ok=Matches(kNativeCreate,jump,sizeof(jump)) &&
        edf::RedirectCall(image+kCreateSite,image+kNativeCreate,reinterpret_cast<void*>(&CreateDevice),changed);
    Log("RENDER DX12 device creation site=%d",ok);
    return ok;
}
}
