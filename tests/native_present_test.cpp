// Independent producer, DX12 handoff, GPU readback and actual DXGI Present.
// Hidden tool window only. No EDF binary, injection or desktop capture.
#define EDF6_TEST_NATIVE_PRESENT
#include "dx12_present.h"
#include <cstdio>
#include <initializer_list>
using Microsoft::WRL::ComPtr;
using namespace crew::present12;

namespace {
#define REQUIRE(cond) do { if(!(cond)) { std::printf("failed line %d: %s\n",__LINE__,#cond);return false; } } while(false)
#define OK(call) do { const HRESULT status_=(call); if(FAILED(status_)){std::printf("line %d %s hr=%08lX\n",__LINE__,#call,status_);return false;} } while(false)
constexpr UINT width=320,height=180;
bool Pixels(Presenter& view,IDXGISwapChain3* chain,unsigned expected) {
    ComPtr<ID3D12Resource> back,read;
    OK(chain->GetBuffer(chain->GetCurrentBackBufferIndex(),IID_PPV_ARGS(&back)));
    const auto info=back->GetDesc();
    auto* dev=view.Device();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT64 bytes=0;
    dev->GetCopyableFootprints(&info,0,1,0,&footprint,nullptr,nullptr,&bytes);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type=D3D12_HEAP_TYPE_READBACK;heap.CreationNodeMask=heap.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC d{};
    d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=bytes;d.Height=1;d.DepthOrArraySize=d.MipLevels=1;
    d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    OK(dev->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&read)));
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> list;
    OK(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&alloc)));
    OK(dev->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,alloc.Get(),nullptr,IID_PPV_ARGS(&list)));
    auto begin=Transition(back.Get(),D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_COPY_SOURCE);
    auto end=Transition(back.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_PRESENT);
    D3D12_TEXTURE_COPY_LOCATION a{},b{};
    a.pResource=back.Get();a.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    b.pResource=read.Get();b.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;b.PlacedFootprint=footprint;
    list->ResourceBarrier(1,&begin);
    list->CopyTextureRegion(&b,0,0,0,&a,nullptr);
    list->ResourceBarrier(1,&end);
    OK(list->Close());
    ID3D12CommandList* work[]{list.Get()};
    ComPtr<ID3D12Fence> fence;
    OK(dev->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)));
    view.Queue()->ExecuteCommandLists(1,work);
    OK(view.Queue()->Signal(fence.Get(),1));
    OK(fence->SetEventOnCompletion(1,nullptr));
    REQUIRE(fence->GetCompletedValue()==1);
    void* data=nullptr;
    OK(read->Map(0,nullptr,&data));
    unsigned wrong=0;
    for(UINT y=0;y<height;++y) {
        const auto* row=reinterpret_cast<const unsigned*>(static_cast<const unsigned char*>(data)+footprint.Offset+y*footprint.Footprint.RowPitch);
        for(UINT x=0;x<width;++x)if(row[x]!=expected)++wrong;
    }
    read->Unmap(0,nullptr);
    REQUIRE(wrong==0);
    return true;
}
bool Trial(HWND window,UINT samples) {
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    OK(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&dev,nullptr,&ctx));
    ComPtr<IDXGIDevice> dx;
    ComPtr<IDXGIAdapter> ad;
    ComPtr<IDXGIFactory> factory;
    OK(dev.As(&dx));OK(dx->GetAdapter(&ad));OK(ad->GetParent(IID_PPV_ARGS(&factory)));
    DXGI_SWAP_CHAIN_DESC d{};
    d.BufferDesc.Width=width;d.BufferDesc.Height=height;d.BufferDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count=1;d.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;d.BufferCount=kSlots;
    d.OutputWindow=window;d.Windowed=TRUE;d.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
    D3D11_TEXTURE2D_DESC t{};
    t.Width=width;t.Height=height;t.MipLevels=t.ArraySize=1;t.SampleDesc.Count=samples;
    t.Format=d.BufferDesc.Format;t.BindFlags=D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> target;
    ComPtr<ID3D11RenderTargetView> rtv;
    OK(dev->CreateTexture2D(&t,nullptr,&target));
    OK(dev->CreateRenderTargetView(target.Get(),nullptr,&rtv));
    ComPtr<IDXGISwapChain> swap;
    auto bad=d;bad.SampleDesc.Count=8;
    REQUIRE(FAILED(Presenter::Create(factory.Get(),target.Get(),bad,&swap)));
    OK(Presenter::Create(factory.Get(),target.Get(),d,&swap));
    auto view=Presenter::Of(swap.Get());
    REQUIRE(view);
    ComPtr<IDXGISwapChain3> chain;
    OK(swap.As(&chain));
    for(unsigned i=0;i<64;++i) {
        const float colour[]={float(i&1),float((i>>1)&1),float((i>>2)&1),1.f};
        ctx->ClearRenderTargetView(rtv.Get(),colour);
        OK(view->Submit(swap.Get()));
        if(i<8 || i>=56)REQUIRE(Pixels(*view.Get(),chain.Get(),0xff000000u|((i&1)?0xff:0)|((i&2)?0xff00:0)|((i&4)?0xff0000:0)));
        OK(swap->Present(0,0));
    }
    REQUIRE(view->Frames()==64);
    std::printf("DX12 present samples=%u frames=%llu ring_waits=%u pixels=%u all exact\n",samples,view->Frames(),view->Waits(),width*height*16);
    return true;
}
}
int main() {
    HWND window=CreateWindowExW(WS_EX_TOOLWINDOW,L"STATIC",L"Native frame verification",WS_POPUP,0,0,width,height,
                                nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!window)return 1;
    const bool ok=Trial(window,1) && Trial(window,8) && Trial(window,1);
    DestroyWindow(window);
    return ok ? 0 : 1;
}
