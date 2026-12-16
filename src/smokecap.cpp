// Development probe: pictures of a RocketBullet01's smoke strip around its death (smokecap.h).
//  - submit (barrage.cpp ProbeSubmit, the strip draw's thread): each followed round's smoke vertices kept by Present,
//    sampled to kPts points (position and alpha); its first dead submit, once the hide step has settled and the strip
//    lies on the screen, picks it (one round a step).
//  - Present (swap_flip.cpp SwapFlipProbePresent, render thread): while a round is followed, each back buffer copied into
//    a staging texture; the last kPre held, the rest released. From the picked round's first dead Present on, for
//    kPostFrames game frames: every Present through its first kDenseFrames game frames, then the first Present of every
//    kSparseFrames-th game frame; each read kLag Presents after its copy, cropped to the strip's
//    box at its death and handed to the writer thread (WIC PNG), and one meta.txt line a picture: its Present, the game
//    frame, the crop offset, the smoke points projected with the HUD's view-projection of that Present.
// One lock for both sides (the submit and the Present need not run on one thread: both log their thread once).
#include "smokecap.h"
#include "config.h"
#include "hud.h"
#include "launchers.h"   // RocketWatch / RocketWatchSay (trail_shrink.cpp)
#include "plugin_log.h"
#include "scene.h"
#include "sight.h"
#include "swap_flip.h"
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <new>
#include <d3d11.h>
#include <dxgi.h>
#include <wincodec.h>

