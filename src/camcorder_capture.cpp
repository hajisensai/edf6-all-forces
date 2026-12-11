// The camcorder's photos and recordings (src/camcorder_capture.h).
// Threads:
//  - game thread: Photo / Start / Stop post a request (under reqLock); Recording / Read.
//  - render thread (OnPresent, before the chain's Present): takes the requests, copies the region of the back buffer
//    (GetBuffer(0): the frame about to be shown, the HUD drawn) into a staging texture of a ring of kRing, and reads the
//    one copied kLag frames before (the GPU done with it) into memory; the pixels go to the worker as they are.
//  - worker (Worker, started at the first request): converts to top-down BGRA (alpha opaque), writes the PNG (WIC) or
//    feeds the MP4 (Media Foundation sink writer, H.264, hardware encoders allowed; RGB32 in, the sink writer's own
//    converter to the encoder's format).
// Its queue is bounded (kQueue): a recording frame that finds it full is dropped (counted, logged at the end), never
// waited for on the render thread.
#include "camcorder_capture.h"
#include "plugin_log.h"
#include "swap_flip.h"
#include "scope_lens.h"
#include "scope_pip_gpu.h"
#include "scene.h"
#include <wrl/client.h>
#include "edf41classes.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <d3d11.h>
#include <dxgi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <new>
#include <wincodec.h>

