// Shared per-D3D11-device D3D12 device and DIRECT command queue, plus
// stack-allocated resource barrier batching. Attached to ID3D11Device via
// COM private data without retaining any back-reference to D3D11, avoiding
// COM reference cycles and eliminating redundant D3D12CreateDevice /
// CreateCommandQueue calls and cross-queue hardware context switches across
// graphics, compute and presentation. Each producer still signals its
// own fence; the asynchronous DXR queue has separate progress and is
// deliberately not a member of the serial graphics queue.
#pragma once
#include "dx12_device.h"
#include <atomic>
#include <new>

namespace crew::dx12 {
inline constexpr GUID kSharedHub={0x94c2e8a1,0x5f31,0x49d6,{0x8a,0x73,0x21,0x5b,0x9e,0x44,0xc0,0x17}};

inline HMODULE Runtime() noexcept {
    static const HMODULE module=LoadLibraryExW(L"d3d12.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    return module;
}

class Hub final : public IUnknown {
    std::atomic<ULONG> refs_{1};
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> direct_;

    Hub(Microsoft::WRL::ComPtr<ID3D12Device> d,Microsoft::WRL::ComPtr<ID3D12CommandQueue> q) noexcept :
        device_(std::move(d)),direct_(std::move(q)) {}
    ~Hub() noexcept=default;

    static SRWLOCK& Lock() noexcept {
        static SRWLOCK lock=SRWLOCK_INIT;
        return lock;
    }
    static Microsoft::WRL::ComPtr<Hub> Lookup(ID3D11Device* base) noexcept {
        Microsoft::WRL::ComPtr<IUnknown> raw;
        UINT size=sizeof(IUnknown*);
        if(!base || FAILED(base->GetPrivateData(kSharedHub,&size,raw.GetAddressOf())) ||
           size!=sizeof(IUnknown*) || !raw)return {};
        Microsoft::WRL::ComPtr<Hub> hub;
        hub.Attach(static_cast<Hub*>(raw.Detach()));
        if(!hub->device_ || !hub->direct_ || FAILED(hub->device_->GetDeviceRemovedReason()))return {};
        return hub;
    }
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out) noexcept override {
        if(!out)return E_POINTER;
        *out=nullptr;
        if(id!=__uuidof(IUnknown))return E_NOINTERFACE;
        *out=static_cast<IUnknown*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override {return ++refs_;}
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const auto n=--refs_;
        if(!n)delete this;
        return n;
    }

    static HRESULT Acquire(ID3D11Device* base,Microsoft::WRL::ComPtr<ID3D12Device>& device,
                           Microsoft::WRL::ComPtr<ID3D12CommandQueue>& direct) noexcept {
        using Microsoft::WRL::ComPtr;
        if(!base)return E_INVALIDARG;
        {
            AcquireSRWLockShared(&Lock());
            auto cached=Lookup(base);
            ReleaseSRWLockShared(&Lock());
            if(cached) {
                device=cached->device_;
                direct=cached->direct_;
                return S_OK;
            }
        }
        AcquireSRWLockExclusive(&Lock());
        struct Unlock { ~Unlock() noexcept {ReleaseSRWLockExclusive(&Lock());} } guard;
        if(auto cached=Lookup(base)) {
            device=cached->device_;
            direct=cached->direct_;
            return S_OK;
        }
        const auto create=Entry<decltype(&D3D12CreateDevice)>(Runtime(),"D3D12CreateDevice");
        if(!create)return E_NOINTERFACE;
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        HRESULT hr=base->QueryInterface(IID_PPV_ARGS(&dxgi));
        if(FAILED(hr))return hr;
        hr=dxgi->GetAdapter(&adapter);
        if(FAILED(hr))return hr;
        ComPtr<ID3D12Device> d;
        hr=create(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&d));
        if(FAILED(hr))return hr;
        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        ComPtr<ID3D12CommandQueue> q;
        hr=d->CreateCommandQueue(&qd,IID_PPV_ARGS(&q));
        if(FAILED(hr))return hr;
        ComPtr<Hub> hub;
        hub.Attach(new(std::nothrow) Hub(d,q));
        if(!hub)return E_OUTOFMEMORY;
        // The queue is part of the same-device contract. Never return a
        // private queue if registration failed: subsequent consumers
        // would observe another queue and could assume false ordering.
        hr=base->SetPrivateDataInterface(kSharedHub,hub.Get());
        if(FAILED(hr))return hr;
        device=std::move(d);
        direct=std::move(q);
        return S_OK;
    }

    static HRESULT DeviceOf(ID3D11Device* base,Microsoft::WRL::ComPtr<ID3D12Device>& device) noexcept {
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> unused;
        return Acquire(base,device,unused);
    }
};

// Accumulate multiple transitions / UAV barriers into a single
// ID3D12GraphicsCommandList::ResourceBarrier submission.
template<UINT Capacity>
struct BarrierBatch {
    D3D12_RESOURCE_BARRIER items[Capacity]{};
    UINT count=0;

    void Flush(ID3D12GraphicsCommandList* list) noexcept {
        if(!count)return;
        list->ResourceBarrier(count,items);
        count=0;
    }
    void Transition(ID3D12GraphicsCommandList* list,ID3D12Resource* resource,
                    D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after,
                    UINT subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) noexcept {
        if(!resource || before==after)return;
        if(count==Capacity)Flush(list);
        auto& b=items[count++];
        b={};
        b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition={resource,subresource,before,after};
    }
    void Uav(ID3D12GraphicsCommandList* list,ID3D12Resource* resource) noexcept {
        if(count==Capacity)Flush(list);
        auto& b=items[count++];
        b={};
        b.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
        b.UAV.pResource=resource;
    }
};
}  // namespace crew::dx12