#include "lazy_rows.h"
namespace crew::smokecap {
namespace {
// The steps, in order: SmokeProbeHide's bits and TrailShrinkScale for the probe's round of each. With the smoke drawn
// and hidden (4), the stock flame (scale 1) against the stretched one (4).
struct Step { int hide,scale; };
constexpr Step kSteps[]={{0,1},{0,4},{4,1},{4,4}};
constexpr int kStepCount=static_cast<int>(sizeof(kSteps)/sizeof(kSteps[0]));
constexpr float kCropMargin=160.0f;     // px kept around the strip's screen box at its death
// Presents before the first dead one; from it, game frames (Presents run at ~160/s, game frames at 60/s): kPostFrames
// (3 s) covers the flame at TrailShrinkScale 4 (about 40 frames stock, so 160) and most of the smoke. Every Present of
// the first kDenseFrames game frames after the death (the frames the stock DemoIndirectFireE50 round used to vanish in),
// then one a kSparseFrames-th game frame (the writer keeps up, the curve keeps its shape).
constexpr int kPre=5;
constexpr unsigned long long kPostFrames=180,kDenseFrames=10,kSparseFrames=3;
constexpr int kPool=kPre+8;            // staging textures: the held ones and those waiting to be read
constexpr unsigned kLag=2;             // Presents between a copy and its read
constexpr unsigned kSettle=20;         // Presents after a hide switch before a death counts
constexpr unsigned kRecent=3;          // a round drawn this many Presents ago still arms the hold
constexpr int kRockets=48,kHist=12,kPts=64;
constexpr std::size_t kVertexBytes=0x30;
constexpr int kMinOnScreen=8;          // points of the strip inside the screen for a round to be picked
constexpr float kMinSpan=80.0f;        // and their extent in pixels
// The shot's windows count game frames (GameFrame, 60 a second), not Presents: the rounds live by the game's frames,
// and the Presents run 2.5 times as fast and unevenly (the 2026-12-10 21:30 capture gave up on rounds still in flight).
constexpr unsigned long long kClaim=45;   // after a shot from a known start: its round's first smoke submit looked for
// The same for a shot with no start known (Fired with no `from`: the stock DemoIndirectFireE50, jet_bay.cpp StockStrike):
// its own wait (180 game frames, its SGO's IFC #15) first; its round is the first RocketBullet01 whose smoke starts in
// that time, anywhere (the empty test range fires no other). The 21:30 capture's rounds started about 180 frames after
// the shot and died 320 to 380 frames after it.
constexpr unsigned long long kClaimAnywhere=600;
constexpr float kClaimReach=30.0f;     // m from the shot's start a point of that strip lies within
constexpr unsigned long long kShotWait=1200;   // game frames a shot whose round was neither taken nor seen to die is waited for
constexpr float kFitMargin=0.08f;      // of the screen's width / height kept clear around a shot's flight (ShotFits)
constexpr int kMaxShots=4;             // shots a hide step fires before it is given up

struct Hist {
    unsigned present=0;                // the Present this submit belongs to (presents + 1 at the submit)
    unsigned long long frame=0;        // GameFrame at the submit
    unsigned long long total=0;        // the strip's vertex count
    bool dead=false;
    int n=0;
    float p[kPts][4]={};               // x y z, alpha
};
struct Rocket {
    const unsigned char* b=nullptr;
    unsigned seen=0;                   // its last submit's Present
    bool dead=false;
    bool probe=false;                  // the round of the probe's own shot (Fired), the only kind taken
    int head=-1;                       // its newest Hist
    Hist h[kHist];
};
LazyRows<Rocket,kRockets> rockets;

enum class State : unsigned char { off,armed,post,done };
struct Slot {
    ID3D11Texture2D* tex=nullptr;
    UINT w=0,h=0;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    bool held=false,pending=false;
    unsigned present=0;
    unsigned long long gameFrame=0;
    int step=0,rel=0;
    float vp[16]={};
    bool hasVp=false;
};
Slot pool[kPool];
ID3D11Texture2D* resolved=nullptr;
D3D11_TEXTURE2D_DESC resolvedDesc{};

SRWLOCK capLock=SRWLOCK_INIT;
State state=State::off;
int step=0;
unsigned presents=0,switchAt=0,deathPresent=0;
unsigned long long deathFrame=0,lastSparse=~0ULL;   // the round's first dead game frame; the sparse frame last taken
int chosen=-1;
UINT screenW=0,screenH=0;
std::atomic<int> hideOverride{-1},scaleOverride{-1};
long cropX0=0,cropY0=0,cropX1=0,cropY1=0;   // the step's picture box (CropAt), empty: the whole frame
std::atomic<long> queued{0};                 // pictures handed to the writer and not yet written
std::atomic<bool> allTaken{false},writtenSaid{false};
std::atomic<int> pictures{0};
wchar_t outDir[MAX_PATH]={};
std::FILE* meta=nullptr;
bool submitLogged=false,presentLogged=false,refusedLogged=false;
// The probe's own shot (barrage.cpp ProbeAuto: ShotDue, Fired): its game frame, where it leaves from / was made, its round found.
unsigned long long shotFrame=0,switchFrame=0;   // GameFrame at the shot and at the step's switch
float shotFrom[3]={},shotAim[3]={};
bool shotOpen=false,shotClaimed=false,shotAnywhere=false,shotAimed=false;
int shots=0;
// The stock round's sky start less the point it was made on (learnt from the first one claimed, SkyOffset).
float skyOffset[3]={};
bool skyKnown=false;

// --- The writer thread ---
struct Item {
    Item* next=nullptr;
    UINT w=0,h=0;
    unsigned char* pixels=nullptr;     // BGRA, rows packed
    wchar_t path[MAX_PATH]={};
};
SRWLOCK queueLock=SRWLOCK_INIT;
CONDITION_VARIABLE queueReady=CONDITION_VARIABLE_INIT;
Item* queueHead=nullptr;
Item* queueTail=nullptr;

bool WritePng(const Item& it) noexcept {
    IWICImagingFactory* factory=nullptr;
    IWICStream* stream=nullptr;
    IWICBitmapEncoder* encoder=nullptr;
    IWICBitmapFrameEncode* frame=nullptr;
    HRESULT hr=CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));
    if(SUCCEEDED(hr))hr=factory->CreateStream(&stream);
    if(SUCCEEDED(hr))hr=stream->InitializeFromFilename(it.path,GENERIC_WRITE);
    if(SUCCEEDED(hr))hr=factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder);
    if(SUCCEEDED(hr))hr=encoder->Initialize(stream,WICBitmapEncoderNoCache);
    if(SUCCEEDED(hr))hr=encoder->CreateNewFrame(&frame,nullptr);
    if(SUCCEEDED(hr))hr=frame->Initialize(nullptr);
    if(SUCCEEDED(hr))hr=frame->SetSize(it.w,it.h);
    WICPixelFormatGUID format=GUID_WICPixelFormat32bppBGRA;
    if(SUCCEEDED(hr))hr=frame->SetPixelFormat(&format);
    if(SUCCEEDED(hr) && format!=GUID_WICPixelFormat32bppBGRA)hr=E_FAIL;
    const UINT stride=it.w*4u;
    if(SUCCEEDED(hr))hr=frame->WritePixels(it.h,stride,stride*it.h,it.pixels);
    if(SUCCEEDED(hr))hr=frame->Commit();
    if(SUCCEEDED(hr))hr=encoder->Commit();
    if(frame)frame->Release();
    if(encoder)encoder->Release();
    if(stream)stream->Release();
    if(factory)factory->Release();
    if(FAILED(hr))Log("SMOKECAP %ls not written (0x%08X)",it.path,static_cast<unsigned>(hr));
    return SUCCEEDED(hr);
}

// Once every step is done and the writer has nothing left: the line tests/autopilot/smokecap_run.py quits the game on
// (a game quit at "all steps done" lost the pictures still queued, and cut the one being written short).
void SayWritten() noexcept {
    if(allTaken.load(std::memory_order_acquire) && queued.load(std::memory_order_acquire)==0 &&
       !writtenSaid.exchange(true,std::memory_order_acq_rel))
        Log("SMOKECAP all pictures written: %d in %ls",pictures.load(std::memory_order_relaxed),outDir);
}

