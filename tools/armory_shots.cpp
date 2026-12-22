// 整备画面离线截图：真的绘制链（nav::Build → armory_draw.cpp → uigpu::Renderer / uitext::Labels / 原版界面贴图），跑在
// D3D11 WARP 上，游戏侧全是假数据，不开游戏。每页一张 BMP。3D 预览是洞：这里在洞里垫一块渐变和人形剪影代替。
//   armory_shots <uiskin.bin 所在目录> <输出目录> [宽 高 [页名...]]     环境变量 EDF6_SHOT_LANG：zh-CN（默认）/ zh-TW / en / ja
// 环境变量 EDF6_SHOT_FONTS：放着游戏字体（Root.cpk 的 UI/*.TTF 解出来）的目录，不设就用系统替代字体。
// 例：armory_shots "D:/.../Mods-AllForces/Plugins" tmp/ui-1222/after 1920 1080
#include "../src/armory_draw.h"
#include "../src/config.h"
#include "../src/ui_chrome.h"
#include "../tests/armory_fixture.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>

using Microsoft::WRL::ComPtr;
namespace {
wchar_t iniPath[MAX_PATH]{};
}
namespace crew {
// 运行时那几样的替身（ui_skin.cpp / ui_chrome.cpp 只用到这些）。
unsigned char* image=nullptr;
void Log(const char* f,...) noexcept { va_list a;va_start(a,f);std::vprintf(f,a);va_end(a);std::printf("\n"); }
const wchar_t* ConfigPath() noexcept { return iniPath; }

}

namespace {
using namespace armoryfix;
[[noreturn]] void Die(const char* what) { std::printf("FAIL %s\n",what);std::exit(1); }
Page page;   // 大：静态

struct Target {
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> tex,read;ComPtr<ID3D11RenderTargetView> rtv;
    int w=0,h=0;
    void Make(int W,int H) {
        w=W;h=H;
        const D3D_FEATURE_LEVEL want=D3D_FEATURE_LEVEL_11_1;
        if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,&want,1,D3D11_SDK_VERSION,&device,nullptr,&context)))Die("WARP");
        D3D11_TEXTURE2D_DESC d{};d.Width=static_cast<UINT>(w);d.Height=static_cast<UINT>(h);d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;d.SampleDesc.Count=1;d.BindFlags=D3D11_BIND_RENDER_TARGET;
        if(FAILED(device->CreateTexture2D(&d,nullptr,&tex)) || FAILED(device->CreateRenderTargetView(tex.Get(),nullptr,&rtv)))Die("target");
        d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(device->CreateTexture2D(&d,nullptr,&read)))Die("staging");
    }
    void Save(const std::wstring& path) {
        context->CopyResource(read.Get(),tex.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if(FAILED(context->Map(read.Get(),0,D3D11_MAP_READ,0,&m)))Die("map");
        BITMAPFILEHEADER f{};BITMAPINFOHEADER b{};
        b.biSize=sizeof(b);b.biWidth=w;b.biHeight=-h;b.biPlanes=1;b.biBitCount=32;
        f.bfType=0x4D42;f.bfOffBits=sizeof(f)+sizeof(b);f.bfSize=f.bfOffBits+static_cast<DWORD>(w*h*4);
        FILE* out=nullptr;
        if(_wfopen_s(&out,path.c_str(),L"wb") || !out)Die("output file");
        std::fwrite(&f,sizeof(f),1,out);std::fwrite(&b,sizeof(b),1,out);
        for(int y=0;y<h;++y)std::fwrite(static_cast<const char*>(m.pData)+static_cast<std::size_t>(y)*m.RowPitch,4,static_cast<std::size_t>(w),out);
        std::fclose(out);
        context->Unmap(read.Get(),0);
    }
};
// 洞后面的「3D」：地面渐变、一个剪影。
void Stage(crew::uigpu::Painter& p,const ar::skin::Rect& r,bool machine) {
    p.Gradient(r.x0,r.y0,r.x1,r.y1,0xFF24343Eu,0xFF5C6E74u,true);
    p.Gradient(r.x0,r.y1-r.H()*0.22f,r.x1,r.y1,0xFF6E7C7Eu,0xFF39474Eu,true);
    const float cx=(r.x0+r.x1)/2,h=r.H()*0.78f,y1=r.y1-r.H()*0.08f,y0=y1-h;
    const std::uint32_t body=0xFFB9B49Eu,dark=0xFF4A4E4Cu;
    if(machine){
        const float w=r.W()*0.34f;
        p.Rect(cx-w,y1-h*0.52f,cx+w,y1-h*0.2f,body);p.Rect(cx-w*0.4f,y1-h*0.72f,cx+w*0.4f,y1-h*0.5f,body);
        p.Rect(cx-w*0.9f,y1-h*0.2f,cx-w*0.5f,y1,dark);p.Rect(cx+w*0.5f,y1-h*0.2f,cx+w*0.9f,y1,dark);
        return;
    }
    const float u=h/8;
    p.Rect(cx-u*0.5f,y0,cx+u*0.5f,y0+u,dark);p.Rect(cx-u*1.1f,y0+u*1.1f,cx+u*1.1f,y0+u*4,body);
    p.Rect(cx-u*1.7f,y0+u*1.3f,cx-u*1.2f,y0+u*4.2f,dark);p.Rect(cx+u*1.2f,y0+u*1.3f,cx+u*1.7f,y0+u*4.2f,dark);
    p.Rect(cx-u*0.9f,y0+u*4,cx-u*0.1f,y1,body);p.Rect(cx+u*0.1f,y0+u*4,cx+u*0.9f,y1,body);
}
}  // namespace

