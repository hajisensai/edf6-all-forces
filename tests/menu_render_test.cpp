// Real WARP draws of the select page and its labels. The test provides a
// bound colour target and oversize quads in place of map tiles. No game or
// window. With --fonts, also test the menu fonts and armory paragraphs.
#define NOMINMAX
#include "../src/worldmap.h"
#include "../src/mission_list_logic.h"
#include "../src/armory_draw.h"
#include "../src/ui_skin.h"
#include "../src/ui_chrome.h"

#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <fcntl.h>
#include <io.h>
#include <memory>
#include <string>
#include <vector>

// The fixture has no skin images or chrome. Never attempt a file lookup or
// a game callback. Text and the D3D11 pipeline use the production code.
namespace crew::uiskin {
bool ImageOf(int,Image*) noexcept {std::abort();}
}
namespace crew::uichrome {
void DrawTopBar(const Canvas&,const wchar_t*,const wchar_t*,const wchar_t*,TopKind) noexcept {std::abort();}
void DrawBottomBar(const Canvas&,const Key*,int) noexcept {std::abort();}
}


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

// Font checks use the same private, in-memory faces as the game. Only the
// three font blobs on stdin are consumed, never installed or exported.
using Lang=hudtext::Lang;
constexpr int em=40;
struct Faces {
    HANDLE handles[3]{};
    void Load() {
        Check(_setmode(_fileno(stdin),_O_BINARY)!=-1,"binary font input");
        for(auto& handle:handles) {
            DWORD size=0,count=0;
            Check(std::fread(&size,sizeof(size),1,stdin)==1 && size>0 && size<=64u*1024*1024,"font length");
            std::vector<unsigned char> bytes(size);
            Check(std::fread(bytes.data(),1,size,stdin)==size,"font data");
            handle=AddFontMemResourceEx(bytes.data(),size,nullptr,&count);
            Check(handle && count,"private font");
        }
    }
    ~Faces() {for(auto h:handles)if(h)RemoveFontMemResourceEx(h);}
};
const wchar_t* ExpectedFace(Lang lang) {
    switch(lang) {
        case Lang::zhCN:return L"AR UDJingXiHeiG30 BD";
        case Lang::zhTW:return L"AR UDJingXiHeiB5 BD";
        default:return L"FTT-NewCezanne DB";
    }
}

// Independent oracle. Query glyph IDs in the specified face, then use
// ETO_GLYPH_INDEX so Windows cannot silently fill holes from another face.
struct Reference {
    int w=0,h=0;
    std::vector<unsigned char> coverage;
    bool complete=false;

    Reference(Lang lang,const wchar_t* text) {
        const auto dc=CreateCompatibleDC(nullptr);
        const auto font=CreateFontW(-em,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_TT_PRECIS,
                                    CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH|FF_DONTCARE,ExpectedFace(lang));
        Check(dc && font,"reference GDI objects");
        const auto previous=SelectObject(dc,font);
        const int n=static_cast<int>(std::wcslen(text));
        std::vector<WORD> ids(n);
        Check(GetGlyphIndicesW(dc,text,n,ids.data(),GGI_MARK_NONEXISTING_GLYPHS)==DWORD(n),"reference glyph ids");
        complete=std::find(ids.begin(),ids.end(),0xFFFFu)==ids.end();
        if(complete) {
            SIZE size{};
            Check(GetTextExtentPointI(dc,ids.data(),n,&size)!=0,"glyph width");
            w=size.cx+4;h=size.cy+4;
            BITMAPINFO info{};
            info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth=w;info.bmiHeader.biHeight=-h;
            info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
            void* bits=nullptr;
            const auto bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
            Check(bitmap && bits,"reference bitmap");
            const auto oldBitmap=SelectObject(dc,bitmap);
            std::memset(bits,0,std::size_t(w)*h*4);
            SetBkMode(dc,TRANSPARENT);
            SetTextColor(dc,RGB(255,255,255));
            Check(ExtTextOutW(dc,2,2,ETO_GLYPH_INDEX,nullptr,reinterpret_cast<const wchar_t*>(ids.data()),UINT(n),nullptr)
                  && GdiFlush(),"forced face text");
            const auto* px=static_cast<const unsigned char*>(bits);
            coverage.resize(std::size_t(w)*h);
            for(std::size_t i=0;i<coverage.size();++i)
                coverage[i]=std::max({px[i*4],px[i*4+1],px[i*4+2]});
            SelectObject(dc,oldBitmap);
            DeleteObject(bitmap);
        }
        SelectObject(dc,previous);
        DeleteObject(font);DeleteDC(dc);
    }
};

