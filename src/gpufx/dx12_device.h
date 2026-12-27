#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11_4.h>
#include <d3d12.h>
#include <d3d11on12.h>
#include <wrl/client.h>
#include <cstring>

// One native DX12 queue owns the entire frame. The game's own D3D11
// interfaces are supplied by the OS translation layer. This is deliberately
// distinct from a port of the engine source to native command lists.
namespace crew::dx12 {
template<class Fn> Fn Entry(HMODULE module,const char* name) noexcept {
    const FARPROC address=module ? GetProcAddress(module,name) : nullptr;
    Fn fn=nullptr;
    static_assert(sizeof(fn)==sizeof(address));
    std::memcpy(&fn,&address,sizeof(fn));
    return fn;
}
inline HRESULT Device(IDXGIAdapter* adapter,UINT flags,const D3D_FEATURE_LEVEL* levels,UINT count,
                      ID3D11Device** device,D3D_FEATURE_LEVEL* level,ID3D11DeviceContext** context) noexcept {
    using Microsoft::WRL::ComPtr;
    // Keep the runtime module loaded for the lifetime of the returned
    // device and its queues. No D3D12 import for hosts without the runtime.
    static const HMODULE runtime=LoadLibraryExW(L"d3d12.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto create=Entry<decltype(&D3D12CreateDevice)>(runtime,"D3D12CreateDevice");
    const auto wrap=Entry<PFN_D3D11ON12_CREATE_DEVICE>(GetModuleHandleW(L"d3d11.dll"),"D3D11On12CreateDevice");
    if(!create || !wrap || !device)return E_NOINTERFACE;
    ComPtr<ID3D12Device> native;
    HRESULT hr=create(adapter,D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&native));
    if(FAILED(hr))return hr;
    ComPtr<ID3D12CommandQueue> direct;
    D3D12_COMMAND_QUEUE_DESC desc{};desc.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
    hr=native->CreateCommandQueue(&desc,IID_PPV_ARGS(&direct));
    if(FAILED(hr))return hr;
    IUnknown* queues[]{direct.Get()};
    ComPtr<ID3D11Device> result;
    ComPtr<ID3D11DeviceContext> graphics;
    D3D_FEATURE_LEVEL chosen{};
    // Resource creation on the simulation thread overlaps submission.
    // Avoid deferring another batch of raw resource references to the
    // translation worker and explicitly serialize the immediate context.
    flags|=D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS;
    hr=wrap(native.Get(),flags,levels,count,queues,1,0,&result,&graphics,&chosen);
    if(FAILED(hr))return hr;
    ComPtr<ID3D11Device1> v1;
    ComPtr<IDXGIDevice1> dxgi;
    ComPtr<ID3D11On12Device> translated;
    if(!result || !graphics || chosen<D3D_FEATURE_LEVEL_11_0 ||
       FAILED(result.As(&v1)) || FAILED(result.As(&dxgi)) || FAILED(result.As(&translated)))return E_NOINTERFACE;
    ComPtr<ID3D11Multithread> lock;
    if(FAILED(graphics.As(&lock)))return E_NOINTERFACE;
    lock->SetMultithreadProtected(TRUE);
    if(!lock->GetMultithreadProtected())return E_NOINTERFACE;
    // Require the state isolation used by the native opaque and GPUFX passes.
    ComPtr<ID3DDeviceContextState> isolated;
    const UINT options=(flags&D3D11_CREATE_DEVICE_SINGLETHREADED) ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
    hr=v1->CreateDeviceContextState(options,&chosen,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),nullptr,&isolated);
    if(FAILED(hr))return hr;
    *device=result.Detach();
    if(context)*context=graphics.Detach();
    if(level)*level=chosen;
    return S_OK;
}
}
namespace crew {bool InstallDx12Renderer() noexcept;}