int wmain(int argc,wchar_t** argv) {
    if(argc<3){std::printf("armory_shots <plugins dir> <out dir> [w h [pages...]]\n");return 2;}
    _snwprintf_s(iniPath,_TRUNCATE,L"%ls\\EDF6VehicleCrew.ini",argv[1]);
    const std::wstring out=argv[2];
    const int w=argc>4 ? _wtoi(argv[3]) : 1920,h=argc>4 ? _wtoi(argv[4]) : 1080;
    wchar_t lang[16]{};
    GetEnvironmentVariableW(L"EDF6_SHOT_LANG",lang,16);
    i18n::Use(!_wcsicmp(lang,L"en") ? 1 : !_wcsicmp(lang,L"zh-TW") ? 2 : !_wcsicmp(lang,L"ja") ? 3 : i18n::kSource);
    wchar_t fonts[MAX_PATH]{};
    if(GetEnvironmentVariableW(L"EDF6_SHOT_FONTS",fonts,MAX_PATH)>0)
        for(const wchar_t* f:{L"ARUDJINGXIHEIG30_BD.TTF",L"TT_NEWCEZANNE-DB.TTF"})
            std::printf("font %ls %d\n",f,AddFontResourceExW((std::wstring(fonts)+L"/"+f).c_str(),FR_PRIVATE,nullptr));
    Target t;t.Make(w,h);
    page.Setup();
    crew::uigpu::Renderer r;r.SetFit(true);crew::uitext::Labels labels;
    const crew::uigpu::Viewport vp{0,0,static_cast<float>(w),static_cast<float>(h)};
    struct Shot { const wchar_t* name;void (*set)();bool machine; };
    static const Shot shots[]={
        {L"weapons",[]{page.Go(nav::kWeapons);page.Tap(ar::kDown,2);},false},
        {L"popup",[]{page.Room(false);page.Go(nav::kWeapons);page.Tap(ar::kPresetMenu);},false},
        {L"system",[]{page.Go(nav::kWeapons);page.Tap(ar::kCancel);},false},
        {L"weapons-search",[]{page.Go(nav::kWeapons);page.Tap(ar::kSearch);page.Type(L"雷");},false},
        {L"look",[]{page.Go(nav::kLook);page.Tap(ar::kDown,1);},false},
        {L"squads",[]{page.Go(nav::kSquads);},false},
        {L"vehicles-jet",[]{page.Go(nav::kVehicles);page.Unit(L"STRIKE");},true},
        {L"vehicles-crawler",[]{page.Go(nav::kVehicles);page.Unit(L"OWN_CRAWLER");},true},
        {L"vehicles-parts",[]{page.Go(nav::kVehicles);page.Unit(L"OWN_CRAWLER");page.Tap(ar::kConfirm);page.Tap(ar::kDown,2);page.Tap(ar::kConfirm);},true},
        {L"vehicles-pylon",[]{page.Go(nav::kVehicles);page.Unit(L"STRIKE");page.Tap(ar::kConfirm);page.Tap(ar::kDown,2);page.Tap(ar::kConfirm);},true},
        {L"vehicles-crew",[]{page.Go(nav::kVehicles);page.Unit(L"TANK_CREWED");for(int i=0;i<40 && !rm::IsCrewUnit(*page.vehicle.UnitOfRow(page.hardView.At().row));++i)page.Tap(ar::kDown);page.Tap(ar::kConfirm);page.Tap(ar::kConfirm);},true},
        {L"squads-edit",[]{page.Go(nav::kSquads);page.Tap(ar::kDown,2);for(int i=0;i<6;++i)page.Click(sp::squadview::geo::kAdd);page.Tap(ar::kConfirm);page.Tap(ar::kDown);},false},
        {L"weapons-empty",[]{page.Go(nav::kWeapons);page.Tap(ar::kSearch);page.Type(L"zzzz");},false},
        {L"room-offline",[]{page.Room(false);page.Go(nav::kRoom);},false},
        {L"room",[]{page.Room(true);page.Go(nav::kRoom);},false},
    };
    unsigned frame=0;
    for(const Shot& s:shots) {
        bool want=argc<=5;
        for(int i=5;i<argc;++i)want=want || !_wcsicmp(argv[i],s.name);
        if(!want)continue;
        s.set();
        nav::Build(page.h,page.hub,page.ps,page.w,page.hw,&page.status,&page.view);
        const float clear[4]{0.06f,0.09f,0.11f,1};
        ID3D11RenderTargetView* const rt=t.rtv.Get();
        t.context->ClearRenderTargetView(rt,clear);
        t.context->OMSetRenderTargets(1,&rt,nullptr);
        if(r.Begin(t.context.Get(),vp)!=crew::uigpu::Renderer::Begun::ok)Die(r.Why());
        const ar::Layer& base=page.view.layer[0];
        if(base.hole.W()>0)Stage(r,base.hole,s.machine);
        ar::Paint(r,labels,page.view,hudtext::InUse(),++frame);
        r.End();
        t.Save(out+L"/"+s.name+L".bmp");
        std::printf("%ls quads %d (dropped %d) texts %d (dropped %d)\n",s.name,base.quads.n,base.quads.dropped,base.nt,base.droppedTexts);
        if(base.quads.dropped || base.droppedTexts || page.view.layer[1].droppedTexts)return 1;
    }
    return 0;
}
