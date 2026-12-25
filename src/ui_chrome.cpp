// The plugin screens' chrome: ui_chrome.h. EDF.dll TimeDateStamp 0x678CCB46 RVAs; the RE is
// docs/re/worldmap-select-re.md §11.3.
#include "ui_chrome.h"
#include "ui_fit.h"

#include "edf_layout.h"
#include "plugin_log.h"
#include "memory.h"

#include <Windows.h>
#include <cstdint>

namespace crew::uichrome {
namespace {

// --- The stock frame (ui::HUiMainFrame) ---
constexpr unsigned kFrameDrawSlot=0x1806D40;   // vtable 0x1806D30 + 2 * 8
constexpr unsigned kStockDraw=0x7FA970;        // HUiBase::Draw
constexpr std::size_t kShown=0x15C, kShownDrawn=0x15D;
// 0x8C0958: lea rax,[rip+0F463D1h] (-> 0x1806D30), mov [rdi],rax: the frame's constructor sets this vtable (its only
// writer), so the slot is the frame's alone.
const unsigned char kCtorSig[]={0x48,0x8D,0x05,0xD1,0x63,0xF4,0x00,0x48,0x89,0x07};
// 0x7FA970: HUiBase::Draw's prologue (as armory.cpp checks it), then 0x7FA9A0: movzx eax,byte [rcx+15Ch]; mov rbx,rdx;
// mov [rcx+15Dh],al: its first step copies the shown flag to the drawn one, which its update reads (0x7FB13D) when the
// object keeps its last visibility.
const unsigned char kDrawSig[]={0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x55,0x57,0x41,0x56,0x48,0x8D};
const unsigned char kDrawnSig[]={0x0F,0xB6,0x81,0x5C,0x01,0x00,0x00,0x48,0x8B,0xDA,0x88,0x81,0x5D,0x01,0x00,0x00};
struct Sig { unsigned rva; const unsigned char* bytes; std::size_t size; };
const Sig kSigs[]={{0x8C0958,kCtorSig,sizeof(kCtorSig)},{kStockDraw,kDrawSig,sizeof(kDrawSig)},
                   {0x7FA9A0,kDrawnSig,sizeof(kDrawnSig)}};

using DrawFn=std::uint64_t(__fastcall*)(unsigned char*,unsigned char*);
DrawFn nextDraw=nullptr;
SRWLOCK coverLock=SRWLOCK_INIT;
FrameCover cover;
bool loggedHidden=false,loggedShown=false;

std::uint64_t __fastcall FrameDrawHook(unsigned char* self,unsigned char* ctx) {
    AcquireSRWLockExclusive(&coverLock);
    const bool hidden=DrawHidden(cover);
    ReleaseSRWLockExclusive(&coverLock);
    if(!hidden || !self) {
        if(!loggedShown && loggedHidden){Log("UICHROME the stock frame drawn again (no plugin screen over it)");loggedShown=true;}
        return nextDraw(self,ctx);
    }
    if(!loggedHidden || loggedShown){Log("UICHROME the stock frame %p not drawn: a plugin screen covers it",static_cast<void*>(self));
        loggedHidden=true;loggedShown=false;}
    // What the stock draw does first (0x7FA9AA) and nothing else of it: its update keeps reading the same flag.
    self[kShownDrawn]=self[kShown];
    return 0;   // HUiBase::Draw returns nothing (its rax is left over from its last call, unread)
}

}  // namespace

bool InstallUiChrome() noexcept {
    for(const Sig& s:kSigs)
        if(!Matches(s.rva,s.bytes,s.size)) {
            Log("HOOK uichrome REFUSED: the code at EDF+0x%X is not as expected: the stock frame stays drawn",s.rva);
            return false;
        }
    void** const slot=reinterpret_cast<void**>(image+kFrameDrawSlot);
    void* const current=Readable(slot,8) ? *slot : nullptr;
    if(!current){Log("HOOK uichrome REFUSED: the frame's Draw slot is not readable / empty");return false;}
    if(current!=image+kStockDraw)Log("HOOK uichrome: the frame's Draw chains onto %p (another plugin)",current);
    nextDraw=reinterpret_cast<DrawFn>(current);
    if(!PatchVtableSlot(slot,current,reinterpret_cast<void*>(&FrameDrawHook))) {
        Log("HOOK uichrome REFUSED: the frame's Draw slot could not be patched");
        return false;
    }
    Log("HOOK uichrome frame Draw chained (vtable 0x1806D30 slot 2): not drawn while a plugin screen covers the screen");
    return true;
}

void CoverStockFrame() noexcept {
    AcquireSRWLockExclusive(&coverLock);
    Cover(cover);
    ReleaseSRWLockExclusive(&coverLock);
}

namespace {

// A round pad button over [x0, x1] centred on y: a disc split in two caps and the body between (34 wide: one disc).
void Pill(const Canvas& c,float x0,float x1,float cy,std::uint32_t argb) noexcept {
    const float r=kPadSize/2,y0=cy-r,y1=cy+r;
    ID3D11ShaderResourceView* const disc=c.labels.Disc(c.paint);
    if(x1-x0>kPadSize)c.paint.Rect(x0+r,y0,x1-r,y1,argb);
    if(!disc)return;
    c.paint.Image(disc,x0,y0,x0+r,y1,0.f,0.f,0.5f,1.f,argb);
    c.paint.Image(disc,x1-r,y0,x1,y1,0.5f,0.f,1.f,1.f,argb);
}
void Frame(const Canvas& c,float x0,float y0,float x1,float y1,float w,std::uint32_t argb) noexcept {
    c.paint.Rect(x0,y0,x1,y0+w,argb);
    c.paint.Rect(x0,y1-w,x1,y1,argb);
    c.paint.Rect(x0,y0+w,x0+w,y1-w,argb);
    c.paint.Rect(x1-w,y0+w,x1,y1-w,argb);
}
// `text` centred in [x0, x1] and on cy.
void Centred(const Canvas& c,const wchar_t* text,float x0,float x1,float cy,float size,std::uint32_t argb,bool bold) noexcept {
    const uitext::Label l=c.labels.Get(c.paint,text,size,bold,c.lang,c.frame);
    c.labels.Draw(c.paint,text,(x0+x1)/2,cy-l.h/2,size,argb,uitext::Align::centre,bold,c.lang,c.frame);
}
}  // namespace

void DrawTopBar(const Canvas& c,const wchar_t* title,const wchar_t* subtitle,const wchar_t* rightText,TopKind kind) noexcept {
    const TopMetrics m=Top(kind);
    const uiskin::Palette pal=uiskin::PaletteOf(c.set);
    const std::uint32_t ink=pal.barInk;
    c.paint.Gradient(0.f,0.f,kWidth,m.height,pal.barTop,pal.barBottom,true);
    uitext::Label t{},s{},r{};
    if(Present(title))t=c.labels.Get(c.paint,title,m.titleSize,true,c.lang,c.frame);
    if(Present(subtitle))s=c.labels.Get(c.paint,subtitle,m.subSize,false,c.lang,c.frame);
    if(Present(rightText))r=c.labels.Get(c.paint,rightText,m.rightSize,true,c.lang,c.frame);
    const TopPlaced p=LayOutTop(kind,t.w,t.h,s.w,s.h,r.h);
    if(Present(title))c.labels.Draw(c.paint,title,p.titleX,p.titleY,m.titleSize,ink,uitext::Align::left,true,c.lang,c.frame);
    if(Present(subtitle))c.labels.Draw(c.paint,subtitle,p.subX,p.subY,m.subSize,ink,uitext::Align::left,false,c.lang,c.frame);
    if(Present(rightText) && p.rightMaxW>0.f)
        c.labels.Draw(c.paint,rightText,p.rightX,p.rightY,m.rightSize,ink,uitext::Align::right,true,c.lang,c.frame,
                      p.rightMaxW);
}

void DrawBottomBar(const Canvas& c,const Key* keys,int count) noexcept {
    const uiskin::Palette pal=uiskin::PaletteOf(c.set);
    // across the whole viewport, wherever the design space lies in it (ui_fit.h)
    c.paint.Rect(-uifit::kBleed,kFootTop,kWidth+uifit::kBleed,kHeight+uifit::kBleed,pal.footBase);
    c.paint.Rect(-uifit::kBleed,kFootTop,kWidth+uifit::kBleed,kFootTop+kFootEdgeWidth,pal.footEdge);
    if(!keys || count<=0)return;
    if(count>kMostKeys)count=kMostKeys;
    Measured measured[kMostKeys]{};
    for(int i=0;i<count;++i) {
        const Key& k=keys[i];
        for(int j=0;j<2;++j) {
            if(Present(k.pad[j]))measured[i].pad[j]=c.labels.Get(c.paint,k.pad[j],kPadTextSize,true,c.lang,c.frame).w;
            if(Present(k.kbd[j]))measured[i].kbd[j]=c.labels.Get(c.paint,k.kbd[j],kKbdTextSize,false,c.lang,c.frame).w;
        }
        if(Present(k.label))measured[i].label=c.labels.Get(c.paint,k.label,kLabelSize,k.bold,c.lang,c.frame).w;
    }
    Placed placed[kMostKeys]{};
    LayOutBottom(keys,measured,count,placed);
    const float cy=kFootCentre;
    for(int i=0;i<count;++i) {
        const Placed& p=placed[i];
        if(!p.shown)continue;
        const Key& k=keys[i];
        for(int j=0;j<2;++j) {
            if(Present(k.pad[j])) {
                Pill(c,p.pad[j].x0,p.pad[j].x1,cy,kPadFill);
                Centred(c,k.pad[j],p.pad[j].x0,p.pad[j].x1,cy,kPadTextSize,kPadInk,true);
            }
            if(Present(k.kbd[j])) {
                Frame(c,p.kbd[j].x0,cy-kKbdHeight/2,p.kbd[j].x1,cy+kKbdHeight/2,kKbdBorder,kKbdEdge);
                Centred(c,k.kbd[j],p.kbd[j].x0,p.kbd[j].x1,cy,kKbdTextSize,kKbdInk,false);
            }
        }
        if(Present(k.label)) {
            const uitext::Label l=c.labels.Get(c.paint,k.label,kLabelSize,k.bold,c.lang,c.frame);
            c.labels.Draw(c.paint,k.label,p.labelX,cy-l.h/2,kLabelSize,k.ink ? k.ink : kLabelInk,uitext::Align::left,k.bold,
                          c.lang,c.frame);
        }
    }
}

}  // namespace crew::uichrome
