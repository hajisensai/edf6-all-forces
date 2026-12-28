// Independent producer, DX12 handoff, GPU readback and actual DXGI Present.
// Hidden tool window only. No EDF binary, injection or desktop capture.
#define EDF6_TEST_NATIVE_PRESENT
#include "dx12_present.h"
#include "swap_flip_hud.h"
#include <cstring>
#include <d3dcompiler.h>
#include <cstdio>
#include <initializer_list>
using Microsoft::WRL::ComPtr;
using namespace crew::present12;

namespace {
#define REQUIRE(cond) do { if(!(cond)) { std::printf("failed line %d: %s\n",__LINE__,#cond);return false; } } while(false)
#define OK(call) do { const HRESULT status_=(call); if(FAILED(status_)){std::printf("line %d %s hr=%08lX\n",__LINE__,#call,status_);return false;} } while(false)
constexpr UINT width=320,height=180;
// Rendering only a cleared colour would not detect the original bug:
// ClearRenderTargetView can succeed even when the OM rejected both views.
// Draw a clipped green panel through the stock D24S8 stencil and read it
// after the same 8x resolve used for presentation.
bool HudPixels(ID3D11Device* d,ID3D11DeviceContext* dc,ID3D11RenderTargetView* target,
               const D3D11_TEXTURE2D_DESC& image) {
    static constexpr char hlsl[]=R"(
float4 panel(uint i:SV_VertexID):SV_Position {
 return float4((i&1)?0.5:-0.5,(i&2)?-0.5:0.5,0.5,1);
}
float4 full(uint i:SV_VertexID):SV_Position {
 return float4((i&1)?1:-1,(i&2)?-1:1,0.5,1);
}
float4 green():SV_Target{return float4(0,1,0,1);}
)";
    static const auto compiler=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile=crew::dx12::Entry<decltype(&D3DCompile)>(compiler,"D3DCompile");
    REQUIRE(compile);
    ComPtr<ID3DBlob> codes[3];const char* entry[]={"panel","full","green"};
    for(UINT i=0;i<3;++i)
        OK(compile(hlsl,sizeof(hlsl)-1,"hud_pair",nullptr,nullptr,entry[i],i==2?"ps_5_0":"vs_5_0",0,0,&codes[i],nullptr));
    ComPtr<ID3D11VertexShader> panel,full;
    ComPtr<ID3D11PixelShader> green;
    OK(d->CreateVertexShader(codes[0]->GetBufferPointer(),codes[0]->GetBufferSize(),nullptr,&panel));
    OK(d->CreateVertexShader(codes[1]->GetBufferPointer(),codes[1]->GetBufferSize(),nullptr,&full));
    OK(d->CreatePixelShader(codes[2]->GetBufferPointer(),codes[2]->GetBufferSize(),nullptr,&green));
    D3D11_DEPTH_STENCIL_DESC st{};
    st.DepthFunc=D3D11_COMPARISON_ALWAYS;st.StencilEnable=TRUE;st.StencilReadMask=st.StencilWriteMask=0xff;
    st.FrontFace={D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_REPLACE,D3D11_COMPARISON_ALWAYS};
    st.BackFace=st.FrontFace;
    ComPtr<ID3D11DepthStencilState> mark,read;
    OK(d->CreateDepthStencilState(&st,&mark));
    st.FrontFace.StencilPassOp=D3D11_STENCIL_OP_KEEP;st.FrontFace.StencilFunc=D3D11_COMPARISON_EQUAL;
    st.BackFace=st.FrontFace;
    OK(d->CreateDepthStencilState(&st,&read));
    D3D11_BLEND_DESC b{};auto& m=b.RenderTarget[0];
    m.SrcBlend=m.SrcBlendAlpha=D3D11_BLEND_ONE;m.DestBlend=m.DestBlendAlpha=D3D11_BLEND_ZERO;
    m.BlendOp=m.BlendOpAlpha=D3D11_BLEND_OP_ADD;m.RenderTargetWriteMask=0;
    ComPtr<ID3D11BlendState> stencilOnly;OK(d->CreateBlendState(&b,&stencilOnly));
    const D3D11_VIEWPORT vp{0,0,float(image.Width),float(image.Height),0,1};
    const float blue[]={0,0,1,1};
    dc->ClearRenderTargetView(target,blue);
    dc->RSSetViewports(1,&vp);
    dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    dc->VSSetShader(panel.Get(),nullptr,0);dc->PSSetShader(green.Get(),nullptr,0);
    dc->OMSetDepthStencilState(mark.Get(),0x0D);dc->OMSetBlendState(stencilOnly.Get(),nullptr,UINT_MAX);
    dc->Draw(4,0);
    dc->VSSetShader(full.Get(),nullptr,0);dc->OMSetDepthStencilState(read.Get(),0x0D);
    dc->OMSetBlendState(nullptr,nullptr,UINT_MAX);dc->Draw(4,0);
    dc->ClearState();
    ComPtr<ID3D11Resource> game;target->GetResource(&game);
    auto desc=image;desc.SampleDesc={1,0};
    ComPtr<ID3D11Texture2D> resolve,staging;
    if(image.SampleDesc.Count>1) {
        OK(d->CreateTexture2D(&desc,nullptr,&resolve));
        dc->ResolveSubresource(resolve.Get(),0,game.Get(),0,image.Format);
    }
    desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    OK(d->CreateTexture2D(&desc,nullptr,&staging));
    dc->CopyResource(staging.Get(),resolve?resolve.Get():game.Get());
    D3D11_MAPPED_SUBRESOURCE map{};OK(dc->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));
    const auto pixel=[&](UINT x,UINT y) {
        return reinterpret_cast<const UINT*>(static_cast<const BYTE*>(map.pData)+y*map.RowPitch)[x];
    };
    const bool exact=pixel(image.Width/2,image.Height/2)==0xff00ff00u && pixel(0,0)==0xffff0000u &&
                     pixel(image.Width-1,image.Height-1)==0xffff0000u;
    dc->Unmap(staging.Get(),0);
    REQUIRE(exact);
    return true;
}
bool HudPair(ID3D11Device* d,ID3D11DeviceContext* dc,ID3D11RenderTargetView* rtv,
             const DXGI_SWAP_CHAIN_DESC& present,const D3D11_TEXTURE2D_DESC& image,bool draw=false) {
    auto game=present;
    REQUIRE(crew::flip::HudDescription(game,image)==(image.SampleDesc.Count>1));
    auto expected=present;expected.SampleDesc=image.SampleDesc;
    REQUIRE(!std::memcmp(&game,&expected,sizeof(game)) && present.SampleDesc.Count==1 && !present.SampleDesc.Quality);
    // Match the stock allocator at 0x703480, including its D24S8 format
    // and full sample pair. Test the actual output merger, not only metadata.
    D3D11_TEXTURE2D_DESC z{};
    z.Width=game.BufferDesc.Width;z.Height=game.BufferDesc.Height;
    z.ArraySize=z.MipLevels=1;z.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;
    z.BindFlags=D3D11_BIND_DEPTH_STENCIL;z.SampleDesc=game.SampleDesc;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11DepthStencilView> depth,boundDepth;
    ComPtr<ID3D11RenderTargetView> boundColour;
    OK(d->CreateTexture2D(&z,nullptr,&texture));
    OK(d->CreateDepthStencilView(texture.Get(),nullptr,&depth));
    dc->OMSetRenderTargets(0,nullptr,nullptr);
    dc->OMSetRenderTargets(1,&rtv,depth.Get());
    dc->OMGetRenderTargets(1,&boundColour,&boundDepth);
    REQUIRE(boundColour.Get()==rtv && boundDepth.Get()==depth.Get());
    dc->ClearDepthStencilView(depth.Get(),D3D11_CLEAR_DEPTH|D3D11_CLEAR_STENCIL,1.f,0);
    if(draw)REQUIRE(HudPixels(d,dc,rtv,image));
    dc->OMSetRenderTargets(0,nullptr,nullptr);
    return true;
}
bool HudWarp() {
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> dc;
    OK(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&dc));
    constexpr DXGI_SAMPLE_DESC patterns[]={{1,0},{2,0},{4,UINT_MAX},{8,UINT_MAX},{8,0},{1,0}};
    for(auto pattern:patterns) {
        DXGI_SWAP_CHAIN_DESC present{};
        present.BufferDesc.Width=pattern.Count==4?93:320;
        present.BufferDesc.Height=pattern.Count==4?171:180;
        present.BufferDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        present.SampleDesc={1,0};present.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
        present.Windowed=TRUE;present.BufferCount=2;present.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        D3D11_TEXTURE2D_DESC image{};
        image.Width=present.BufferDesc.Width;image.Height=present.BufferDesc.Height;
        image.Format=present.BufferDesc.Format;image.SampleDesc=pattern;image.ArraySize=image.MipLevels=1;
        image.BindFlags=D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> colour;
        ComPtr<ID3D11RenderTargetView> target;
        OK(d->CreateTexture2D(&image,nullptr,&colour));OK(d->CreateRenderTargetView(colour.Get(),nullptr,&target));
        REQUIRE(HudPair(d.Get(),dc.Get(),target.Get(),present,image,true));
        auto wrong=present;wrong.SwapEffect=DXGI_SWAP_EFFECT_DISCARD;
        REQUIRE(!crew::flip::HudDescription(wrong,image) && wrong.SampleDesc.Count==1);
        for(unsigned i=0;i<6;++i) {
            auto altered=image;auto desc=present;
            if(i==0)++altered.Width;
            if(i==1)++altered.Height;
            if(i==2)altered.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
            if(i==3)altered.BindFlags=0;
            if(i==4)altered.ArraySize=2;
            if(i==5)altered.MipLevels=2;
            REQUIRE(!crew::flip::HudDescription(desc,altered) && !std::memcmp(&desc,&present,sizeof(desc)));
        }
        std::printf("HUD WARP %ux%u samples=%u/%u colour+depth bound, stencil pixels exact\n",
                    image.Width,image.Height,pattern.Count,pattern.Quality);
    }
    return true;
}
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
    DXGI_SWAP_CHAIN_DESC actual{};OK(swap->GetDesc(&actual));
    REQUIRE(HudPair(dev.Get(),ctx.Get(),rtv.Get(),actual,t));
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
int main(int argc,char** argv) {
    if(argc==2 && !std::strcmp(argv[1],"--hud-warp"))return HudWarp()?0:1;
    if(argc!=1)return 2;
    HWND window=CreateWindowExW(WS_EX_TOOLWINDOW,L"STATIC",L"Native frame verification",WS_POPUP,0,0,width,height,
                                nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!window)return 1;
    const bool ok=Trial(window,1) && Trial(window,8) && Trial(window,1);
    DestroyWindow(window);
    return ok ? 0 : 1;
}