DWORD WINAPI Writer(void*) noexcept {
    const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    for(;;) {
        AcquireSRWLockExclusive(&queueLock);
        while(!queueHead)SleepConditionVariableSRW(&queueReady,&queueLock,INFINITE,0);
        Item* it=queueHead;
        queueHead=it->next;
        if(!queueHead)queueTail=nullptr;
        ReleaseSRWLockExclusive(&queueLock);
        if(SUCCEEDED(com))WritePng(*it);
        delete[] it->pixels;
        delete it;
        if(queued.fetch_sub(1,std::memory_order_acq_rel)==1)SayWritten();
    }
}

void Push(Item* it) noexcept {
    queued.fetch_add(1,std::memory_order_acq_rel);
    pictures.fetch_add(1,std::memory_order_relaxed);
    AcquireSRWLockExclusive(&queueLock);
    if(queueTail)queueTail->next=it;
    else queueHead=it;
    queueTail=it;
    ReleaseSRWLockExclusive(&queueLock);
    WakeConditionVariable(&queueReady);
}

// --- Pixels ---
enum class Layout : unsigned char { none,bgra,rgba,rgb10a2 };
Layout LayoutOf(DXGI_FORMAT f) noexcept {
    switch(f) {
    case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8X8_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8X8_TYPELESS:
        return Layout::bgra;
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        return Layout::rgba;
    case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        return Layout::rgb10a2;
    default: return Layout::none;
    }
}
void ToBgra(unsigned char* p,std::size_t n,Layout layout) noexcept {
    for(std::size_t i=0;i<n;++i) {
        unsigned char* const px=p+i*4;
        if(layout==Layout::rgba){const unsigned char r=px[0];px[0]=px[2];px[2]=r;}
        else if(layout==Layout::rgb10a2) {
            std::uint32_t v;std::memcpy(&v,px,4);
            px[2]=static_cast<unsigned char>((v&0x3FFu)>>2);
            px[1]=static_cast<unsigned char>(((v>>10)&0x3FFu)>>2);
            px[0]=static_cast<unsigned char>(((v>>20)&0x3FFu)>>2);
        }
        px[3]=0xFF;
    }
}

// --- The rounds (under capLock) ---
Rocket* RocketOf(const unsigned char* b,bool dead) noexcept {
    Rocket* freeOne=nullptr;
    for(int i=0;i<kRockets;++i) {
        Rocket& r=rockets[i];
        const bool keep=i==chosen && state==State::post;   // the picked round's record stays for its pictures
        if(r.b==b) {
            if(!(r.dead && !dead))return &r;
            if(!keep){r=Rocket{};r.b=b;return &r;}   // the address alive again after its death: a new round
            continue;
        }
        if(keep)continue;
        if(!r.b){if(!freeOne || freeOne->b)freeOne=&r;}
        else if(!freeOne || (freeOne->b && r.seen<freeOne->seen))freeOne=&r;
    }
    if(!freeOne)return nullptr;
    *freeOne=Rocket{};
    freeOne->b=b;
    return freeOne;
}

const Hist* HistAt(const Rocket& r,unsigned present) noexcept {
    for(const Hist& h:r.h)if(h.n>0 && h.present==present)return &h;
    return nullptr;
}

// The points of `h` on a w x h screen through `vp`: how many fall inside and their extent.
void OnScreen(const Hist& h,const float* vp,UINT w,UINT hgt,int* inside,float* span) noexcept {
    float x0=1e9f,y0=1e9f,x1=-1e9f,y1=-1e9f;
    int in=0;
    for(int i=0;i<h.n;++i) {
        float sx,sy;
        if(!sight::ToScreen(vp,h.p[i],1.0f,static_cast<float>(w),static_cast<float>(hgt),&sx,&sy))continue;
        if(sx<0 || sy<0 || sx>=static_cast<float>(w) || sy>=static_cast<float>(hgt))continue;
        ++in;
        x0=sx<x0?sx:x0;y0=sy<y0?sy:y0;x1=sx>x1?sx:x1;y1=sy>y1?sy:y1;
    }
    *inside=in;
    *span=in ? std::fmax(x1-x0,y1-y0) : 0.0f;
}

// The step's picture box: the strip's points on the screen at its death (the smoke lies along the whole flight, the
// flame on its newest part) with kCropMargin around them, inside the screen.
void CropAt(const Hist& h,const float* vp,UINT w,UINT hgt) noexcept {
    float x0=1e9f,y0=1e9f,x1=-1e9f,y1=-1e9f;
    for(int i=0;i<h.n;++i) {
        float sx,sy;
        if(!sight::ToScreen(vp,h.p[i],1.0f,static_cast<float>(w),static_cast<float>(hgt),&sx,&sy))continue;
        x0=sx<x0?sx:x0;y0=sy<y0?sy:y0;x1=sx>x1?sx:x1;y1=sy>y1?sy:y1;
    }
    const auto clampTo=[](float v,UINT most) noexcept { return static_cast<long>(v<0.0f ? 0.0f : v>static_cast<float>(most) ? static_cast<float>(most) : v); };
    cropX0=clampTo(x0-kCropMargin,w);cropY0=clampTo(y0-kCropMargin,hgt);
    cropX1=clampTo(x1+kCropMargin,w);cropY1=clampTo(y1+kCropMargin,hgt);
    if(cropX1<=cropX0 || cropY1<=cropY0)cropX0=cropY0=cropX1=cropY1=0;
}