namespace crew::camcap {
namespace {
constexpr int kRing=3;          // staging textures
constexpr int kLag=2;           // frames between a copy and its read
constexpr int kQueue=8;         // the worker's items
constexpr ULONGLONG kTicks=10000000ULL;   // Media Foundation's 100 ns units a second

// The back buffer's pixel layouts read (anything else, or a multisampled buffer, is refused and logged).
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

// --- The worker's queue ---
enum class Kind : unsigned char { photo,begin,frame,finish };
struct Item {
    Kind kind=Kind::photo;
    Layout layout=Layout::none;
    int w=0,h=0,fps=0;
    LONGLONG qpc=0;
    unsigned char* pixels=nullptr;   // w*h*4, rows packed (owned: delete[])
    wchar_t path[MAX_PATH]={};
};
Item queue[kQueue];
int queueHead=0,queueCount=0;
SRWLOCK queueLock=SRWLOCK_INIT;
CONDITION_VARIABLE queueReady=CONDITION_VARIABLE_INIT;
std::atomic<bool> workerStarted{false};
// The game is shutting down (Shutdown below): the render thread captures no more; the worker sets `closed` when it has
// written what was queued and finalised the recording.
std::atomic<bool> closing{false};
HANDLE closed=nullptr;

// Hands `item` to the worker (its pixels with it); false: the queue is full (the caller still owns the pixels).
bool Push(Item& item) noexcept {
    AcquireSRWLockExclusive(&queueLock);
    const bool room=queueCount<kQueue;
    if(room){queue[(queueHead+queueCount)%kQueue]=item;++queueCount;}
    ReleaseSRWLockExclusive(&queueLock);
    if(room){WakeConditionVariable(&queueReady);item.pixels=nullptr;}
    return room;
}
Item Pop() noexcept {
    AcquireSRWLockExclusive(&queueLock);
    while(queueCount==0)SleepConditionVariableSRW(&queueReady,&queueLock,INFINITE,0);
    Item out=queue[queueHead];
    queue[queueHead].pixels=nullptr;
    queueHead=(queueHead+1)%kQueue;--queueCount;
    ReleaseSRWLockExclusive(&queueLock);
    return out;
}

// --- The game thread's view ---
struct Request {
    bool photo=false; camcorder::Share photoShare{};
    bool start=false; camcorder::Share recShare{}; int fps=30;
    bool stop=false;
};
Request request{};
SRWLOCK reqLock=SRWLOCK_INIT;
std::atomic<bool> recOn{false};      // the game thread's recording (cleared by the render thread when it ends one)
bool recPip=false;                   // game thread
ULONGLONG recStartMs=0;              // game thread
std::atomic<int> saved{0};
std::atomic<ULONGLONG> savedAt{0};
std::atomic<bool> installed{false};

void Saved(int result) noexcept {
    saved.store(result,std::memory_order_release);
    savedAt.store(GetTickCount64(),std::memory_order_release);
}

// --- The worker ---
// Top-down BGRA with an opaque alpha, in place.
void ToBgra(unsigned char* p,int w,int h,Layout layout) noexcept {
    const std::size_t n=static_cast<std::size_t>(w)*static_cast<std::size_t>(h);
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
    if(SUCCEEDED(hr))hr=frame->SetSize(static_cast<UINT>(it.w),static_cast<UINT>(it.h));
    WICPixelFormatGUID format=GUID_WICPixelFormat32bppBGRA;
    if(SUCCEEDED(hr))hr=frame->SetPixelFormat(&format);
    if(SUCCEEDED(hr) && format!=GUID_WICPixelFormat32bppBGRA)hr=E_FAIL;   // the PNG encoder takes BGRA as it is
    const UINT stride=static_cast<UINT>(it.w)*4u;
    if(SUCCEEDED(hr))hr=frame->WritePixels(static_cast<UINT>(it.h),stride,stride*static_cast<UINT>(it.h),it.pixels);
    if(SUCCEEDED(hr))hr=frame->Commit();
    if(SUCCEEDED(hr))hr=encoder->Commit();
    if(frame)frame->Release();
    if(encoder)encoder->Release();
    if(stream)stream->Release();
    if(factory)factory->Release();
    if(FAILED(hr))Log("CAMERA photo %ls not written (0x%08X)",it.path,static_cast<unsigned>(hr));
    else Log("CAMERA photo %ls (%dx%d)",it.path,it.w,it.h);
    return SUCCEEDED(hr);
}

// The recording being written (worker only).
struct Writer {
    IMFSinkWriter* sink=nullptr;
    DWORD stream=0;
    int w=0,h=0,fps=0;
    LONGLONG firstQpc=0;
    unsigned frames=0,failed=0;
    wchar_t path[MAX_PATH]={};
};
Writer writer;
LONGLONG qpcFreq=0;

HRESULT VideoType(IMFMediaType** out,const GUID& subtype,int w,int h,int fps) noexcept {
    IMFMediaType* t=nullptr;
    HRESULT hr=MFCreateMediaType(&t);
    if(SUCCEEDED(hr))hr=t->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video);
    if(SUCCEEDED(hr))hr=t->SetGUID(MF_MT_SUBTYPE,subtype);
    if(SUCCEEDED(hr))hr=t->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive);
    if(SUCCEEDED(hr))hr=MFSetAttributeSize(t,MF_MT_FRAME_SIZE,static_cast<UINT32>(w),static_cast<UINT32>(h));
    if(SUCCEEDED(hr))hr=MFSetAttributeRatio(t,MF_MT_FRAME_RATE,static_cast<UINT32>(fps),1);
    if(SUCCEEDED(hr))hr=MFSetAttributeRatio(t,MF_MT_PIXEL_ASPECT_RATIO,1,1);
    if(FAILED(hr) && t){t->Release();t=nullptr;}
    *out=t;
    return hr;
}

void Close(Writer& wr,bool finish) noexcept {
    if(!wr.sink)return;
    const HRESULT hr=finish ? wr.sink->Finalize() : E_ABORT;
    wr.sink->Release();
    Log("CAMERA recording %ls: %u frames %dx%d at %d fps, %u not written, %s (0x%08X)",wr.path,wr.frames,wr.w,wr.h,wr.fps,
        wr.failed,SUCCEEDED(hr) ? "finished" : "not finished",static_cast<unsigned>(hr));
    Saved(SUCCEEDED(hr) && wr.frames>0 ? 2 : -1);
    wr=Writer{};
}

