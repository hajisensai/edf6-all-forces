// Real WARP draws of the select page. The test provides a bound colour target
// and oversize quads in place of the game's map tiles. No window or game.
#define NOMINMAX
#include "../src/worldmap.h"
#include "../src/mission_list_logic.h"

#include <d3d11.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
using Microsoft::WRL::ComPtr;
using crew::uigpu::Renderer;
using crew::worldmapui::Page;
namespace ml=worldmap::list;
using Pixel=worldmap::Pixel;
using Colour=std::uint32_t;

void Check(bool ok,const char* why) {
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",why);std::exit(1);}
}
struct Target {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    ComPtr<ID3D11Texture2D> colour,copy;
    ComPtr<ID3D11RenderTargetView> view;
    Renderer renderer;

    bool Open() {
        const D3D_FEATURE_LEVEL want=D3D_FEATURE_LEVEL_11_1;
        return SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                          &want,1,D3D11_SDK_VERSION,&device,nullptr,&dc));
    }
    void Setup(UINT w,UINT h) {
        dc->ClearState();
        view.Reset();colour.Reset();copy.Reset();
        D3D11_TEXTURE2D_DESC d{};
        d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;d.BindFlags=D3D11_BIND_RENDER_TARGET;
        Check(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&colour)) &&
              SUCCEEDED(device->CreateRenderTargetView(colour.Get(),nullptr,&view)),"colour target");
        d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Check(SUCCEEDED(device->CreateTexture2D(&d,nullptr,&copy)),"staging target");
        dc->OMSetRenderTargets(1,view.GetAddressOf(),nullptr);
    }
    template<typename CheckPixels> void Read(CheckPixels check) {
        dc->CopyResource(copy.Get(),colour.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        Check(SUCCEEDED(dc->Map(copy.Get(),0,D3D11_MAP_READ,0,&m)),"readback");
        const auto* data=static_cast<const unsigned char*>(m.pData);
        check([&](int x,int y) {return reinterpret_cast<const Colour*>(data+std::size_t(y)*m.RowPitch)[x];});
        dc->Unmap(copy.Get(),0);
    }
};

void Map(Target& t,int w,int h,int dx,int dy) {
    constexpr Colour base=0xFF000000u,tile=0xFF00FF00u,button=0xFFFFFFFFu;
    const Page page{{0,0,float(w),float(h)},float(w),float(h)};
    t.Setup(UINT(w),UINT(h));
    // The stock menu between the two passes deliberately paints the gutters.
    // The map must cover it again while the tile itself stays in the page.
    for(int pass=0;pass<2;++pass) {
        const float red[4]={1,0,0,1};
        t.dc->ClearRenderTargetView(t.view.Get(),red);
        Check(crew::worldmapui::BeginPage(t.renderer,t.dc.Get(),page.viewport,base)==Renderer::Begun::ok,"begin page");
        Check(std::fabs(t.renderer.Scale()*1920.f-(w-2*dx))<0.01f,"fitted text scale");
        t.renderer.Rect(-500,-500,2420,1580,tile);
        const auto b=ml::kLaunchButton;
        t.renderer.Rect(b.x0,b.y0,b.x1,b.y1,button);
        t.renderer.End();
        t.Read([&](const auto& px) {
            unsigned lit=0;
            for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
                const auto sample=px(x,y);
                const bool inside=x>=dx && x<w-dx && y>=dy && y<h-dy;
                if(!inside)Check(sample==base,"uncovered margin or leaked tile");
                else if(sample==button) {
                    const Pixel p=page.FromClient(x+0.5f,y+0.5f,float(w),float(h));
                    Check(ml::InBox(b,p.x,p.y),"visible launch pixel maps outside its button");
                    ++lit;
                } else Check(sample==tile,"hole in map");
            }
            const float scale=float(w-2*dx)/1920.f;
            const auto lo=[scale](float x) {return static_cast<int>(std::lround(x*scale));};
            Check(lit==unsigned((lo(b.x1)-lo(b.x0))*(lo(b.y1)-lo(b.y0))),"launch area size");
            std::printf("map %dx%d pass %d margins %d,%d launch pixels %u\n",w,h,pass+1,dx,dy,lit);
        });
    }
}
}  // namespace

int main() {
    Target t;
    if(!t.Open()){std::puts("SKIP: WARP feature level 11.1 not available");return 77;}
    Map(t,1920,1080,0,0);
    Map(t,3440,1440,440,0);
    Map(t,1280,1024,0,152);
    return 0;
}
