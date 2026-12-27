// Presentation on a native D3D12 direct queue. The engine's original
// colour target and MSAA resolve remain on its D3D11 device. Each swap
// buffer has an independent shared texture, command allocator and list.
// No D3D11On12, CPU pixel staging or cross-adapter transfers.
#pragma once
#include "gpufx/dx12_device.h"
#include <dxgi1_5.h>
#include <atomic>
#include <new>
#include <cstdint>

namespace crew::present12 {
using Microsoft::WRL::ComPtr;
inline constexpr GUID kOwner={0x795519e1,0xbe88,0x4cd7,{0xa5,0x54,0xd3,0x0c,0x34,0xb4,0xd6,0x64}};
inline constexpr GUID kColour={0x4d21c52e,0xc0a8,0x42e9,{0xb4,0xcb,0x8b,0x59,0xdc,0xb4,0x30,0xe2}};
constexpr UINT kSlots=2;
inline D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* r,D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after) noexcept {
    D3D12_RESOURCE_BARRIER b{};
    b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition={r,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};
    return b;
}

struct Slot {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Resource> shared;
    ComPtr<ID3D11Texture2D> alias;
    UINT64 submitted=0;
};

class Presenter final : public IUnknown {
    std::atomic<ULONG> refs_{1};
    ComPtr<ID3D11Device5> graphics_;
    ComPtr<ID3D11DeviceContext4> context_;
    ComPtr<ID3D11Texture2D> colour_;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> direct_;
    ComPtr<ID3D12Fence> ready_,done_;
    ComPtr<ID3D11Fence> signal_;
    Slot slots_[kSlots];
    HANDLE event_=nullptr;
    DXGI_FORMAT format_=DXGI_FORMAT_UNKNOWN;
    UINT samples_=0;
    UINT64 serial_=0;
    unsigned waited_=0;
    HRESULT failure_=S_OK;

    HRESULT Wait(UINT64 serial) noexcept {
        if(!serial)return S_OK;
        const auto value=done_->GetCompletedValue();
        if(value==UINT64_MAX)return DXGI_ERROR_DEVICE_REMOVED;
        if(value>=serial)return S_OK;
        ++waited_;
        const auto hr=done_->SetEventOnCompletion(serial,event_);
        if(FAILED(hr))return hr;
        if(WaitForSingleObject(event_,3000)!=WAIT_OBJECT_0)return DXGI_ERROR_DEVICE_HUNG;
        const auto after=done_->GetCompletedValue();
        return after!=UINT64_MAX && after>=serial ? S_OK : DXGI_ERROR_DEVICE_REMOVED;
    }
    ~Presenter() {
        if(serial_)Wait(serial_);
        if(event_)CloseHandle(event_);
    }
    HRESULT OpenSlot(Slot& s,UINT width,UINT height) noexcept {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type=D3D12_HEAP_TYPE_DEFAULT;heap.CreationNodeMask=heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=width;d.Height=height;
        d.DepthOrArraySize=d.MipLevels=1;d.SampleDesc.Count=1;d.Format=format_;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET|D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
        auto hr=device_->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_SHARED,&d,D3D12_RESOURCE_STATE_COMMON,
                                                  nullptr,IID_PPV_ARGS(&s.shared));
        if(FAILED(hr))return hr;
        HANDLE handle=nullptr;
        hr=device_->CreateSharedHandle(s.shared.Get(),nullptr,GENERIC_ALL,nullptr,&handle);
        if(FAILED(hr))return hr;
        hr=graphics_->OpenSharedResource1(handle,IID_PPV_ARGS(&s.alias));
        CloseHandle(handle);
        if(FAILED(hr))return hr;
        D3D11_TEXTURE2D_DESC actual{};s.alias->GetDesc(&actual);
        if(actual.Format!=format_ || actual.Width!=width || actual.Height!=height || actual.SampleDesc.Count!=1)return E_FAIL;
        hr=device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&s.allocator));
        if(FAILED(hr))return hr;
        return device_->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,s.allocator.Get(),nullptr,IID_PPV_ARGS(&s.list));
    }
    HRESULT Init(ID3D11Texture2D* colour) noexcept {
        D3D11_TEXTURE2D_DESC source{};
        colour->GetDesc(&source);
        format_=source.Format;samples_=source.SampleDesc.Count;
        if(source.MipLevels!=1 || source.ArraySize!=1 || !source.Width || !source.Height || !samples_)return E_INVALIDARG;
        colour_=colour;
        ComPtr<ID3D11Device> owner;
        colour->GetDevice(&owner);
        ComPtr<IDXGIDevice> dx;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<ID3D11DeviceContext> context;
        owner->GetImmediateContext(&context);
        if(FAILED(owner.As(&graphics_)) || FAILED(context.As(&context_)) ||
           FAILED(owner.As(&dx)) || FAILED(dx->GetAdapter(&adapter)))return E_NOINTERFACE;
        static const auto library=LoadLibraryExW(L"d3d12.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto create=dx12::Entry<decltype(&D3D12CreateDevice)>(library,"D3D12CreateDevice");
        if(!create)return E_NOINTERFACE;
        HRESULT hr=create(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device_));
        if(FAILED(hr))return hr;
        D3D12_COMMAND_QUEUE_DESC q{};q.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        if(FAILED(hr=device_->CreateCommandQueue(&q,IID_PPV_ARGS(&direct_))) ||
           FAILED(hr=device_->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&ready_))) ||
           FAILED(hr=device_->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&done_))))return hr;
        HANDLE handle=nullptr;
        if(FAILED(hr=device_->CreateSharedHandle(ready_.Get(),nullptr,GENERIC_ALL,nullptr,&handle)))return hr;
        hr=graphics_->OpenSharedFence(handle,IID_PPV_ARGS(&signal_));
        CloseHandle(handle);
        if(FAILED(hr))return hr;
        event_=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!event_)return HRESULT_FROM_WIN32(GetLastError());
        for(auto& slot:slots_)if(FAILED(hr=OpenSlot(slot,source.Width,source.Height)))return hr;
        return S_OK;
    }
    HRESULT Record(Slot& slot,ID3D12Resource* back) noexcept {
        const auto d=back->GetDesc(),s=slot.shared->GetDesc();
        if(d.Width!=s.Width || d.Height!=s.Height || d.Format!=s.Format || d.SampleDesc.Count!=1 ||
           d.MipLevels!=1 || d.DepthOrArraySize!=1)return E_INVALIDARG;
        const auto common=D3D12_RESOURCE_STATE_COMMON,src=D3D12_RESOURCE_STATE_COPY_SOURCE,dst=D3D12_RESOURCE_STATE_COPY_DEST;
        const D3D12_RESOURCE_BARRIER start[]={Transition(slot.shared.Get(),common,src),Transition(back,common,dst)};
        const D3D12_RESOURCE_BARRIER end[]={Transition(slot.shared.Get(),src,common),Transition(back,dst,common)};
        slot.list->ResourceBarrier(2,start);
        slot.list->CopyResource(back,slot.shared.Get());
        slot.list->ResourceBarrier(2,end);
        return slot.list->Close();
    }
    HRESULT Issue(UINT index) noexcept {
        if(index>=kSlots)return E_INVALIDARG;
        Slot& s=slots_[index];
        // The command list for this exact back buffer is immutable. Wait
        // only on a ring wrap where the prior use has not finished.
        HRESULT hr=Wait(s.submitted);
        if(FAILED(hr))return hr;
        if(samples_>1)context_->ResolveSubresource(s.alias.Get(),0,colour_.Get(),0,format_);
        else context_->CopyResource(s.alias.Get(),colour_.Get());
        const UINT64 next=serial_+1;
        if(FAILED(hr=context_->Signal(signal_.Get(),next)))return hr;
        context_->Flush();
        if(FAILED(hr=direct_->Wait(ready_.Get(),next)))return hr;
        ID3D12CommandList* list[]={s.list.Get()};
        direct_->ExecuteCommandLists(1,list);
        if(FAILED(hr=direct_->Signal(done_.Get(),next)))return hr;
        serial_=s.submitted=next;
        return S_OK;
    }