void Begin(const Item& it) noexcept {
    Close(writer,true);
    IMFAttributes* attrs=nullptr;
    IMFSinkWriter* sink=nullptr;
    IMFMediaType* outType=nullptr;
    IMFMediaType* inType=nullptr;
    DWORD stream=0;
    HRESULT hr=MFCreateAttributes(&attrs,1);
    if(SUCCEEDED(hr))hr=attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS,TRUE);
    if(SUCCEEDED(hr))hr=MFCreateSinkWriterFromURL(it.path,nullptr,attrs,&sink);
    if(SUCCEEDED(hr))hr=VideoType(&outType,MFVideoFormat_H264,it.w,it.h,it.fps);
    if(SUCCEEDED(hr))hr=outType->SetUINT32(MF_MT_AVG_BITRATE,camcorder::BitRate(it.w,it.h,it.fps));
    if(SUCCEEDED(hr))hr=sink->AddStream(outType,&stream);
    if(SUCCEEDED(hr))hr=VideoType(&inType,MFVideoFormat_RGB32,it.w,it.h,it.fps);
    // A positive stride: the rows top-down (RGB32's default is bottom-up).
    if(SUCCEEDED(hr))hr=inType->SetUINT32(MF_MT_DEFAULT_STRIDE,static_cast<UINT32>(it.w*4));
    if(SUCCEEDED(hr))hr=sink->SetInputMediaType(stream,inType,nullptr);
    if(SUCCEEDED(hr))hr=sink->BeginWriting();
    if(inType)inType->Release();
    if(outType)outType->Release();
    if(attrs)attrs->Release();
    if(FAILED(hr)) {
        if(sink)sink->Release();
        Log("CAMERA recording %ls could not start (0x%08X, %dx%d at %d fps)",it.path,static_cast<unsigned>(hr),it.w,it.h,it.fps);
        Saved(-1);
        return;
    }
    writer.sink=sink;writer.stream=stream;writer.w=it.w;writer.h=it.h;writer.fps=it.fps;writer.firstQpc=0;
    std::memcpy(writer.path,it.path,sizeof(writer.path));
    Log("CAMERA recording %ls: %dx%d at %d fps, %u bit/s",it.path,it.w,it.h,it.fps,camcorder::BitRate(it.w,it.h,it.fps));
}

void Frame(const Item& it) noexcept {
    if(!writer.sink || it.w!=writer.w || it.h!=writer.h)return;
    if(!writer.firstQpc)writer.firstQpc=it.qpc;
    const DWORD bytes=static_cast<DWORD>(it.w)*static_cast<DWORD>(it.h)*4u;
    IMFMediaBuffer* buffer=nullptr;
    IMFSample* sample=nullptr;
    HRESULT hr=MFCreateMemoryBuffer(bytes,&buffer);
    BYTE* data=nullptr;
    if(SUCCEEDED(hr))hr=buffer->Lock(&data,nullptr,nullptr);
    if(SUCCEEDED(hr)){std::memcpy(data,it.pixels,bytes);buffer->Unlock();hr=buffer->SetCurrentLength(bytes);}
    if(SUCCEEDED(hr))hr=MFCreateSample(&sample);
    if(SUCCEEDED(hr))hr=sample->AddBuffer(buffer);
    const auto time=static_cast<LONGLONG>(static_cast<double>(it.qpc-writer.firstQpc)*static_cast<double>(kTicks)/
                                          static_cast<double>(qpcFreq));
    if(SUCCEEDED(hr))hr=sample->SetSampleTime(time);
    if(SUCCEEDED(hr))hr=sample->SetSampleDuration(static_cast<LONGLONG>(kTicks/static_cast<ULONGLONG>(writer.fps)));
    if(SUCCEEDED(hr))hr=writer.sink->WriteSample(writer.stream,sample);
    if(sample)sample->Release();
    if(buffer)buffer->Release();
    if(SUCCEEDED(hr))++writer.frames;else ++writer.failed;
}

DWORD WINAPI Worker(void*) noexcept {
    const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    const HRESULT mf=MFStartup(MF_VERSION);
    Log("CAMERA writer thread: COM 0x%08X, Media Foundation 0x%08X",static_cast<unsigned>(com),static_cast<unsigned>(mf));
    for(;;) {
        Item it=Pop();
        if(it.pixels && it.kind!=Kind::begin)ToBgra(it.pixels,it.w,it.h,it.layout);
        switch(it.kind) {
        case Kind::photo: Saved(SUCCEEDED(com) && WritePng(it) ? 1 : -1); break;
        case Kind::begin:
            if(FAILED(mf)){Log("CAMERA recording: Media Foundation did not start (0x%08X)",static_cast<unsigned>(mf));Saved(-1);}
            else Begin(it);
            break;
        case Kind::frame: Frame(it); break;
        case Kind::finish:
            Close(writer,true);
            if(closing.load(std::memory_order_acquire) && closed)SetEvent(closed);
            break;
        }
        delete[] it.pixels;
    }
}