void Words(Target& t) {
    Faces faces;
    faces.Load();
    struct Case {const char* name; Lang source,selected; const wchar_t* tail;};
    // The first run is covered by both faces. The second run forces a
    // different face, including a character shared by both Chinese fonts.
    constexpr Case cases[]={
        {"en",Lang::en,Lang::zhTW,L"啟動"},
        {"zh-CN",Lang::zhCN,Lang::ja,L"ゔい"},
        {"zh-TW",Lang::zhTW,Lang::zhCN,L"军团"},
        {"ja",Lang::ja,Lang::zhCN,L"战场"}
    };
    constexpr wchar_t lead[]=L"骨甲兵";
    constexpr Colour white=0xFFFFFFFFu;
    t.Setup(1920,1080);
    crew::uitext::Labels labels;
    unsigned frame=0;
    auto view=std::make_unique<crew::armory::View>();
    for(const auto& c:cases) {
        ++frame;
        const std::wstring text=std::wstring(lead)+L"   "+c.tail;
        const Reference initial(c.source,lead),missing(c.source,c.tail);
        const Reference first(c.selected,lead),second(c.selected,c.tail),whole(c.selected,text.c_str());
        Check(initial.complete && !missing.complete,"a real missing glyph in the requested font");
        Check(first.complete && second.complete && whole.complete,"the chosen face covers the whole label");
        Check(first.coverage!=initial.coverage,"the two fonts are visually distinguishable");
        Check(labels.LangFor(lead,c.source)==c.source && labels.LangFor(text.c_str(),c.source)==c.selected,
              "whole-label font decision");
        auto& p=t.renderer;
        Check(crew::worldmapui::BeginPage(p,t.dc.Get(),{0,0,1920,1080},0xFF000000u)==Renderer::Begun::ok,"begin text");
        using crew::uitext::Align;
        // Reuse a warm cache across languages. Draw the original, common
        // fragment independently too, to guard against a sticky fallback.
        labels.Draw(p,lead,64,32,em,white,Align::left,false,c.source,frame);
        labels.Draw(p,text.c_str(),64,128,em,white,Align::left,false,c.source,frame);
        crew::uitext::Fit fit;
        fit.maxW=float(std::max(first.w,second.w)+1);
        fit.rowY[0]=224;fit.rowY[1]=320;fit.policy=crew::textfit::Policy::wrap;
        labels.DrawFit(p,text.c_str(),64,224,em,white,Align::left,true,c.source,frame,fit);
        // The armory can also hand Paint an already wrapped paragraph.
        view->Clear();view->open=true;
        auto& layer=view->layer[0];
        layer.Say(lead,64,416,em,white);
        const int line=layer.Say(c.tail,64,512,em,white);
        Check(line==1,"two armory rows");
        layer.texts[line].goesOn=true;
        crew::armory::Paint(p,labels,*view,c.source,frame);
        p.End();
        unsigned ink=0;
        t.Read([&](const auto& px) {
            auto verify=[&](const Reference& ref,int top) {
                unsigned active=0;
                for(int y=0;y<80;++y)for(int x=0;x<640;++x) {
                    const int value=x<ref.w && y<ref.h ? ref.coverage[std::size_t(y)*ref.w+x] : 0;
                    const int seen=static_cast<int>(px(64+x,top+y)&255u);
                    if(std::abs(seen-value)>1 || (!seen)!=(!value)) {
                        std::fprintf(stderr,"FAIL %s row %d at %d,%d got %d expected %d\n",c.name,top,x,y,seen,value);
                        std::exit(1);
                    }
                    active+=seen!=0;
                }
                Check(active>0,"nonempty line");
                ink+=active;
            };
            verify(initial,32);verify(whole,128);
            verify(first,224);verify(second,320);
            verify(first,416);verify(second,512);
        });
        std::printf("FONT %s column %d -> %d, 6 rows, %u pixels of ink\n",c.name,int(c.source),int(c.selected),ink);
    }
}
}  // namespace

int main(int argc,char** argv) {
    Target t;
    if(!t.Open()){std::puts("SKIP: WARP feature level 11.1 not available");return 77;}
    if(argc==2 && !std::strcmp(argv[1],"--fonts")){Words(t);return 0;}
    if(argc!=1)return 2;
    Map(t,1920,1080,0,0);
    Map(t,3440,1440,440,0);
    Map(t,1280,1024,0,152);
    return 0;
}
