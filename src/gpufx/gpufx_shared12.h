// A game-owned DX11 texture can expose the same allocation to DX12.
// The texture owns exactly one imported interface. No process-wide map,
// no resource lookup by stale addresses, and no outstanding NT handles.
#pragma once
#include "dx12_device.h"
#include <dxgi1_2.h>

namespace crew::post12 {
inline constexpr GUID kSharedTexture={0x33ff8a27,0xbc8a,0x41b1,{0xa2,0x1f,0x98,0xf1,0x12,0x33,0x79,0x3b}};
inline constexpr UINT kSharedFlags=D3D11_RESOURCE_MISC_SHARED|D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
inline HMODULE Runtime12() noexcept {
    static const HMODULE module=LoadLibraryExW(L"d3d12.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    return module;
}
inline bool AttachShared(ID3D11Texture2D* texture) noexcept {
    using Microsoft::WRL::ComPtr;
    if(!texture)return false;
    D3D11_TEXTURE2D_DESC original{};
    texture->GetDesc(&original);
    if((original.MiscFlags&kSharedFlags)!=kSharedFlags ||
       (original.MiscFlags&D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX) || original.CPUAccessFlags ||
       original.SampleDesc.Count!=1 || original.Usage!=D3D11_USAGE_DEFAULT)return false;
    const auto create=dx12::Entry<decltype(&D3D12CreateDevice)>(Runtime12(),"D3D12CreateDevice");
    ComPtr<ID3D11Device> base;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<ID3D12Device> device;
    ComPtr<IDXGIResource1> shared;
    texture->GetDevice(&base);
    if(!create || !base || FAILED(base.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) ||
       FAILED(create(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device))) ||
       FAILED(texture->QueryInterface(IID_PPV_ARGS(&shared))))return false;
    HANDLE handle=nullptr;
    if(FAILED(shared->CreateSharedHandle(nullptr,DXGI_SHARED_RESOURCE_READ|DXGI_SHARED_RESOURCE_WRITE,
                                        nullptr,&handle)))return false;
    ComPtr<ID3D12Resource> imported;
    const HRESULT hr=device->OpenSharedHandle(handle,IID_PPV_ARGS(&imported));
    CloseHandle(handle);
    if(FAILED(hr))return false;
    const auto d=imported->GetDesc();
    const UINT bindings=original.BindFlags;
    // Simultaneous access and depth/stencil are mutually exclusive.
    D3D12_RESOURCE_FLAGS required=(bindings&D3D11_BIND_DEPTH_STENCIL) ?
        D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
    if(bindings&D3D11_BIND_RENDER_TARGET)required|=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    if(bindings&D3D11_BIND_UNORDERED_ACCESS)required|=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    if(d.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || d.Width!=original.Width || d.Height!=original.Height ||
       d.Format!=original.Format || d.MipLevels!=original.MipLevels || d.DepthOrArraySize!=original.ArraySize ||
       d.SampleDesc.Count!=1 || (d.Flags&required)!=required ||
       ((bindings&D3D11_BIND_SHADER_RESOURCE) && (d.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE)))return false;
    return SUCCEEDED(texture->SetPrivateDataInterface(kSharedTexture,imported.Get()));
}
inline bool BorrowShared(ID3D11Texture2D* host,ID3D12Device* device,ID3D12Resource** out) noexcept {
    using Microsoft::WRL::ComPtr;
    if(!out)return false;
    *out=nullptr;
    if(!host || !device)return false;
    ComPtr<ID3D12Resource> resource;
    UINT size=sizeof(ID3D12Resource*);
    if(FAILED(host->GetPrivateData(kSharedTexture,&size,resource.GetAddressOf())) ||
       size!=sizeof(ID3D12Resource*) || !resource)return false;
    ComPtr<ID3D12Device> actual;
    if(FAILED(resource->GetDevice(IID_PPV_ARGS(&actual))) || actual.Get()!=device)return false;
    *out=resource.Detach();
    return true;
}
}