void StartWorker() noexcept {
    if(workerStarted.exchange(true,std::memory_order_acq_rel))return;
    LARGE_INTEGER f;QueryPerformanceFrequency(&f);qpcFreq=f.QuadPart;
    closed=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    const HANDLE t=CreateThread(nullptr,0,&Worker,nullptr,0,nullptr);
    if(!t){Log("CAMERA the writer thread could not start (%lu): no photo / recording",GetLastError());return;}
    CloseHandle(t);
}

// <the game's folder>\Captures\EDF6_<date>_<time>.<ext>; false: no folder.
bool CapturePath(wchar_t* out,const wchar_t* ext) noexcept {
    wchar_t dir[MAX_PATH];
    const DWORD n=GetModuleFileNameW(nullptr,dir,MAX_PATH);
    if(!n || n>=MAX_PATH)return false;
    wchar_t* slash=wcsrchr(dir,L'\\');
    if(!slash)return false;
    slash[1]=L'\0';
    if(wcscat_s(dir,L"Captures")!=0)return false;
    if(!CreateDirectoryW(dir,nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS) {
        Log("CAMERA the folder %ls cannot be made (%lu)",dir,GetLastError());
        return false;
    }
    SYSTEMTIME t;GetLocalTime(&t);
    return std::swprintf(out,MAX_PATH,L"%ls\\EDF6_%04u%02u%02u_%02u%02u%02u_%03u.%ls",dir,t.wYear,t.wMonth,t.wDay,t.wHour,
                         t.wMinute,t.wSecond,t.wMilliseconds,ext)>0;
}

// --- The render thread ---
struct Slot {
    ID3D11Texture2D* tex=nullptr;
    int w=0,h=0;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    bool pending=false;
    Kind kind=Kind::photo;
    LONGLONG qpc=0;
    unsigned frame=0;               // the Present it was copied at
    wchar_t path[MAX_PATH]={};
};
Slot ring[kRing];
unsigned presents=0;
struct Rec {
    bool active=false,stopping=false;
    camcorder::Share share{};
    int fps=30;
    int rect[4]={};                 // fixed at the start
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    std::int64_t next=0,period=0;
    unsigned dropped=0;
    // Its Presents and the frames taken from them: a short file shows whether the game presented few frames (a stall:
    // each slow Present is due and taken, FrameDue) or the capture lost them (dropped).
    unsigned presents=0,taken=0;
};
Rec rec;
bool refusedLogged=false;

void Release(Slot& s) noexcept { if(s.tex){s.tex->Release();s.tex=nullptr;} s.pending=false; }

// A free slot with a staging texture of w x h `format`; nullptr: none (all in flight, or no texture).
Slot* FreeSlot(ID3D11Device* device,int w,int h,DXGI_FORMAT format) noexcept {
    for(Slot& s:ring) {
        if(s.pending)continue;
        if(!s.tex || s.w!=w || s.h!=h || s.format!=format) {
            Release(s);
            D3D11_TEXTURE2D_DESC d{};
            d.Width=static_cast<UINT>(w);d.Height=static_cast<UINT>(h);d.MipLevels=1;d.ArraySize=1;d.Format=format;
            d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(FAILED(device->CreateTexture2D(&d,nullptr,&s.tex)) || !s.tex){s.tex=nullptr;return nullptr;}
            s.w=w;s.h=h;s.format=format;
        }
        return &s;
    }
    return nullptr;
}

// The slots copied kLag Presents ago (or all of them: `all`), read into memory and handed to the worker.
void Drain(ID3D11DeviceContext* ctx,bool all) noexcept {
    for(Slot& s:ring) {
        if(!s.pending || (!all && presents-s.frame<static_cast<unsigned>(kLag)))continue;
        s.pending=false;
        D3D11_MAPPED_SUBRESOURCE m{};
        if(FAILED(ctx->Map(s.tex,0,D3D11_MAP_READ,0,&m))) {
            if(s.kind==Kind::photo)Saved(-1);else ++rec.dropped;
            continue;
        }
        const std::size_t row=static_cast<std::size_t>(s.w)*4;
        unsigned char* const pixels=new(std::nothrow) unsigned char[row*static_cast<std::size_t>(s.h)];
        if(pixels)for(int y=0;y<s.h;++y)std::memcpy(pixels+row*static_cast<std::size_t>(y),static_cast<const unsigned char*>(m.pData)+static_cast<std::size_t>(m.RowPitch)*static_cast<std::size_t>(y),row);
        ctx->Unmap(s.tex,0);
        if(!pixels){if(s.kind==Kind::photo)Saved(-1);else ++rec.dropped;continue;}
        Item it;
        it.kind=s.kind;it.layout=LayoutOf(s.format);it.w=s.w;it.h=s.h;it.qpc=s.qpc;it.pixels=pixels;
        std::memcpy(it.path,s.path,sizeof(it.path));
        if(!Push(it)) {
            delete[] it.pixels;
            if(s.kind==Kind::photo){Log("CAMERA photo dropped: the writer is behind");Saved(-1);}
            else ++rec.dropped;
        }
    }
}
bool VideoPending() noexcept {
    for(const Slot& s:ring)if(s.pending && s.kind==Kind::frame)return true;
    return false;
}

// The region `share` of the back buffer `desc` (resolved: one sample) in pixels; false (logged once): a buffer not read.
bool Region(const D3D11_TEXTURE2D_DESC& desc,const camcorder::Share& share,int* rect) noexcept {
    if(LayoutOf(desc.Format)==Layout::none) {
        if(!refusedLogged)Log("CAMERA the back buffer (format %u) is not read: no photo / recording",
                              static_cast<unsigned>(desc.Format));
        refusedLogged=true;
        return false;
    }
    return camcorder::PixelRect(share,static_cast<int>(desc.Width),static_cast<int>(desc.Height),rect);
}

// A multisampled back buffer is resolved into a one-sample texture of its size and format (render thread) before it is
// copied: CopySubresourceRegion cannot read a multisampled source into a staging texture. The texture is kept for the next
// Present while the buffer's size and format stay. nullptr: it could not be made.
using Microsoft::WRL::ComPtr;
ComPtr<ID3D11Texture2D> resolved;
ID3D11Device* resolvedDevice=nullptr;   // identity only, while the texture keeps the device alive
D3D11_TEXTURE2D_DESC resolvedDesc{};
ID3D11Texture2D* Resolve(ID3D11Device* device,ID3D11DeviceContext* ctx,ID3D11Texture2D* back,const D3D11_TEXTURE2D_DESC& desc) noexcept {
    if(!resolved || resolvedDevice!=device || resolvedDesc.Width!=desc.Width || resolvedDesc.Height!=desc.Height || resolvedDesc.Format!=desc.Format) {
        resolved.Reset();
        D3D11_TEXTURE2D_DESC d{};
        d.Width=desc.Width;d.Height=desc.Height;d.MipLevels=1;d.ArraySize=1;d.Format=desc.Format;
        d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(device->CreateTexture2D(&d,nullptr,&resolved)) || !resolved){resolved=nullptr;return nullptr;}
        resolvedDesc=d;resolvedDevice=device;
    }
    DXGI_FORMAT typed=desc.Format;   // ResolveSubresource wants a format that is not typeless
    switch(desc.Format) {
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: typed=DXGI_FORMAT_B8G8R8A8_UNORM; break;
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: typed=DXGI_FORMAT_B8G8R8X8_UNORM; break;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: typed=DXGI_FORMAT_R8G8B8A8_UNORM; break;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: typed=DXGI_FORMAT_R10G10B10A2_UNORM; break;
    default: break;
    }
    ctx->ResolveSubresource(resolved.Get(),0,back,0,typed);
    return resolved.Get();
}

