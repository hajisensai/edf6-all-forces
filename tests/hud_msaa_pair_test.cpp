#include "../src/swap_flip.cpp"
namespace crew {
unsigned char* image=nullptr;
void Log(const char*,...) noexcept {}
bool MeasurementSurfaceActive() noexcept {return false;}
}
#include <cstring>
#include <d3dcompiler.h>
#include <cstdio>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;

namespace {
unsigned checks=0;
#define REQUIRE(cond) do { ++checks; if(!(cond)) { std::printf("failed line %d: %s\n",__LINE__,#cond);return false; } } while(false)
#define OK(call) do { ++checks; const HRESULT status_=(call); if(FAILED(status_)){std::printf("line %d %s hr=%08lX\n",__LINE__,#call,status_);return false;} } while(false)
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
    ComPtr<ID3DBlob> codes[3];const char* entry[]={"panel","full","green"};
    for(UINT i=0;i<3;++i)
        OK(D3DCompile(hlsl,sizeof(hlsl)-1,"hud_pair",nullptr,nullptr,entry[i],i==2?"ps_5_0":"vs_5_0",0,0,&codes[i],nullptr));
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
             const DXGI_SWAP_CHAIN_DESC& present,const D3D11_TEXTURE2D_DESC& image) {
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
    REQUIRE(HudPixels(d,dc,rtv,image));
    dc->OMSetRenderTargets(0,nullptr,nullptr);
    return true;
}
// Run the production Present hook against a hidden WARP flip chain. The camera
// restores a green inset on blue. Both downstream readers must see it in buffer 0.
bool PaintInset(IDXGISwapChain* chain) {
    ComPtr<ID3D11Texture2D> colour;
    OK(crew::CaptureBackBuffer(chain,&colour));
    D3D11_TEXTURE2D_DESC image{};colour->GetDesc(&image);
    REQUIRE(image.SampleDesc.Count==4);
    ComPtr<ID3D11Device> d;colour->GetDevice(&d);
    ComPtr<ID3D11DeviceContext> dc;d->GetImmediateContext(&dc);
    ComPtr<ID3D11RenderTargetView> target;
    OK(d->CreateRenderTargetView(colour.Get(),nullptr,&target));
    DXGI_SWAP_CHAIN_DESC present{};OK(chain->GetDesc(&present));
    return HudPair(d.Get(),dc.Get(),target.Get(),present,image);
}
bool InsetVisible(IDXGISwapChain* chain) {
    ComPtr<ID3D11Texture2D> back,staging;
    OK(chain->GetBuffer(0,IID_PPV_ARGS(&back)));
    D3D11_TEXTURE2D_DESC desc{};back->GetDesc(&desc);
    REQUIRE(desc.SampleDesc.Count==1);
    ComPtr<ID3D11Device> d;back->GetDevice(&d);
    ComPtr<ID3D11DeviceContext> dc;d->GetImmediateContext(&dc);
    desc.BindFlags=desc.MiscFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    OK(d->CreateTexture2D(&desc,nullptr,&staging));
    dc->CopyResource(staging.Get(),back.Get());
    D3D11_MAPPED_SUBRESOURCE map{};OK(dc->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));
    const auto* middle=static_cast<const BYTE*>(map.pData)+map.RowPitch*(desc.Height/2);
    const bool painted=reinterpret_cast<const UINT*>(middle)[desc.Width/2]==0xff00ff00u &&
                       *static_cast<const UINT*>(map.pData)==0xffff0000u;
    dc->Unmap(staging.Get(),0);
    REQUIRE(painted);
    return true;
}
bool noDesktop=false;
bool PresentOrder(ID3D11Device* d) {
    ComPtr<IDXGIDevice> dxgi;OK(d->QueryInterface(IID_PPV_ARGS(&dxgi)));
    ComPtr<IDXGIAdapter> adapter;OK(dxgi->GetAdapter(&adapter));
    ComPtr<IDXGIFactory> factory;OK(adapter->GetParent(IID_PPV_ARGS(&factory)));
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferDesc.Width=desc.BufferDesc.Height=64;desc.BufferDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc={4,0};desc.Windowed=TRUE;desc.BufferCount=1;desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow=CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,64,64,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    REQUIRE(desc.OutputWindow);
    ComPtr<IDXGISwapChain> chain;
    crew::colourHook=crew::hudHooks=true;
    const HRESULT made=crew::CreateSwapChainHook(factory.Get(),d,&desc,&chain);
    if(made==DXGI_ERROR_NOT_CURRENTLY_AVAILABLE) {   // a service session (the build machine's ssh) has no desktop to present on
        noDesktop=true;
        DestroyWindow(desc.OutputWindow);
        return true;
    }
    OK(made);
    static bool restored=false,probed=false,recorded=false;
    crew::beforePresent=[](void* c) noexcept {restored=PaintInset(static_cast<IDXGISwapChain*>(c));};
    crew::probePresent=[](void* c) noexcept {probed=InsetVisible(static_cast<IDXGISwapChain*>(c));};
    crew::callsPresent=[](void* c) noexcept {recorded=InsetVisible(static_cast<IDXGISwapChain*>(c));};
    OK(crew::PresentHook(chain.Get(),0,DXGI_PRESENT_TEST));
    chain.Reset();
    DestroyWindow(desc.OutputWindow);
    REQUIRE(restored && probed && recorded);
    return true;
}
bool HudWarp() {
    ComPtr<ID3D11Device> d;ComPtr<ID3D11DeviceContext> dc;
    OK(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&d,nullptr,&dc));
    REQUIRE(PresentOrder(d.Get()));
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
        REQUIRE(HudPair(d.Get(),dc.Get(),target.Get(),present,image));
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
}
int main(int argc,char** argv) {
    if(argc!=2 || std::strcmp(argv[1],"--hud-warp"))return 2;
    if(!HudWarp())return 1;
    std::printf("hud_msaa_pair: %u checks\n",checks);
    if(noDesktop)std::printf("SKIP the present order: no desktop in this session\n");
    return noDesktop ? 77 : 0;
}
