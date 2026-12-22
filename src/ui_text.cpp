// ui_text.h: GDI labels and the sprites as D3D11 textures.
#include "ui_text.h"

#include "text_fit.h"
#include "ui_skin.h"
#include "ui_skin_logic.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>
#include <vector>

namespace crew::uitext {
namespace {
using Microsoft::WRL::ComPtr;

// The stock menus' faces (the game adds them from its own font files with AddFontMemResourceEx before any menu): the
// Latin / kana face for ja and en, the Arphic heavy gothic for the Chinese languages. They are bold by design, so a
// "bold" label is FW_NORMAL too (GDI would embolden them once more).
const wchar_t* FaceFor(hudtext::Lang lang) noexcept {
    switch(lang) {
    case hudtext::Lang::zhCN: return L"AR UDJingXiHeiG30 BD";
    case hudtext::Lang::zhTW: return L"AR UDJingXiHeiB5 BD";
    default: return L"FTT-NewCezanne DB";
    }
}

// White BGRA pixels with the alpha given, as an immutable texture's view.
ComPtr<ID3D11ShaderResourceView> Texture(ID3D11Device* device,const std::vector<unsigned>& bgra,int w,int h) noexcept {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=static_cast<UINT>(w);
    desc.Height=static_cast<UINT>(h);
    desc.MipLevels=1;
    desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count=1;
    desc.Usage=D3D11_USAGE_IMMUTABLE;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA data{bgra.data(),static_cast<UINT>(w)*4u,0};
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    if(FAILED(device->CreateTexture2D(&desc,&data,&texture)) ||
       FAILED(device->CreateShaderResourceView(texture.Get(),nullptr,&view)))return nullptr;
    return view;
}

// A 64 x 64 sprite: alpha = coverage of `inside(distance from the centre in texels)` sampled 4 x 4 a texel.
template<class Inside> ComPtr<ID3D11ShaderResourceView> Sprite(ID3D11Device* device,Inside inside) noexcept {
    constexpr int n=64;
    std::vector<unsigned> px(static_cast<std::size_t>(n*n));
    for(int y=0;y<n;++y)
        for(int x=0;x<n;++x) {
            int hits=0;
            for(int sy=0;sy<4;++sy)
                for(int sx=0;sx<4;++sx) {
                    const float dx=static_cast<float>(x)+(static_cast<float>(sx)+0.5f)/4.f-n*0.5f;
                    const float dy=static_cast<float>(y)+(static_cast<float>(sy)+0.5f)/4.f-n*0.5f;
                    hits+=inside(std::sqrt(dx*dx+dy*dy)) ? 1 : 0;
                }
            const unsigned a=static_cast<unsigned>(hits*255/16);
            px[static_cast<std::size_t>(y*n+x)]=(a<<24)|0x00FFFFFFu;
        }
    return Texture(device,px,n,n);
}

}  // namespace

struct Labels::Impl {
    struct Entry {
        std::wstring text;
        float size;
        bool bold;
        int lang;
        float scale;
        unsigned used;
        ComPtr<ID3D11ShaderResourceView> view;
        float w,h;
    };
    // A fitted line (DrawFit): the request and how text_fit.h laid it, kept as the labels are (measured by GDI once).
    struct Laying {
        std::wstring text;
        float size,maxW,minSize,size2,scale;
        textfit::Policy policy;
        bool bold;
        int lang;
        unsigned used;
        textfit::Laid laid;
    };
    static constexpr std::size_t kLayings=192;
    ID3D11Device* device=nullptr;   // the device the textures are of (a new one: all dropped)
    std::vector<Entry> entries;
    std::vector<Laying> layings;
    ComPtr<ID3D11ShaderResourceView> disc,ring;
    ComPtr<ID3D11ShaderResourceView> skin[uiskin::kPieces*uiskin::kSets];
    bool skinTried[uiskin::kPieces*uiskin::kSets]{};

    void Bind(ID3D11Device* d) noexcept {
        if(d==device)return;
        entries.clear();
        layings.clear();
        disc.Reset();
        ring.Reset();
        for(int i=0;i<uiskin::kPieces*uiskin::kSets;++i){skin[i].Reset();skinTried[i]=false;}
        device=d;
    }