void Copy(ID3D11DeviceContext* ctx,ID3D11Texture2D* back,Slot& s,const int* rect,Kind kind,LONGLONG qpc) noexcept {
    const D3D11_BOX box{static_cast<UINT>(rect[0]),static_cast<UINT>(rect[1]),0,static_cast<UINT>(rect[0]+rect[2]),
                        static_cast<UINT>(rect[1]+rect[3]),1};
    ctx->CopySubresourceRegion(s.tex,0,0,0,0,back,0,&box);
    s.pending=true;s.kind=kind;s.qpc=qpc;s.frame=presents;
}

void EndRecording(const char* why) noexcept {
    rec.stopping=true;
    Log("CAMERA recording ends: %s (%u Presents, %u frames taken, %u dropped so far)",why ? why : "stop asked",rec.presents,
        rec.taken,rec.dropped);
    recOn.store(false,std::memory_order_release);
}

// Render thread only. Viewport 3's native composite is complete at this point, but the game's HUD
// and the plugin's HUD have yet to run. Keep just the inset on the GPU, never a back-buffer reference.
// With MSAA, a partial copy is illegal: keep the resolve and draw the inset through a scissor.
struct Inset {
    ComPtr<ID3D11Texture2D> pixels;
    ID3D11Device* device=nullptr;  // identity only
    void* chain=nullptr;
    int rect[4]{};
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    bool msaa=false,pending=false;
};
Inset inset;
scopepip::LensCompositor insetPass;
bool insetError=false;

