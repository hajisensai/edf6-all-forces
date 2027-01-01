// 整备画面离线截图：真的绘制链（nav::Build → armory_draw.cpp → uigpu::Renderer / uitext::Labels / 原版界面贴图），跑在
// D3D11 WARP 上，游戏侧全是假数据，不开游戏。每页一张 BMP。3D 预览是洞：这里在洞里垫一块渐变和人形剪影代替。
//   armory_shots <uiskin.bin 所在目录> <输出目录> [宽 高 [页名...]]     环境变量 EDF6_SHOT_LANG：zh-CN（默认）/ zh-TW / en / ja
// 环境变量 EDF6_SHOT_FONTS：放着游戏字体（Root.cpk 的 UI/*.TTF 解出来）的目录，不设就用系统替代字体。
// 例：armory_shots "D:/.../Mods-AllForces/Plugins" tmp/ui-1222/after 1920 1080
#include "../src/armory_draw.h"
#include "../src/worldmap_strategy_logic.h"
#include "../src/worldmap_tiles.h"
#include "../src/config.h"
#include "../src/feedback_box.h"
#include "../src/ui_chrome.h"
#include "../tests/armory_scenes.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
using namespace armoryscene;
[[noreturn]] void Die(const char* what) { std::printf("FAIL %s\n",what);std::exit(1); }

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
    unsigned frame=0;
    wchar_t palette[8]{};
    GetEnvironmentVariableW(L"EDF6_SHOT_SET",palette,8);
    const int set=crew::uiskin::SetOf(_wtoi(palette));
    crew::uiskin::Current()=page.view.theme={set,set};
    for(const Scene& s:Scenes()) {
        bool want=argc<=5;
        for(int i=5;i<argc;++i)want=want || ck::Utf8(argv[i])==s.name;
        if(!want)continue;
        s.set();
        Idle();
        if(!sceneBad.empty())Die(sceneBad.c_str());
        nav::Build(page.h,page.hub,page.ps,page.w,page.hw,&page.status,&page.view);
        const float clear[4]{0.06f,0.09f,0.11f,1};
        ID3D11RenderTargetView* const rt=t.rtv.Get();
        t.context->ClearRenderTargetView(rt,clear);
        t.context->OMSetRenderTargets(1,&rt,nullptr);
        if(r.Begin(t.context.Get(),vp)!=crew::uigpu::Renderer::Begun::ok)Die(r.Why());
        const ar::Layer& base=page.view.layer[0];
        if(base.hole.W()>0)Stage(r,base.hole,!std::strncmp(s.name,"vehicles",8));
        ar::Paint(r,labels,page.view,hudtext::InUse(),++frame);
        r.End();
        t.Save(out+L"/"+std::wstring(s.name,s.name+std::strlen(s.name))+L".bmp");
        std::printf("%s quads %d (dropped %d) texts %d (dropped %d)\n",s.name,base.quads.n,base.quads.dropped,base.nt,base.droppedTexts);
        if(base.quads.dropped || base.droppedTexts || page.view.layer[1].droppedTexts)return 1;
    }
    for(int rescue=0;rescue<2;++rescue){
        const char* name=rescue?"worldmap-sos":"worldmap-strategy";
        bool want=false;
        for(int i=5;i<argc;++i)want=want || ck::Utf8(argv[i])==name;
        if(!want)continue;
        using namespace crew::campaign;
        crew::strategy::Panel d;
        auto& state=d.snap.state;
        SettleMission(state,{M01,true});Upgrade(state,Intel);Upgrade(state,Med);
        Deploy(state,0);Deploy(state,1);Deploy(state,5);Buff(state,Intel);Buff(state,Med);
        if(rescue){
            MissionReport report{M02,false};
            report.losses[0]={true,false,0,0};SettleMission(state,report);
        }
        d.mission=state.selected=Byte(rescue?Rescue:M02);d.focus.id=d.mission;
        const worldmap::Screen screen{1920,1080,float(w)};
        const auto v=worldmap::FramePlace(worldmap::Project(35.53f,139.46f),screen,1.6f,{932,514});
        crew::strategy::Locate(d,v,screen);
        crew::strategy::Build(d,page.view,12);
        if(page.view.layer[0].quads.dropped || page.view.layer[0].droppedTexts)Die("strategy overflow");
        ID3D11RenderTargetView* const rt=t.rtv.Get();
        t.context->OMSetRenderTargets(1,&rt,nullptr);
        if(r.Begin(t.context.Get(),vp)!=crew::uigpu::Renderer::Begun::ok)Die(r.Why());
        CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        worldmap::TileStore tiles;
        if(!tiles.Open((std::wstring(argv[1])+L"/EDF6VehicleCrew.worldmap.bin").c_str(),worldmap::kTile,worldmap::kTileLevels,worldmap::kTilesFormat))Die(tiles.Why());
        const int level=worldmap::LevelFor(v,screen);
        int xy[128];
        const int n=worldmap::CentreFirst(v,screen,worldmap::Visible(v,screen,level),xy,64);
        ComPtr<ID3D11ShaderResourceView> textures[64];
        for(int i=0;i<n;++i){
            int x=xy[2*i],y=xy[2*i+1];
            std::vector<std::uint8_t> raw;
            worldmap::TilePixels pixels;
            if(!tiles.Read(worldmap::TileIndex(level,x,y),raw) || !worldmap::DecodeJpeg(raw.data(),raw.size(),pixels))Die("tile");
            auto box=worldmap::TileRect(level,x,y);
            auto a=worldmap::ToScreenUnwrapped(v,screen,box.u0,box.v0),z=worldmap::ToScreenUnwrapped(v,screen,box.u1,box.v1);
            textures[i].Attach(crew::uigpu::MakeImage(r.Device(),pixels.bgra.data(),pixels.w,pixels.h,r.Srgb()));
            r.Image(textures[i].Get(),a.x,a.y,z.x,z.y,0,0,1,1);
        }
        ar::Paint(r,labels,page.view,hudtext::InUse(),++frame);r.End();
        t.Save(out+L"/"+(rescue?L"worldmap-sos.bmp":L"worldmap-strategy.bmp"));
        CoUninitialize();
    }
    // 游戏内反馈的框（src/feedback_box.h）：刚打开、写了一半、没发出去、发出去了。
    const char* const boxes[]={"feedback-new","feedback-typed","feedback-failed","feedback-sent"};
    for(int k=0;k<4;++k) {
        bool want=argc<=5;
        for(int i=5;i<argc;++i)want=want || ck::Utf8(argv[i])==boxes[k];
        if(!want)continue;
        namespace fb=crew::feedback;
        fb::box::Box b;fb::Ready ready;
        ready.packing=k==0;ready.ok=ready.shot=k!=0;ready.shotSize=3417000;ready.zipSize=912000;ready.machine="0123456789abcdef";
        for(const char* n:{"Mods/Plugins/EDF6VehicleCrew.log","Mods/Plugins/EDF6AutoTurret.log","Mods/Plugins/EDF6Coop.log","game/ModLoader.log","Mods/Plugins/EDF6VehicleCrew.ini","Plugins/EDF6VehicleCrew.outfit41.ini","game/ModLoader.ini","Mods/.edf6_install.json","versions.txt"})if(k)ready.items.push_back({n,123456});
        b.Files(static_cast<int>(ready.items.size()));b.draft.packing=k==0;b.draft.packed=k!=0;
        if(k==2){b.focus.id=fb::box::kList;b.listFirst=2;}
        b.hasShot=true;
        if(k) {
            b.kind=1;
            b.editor.Insert(L"坦克开到桥上卡住了，倒车也出不来。\nThe tank got stuck on the bridge and could not reverse out of it no matter what I tried.\n二回目の出撃でも同じ場所で止まりました。");
        }
        if(k==2){b.draft.phase=fb::Phase::failed;b.draft.last=fb::Reply(429,"");}
        if(k==3){b.draft.phase=fb::Phase::sent;b.draft.last=fb::Reply(201,"{\"id\":4711}");}
        page.view.Clear();page.view.open=true;
        fb::box::Draw(b,ready,fb::box::About{L"任务中 \x00B7 任务编号 13 \x00B7 联机",L"1.2.3 (abcdef0)",L"Windows 10.0.26200",40,true},&page.view.layer[0]);
        const float clear[4]{0.06f,0.09f,0.11f,1};
        ID3D11RenderTargetView* const rt=t.rtv.Get();
        t.context->ClearRenderTargetView(rt,clear);
        t.context->OMSetRenderTargets(1,&rt,nullptr);
        if(r.Begin(t.context.Get(),vp)!=crew::uigpu::Renderer::Begun::ok)Die(r.Why());
        ar::Paint(r,labels,page.view,hudtext::InUse(),++frame);
        r.End();
        t.Save(out+L"/"+std::wstring(boxes[k],boxes[k]+std::strlen(boxes[k]))+L".bmp");
        std::printf("%s dropped %d %d\n",boxes[k],page.view.layer[0].quads.dropped,page.view.layer[0].droppedTexts);
        if(page.view.layer[0].quads.dropped || page.view.layer[0].droppedTexts)return 1;
    }
    return 0;
}