    // Whether the font GDI selected is the asked one and not a stand-in: the name is among those of its own `name` table
    // (UTF-16BE). GetTextFace answers with the name in Windows' language, and a font loaded from memory is not enumerable.
    static bool IsFace(HDC dc,const wchar_t* name) {
        constexpr DWORD kNameTable=0x656D616Eu;   // "name"
        const DWORD bytes=GetFontData(dc,kNameTable,0,nullptr,0);
        if(bytes==GDI_ERROR || !bytes)return false;
        std::string table(bytes,'\0'),want;
        if(GetFontData(dc,kNameTable,0,table.data(),bytes)==GDI_ERROR)return false;
        for(const wchar_t* p=name;*p;++p){want+=static_cast<char>(*p>>8);want+=static_cast<char>(*p&0xFF);}
        return table.find(want)!=std::string::npos;
    }
    // The characters a face has (none when it is not installed), read once.
    struct Cover { bool read=false; std::vector<std::uint8_t> has; };
    Cover cover[4];
    bool Has(hudtext::Lang lang,const wchar_t* text) noexcept {
        Cover& c=cover[static_cast<int>(lang)];
        if(!c.read) {
            c.read=true;
            HDC dc=CreateCompatibleDC(nullptr);
            HFONT font=dc ? CreateFontW(-16,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_TT_PRECIS,CLIP_DEFAULT_PRECIS,
                                        ANTIALIASED_QUALITY,DEFAULT_PITCH|FF_DONTCARE,FaceFor(lang)) : nullptr;
            if(font) {
                HGDIOBJ was=SelectObject(dc,font);
                try {
                    const DWORD bytes=IsFace(dc,FaceFor(lang)) ? GetFontUnicodeRanges(dc,nullptr) : 0;
                    std::vector<std::uint32_t> raw(bytes/4+1);
                    auto* const set=reinterpret_cast<GLYPHSET*>(raw.data());
                    if(bytes && GetFontUnicodeRanges(dc,set)) {
                        c.has.assign(0x10000,0);
                        for(DWORD i=0;i<set->cRanges;++i)
                            for(unsigned k=0;k<set->ranges[i].cGlyphs;++k)c.has[(set->ranges[i].wcLow+k)&0xFFFFu]=1;
                    }
                } catch(...) { c.has.clear(); }
                SelectObject(dc,was);
                DeleteObject(font);
            }
            if(dc)DeleteDC(dc);
        }
        if(c.has.empty())return false;
        for(const wchar_t* p=text;*p;++p)
            if(*p>=0x3040 && *p<0xFE00 && !(*p>=0xD800 && *p<0xF900) && !c.has[static_cast<std::uint16_t>(*p)])return false;   // signs and marks do not decide it
        return true;
    }

    // The partial extents of text[0, n) in a font `px` target pixels tall, in pixels; false when GDI fails.
    static bool Extents(const wchar_t* text,int n,int px,bool bold,hudtext::Lang lang,int* ends) noexcept {
        HDC dc=CreateCompatibleDC(nullptr);
        if(!dc)return false;
        HFONT font=CreateFontW(-px,0,0,0,(static_cast<void>(bold),FW_NORMAL),FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_TT_PRECIS,
                               CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH|FF_DONTCARE,FaceFor(lang));
        bool ok=false;
        if(font) {
            HGDIOBJ was=SelectObject(dc,font);
            SIZE size{};
            ok=GetTextExtentExPointW(dc,text,n,0,nullptr,ends,&size)!=0;
            SelectObject(dc,was);
            DeleteObject(font);
        }
        DeleteDC(dc);
        return ok;
    }
    static int PixelsOf(float size,float scale) noexcept {
        const int px=static_cast<int>(std::lround(size*scale));
        return px<6 ? 6 : px;
    }
    // How `text` goes into `fit` (cached; null when it cannot be laid: then it is drawn cut at the width).
    const textfit::Laid* Lay(const wchar_t* text,float size,bool bold,hudtext::Lang lang,float scale,const Fit& fit,
                             unsigned frame) noexcept {
        for(Laying& l:layings)
            if(l.size==size && l.maxW==fit.maxW && l.minSize==fit.minSize && l.size2==fit.size2 && l.policy==fit.policy &&
               l.scale==scale &&
               l.bold==bold && l.lang==static_cast<int>(lang) && l.text==text) {
                l.used=frame;
                return &l.laid;
            }
        Laying l{};
        try { l.text=text; } catch(...) { return nullptr; }
        l.size=size;l.maxW=fit.maxW;l.minSize=fit.minSize;l.size2=fit.size2;l.policy=fit.policy;l.scale=scale;l.bold=bold;
        l.lang=static_cast<int>(lang);l.used=frame;
        const auto measure=[&](const wchar_t* s,int n,float at,float* ends) noexcept -> bool {
            int px[textfit::kMostChars];
            if(n<=0 || n>textfit::kMostChars || !Extents(s,n,PixelsOf(at,scale),bold,lang,px))return false;
            for(int i=0;i<n;++i)ends[i]=static_cast<float>(px[i])/scale;
            return true;
        };
        const textfit::Request r=textfit::RequestOf(size,fit.maxW,fit.policy,fit.minSize,fit.size2);
        if(!textfit::Lay(text,static_cast<int>(std::wcslen(text)),r,measure,&l.laid))return nullptr;
        std::size_t at=layings.size();
        if(at>=kLayings) {
            for(std::size_t i=0;i<layings.size();++i)
                if(layings[i].used!=frame && (at==layings.size() || layings[i].used<layings[at].used))at=i;
            if(at==layings.size())return nullptr;
            layings[at]=std::move(l);
            return &layings[at].laid;
        }
        try { layings.push_back(std::move(l)); } catch(...) { return nullptr; }
        return &layings.back().laid;
    }