void KeepInset(void* chainPtr,ID3D11DeviceContext* ctx,const float* share) noexcept {
    inset.pending=false;
    if(!chainPtr || !ctx || closing.load(std::memory_order_acquire))return;
    ComPtr<ID3D11Texture2D> back;
    auto* const chain=static_cast<IDXGISwapChain*>(chainPtr);
    if(FAILED(chain->GetBuffer(0,IID_PPV_ARGS(&back))) || !back)return;
    D3D11_TEXTURE2D_DESC desc{};
    back->GetDesc(&desc);
    int rect[4];
    if(!Region(desc,{share[0],share[1],share[2],share[3]},rect))return;
    ComPtr<ID3D11Device> device;
    back->GetDevice(&device);
    const bool msaa=desc.SampleDesc.Count>1;
    if(msaa) {
        if(!Resolve(device.Get(),ctx,back.Get(),desc))return;
        inset.pixels.Reset();
    } else {
        if(!inset.pixels || inset.device!=device.Get() || inset.format!=desc.Format ||
           inset.rect[2]!=rect[2] || inset.rect[3]!=rect[3]) {
            inset.pixels.Reset();
            D3D11_TEXTURE2D_DESC d{};
            d.Width=static_cast<UINT>(rect[2]);d.Height=static_cast<UINT>(rect[3]);
            d.Format=desc.Format;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_DEFAULT;
            if(FAILED(device->CreateTexture2D(&d,nullptr,&inset.pixels)))return;
        }
        const D3D11_BOX box{static_cast<UINT>(rect[0]),static_cast<UINT>(rect[1]),0,static_cast<UINT>(rect[0]+rect[2]),
                            static_cast<UINT>(rect[1]+rect[3]),1};
        ctx->CopySubresourceRegion(inset.pixels.Get(),0,0,0,0,back.Get(),0,&box);
    }
    std::memcpy(inset.rect,rect,sizeof(rect));
    inset.device=device.Get();inset.chain=chainPtr;inset.format=desc.Format;inset.msaa=msaa;inset.pending=true;
}

void RestoreInset(ID3D11DeviceContext* ctx,ID3D11Texture2D* back,const D3D11_TEXTURE2D_DESC& desc) noexcept {
    const int* r=inset.rect;
    if(desc.Format!=inset.format || inset.msaa!=(desc.SampleDesc.Count>1) ||
       r[0]+r[2]>static_cast<int>(desc.Width) || r[1]+r[3]>static_cast<int>(desc.Height))return;
    if(inset.msaa) {
        if(!insetPass.RestoreInset(ctx,back,resolved.Get(),r) && !insetError) {
            insetError=true;
            Log("CAMERA the MSAA inset cannot be restored above the HUD");
        }
    } else ctx->CopySubresourceRegion(back,0,static_cast<UINT>(r[0]),static_cast<UINT>(r[1]),0,inset.pixels.Get(),0,nullptr);
}