void StartRun() noexcept {
    if(!rockets.Allocate("smoke capture history")){state=State::done;return;}
    wchar_t dir[MAX_PATH];
    const DWORD n=GetModuleFileNameW(nullptr,dir,MAX_PATH);
    wchar_t* slash=n && n<MAX_PATH ? wcsrchr(dir,L'\\') : nullptr;
    if(!slash){Log("SMOKECAP the game's folder is not known: no pictures");state=State::done;return;}
    slash[1]=L'\0';
    wcscat_s(dir,L"Captures");
    CreateDirectoryW(dir,nullptr);
    SYSTEMTIME t;GetLocalTime(&t);
    std::swprintf(outDir,MAX_PATH,L"%ls\\smokeprobe_%04u%02u%02u_%02u%02u%02u",dir,t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,
                  t.wSecond);
    if(!CreateDirectoryW(outDir,nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS) {
        Log("SMOKECAP the folder %ls cannot be made (%lu): no pictures",outDir,GetLastError());
        state=State::done;return;
    }
    wchar_t path[MAX_PATH];
    std::swprintf(path,MAX_PATH,L"%ls\\meta.txt",outDir);
    if(_wfopen_s(&meta,path,L"w")!=0)meta=nullptr;
    if(!meta){Log("SMOKECAP %ls cannot be written: no pictures",path);state=State::done;return;}
    std::fprintf(meta,"# smokecap: steps (SmokeProbeHide/TrailShrinkScale) 0/1 0/4 4/1 4/4, %d Presents before the first dead one, then %llu game frames from it (every Present of the first %llu)\n",kPre,kPostFrames,kDenseFrames);
    std::fprintf(meta,"# shot <file> step <S> hide <H> scale <TrailShrinkScale> rel <Presents from the first dead one> present <P> gameframe <at the Present> "
                      "subframe <the strip's submit frame> fresh <submitted for this Present> dead <0|1> verts <n> cropx <picture x in the frame> cropy <y> screen <frame w> <h> "
                      "pts <x,y,alpha;... the smoke vertices in array order, nan off the screen / behind the eye>\n");
    step=0;switchAt=presents;switchFrame=GameFrame();state=State::armed;
    hideOverride.store(kSteps[0].hide,std::memory_order_release);
    scaleOverride.store(kSteps[0].scale,std::memory_order_release);
    Log("SMOKECAP capturing into %ls: %d steps (SmokeProbeHide / TrailShrinkScale 0/1, 0/4, 4/1, 4/4); step 0 now",outDir,kStepCount);
}

void WriteMeta(const Slot& s,const wchar_t* file,UINT x0,UINT y0) noexcept {
    if(!meta || chosen<0)return;
    const Rocket& r=rockets[chosen];
    const Hist* h=HistAt(r,s.present);
    const bool fresh=h!=nullptr;
    if(!h) {   // not submitted for this Present: the newest before it
        for(const Hist& c:r.h)if(c.n>0 && c.present<s.present && (!h || c.present>h->present))h=&c;
    }
    std::fprintf(meta,"shot %ls step %d hide %d scale %d rel %d present %u gameframe %llu subframe %llu fresh %d dead %d verts %llu "
                      "cropx %u cropy %u screen %u %u pts ",
                 file,s.step,kSteps[s.step].hide,kSteps[s.step].scale,s.rel,s.present,s.gameFrame,h ? h->frame : 0ULL,fresh ? 1 : 0,
                 h && h->dead ? 1 : 0,h ? h->total : 0ULL,x0,y0,s.w,s.h);
    if(h && s.hasVp) {
        for(int i=0;i<h->n;++i) {
            float sx,sy;
            if(sight::ToScreen(s.vp,h->p[i],1.0f,static_cast<float>(s.w),static_cast<float>(s.h),&sx,&sy))
                std::fprintf(meta,"%s%.1f,%.1f,%.3f",i?";":"",sx,sy,h->p[i][3]);
            else std::fprintf(meta,"%snan,nan,%.3f",i?";":"",h->p[i][3]);
        }
    }
    std::fprintf(meta,"\n");
}

// --- The Present (render thread, under capLock) ---
Slot* FreeSlot(ID3D11Device* device,UINT w,UINT h,DXGI_FORMAT format) noexcept {
    for(Slot& s:pool) {
        if(s.held || s.pending)continue;
        if(!s.tex || s.w!=w || s.h!=h || s.format!=format) {
            if(s.tex){s.tex->Release();s.tex=nullptr;}
            D3D11_TEXTURE2D_DESC d{};
            d.Width=w;d.Height=h;d.MipLevels=1;d.ArraySize=1;d.Format=format;
            d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(FAILED(device->CreateTexture2D(&d,nullptr,&s.tex)) || !s.tex){s.tex=nullptr;return nullptr;}
            s.w=w;s.h=h;s.format=format;
        }
        return &s;
    }
    return nullptr;
}

ID3D11Texture2D* Resolve(ID3D11Device* device,ID3D11DeviceContext* ctx,ID3D11Texture2D* back,const D3D11_TEXTURE2D_DESC& desc) noexcept {
    if(!resolved || resolvedDesc.Width!=desc.Width || resolvedDesc.Height!=desc.Height || resolvedDesc.Format!=desc.Format) {
        if(resolved){resolved->Release();resolved=nullptr;}
        D3D11_TEXTURE2D_DESC d{};
        d.Width=desc.Width;d.Height=desc.Height;d.MipLevels=1;d.ArraySize=1;d.Format=desc.Format;
        d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_DEFAULT;
        if(FAILED(device->CreateTexture2D(&d,nullptr,&resolved)) || !resolved){resolved=nullptr;return nullptr;}
        resolvedDesc=d;
    }
    DXGI_FORMAT typed=desc.Format;
    switch(desc.Format) {
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: typed=DXGI_FORMAT_B8G8R8A8_UNORM; break;
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: typed=DXGI_FORMAT_B8G8R8X8_UNORM; break;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: typed=DXGI_FORMAT_R8G8B8A8_UNORM; break;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: typed=DXGI_FORMAT_R10G10B10A2_UNORM; break;
    default: break;
    }
    ctx->ResolveSubresource(resolved,0,back,0,typed);
    return resolved;
}

// The slots copied kLag Presents ago (all: `all`): read, their meta line written, handed to the writer.
void Drain(ID3D11DeviceContext* ctx,bool all) noexcept {
    for(Slot& s:pool) {
        if(!s.pending || (!all && presents-s.present<kLag))continue;
        s.pending=false;
        D3D11_MAPPED_SUBRESOURCE m{};
        if(FAILED(ctx->Map(s.tex,0,D3D11_MAP_READ,0,&m))){Log("SMOKECAP a staging read failed: picture lost (rel %d)",s.rel);continue;}
        // Only the step's box (CropAt): a whole 4K frame is 33 MB to queue and a third of a second to encode.
        const bool crop=cropX1>cropX0 && cropY1>cropY0 && static_cast<UINT>(cropX1)<=s.w && static_cast<UINT>(cropY1)<=s.h;
        const UINT x0=crop ? static_cast<UINT>(cropX0) : 0,y0=crop ? static_cast<UINT>(cropY0) : 0;
        const UINT w=crop ? static_cast<UINT>(cropX1-cropX0) : s.w,hgt=crop ? static_cast<UINT>(cropY1-cropY0) : s.h;
        const std::size_t rowBytes=static_cast<std::size_t>(w)*4;
        auto* const it=new(std::nothrow) Item;
        unsigned char* const px=it ? new(std::nothrow) unsigned char[rowBytes*hgt] : nullptr;
        if(px) {
            for(UINT y=0;y<hgt;++y)
                std::memcpy(px+rowBytes*y,static_cast<const unsigned char*>(m.pData)+static_cast<std::size_t>(m.RowPitch)*(y0+y)+
                            static_cast<std::size_t>(x0)*4,rowBytes);
        }
        ctx->Unmap(s.tex,0);
        if(!px){delete it;Log("SMOKECAP out of memory: picture lost (rel %d)",s.rel);continue;}
        ToBgra(px,static_cast<std::size_t>(w)*hgt,LayoutOf(s.format));
        it->w=w;it->h=hgt;it->pixels=px;
        wchar_t file[64];
        std::swprintf(file,64,L"step%d_hide%d_scale%d_%+03d.png",s.step,kSteps[s.step].hide,kSteps[s.step].scale,s.rel);
        std::swprintf(it->path,MAX_PATH,L"%ls\\%ls",outDir,file);
        WriteMeta(s,file,x0,y0);
        Push(it);
    }
}

void Copy(ID3D11DeviceContext* ctx,ID3D11Texture2D* source,Slot& s) noexcept {
    ctx->CopyResource(s.tex,source);
    s.present=presents;
    s.gameFrame=GameFrame();
    s.step=step;
    s.hasVp=LastViewProj(s.vp);
}

bool AnyRecent() noexcept {
    for(const Rocket& r:rockets)if(r.b && r.probe && !r.dead && r.seen+kRecent>=presents)return true;
    return false;
}

void NextStep() noexcept {
    if(meta)std::fflush(meta);
    if(chosen>=0)Log("SMOKECAP step %d (SmokeProbeHide %d, TrailShrinkScale %d) done (round %p, its first dead Present %u)",step,
                     kSteps[step].hide,kSteps[step].scale,static_cast<const void*>(rockets[chosen].b),deathPresent);
    else Log("SMOKECAP step %d (SmokeProbeHide %d, TrailShrinkScale %d) FAILED: none of its %d shots' rounds died on the screen",
             step,kSteps[step].hide,kSteps[step].scale,shots);
    cropX0=cropY0=cropX1=cropY1=0;
    chosen=-1;
    shotOpen=false;shots=0;
    for(Slot& s:pool)s.held=false;
    if(++step>=kStepCount) {
        state=State::done;
        hideOverride.store(-1,std::memory_order_release);
        scaleOverride.store(-1,std::memory_order_release);
        if(meta){std::fclose(meta);meta=nullptr;}
        Log("SMOKECAP all steps done: %ls (SmokeProbeHide and TrailShrinkScale back to the ini's); %ld pictures still to write",
            outDir,queued.load(std::memory_order_acquire));
        allTaken.store(true,std::memory_order_release);
        SayWritten();
        return;
    }
    hideOverride.store(kSteps[step].hide,std::memory_order_release);
    scaleOverride.store(kSteps[step].scale,std::memory_order_release);
    switchAt=presents;
    switchFrame=GameFrame();
    state=State::armed;
    Log("SMOKECAP step %d (SmokeProbeHide %d, TrailShrinkScale %d) now",step,kSteps[step].hide,kSteps[step].scale);
}

void PresentLocked(IDXGISwapChain* chain) noexcept {
    ++presents;
    if(!presentLogged){presentLogged=true;Log("SMOKECAP Present on thread %lu",GetCurrentThreadId());}
    if(state==State::off) {
        if(!Cfg().smokeProbe || !Cfg().smokeProbeCapture)return;
        StartRun();
    }
    bool pendingAny=false;
    for(const Slot& s:pool)pendingAny=pendingAny || s.pending;
    const bool hold=state==State::armed && AnyRecent();
    if(!hold && state!=State::post && !pendingAny) {
        if(state==State::armed)for(Slot& s:pool)s.held=false;   // nothing in flight: the old hold is stale
        ID3D11Texture2D* back=nullptr;
        if(SUCCEEDED(chain->GetBuffer(0,IID_PPV_ARGS(&back))) && back) {
            D3D11_TEXTURE2D_DESC desc{};back->GetDesc(&desc);screenW=desc.Width;screenH=desc.Height;back->Release();
        }
        return;
    }
    ID3D11Texture2D* back=nullptr;
    if(FAILED(chain->GetBuffer(0,IID_PPV_ARGS(&back))) || !back) {
        if(!refusedLogged)Log("SMOKECAP the back buffer is not a Direct3D 11 texture: no pictures");
        refusedLogged=true;state=State::done;hideOverride.store(-1,std::memory_order_release);
        scaleOverride.store(-1,std::memory_order_release);
        return;
    }
    ID3D11Device* device=nullptr;
    ID3D11DeviceContext* ctx=nullptr;
    back->GetDevice(&device);
    device->GetImmediateContext(&ctx);
    D3D11_TEXTURE2D_DESC desc{};
    back->GetDesc(&desc);
    screenW=desc.Width;screenH=desc.Height;
    Drain(ctx,false);
    ID3D11Texture2D* source=back;
    if(LayoutOf(desc.Format)==Layout::none) {
        if(!refusedLogged)Log("SMOKECAP the back buffer's format %u is not read: no pictures",static_cast<unsigned>(desc.Format));
        refusedLogged=true;state=State::done;hideOverride.store(-1,std::memory_order_release);
        scaleOverride.store(-1,std::memory_order_release);source=nullptr;
    } else if(desc.SampleDesc.Count>1) {
        source=Resolve(device,ctx,back,desc);
        if(!source && !refusedLogged)Log("SMOKECAP the multisampled back buffer cannot be resolved: no pictures");
        if(!source){refusedLogged=true;state=State::done;hideOverride.store(-1,std::memory_order_release);
                    scaleOverride.store(-1,std::memory_order_release);}
    }
    if(source && state==State::armed && hold) {
        int held=0;Slot* oldest=nullptr;
        for(Slot& s:pool)if(s.held){++held;if(!oldest || s.present<oldest->present)oldest=&s;}
        if(held>=kPre && oldest)oldest->held=false;
        if(Slot* s=FreeSlot(device,desc.Width,desc.Height,desc.Format)){Copy(ctx,source,*s);s->held=true;}
    } else if(source && state==State::post) {
        if(presents==deathPresent) {   // the held ones are the Presents before it
            for(Slot& s:pool)if(s.held){s.held=false;s.pending=true;s.rel=static_cast<int>(s.present)-static_cast<int>(deathPresent);}
        }
        const int rel=static_cast<int>(presents-deathPresent);
        const unsigned long long now=GameFrame(),since=now>deathFrame ? now-deathFrame : 0;
        bool take=since<=kDenseFrames;
        if(!take && since%kSparseFrames==0 && since!=lastSparse){take=true;lastSparse=since;}
        if(take) {
            if(Slot* s=FreeSlot(device,desc.Width,desc.Height,desc.Format)) {
                Copy(ctx,source,*s);
                s->pending=true;s->rel=rel;
            } else Log("SMOKECAP no free staging texture: rel %d lost",rel);
        }
        if(since>=kPostFrames) {
            Drain(ctx,true);
            NextStep();
        }
    }
    ctx->Release();
    device->Release();
    back->Release();
}

void OnPresent(void* chain) noexcept {
    AcquireSRWLockExclusive(&capLock);
    PresentLocked(static_cast<IDXGISwapChain*>(chain));
    ReleaseSRWLockExclusive(&capLock);
}

// The strip's vertices sampled to kPts (position, alpha) before the lock: a bad read faults here, not under it.
struct Sample { int n=0; float p[kPts][4]; };
bool SampleVerts(const void* verts,unsigned long long n,Sample* out) noexcept {
    const int count=n>static_cast<unsigned long long>(kPts) ? kPts : static_cast<int>(n);
    __try {
        for(int i=0;i<count;++i) {
            const unsigned long long k=count<=1 ? 0 : static_cast<unsigned long long>(i)*(n-1)/static_cast<unsigned long long>(count-1);
            const auto* v=reinterpret_cast<const float*>(static_cast<const unsigned char*>(verts)+k*kVertexBytes);
            out->p[i][0]=v[0];out->p[i][1]=v[1];out->p[i][2]=v[2];out->p[i][3]=v[7];
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
    out->n=count;
    return true;
}

void StripLocked(const unsigned char* b,const Sample& sample,unsigned long long n,bool dead) noexcept {
    if(state!=State::armed && state!=State::post)return;
    if(!submitLogged){submitLogged=true;Log("SMOKECAP strip submit on thread %lu",GetCurrentThreadId());}
    Rocket* r=RocketOf(b,dead);
    if(!r)return;
    const unsigned at=presents+1;
    if(r->head<0 && shotOpen && !shotClaimed && GameFrame()<=shotFrame+(shotAnywhere ? kClaimAnywhere : kClaim)) {   // its first submit: the shot's round?
        float nearest=1e9f;
        for(int i=0;i<sample.n && !shotAnywhere;++i) {
            const float dx=sample.p[i][0]-shotFrom[0],dy=sample.p[i][1]-shotFrom[1],dz=sample.p[i][2]-shotFrom[2];
            nearest=std::fmin(nearest,std::sqrt(dx*dx+dy*dy+dz*dz));
        }
        if(shotAnywhere && sample.n>0) {
            r->probe=true;shotClaimed=true;
            Log("SMOKECAP shot %d's round is %p (first smoke submit %llu game frames after the shot, at (%.0f %.0f %.0f): its own start)",
                shots,static_cast<const void*>(b),GameFrame()-shotFrame,static_cast<double>(sample.p[0][0]),
                static_cast<double>(sample.p[0][1]),static_cast<double>(sample.p[0][2]));
            if(shotAimed) {
                for(int k=0;k<3;++k)skyOffset[k]=sample.p[0][k]-shotAim[k];
                skyKnown=true;
                Log("SMOKECAP the stock round starts (%.0f %.0f %.0f) m from where it was made: the next shots placed to keep that flight on the screen",
                    static_cast<double>(skyOffset[0]),static_cast<double>(skyOffset[1]),static_cast<double>(skyOffset[2]));
            }
            RocketWatch(b);
            RocketWatchSay("claimed");
        } else if(!shotAnywhere && nearest<=kClaimReach) {
            r->probe=true;shotClaimed=true;
            Log("SMOKECAP shot %d's round is %p (first smoke submit %llu game frames after the shot, %.1f m from its start)",shots,
                static_cast<const void*>(b),GameFrame()-shotFrame,static_cast<double>(nearest));
            RocketWatch(b);
            RocketWatchSay("claimed");
        }
    }
    const bool firstDead=dead && !r->dead;
    r->seen=at;
    r->dead=r->dead || dead;
    if(r->head>=0 && r->h[r->head].present==at)return;   // one a Present (a second view's submit the same)
    r->head=(r->head+1)%kHist;
    Hist& h=r->h[r->head];
    h=Hist{};
    h.present=at;h.frame=GameFrame();h.total=n;h.dead=dead;
    std::memcpy(h.p,sample.p,sizeof(h.p));
    h.n=sample.n;
    if(firstDead && r->probe)RocketWatchSay("first drawn dead");
    if(!firstDead || !r->probe || state!=State::armed)return;
    shotOpen=false;   // this shot is settled, taken or not: the next one may go
    if(at<switchAt+kSettle){Log("SMOKECAP round %p died %u Presents after the switch: not taken",static_cast<const void*>(b),at-switchAt);return;}
    float vp[16];
    int inside=0;float span=0.0f;
    if(LastViewProj(vp) && screenW && screenH)OnScreen(h,vp,screenW,screenH,&inside,&span);
    if(inside<kMinOnScreen || span<kMinSpan) {
        Log("SMOKECAP round %p died off the screen (%d of %d smoke points inside, %.0f px): not taken",static_cast<const void*>(b),
            inside,h.n,span);
        return;
    }
    CropAt(h,vp,screenW,screenH);
    int held=0;
    for(const Slot& s:pool)held+=s.held ? 1 : 0;
    chosen=static_cast<int>(r-&rockets[0]);
    deathPresent=at;deathFrame=h.frame;lastSparse=~0ULL;
    state=State::post;
    Log("SMOKECAP step %d: round %p died at game frame %llu (Present %u), %d smoke points on the screen over %.0f px, %d held before it; "
        "pictures cropped to (%ld %ld)-(%ld %ld)",step,static_cast<const void*>(b),h.frame,at,inside,span,held,cropX0,cropY0,cropX1,cropY1);
}
}  // namespace

bool Install() noexcept {
    if(!SwapFlipProbePresent(&OnPresent)){Log("SMOKECAP the Present cannot be hooked: no pictures");return false;}
    const HANDLE t=CreateThread(nullptr,0,&Writer,nullptr,0,nullptr);
    if(!t){Log("SMOKECAP the writer thread cannot start: no pictures");return false;}
    CloseHandle(t);
    Log("SMOKECAP installed: pictures around the probe's own RocketBullet01's death for %d steps of SmokeProbeHide / TrailShrinkScale when SmokeProbe and SmokeProbeCapture are on",kStepCount);
    return true;
}

void Strip(const unsigned char* rocket,int strip,const void* verts,unsigned long long n,bool dead) noexcept {
    if(strip!=0 || !verts || !n || hideOverride.load(std::memory_order_acquire)<0)return;
    Sample sample;
    if(!SampleVerts(verts,n,&sample))return;
    AcquireSRWLockExclusive(&capLock);
    StripLocked(rocket,sample,n,dead);
    ReleaseSRWLockExclusive(&capLock);
}

bool ShotDue() noexcept {
    AcquireSRWLockExclusive(&capLock);
    bool due=false;
    if(state==State::armed && presents>=switchAt+kSettle) {
        if(shotOpen && GameFrame()>shotFrame+kShotWait) {
            Log("SMOKECAP shot %d: its round %s in %llu game frames: given up",shots,shotClaimed ? "did not die" : "was never seen",kShotWait);
            if(shotClaimed)RocketWatchSay("given up");
            shotOpen=false;
        }
        // The earlier shots' rounds gone first (no submit for kRecent Presents): their smoke is not in this step's pictures.
        bool lingers=false;
        for(const Rocket& r:rockets)lingers=lingers || (r.b && r.probe && r.seen+kRecent>=presents);
        if(lingers && GameFrame()<=switchFrame+kShotWait)due=false;
        else if(!shotOpen) {
            if(lingers)Log("SMOKECAP an earlier probe round still draws %llu game frames after the switch: shot anyway",GameFrame()-switchFrame);
            if(shots>=kMaxShots)NextStep();
            else due=true;
        }
    }
    ReleaseSRWLockExclusive(&capLock);
    return due;
}

void Fired(bool fired,const float* from,const float* aim) noexcept {
    AcquireSRWLockExclusive(&capLock);
    ++shots;
    shotFrame=GameFrame();shotOpen=fired;shotClaimed=false;shotAnywhere=fired && !from;
    shotAimed=fired && aim;
    if(fired && from)std::memcpy(shotFrom,from,sizeof(shotFrom));
    if(shotAimed)std::memcpy(shotAim,aim,sizeof(shotAim));
    ReleaseSRWLockExclusive(&capLock);
}

bool SkyOffset(float* out) noexcept {
    AcquireSRWLockExclusive(&capLock);
    const bool known=skyKnown;
    if(known)std::memcpy(out,skyOffset,sizeof(skyOffset));
    ReleaseSRWLockExclusive(&capLock);
    return known;
}

bool ShotFits(const float* aim,const float* offset) noexcept {
    float vp[16];
    AcquireSRWLockExclusive(&capLock);
    const float w=static_cast<float>(screenW),h=static_cast<float>(screenH);
    ReleaseSRWLockExclusive(&capLock);
    if(!(w>0.0f && h>0.0f) || !LastViewProj(vp))return false;
    const float mx=w*kFitMargin,my=h*kFitMargin;
    constexpr int kAlong=8;   // the flight's straight line sampled: its ends and the points between
    for(int i=0;i<=(offset ? kAlong : 0);++i) {
        const float t=static_cast<float>(i)/static_cast<float>(kAlong);
        float p[3]={aim[0],aim[1],aim[2]};
        if(offset)for(int k=0;k<3;++k)p[k]+=offset[k]*t;
        float sx,sy;
        if(!sight::ToScreen(vp,p,1.0f,w,h,&sx,&sy) || sx<mx || sy<my || sx>w-mx || sy>h-my)return false;
    }
    return true;
}

int ShrinkScale(int configured) noexcept {
    const int o=scaleOverride.load(std::memory_order_acquire);
    return o>=0 ? o : configured;
}

int Hide(int configured) noexcept {
    const int o=hideOverride.load(std::memory_order_acquire);
    return o>=0 ? o : configured;
}
}  // namespace crew::smokecap