    // `text` rasterized `px` target pixels tall: its view and size in pixels; false when GDI or D3D fails.
    bool Make(const wchar_t* text,int px,bool bold,hudtext::Lang lang,Entry& e) noexcept {
        const int len=static_cast<int>(std::wcslen(text));
        if(len<=0)return false;
        HDC dc=CreateCompatibleDC(nullptr);
        if(!dc)return false;
        HFONT font=CreateFontW(-px,0,0,0,(static_cast<void>(bold),FW_NORMAL),FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_TT_PRECIS,
                               CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH|FF_DONTCARE,FaceFor(lang));
        bool ok=false;
        if(font) {
            HGDIOBJ was=SelectObject(dc,font);
            SIZE size{};
            if(GetTextExtentPoint32W(dc,text,len,&size) && size.cx>0 && size.cy>0) {
                const int pad=2;
                const int w=size.cx+2*pad>4096 ? 4096 : size.cx+2*pad,h=size.cy+2*pad;
                BITMAPINFO bi{};
                bi.bmiHeader.biSize=sizeof(bi.bmiHeader);
                bi.bmiHeader.biWidth=w;
                bi.bmiHeader.biHeight=-h;   // top down
                bi.bmiHeader.biPlanes=1;
                bi.bmiHeader.biBitCount=32;
                bi.bmiHeader.biCompression=BI_RGB;
                void* bits=nullptr;
                HBITMAP bitmap=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
                if(bitmap && bits) {
                    HGDIOBJ wasBitmap=SelectObject(dc,bitmap);
                    std::memset(bits,0,static_cast<std::size_t>(w)*static_cast<std::size_t>(h)*4u);
                    SetBkMode(dc,TRANSPARENT);
                    SetTextColor(dc,RGB(255,255,255));
                    TextOutW(dc,pad,pad,text,len);
                    GdiFlush();
                    const unsigned* src=static_cast<const unsigned*>(bits);
                    std::vector<unsigned> pixels(static_cast<std::size_t>(w)*static_cast<std::size_t>(h));
                    for(std::size_t i=0;i<pixels.size();++i) {
                        const unsigned c=src[i];
                        unsigned a=c&0xFFu;
                        if(((c>>8)&0xFFu)>a)a=(c>>8)&0xFFu;
                        if(((c>>16)&0xFFu)>a)a=(c>>16)&0xFFu;
                        pixels[i]=(a<<24)|0x00FFFFFFu;
                    }
                    e.view=Texture(device,pixels,w,h);
                    e.w=static_cast<float>(w);
                    e.h=static_cast<float>(h);
                    ok=e.view!=nullptr;
                    SelectObject(dc,wasBitmap);
                }
                if(bitmap)DeleteObject(bitmap);
            }
            SelectObject(dc,was);
            DeleteObject(font);
        }
        DeleteDC(dc);
        return ok;
    }
};

Labels::Labels() noexcept : impl_(new(std::nothrow) Impl()) {}
Labels::~Labels() noexcept=default;

hudtext::Lang Labels::LangFor(const wchar_t* text,hudtext::Lang lang) noexcept {
    using L=hudtext::Lang;
    if(!impl_ || !text)return lang;
    bool cjk=false;
    for(const wchar_t* p=text;*p && !cjk;++p)cjk=*p>=0x3040;
    if(!cjk || impl_->Has(lang,text))return lang;
    static constexpr L kNext[3][2]={{L::zhTW,L::zhCN},{L::zhTW,L::ja},{L::zhCN,L::ja}};
    for(const L next:kNext[lang==L::zhCN ? 1 : lang==L::zhTW ? 2 : 0])
        if(impl_->Has(next,text))return next;
    return lang;
}

Label Labels::Get(uigpu::Painter& paint,const wchar_t* text,float size,bool bold,hudtext::Lang lang,unsigned frame) noexcept {
    ID3D11Device* const device=paint.Device();
    if(!impl_ || !device || !text || !*text)return Label{};
    lang=LangFor(text,lang);
    Impl& s=*impl_;
    s.Bind(device);
    const float scale=paint.Scale();
    for(Impl::Entry& e:s.entries)
        if(e.size==size && e.bold==bold && e.lang==static_cast<int>(lang) && e.scale==scale && e.text==text) {
            e.used=frame;
            return Label{e.view.Get(),e.w/scale,e.h/scale};
        }
    Impl::Entry e{};
    try { e.text=text; } catch(...) { return Label{}; }
    e.size=size;e.bold=bold;e.lang=static_cast<int>(lang);e.scale=scale;e.used=frame;
    const int px=static_cast<int>(std::lround(size*scale));
    if(!s.Make(text,px<6 ? 6 : px,bold,lang,e))return Label{};
    const Label made{e.view.Get(),e.w/scale,e.h/scale};
    if(s.entries.size()>=static_cast<std::size_t>(kLabels)) {
        // The least recently drawn (never one of this frame: its view is in use).
        std::size_t victim=s.entries.size();
        for(std::size_t i=0;i<s.entries.size();++i)
            if(s.entries[i].used!=frame && (victim==s.entries.size() || s.entries[i].used<s.entries[victim].used))victim=i;
        if(victim==s.entries.size())return Label{};   // full of this frame's labels: this one next frame
        s.entries[victim]=std::move(e);
        return made;
    }
    try { s.entries.push_back(std::move(e)); } catch(...) { return Label{}; }
    return made;
}

ID3D11ShaderResourceView* Labels::Disc(uigpu::Painter& paint) noexcept {
    ID3D11Device* const device=paint.Device();
    if(!impl_ || !device)return nullptr;
    impl_->Bind(device);
    if(!impl_->disc)impl_->disc=Sprite(device,[](float d) { return d<=31.f; });
    return impl_->disc.Get();
}
ID3D11ShaderResourceView* Labels::Ring(uigpu::Painter& paint) noexcept {
    ID3D11Device* const device=paint.Device();
    if(!impl_ || !device)return nullptr;
    impl_->Bind(device);
    if(!impl_->ring)impl_->ring=Sprite(device,[](float d) { return d<=31.f && d>=25.f; });
    return impl_->ring.Get();
}

ID3D11ShaderResourceView* Labels::Skin(uigpu::Painter& paint,int index) noexcept {
    ID3D11Device* const device=paint.Device();
    if(!impl_ || !device || index<0 || index>=uiskin::kPieces*uiskin::kSets)return nullptr;
    impl_->Bind(device);
    if(!impl_->skinTried[index]) {
        impl_->skinTried[index]=true;
        uiskin::Image im;
        if(uiskin::ImageOf(index,&im))impl_->skin[index].Attach(uigpu::MakeImage(device,im.bgra,im.w,im.h,paint.Srgb()));
    }
    return impl_->skin[index].Get();
}

Label Labels::Draw(uigpu::Painter& paint,const wchar_t* text,float x,float y,float size,std::uint32_t argb,Align align,
                   bool bold,hudtext::Lang lang,unsigned frame,float maxW,bool shadow) noexcept {
    Fit fit;
    fit.maxW=maxW;
    return DrawFit(paint,text,x,y,size,argb,align,bold,lang,frame,fit,shadow);
}

namespace {
// One row: `l` drawn with its anchor at (x, y), cut at `maxW` (0: not) from the anchor's side; its width as drawn.
// The texture's 2-pixel margins are not text: a row inside but for them keeps its last letter.
float Row(uigpu::Painter& paint,const Label& l,float x,float y,std::uint32_t argb,Align align,float maxW,bool shadow) noexcept {
    if(!l.view || !(l.w>0.f))return 0.f;
    float x0=align==Align::left ? x : align==Align::centre ? x-l.w*0.5f : x-l.w;
    float cx0=-1e9f,cx1=1e9f;
    const bool cut=maxW>0.f && l.w-4.f/(paint.Scale()>0.f ? paint.Scale() : 1.f)>maxW;
    if(cut) {
        if(align==Align::left)cx1=x+maxW;
        else if(align==Align::right)cx0=x-maxW;
        else{cx0=x-maxW*0.5f;cx1=x+maxW*0.5f;x0=x-l.w*0.5f;}
    }
    if(shadow)paint.ImageClipped(l.view,x0+1.5f,y+1.5f,x0+1.5f+l.w,y+1.5f+l.h,0.f,0.f,1.f,1.f,
                                 ((argb>>24)*3/4)<<24,cx0+1.5f,-1e9f,cx1+1.5f,1e9f);
    paint.ImageClipped(l.view,x0,y,x0+l.w,y+l.h,0.f,0.f,1.f,1.f,argb,cx0,-1e9f,cx1,1e9f);
    return cut ? maxW : l.w;
}
}  // namespace

Label Labels::DrawFit(uigpu::Painter& paint,const wchar_t* text,float x,float y,float size,std::uint32_t argb,Align align,
                      bool bold,hudtext::Lang lang,unsigned frame,const Fit& fit,bool shadow) noexcept {
    if(!impl_ || !text || !*text)return Label{};
    lang=LangFor(text,lang);
    const Label whole=Get(paint,text,size,bold,lang,frame);
    // no width asked, or it fits as it is (the texture's 2-pixel margins aside): the line as it is
    const float scale=paint.Scale()>0.f ? paint.Scale() : 1.f;
    if(!(fit.maxW>0.f) || (whole.view && whole.w-4.f/scale<=fit.maxW)) {
        Row(paint,whole,x,y,argb,align,fit.maxW,shadow);
        return whole;
    }
    const textfit::Laid* laid=paint.Device() ? impl_->Lay(text,size,bold,lang,scale,fit,frame) : nullptr;
    if(!laid) {   // not laid (too long, GDI failed): cut at the width
        Row(paint,whole,x,y,argb,align,fit.maxW,shadow);
        return whole;
    }
    Label out{};
    for(int k=0;k<laid->rows && k<2;++k) {
        const textfit::Row& row=laid->row[k];
        wchar_t line[textfit::kMostChars+2];
        int n=0;
        for(int i=0;i<row.len && n<textfit::kMostChars;++i)line[n++]=text[row.from+i];
        if(row.ellipsis)line[n++]=textfit::kEllipsis;
        line[n]=0;
        if(!n)continue;
        // The shrunk size is a fraction of a pixel and the glyphs are whole ones: rounded up they were wider than the
        // room and lost their end (960x540, where a pixel is two units). One pixel smaller, until the row is inside.
        float at=laid->size;
        Label l=Get(paint,line,at,bold,lang,frame);
        for(int px=Impl::PixelsOf(at,scale)-1;l.view && l.w-4.f/scale>fit.maxW && px>=6;--px){
            at=static_cast<float>(px)/scale;
            l=Get(paint,line,at,bold,lang,frame);
        }
        // one row shrunk stays centred on the line it was given; two rows at the tops asked
        const float top=laid->rows==2 ? fit.rowY[k] : y+(size-at)*0.5f;
        const float w=Row(paint,l,x,top,argb,align,fit.maxW,shadow);
        if(!out.view)out.view=l.view;
        if(w>out.w)out.w=w;
        if(top-y+l.h>out.h)out.h=top-y+l.h;
    }
    return out;
}

void Labels::Reset() noexcept {
    if(!impl_)return;
    impl_->entries.clear();
    impl_->layings.clear();
    impl_->disc.Reset();
    impl_->ring.Reset();
    impl_->device=nullptr;
}

}  // namespace crew::uitext