void OnPresent(void* chainPtr) noexcept {
    ++presents;
    if(closing.load(std::memory_order_acquire))return;   // the game is shutting down: the worker is finishing the file
    Request r;
    AcquireSRWLockExclusive(&reqLock);
    r=request;request=Request{};
    ReleaseSRWLockExclusive(&reqLock);
    const bool busy=r.photo || r.start || rec.active || [](){for(const Slot& s:ring)if(s.pending)return true;return false;}();
    // Consume only the inset issued for this Present. Never paint over a pause menu, a split screen,
    // a closed inset or the first frame on a replacement swap chain.
    const bool restore=inset.pending && chainPtr==inset.chain && scopelens::PipShown() && !GamePaused();
    inset.pending=false;
    if(!restore && inset.chain) {
        inset=Inset{};
        insetPass.DiscardInset();
        if(!busy)resolved.Reset();
    }
    if(!busy && !r.stop && !restore)return;
    auto* const chain=static_cast<IDXGISwapChain*>(chainPtr);
    ID3D11Texture2D* back=nullptr;
    ID3D11Device* device=nullptr;
    ID3D11DeviceContext* ctx=nullptr;
    if(FAILED(chain->GetBuffer(0,IID_PPV_ARGS(&back))) || !back) {
        if(!refusedLogged)Log("CAMERA the swap chain's back buffer is not a Direct3D 11 texture: no photo / recording");
        refusedLogged=true;
        if(r.photo)Saved(-1);
        if(r.start || rec.active){rec=Rec{};recOn.store(false,std::memory_order_release);}
        return;
    }
    back->GetDevice(&device);
    device->GetImmediateContext(&ctx);
    D3D11_TEXTURE2D_DESC desc{};
    back->GetDesc(&desc);
    if(restore && inset.device==device)RestoreInset(ctx,back,desc);
    if(!busy && !r.stop){ctx->Release();device->Release();back->Release();return;}
    ID3D11Texture2D* source=back;   // what is read: the back buffer, or its resolve when it is multisampled
    if(desc.SampleDesc.Count>1) {
        source=Resolve(device,ctx,back,desc);
        if(!source) {
            if(!refusedLogged)Log("CAMERA the multisampled back buffer (format %u, %u samples) cannot be resolved: no photo / recording",
                                  static_cast<unsigned>(desc.Format),desc.SampleDesc.Count);
            refusedLogged=true;
            if(r.photo)Saved(-1);
            if(r.start || rec.active){rec=Rec{};recOn.store(false,std::memory_order_release);}
            ctx->Release();device->Release();back->Release();
            return;
        }
        desc.SampleDesc.Count=1;
    }
    LARGE_INTEGER now;QueryPerformanceCounter(&now);

    Drain(ctx,false);
    if(r.stop && rec.active && !rec.stopping)EndRecording(nullptr);
    if(r.start && rec.active) {   // the last recording still finishing: the new one waits for a later Present
        AcquireSRWLockExclusive(&reqLock);
        if(!request.start && !request.stop){request.start=true;request.recShare=r.recShare;request.fps=r.fps;}
        ReleaseSRWLockExclusive(&reqLock);
    } else if(r.start) {
        Rec next;
        next.share=r.recShare;next.fps=r.fps;next.format=desc.Format;
        Item begin;
        begin.kind=Kind::begin;begin.fps=r.fps;
        if(Region(desc,r.recShare,next.rect) && CapturePath(begin.path,L"mp4")) {
            begin.w=next.rect[2];begin.h=next.rect[3];
            LARGE_INTEGER f;QueryPerformanceFrequency(&f);
            next.period=f.QuadPart/r.fps;next.next=now.QuadPart;next.active=true;
            if(Push(begin))rec=next;
            else{Log("CAMERA recording not started: the writer is behind");Saved(-1);recOn.store(false,std::memory_order_release);}
        } else {Saved(-1);recOn.store(false,std::memory_order_release);}
    }
    if(rec.active && !rec.stopping) {
        ++rec.presents;
        if(static_cast<int>(desc.Width)<rec.rect[0]+rec.rect[2] || static_cast<int>(desc.Height)<rec.rect[1]+rec.rect[3] ||
           desc.Format!=rec.format)
            EndRecording("the screen's size or format changed");
        else if(camcorder::FrameDue(now.QuadPart,&rec.next,rec.period)) {
            if(Slot* s=FreeSlot(device,rec.rect[2],rec.rect[3],desc.Format)){Copy(ctx,source,*s,rec.rect,Kind::frame,now.QuadPart);++rec.taken;}
            else ++rec.dropped;
        }
    }
    if(r.photo) {
        int rect[4];
        Slot* s=nullptr;
        if(Region(desc,r.photoShare,rect) && (s=FreeSlot(device,rect[2],rect[3],desc.Format))!=nullptr && CapturePath(s->path,L"png"))
            Copy(ctx,source,*s,rect,Kind::photo,now.QuadPart);
        else Saved(-1);
    }
    if(rec.active && rec.stopping && !VideoPending()) {
        Item finish;finish.kind=Kind::finish;
        // The finish must reach the writer: the queue drains on its own thread, so a full one only delays it a Present.
        if(Push(finish))rec=Rec{};
    }
    ctx->Release();
    device->Release();
    back->Release();
}
}  // namespace