public:
    Presenter()=default;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out) noexcept override {
        if(!out)return E_POINTER;
        *out=nullptr;
        if(id!=__uuidof(IUnknown))return E_NOINTERFACE;
        *out=static_cast<IUnknown*>(this);AddRef();return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override {return ++refs_;}
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const auto n=--refs_;
        if(!n)delete this;
        return n;
    }
    static HRESULT Create(IDXGIFactory* factory,ID3D11Texture2D* colour,DXGI_SWAP_CHAIN_DESC desc,
                          IDXGISwapChain** out) noexcept {
        if(!out || !factory || !colour || !desc.Windowed || desc.BufferCount!=kSlots ||
           desc.SampleDesc.Count!=1 || desc.SwapEffect!=DXGI_SWAP_EFFECT_FLIP_DISCARD)return E_INVALIDARG;
        ComPtr<Presenter> state;
        state.Attach(new(std::nothrow) Presenter);
        if(!state)return E_OUTOFMEMORY;
        HRESULT hr=state->Init(colour);
        if(FAILED(hr))return hr;
        ComPtr<IDXGISwapChain> chain;
        hr=factory->CreateSwapChain(state->direct_.Get(),&desc,&chain);
        if(FAILED(hr))return hr;
        ComPtr<IDXGISwapChain3> current;
        if(FAILED(hr=chain.As(&current)))return hr;
        for(UINT i=0;i<kSlots;++i) {
            ComPtr<ID3D12Resource> buffer;
            if(FAILED(hr=chain->GetBuffer(i,IID_PPV_ARGS(&buffer))) ||
               FAILED(hr=state->Record(state->slots_[i],buffer.Get())))return hr;
        }
        if(FAILED(hr=chain->SetPrivateDataInterface(kColour,colour)) ||
           FAILED(hr=chain->SetPrivateDataInterface(kOwner,state.Get())))return hr;
        *out=chain.Detach();
        return S_OK;
    }
    static ComPtr<Presenter> Of(IDXGISwapChain* chain) noexcept {
        ComPtr<IUnknown> tag;
        ComPtr<Presenter> result;
        UINT n=sizeof(IUnknown*);
        if(SUCCEEDED(chain->GetPrivateData(kOwner,&n,tag.GetAddressOf())) && tag)
            result.Attach(static_cast<Presenter*>(tag.Detach()));
        return result;
    }
    HRESULT Submit(IDXGISwapChain* chain) noexcept {
        if(FAILED(failure_))return failure_;
        ComPtr<IDXGISwapChain3> current;
        if(FAILED(chain->QueryInterface(IID_PPV_ARGS(&current))))return failure_=E_NOINTERFACE;
        return failure_=Issue(current->GetCurrentBackBufferIndex());
    }
    UINT64 Frames() const noexcept {return serial_;}
    unsigned Waits() const noexcept {return waited_;}
#ifdef EDF6_TEST_NATIVE_PRESENT
    ID3D12Device* Device() const noexcept {return device_.Get();}
    ID3D12CommandQueue* Queue() const noexcept {return direct_.Get();}
#endif
};
} // namespace crew::present12