// The game's shutdown (edf41c::AtGameShutdown: the game thread, right before the application destructor, well before
// ExitProcess; not under the loader lock, where a thread could not be waited for): a recording going on is finished
// here. The render thread stops capturing; a finish goes after what the worker has queued, and the worker finalises
// the MP4 (and writes any photo queued first). Waited for a bounded time; the frames still in the staging ring are lost.
void Shutdown() noexcept {
    if(!workerStarted.load(std::memory_order_acquire) || !closed)return;
    closing.store(true,std::memory_order_release);
    Item finish;finish.kind=Kind::finish;
    for(int i=0;i<300 && !Push(finish);++i)Sleep(10);   // the worker drains its queue on its own thread
    const DWORD r=WaitForSingleObject(closed,10000);
    Log("CAMERA the game's shutdown: %s",r==WAIT_OBJECT_0 ? "the recording is finished" : "the writer did not finish in time");
}

bool Install() noexcept {
    if(installed.load(std::memory_order_acquire))return true;
    if(!SwapFlipBeforePresent(&OnPresent)){Log("CAMERA the Present cannot be hooked: no photo / recording");return false;}
    scopelens::SetPipBeforeHud(&KeepInset);
    installed.store(true,std::memory_order_release);
    edf41c::AtGameShutdown(&Shutdown);
    return true;
}

void Photo(const camcorder::Share& region) noexcept {
    if(!installed.load(std::memory_order_acquire)){Saved(-1);return;}
    StartWorker();
    AcquireSRWLockExclusive(&reqLock);
    request.photo=true;request.photoShare=region;
    ReleaseSRWLockExclusive(&reqLock);
}

void Start(const camcorder::Share& region,int fps) noexcept {
    if(!installed.load(std::memory_order_acquire)){Saved(-1);return;}
    StartWorker();
    const int f=fps<10 ? 10 : fps>60 ? 60 : fps;
    AcquireSRWLockExclusive(&reqLock);
    request.start=true;request.stop=false;request.recShare=region;request.fps=f;
    ReleaseSRWLockExclusive(&reqLock);
    recPip=!(region.x==camcorder::kWhole.x && region.y==camcorder::kWhole.y && region.w==camcorder::kWhole.w &&
             region.h==camcorder::kWhole.h);
    recStartMs=GetTickCount64();
    recOn.store(true,std::memory_order_release);
    Log("CAMERA recording requested: %s at %d fps",recPip ? "the picture-in-picture" : "the whole screen",f);
}

void Stop(const char* why) noexcept {
    AcquireSRWLockExclusive(&reqLock);
    request.stop=true;request.start=false;
    ReleaseSRWLockExclusive(&reqLock);
    if(recOn.exchange(false,std::memory_order_acq_rel))Log("CAMERA recording stop requested: %s",why);
}

bool Recording() noexcept { return recOn.load(std::memory_order_acquire); }
bool RecordingPip() noexcept { return recPip; }

Status Read() noexcept {
    Status s{};
    s.recording=Recording();
    s.seconds=s.recording ? static_cast<float>(GetTickCount64()-recStartMs)/1000.0f : 0.0f;
    s.saved=saved.load(std::memory_order_acquire);
    s.savedAt=savedAt.load(std::memory_order_acquire);
    return s;
}
}  // namespace crew::camcap
