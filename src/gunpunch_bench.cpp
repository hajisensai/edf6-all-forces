// The gun-punch bench (gunpunch_bench.h). Game thread: the steps, the trigger, the log of each frame. Render thread: the
// back buffer copied at the frames asked for, read kLag Presents later, shrunk and handed to the writer thread.
#include "gunpunch_bench.h"
#include "gunpunch_bench_logic.h"
#include "gun_punch.h"
#include "barrel_recoil.h"
#include "body506.h"
#include "camcorder.h"
#include "config.h"
#include "debug_spawn.h"
#include "debug_spawn_api.h"
#include "edf/weapon.h"
#include "edf_layout.h"
#include "frame_png.h"
#include "hud.h"
#include "layout.h"
#include "memory.h"
#include "objref.h"
#include "plugin_log.h"
#include "render_record.h"
#include "ride_native.h"
#include "scene.h"
#include "screen_view.h"
#include "sight.h"
#include "stores.h"
#include "swap_flip.h"
#include "vehicler_start_logic.h"
#include <atomic>
#include <cstdio>
#include <cwchar>
#include <new>
#include <string_view>
#include <dxgi.h>

namespace crew {
namespace {
using namespace punchbench;
using namespace ride_native;
constexpr std::size_t kSeatTrigger=0x2E4;                          // npcai.cpp kGunnerInputs: the primary trigger
constexpr std::size_t kHumanBusy=0x39C;                            // set: RideVehicle refuses (ride_native.h)
constexpr std::size_t kHumanSets=0x1970,kHumanSetCount=0x1980,kSetStride=0x150,kSetWeapon=0x40;   // npcai.cpp
constexpr std::size_t kHumanAimPitch=0x1230,kHumanAimYaw=0x1234;   // the look's target (npcai.cpp)
constexpr int kGuns=4;
constexpr float kAhead=30.0f,kApart=35.0f;   // m: the first vehicle off the player, each next one beyond the last
constexpr float kClear=30.0f;                // m the vehicles there already stand off a made one's point
constexpr float kFalling=0.05f;              // m a frame down: the range's own vehicles still drop onto the map
constexpr float kStill=0.003f;               // m a frame: the hull at rest
constexpr float kSetPitch=-0.05f;            // rad, negative up: every set fires alike, its round off far from the pictures
constexpr float kAimStill=2e-5f;             // rad a frame: the turret and the look at rest (0.07 deg/s)
constexpr int kOthers=96;

enum class Phase : unsigned char { idle,begin,find,ride,settle,before,fire,after,view,burst,finish };
struct Other { const unsigned char* v=nullptr;float at[3]={};ULONGLONG seen=0; };   // `v` never read through
struct Gun { unsigned char* weapon=nullptr; float calibre=0.0f; Ammo ammo; };
struct Bench {
    Phase phase=Phase::idle;
    ULONGLONG since=0;             // GameFrame the phase began
    Command cmd;
    char row[64]={};               // the row standing
    WeakRef vehicle;
    int seat=-1;
    Gun gun[kGuns];
    int guns=0;
    bool origin=false;
    float at[3]={},ahead[3]={};    // the first vehicle's point and the line the others stand on
    int placed=0;
    float hull[3]={};              // its hull's position last frame
    int still=0;
    float aim[4]={};int aimStill=0;
    Other other[kOthers];          // the vehicles of the map, where each last was
    ULONGLONG fell=0;              // GameFrame one of them last fell
    const void* made=nullptr;
    bool side=false;               // the side view worked out for this vehicle
    float eye[3]={},look[3]={};
    bool held=false;               // the script camera is ours
    int set=0,shots=0;
    ULONGLONG shotFrame=0;
    bool native=false;
} bench;

// The player's camera as the picture is projected from it (+0x220, after gun_shake.cpp's turn): the HUD's view-projection
// is built from the camera's own unshaken copy, so it cannot show the shake. Game thread.
constexpr unsigned kGhostCameraVt=0x1768C10;                       // CharacterGhostCamera (docs/camera-re.md)
constexpr std::size_t kCamTarget=0x360,kCamWorld=0x220;
float drawn[16]{};
bool hasDrawn=false;
void Drawn(void* camera,const int*,bool) noexcept {
    if(bench.phase!=Phase::burst || !camera)return;
    __try {
        const auto* const c=static_cast<const unsigned char*>(camera);
        if(At<const unsigned char*>(c,0)!=image+kGhostCameraVt || At<const unsigned char*>(c,kCamTarget)!=PlayerHuman())return;
        std::memcpy(drawn,c+kCamWorld,sizeof(drawn));
        hasDrawn=true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

// --- The pictures (under capLock where both threads read) ---
constexpr int kPool=8;
constexpr unsigned kLag=2;
struct Slot {
    ID3D11Texture2D* tex=nullptr;
    UINT w=0,h=0;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    bool pending=false;
    unsigned present=0;
    ULONGLONG frame=0;
    int set=0,want=0;
    long long rel=0;
    char name[96]={};
    bool onScreen=false;
    float sx=0.0f,sy=0.0f;         // the muzzle on the whole frame
};
struct Capture {
    bool on=false;
    int set=0,before=0,next=0;
    ULONGLONG lastBefore=0,shot=0;
    char name[64]={};              // <row>_<tag>
    float muzzle[3]={};
    const char* failed=nullptr;
};
SRWLOCK capLock=SRWLOCK_INIT;
Capture cap;
Slot pool[kPool];
ID3D11Texture2D* resolved=nullptr;
D3D11_TEXTURE2D_DESC resolvedDesc{};
unsigned presents=0;
std::FILE* meta=nullptr;
wchar_t outDir[MAX_PATH]={};
std::atomic<long> queued{0},written{0},lost{0};
std::atomic<bool> live{false};      // a command was given this mission: the steps and the Present do nothing before it

// One line of the log, written whole: the game thread's frames and the render thread's pictures share the file.
struct Line {
    char text[2048]={};
    std::size_t n=0;
    template<class... A> void Add(const char* format,A... a) noexcept {
        const int k=std::snprintf(text+n,sizeof(text)-n,format,a...);
        if(k>0)n=(std::min)(n+static_cast<std::size_t>(k),sizeof(text)-1);
    }
    void Number(float v) noexcept {
        if(std::isfinite(v))Add("%.6g",static_cast<double>(v));
        else Add("%s","null");
    }
    void Row(const char* key,const float* v,int count) noexcept {
        Add(",\"%s\":[",key);
        for(int i=0;i<count;++i){if(i)Add("%s",",");Number(v[i]);}
        Add("%s","]");
    }
    void Write() noexcept { Add("%s","}\n");if(meta)std::fputs(text,meta); }
};

struct Item {
    Item* next=nullptr;
    UINT w=0,h=0;
    unsigned char* pixels=nullptr;
    wchar_t path[MAX_PATH]={};
};
SRWLOCK queueLock=SRWLOCK_INIT;
CONDITION_VARIABLE queueReady=CONDITION_VARIABLE_INIT;
Item* queueHead=nullptr;
Item* queueTail=nullptr;

DWORD WINAPI Writer(void*) noexcept {
    const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    for(;;) {
        AcquireSRWLockExclusive(&queueLock);
        while(!queueHead)SleepConditionVariableSRW(&queueReady,&queueLock,INFINITE,0);
        Item* const it=queueHead;
        queueHead=it->next;
        if(!queueHead)queueTail=nullptr;
        ReleaseSRWLockExclusive(&queueLock);
        const HRESULT hr=SUCCEEDED(com) ? framepng::Write(it->path,it->w,it->h,it->pixels) : com;
        if(SUCCEEDED(hr))written.fetch_add(1,std::memory_order_relaxed);
        else{lost.fetch_add(1,std::memory_order_relaxed);Log("GUNPUNCH %ls not written (0x%08X)",it->path,static_cast<unsigned>(hr));}
        delete[] it->pixels;
        delete it;
        queued.fetch_sub(1,std::memory_order_acq_rel);
    }
}
void Push(Item* it) noexcept {
    queued.fetch_add(1,std::memory_order_acq_rel);
    AcquireSRWLockExclusive(&queueLock);
    if(queueTail)queueTail->next=it;
    else queueHead=it;
    queueTail=it;
    ReleaseSRWLockExclusive(&queueLock);
    WakeConditionVariable(&queueReady);
}

Slot* FreeSlot(ID3D11Device* device,const D3D11_TEXTURE2D_DESC& desc) noexcept {
    for(Slot& s:pool) {
        if(s.pending)continue;
        if(!s.tex || s.w!=desc.Width || s.h!=desc.Height || s.format!=desc.Format) {
            if(s.tex){s.tex->Release();s.tex=nullptr;}
            D3D11_TEXTURE2D_DESC d{};
            d.Width=desc.Width;d.Height=desc.Height;d.MipLevels=1;d.ArraySize=1;d.Format=desc.Format;
            d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(FAILED(device->CreateTexture2D(&d,nullptr,&s.tex)) || !s.tex){s.tex=nullptr;return nullptr;}
            s.w=desc.Width;s.h=desc.Height;s.format=desc.Format;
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
    ctx->ResolveSubresource(resolved,0,back,0,framepng::ResolveFormat(desc.Format));
    return resolved;
}
void Lost(const Slot& s,const char* why) noexcept {
    lost.fetch_add(1,std::memory_order_relaxed);
    Log("GUNPUNCH picture %s lost: %s",s.name,why);
}
// The copies kLag Presents old: read, shrunk, queued, their line in the log.
void Drain(ID3D11DeviceContext* ctx) noexcept {
    for(Slot& s:pool) {
        if(!s.pending || presents-s.present<kLag)continue;
        s.pending=false;
        const Box b=Crop(s.w,s.h);
        const UINT w=b.w*b.step,h=b.h*b.step;
        if(!w || !h){Lost(s,"the frame has no size");continue;}
        D3D11_MAPPED_SUBRESOURCE m{};
        if(FAILED(ctx->Map(s.tex,0,D3D11_MAP_READ,0,&m))){Lost(s,"the staging read failed");continue;}
        auto* const it=new(std::nothrow) Item;
        auto* const row=new(std::nothrow) unsigned char[static_cast<std::size_t>(w)*b.step*4u];
        if(it)it->pixels=new(std::nothrow) unsigned char[static_cast<std::size_t>(b.w)*b.h*4u];
        const bool room=it && row && it->pixels;
        if(room) {
            // One output row's sources at a time out of the mapped (uncached) memory, in the frame's format; then averaged.
            const auto layout=framepng::LayoutOf(s.format);
            const std::size_t bytes=static_cast<std::size_t>(w)*4u;
            const Box one{0,0,b.w,1,b.step};
            for(UINT y=0;y<b.h;++y) {
                for(UINT j=0;j<b.step;++j)
                    std::memcpy(row+bytes*j,static_cast<const unsigned char*>(m.pData)+static_cast<std::size_t>(m.RowPitch)*(b.y+y*b.step+j)+
                                static_cast<std::size_t>(b.x)*4u,bytes);
                framepng::ToBgra(row,static_cast<std::size_t>(w)*b.step,layout);
                Shrink(row,bytes,one,it->pixels+static_cast<std::size_t>(y)*b.w*4u);
            }
        }
        ctx->Unmap(s.tex,0);
        delete[] row;
        if(!room){if(it)delete[] it->pixels;delete it;Lost(s,"out of memory");continue;}
        it->w=b.w;it->h=b.h;
        std::swprintf(it->path,MAX_PATH,L"%ls\\%hs",outDir,s.name);
        {
            Line line;
            const float k=1.0f/static_cast<float>(b.step);
            line.Add("{\"k\":\"p\",\"set\":%d,\"name\":\"%s\",\"want\":%d,\"rel\":%lld,\"gf\":%llu,\"present\":%u,\"w\":%u,\"h\":%u,\"step\":%u",
                         s.set,s.name,s.want,s.rel,s.frame,s.present,b.w,b.h,b.step);
            if(s.onScreen)line.Add(",\"mx\":%.1f,\"my\":%.1f",(s.sx-static_cast<float>(b.x))*k,(s.sy-static_cast<float>(b.y))*k);
            line.Write();
        }
        Push(it);
    }
}
void PresentLocked(IDXGISwapChain* chain) noexcept {
    ++presents;
    bool pending=false;
    for(const Slot& s:pool)pending=pending || s.pending;
    const ULONGLONG now=GameFrame();
    int want=0,index=-1;
    bool take=false;
    if(cap.on && !cap.failed) {
        if(!cap.shot) {
            if(cap.before<kBeforeCount && (cap.before==0 || now>=cap.lastBefore+kBeforeGap)){take=true;want=cap.before-kBeforeCount;}
        } else if(now>=cap.shot && (index=Due(cap.next,static_cast<long long>(now-cap.shot)))>=0){take=true;want=kAfter[index];}
    }
    if(!take && !pending)return;
    ID3D11Texture2D* back=nullptr;
    if(FAILED(chain->GetBuffer(0,IID_PPV_ARGS(&back))) || !back){cap.failed="the back buffer is not a Direct3D 11 texture";return;}
    ID3D11Device* device=nullptr;
    ID3D11DeviceContext* ctx=nullptr;
    back->GetDevice(&device);
    device->GetImmediateContext(&ctx);
    D3D11_TEXTURE2D_DESC desc{};
    back->GetDesc(&desc);
    Drain(ctx);
    if(take) {
        ID3D11Texture2D* source=back;
        if(framepng::LayoutOf(desc.Format)==framepng::Layout::none){cap.failed="the back buffer's format is not read";source=nullptr;}
        else if(desc.SampleDesc.Count>1 && (source=Resolve(device,ctx,back,desc))==nullptr)cap.failed="the multisampled back buffer cannot be resolved";
        if(source) {
            Slot* const s=FreeSlot(device,desc);
            if(s) {
                ctx->CopyResource(s->tex,source);
                s->pending=true;s->present=presents;s->frame=now;s->set=cap.set;s->want=want;
                s->rel=cap.shot ? static_cast<long long>(now-cap.shot) : want;
                std::snprintf(s->name,sizeof(s->name),"%s_%s%02d.png",cap.name,want<0 ? "m" : "p",want<0 ? -want : want);
                float vp[16];
                s->onScreen=LastShownViewProj(vp) && sight::ToScreen(vp,cap.muzzle,1.0f,static_cast<float>(desc.Width),
                                                                     static_cast<float>(desc.Height),&s->sx,&s->sy);
            } else {
                lost.fetch_add(1,std::memory_order_relaxed);
                Log("GUNPUNCH picture %s %d lost: no free staging texture",cap.name,want);
            }
            if(cap.shot)cap.next=index+1;
            else{++cap.before;cap.lastBefore=now;}
        }
    }
    ctx->Release();
    device->Release();
    back->Release();
}
void OnPresent(void* chain) noexcept {
    if(!live.load(std::memory_order_acquire) || !chain)return;
    AcquireSRWLockExclusive(&capLock);
    PresentLocked(static_cast<IDXGISwapChain*>(chain));
    ReleaseSRWLockExclusive(&capLock);
}

// The folder, the log and the Present's callback, once a game process.
bool Open() noexcept {
    static bool tried=false,ok=false;
    if(tried)return ok;
    tried=true;
    if(Cfg().smokeProbe && Cfg().smokeProbeCapture){Log("GUNPUNCH FAILED the smoke capture holds the Present (SmokeProbeCapture=1)");return false;}
    wchar_t dir[MAX_PATH];
    const DWORD n=GetModuleFileNameW(nullptr,dir,MAX_PATH);
    wchar_t* const slash=n && n<MAX_PATH ? std::wcsrchr(dir,L'\\') : nullptr;
    if(!slash){Log("GUNPUNCH FAILED the game's folder is not known");return false;}
    slash[1]=0;
    wcscat_s(dir,L"Captures");
    CreateDirectoryW(dir,nullptr);
    SYSTEMTIME t;GetLocalTime(&t);
    std::swprintf(outDir,MAX_PATH,L"%ls\\gunpunch_%04u%02u%02u_%02u%02u%02u",dir,t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond);
    wchar_t path[MAX_PATH];
    std::swprintf(path,MAX_PATH,L"%ls\\bench.jsonl",outDir);
    if(!CreateDirectoryW(outDir,nullptr) || _wfopen_s(&meta,path,L"w")!=0 || !meta) {
        meta=nullptr;Log("GUNPUNCH FAILED %ls cannot be written",path);return false;
    }
    const HANDLE thread=CreateThread(nullptr,0,&Writer,nullptr,0,nullptr);
    if(!thread){Log("GUNPUNCH FAILED the writer thread did not start (%lu)",GetLastError());return false;}
    CloseHandle(thread);
    if(!SwapFlipProbePresent(&OnPresent)){Log("GUNPUNCH FAILED the Present cannot be hooked");return false;}
    bench.native=Matches(kRideVehicle,kRideSig,sizeof(kRideSig)) && Matches(kRideRelease,kRideReleaseSig,sizeof(kRideReleaseSig)) &&
                 Matches(kAnnounceRide,kAnnounceRideSig,sizeof(kAnnounceRideSig));
    if(!bench.native)Log("GUNPUNCH the ride's bytes are not the expected ones: no vehicle sets");
    Log("GUNPUNCH writing into %ls",outDir);
    ok=true;
    return ok;
}

// --- The game thread ---
void Go(Phase p) noexcept { bench.phase=p;bench.since=GameFrame(); }
ULONGLONG In() noexcept { return GameFrame()-bench.since; }
void CaptureOff() noexcept {
    AcquireSRWLockExclusive(&capLock);
    cap.on=false;
    ReleaseSRWLockExclusive(&capLock);
}
void ViewOff() noexcept {
    if(bench.held)CamcorderScriptOff();
    bench.held=false;
}
const char* VerbName() noexcept {
    return bench.cmd.verb==Verb::shot ? "shot" : bench.cmd.verb==Verb::burst ? "burst" : "foot";
}
void Fail(const char* why) noexcept {
    CaptureOff();
    ViewOff();
    Log("GUNPUNCH FAILED %s row=%s tag=%s: %s",VerbName(),bench.cmd.row[0] ? bench.cmd.row : "-",bench.cmd.tag,why);
    Go(Phase::idle);
}
void Done() noexcept {
    CaptureOff();
    Log("GUNPUNCH done %s row=%s tag=%s set=%d shots=%d",VerbName(),bench.cmd.row[0] ? bench.cmd.row : "-",bench.cmd.tag,bench.set,bench.shots);
    Go(Phase::idle);
}

std::wstring_view FileOf(const unsigned char* weapon) noexcept {
    std::size_t n=0;
    const wchar_t* const file=WeaponFile(weapon,&n);
    return file ? std::wstring_view(file,n) : std::wstring_view();
}
// The size the frame is set by: the gun's punch calibre, a gun outside the sample set by the same measure of its round.
float CalibreFor(const unsigned char* weapon) noexcept {
    const auto file=FileOf(weapon);
    const float speed=At<float>(weapon,kWeaponSpeed);
    const float sample=punch::CalibreOf(file,speed);
    return sample>0.0f ? sample : punch::Calibre(kick::Projectile(file,0.0f),speed*60.0f);
}
// The seat with a gun of the sample set (the first one), else the driver's with any gun the round table knows; up to
// kGuns of that seat's guns (a twin mount fires them in turn).
bool PickGuns(unsigned char* v) noexcept {
    bench.guns=0;bench.seat=-1;
    for(const bool sample:{true,false}) {
        const auto seats=sample ? static_cast<int>(edf::SeatCount(v)) : 1;
        for(int i=0;i<seats && bench.guns==0;++i) {
            const unsigned char* const seat=edf::SeatAt(v,static_cast<unsigned>(i));
            auto* const holders=At<unsigned char* const*>(seat,kSeatWeapons);
            const auto count=At<std::uint64_t>(seat,kSeatWeaponCount);
            if(!count || count>16 || !Readable(holders,count*8))continue;
            for(std::uint64_t k=0;k<count && bench.guns<kGuns;++k) {
                if(!Readable(holders[k],kHolderWeapon+8))continue;
                auto* const w=At<unsigned char*>(holders[k],kHolderWeapon);
                if(!w || !Readable(w,kWeaponAmmo+4) || At<std::int32_t>(w,kWeaponAmmo)<=0)continue;
                if(sample && !punch::Sample(FileOf(w)))continue;
                const float mm=CalibreFor(w);
                if(!(mm>0.0f))continue;
                Gun& g=bench.gun[bench.guns++];
                g=Gun{w,mm,{w,At<std::int32_t>(w,kWeaponAmmo)}};
                bench.seat=i;
            }
        }
        if(bench.guns)break;
    }
    return bench.guns>0;
}
bool PickHands(unsigned char* h) noexcept {
    bench.guns=0;bench.seat=-1;
    auto* const sets=At<unsigned char*>(h,kHumanSets);
    const auto count=At<std::uint64_t>(h,kHumanSetCount);
    if(!count || count>8 || !Readable(sets,count*kSetStride))return false;
    for(std::uint64_t i=0;i<count && i<2;++i) {
        auto* const entry=At<unsigned char**>(sets+i*kSetStride,kSetWeapon);
        if(!Readable(entry,8) || !*entry || !Readable(*entry,kWeaponAmmo+4))continue;
        unsigned char* const w=*entry;
        const std::int32_t left=At<std::int32_t>(w,kWeaponAmmo);
        if(left>0)bench.gun[bench.guns++]=Gun{w,CalibreFor(w),{w,left}};
    }
    return bench.guns>0;
}

// The stock ride (vehicler_start.cpp Ride, any seat). No C++ objects: the caller's __try.
bool Ride(unsigned char* h,unsigned char* v,int index) noexcept {
    auto* const ctrl=At<unsigned char*>(v,kSelfCtrl);
    if(!ctrl || !Readable(ctrl,12) || At<std::int32_t>(ctrl,8)<=0)return false;
    _InterlockedIncrement(reinterpret_cast<volatile long*>(ctrl+8));   // RideVehicle's own release takes it back
    SharedRef ref{v,ctrl};
    reinterpret_cast<RideFn>(image+kRideVehicle)(h,&ref,index);
    if(At<const void*>(h,kHumanRiding)!=v)return false;
    const auto* const seat=At<const unsigned char*>(h,kHumanSeat);
    if(seat && Readable(seat,kSeatKeyRow+4) && vstart::SetsSeatFlag(At<std::int32_t>(seat,kSeatKeyRow)))h[kHumanSeatFlag]=1;
    reinterpret_cast<AnnounceFn>(image+kAnnounceRide)(h);
    return true;
}

int RowOf(const char* id) noexcept {
    for(int i=0;i<debugspawn::kEntryCount;++i)if(!std::strcmp(debugspawn::kEntries[i].id,id))return i;
    return -1;
}
// Every vehicle the game steps, by its input (GunPunchBenchInput).
void See(const unsigned char* v) noexcept {
    const float* const p=reinterpret_cast<const float*>(v+kPosition);
    const ULONGLONG now=GameFrame();
    Other* free=nullptr;
    // A jet diving far off is no matter: the ground the bench uses is within 200 m of the player.
    const auto* const h=PlayerHuman();
    const float* const me=h ? reinterpret_cast<const float*>(h+kPosition) : p;
    const bool near_=(p[0]-me[0])*(p[0]-me[0])+(p[2]-me[2])*(p[2]-me[2])<200.0f*200.0f;
    for(Other& o:bench.other) {
        if(o.v==v) {
            if(near_ && o.at[1]-p[1]>kFalling)bench.fell=now;
            std::memcpy(o.at,p,12);o.seen=now;
            return;
        }
        if(!free && (!o.v || now-o.seen>120))free=&o;
    }
    if(!free)return;
    free->v=v;std::memcpy(free->at,p,12);free->seen=now;
    if(near_)bench.fell=now;   // a new one: a frame to tell whether it falls
}
bool Occupied(const float* p) noexcept {
    const ULONGLONG now=GameFrame();
    for(const Other& o:bench.other) {
        if(!o.v || now-o.seen>120)continue;
        const float dx=o.at[0]-p[0],dz=o.at[2]-p[2];
        if(dx*dx+dz*dz<kClear*kClear)return true;
    }
    return false;
}
// The row asked for made on the line ahead of where the player first stood, on the ground there.
bool Place(unsigned char* h) noexcept {
    const int row=RowOf(bench.cmd.row);
    if(row<0){Fail("no such row in the spawn catalogue");return false;}
    if(!bench.origin) {
        float eye[3],dir[3];
        if(!CameraRay(eye,dir)){Fail("no camera yet");return false;}
        const float flat=std::sqrt(dir[0]*dir[0]+dir[2]*dir[2]);
        if(!(flat>1e-3f)){Fail("the camera looks straight up or down");return false;}
        std::memcpy(bench.at,h+kPosition,12);
        bench.ahead[0]=dir[0]/flat;bench.ahead[2]=dir[2]/flat;
        bench.origin=true;
    }
    const float out=kAhead+kApart*static_cast<float>(bench.placed);
    float p[3]={bench.at[0]+bench.ahead[0]*out,bench.at[1]+2.0f,bench.at[2]+bench.ahead[2]*out};
    // One of the map's own vehicles there: beside the line, to one side and the other.
    for(int i=1;Occupied(p) && i<=16;++i) {
        const float side=10.0f*static_cast<float>((i+1)/2)*(i&1 ? 1.0f : -1.0f);
        p[0]=bench.at[0]+bench.ahead[0]*out-bench.ahead[2]*side;p[2]=bench.at[2]+bench.ahead[2]*out+bench.ahead[0]*side;
    }
    if(Occupied(p)){Fail("no clear ground for the vehicle");return false;}
    const float over=GroundClearance(p);
    if(over==kNoGround){Fail("no ground at the vehicle's point");return false;}
    p[1]-=over;
    wchar_t note[160]={};
    (void)TakePlacedVehicle(row);bench.made=nullptr;
    const int state=PlaceRow(row,p,note,_countof(note));
    if(state!=kDebugSpawnDone && state!=kDebugSpawnLoading) {
        Log("GUNPUNCH the row was not made (%d): %ls",state,note);
        Fail("the row was not made");return false;
    }
    ++bench.placed;
    bench.vehicle.Reset();bench.side=false;bench.row[0]=0;
    return true;
}

void BeginSet(const char* name) noexcept {
    ++bench.set;bench.shots=0;bench.shotFrame=0;
    for(int i=0;i<bench.guns;++i)bench.gun[i].ammo={bench.gun[i].weapon,At<std::int32_t>(bench.gun[i].weapon,kWeaponAmmo)};
    Line line;
    line.Add("{\"k\":\"set\",\"set\":%d,\"mode\":\"%s\",\"row\":\"%s\",\"tag\":\"%s\",\"guns\":[",bench.set,VerbName(),name,bench.cmd.tag);
    for(int i=0;i<bench.guns;++i) {
        line.Add("%s{\"file\":\"",i ? "," : "");
        for(const wchar_t c:FileOf(bench.gun[i].weapon))line.Add("%c",c>32 && c<127 && c!=L'"' && c!=L'\\' ? static_cast<char>(c) : '?');
        line.Add("\",\"sample\":%d,\"mm\":%.2f}",punch::Sample(FileOf(bench.gun[i].weapon)) ? 1 : 0,static_cast<double>(bench.gun[i].calibre));
    }
    line.Add("%s","]");
    if(bench.held)line.Add(",\"dist\":%.3f",static_cast<double>(Distance(bench.gun[0].calibre)));
    line.Write();
}
void BeginPictures(const char* name) noexcept {
    AcquireSRWLockExclusive(&capLock);
    cap=Capture{};
    cap.on=true;cap.set=bench.set;
    std::snprintf(cap.name,sizeof(cap.name),"%02d_%.40s_%.16s",bench.set,name,bench.cmd.tag);
    float dir[3];
    const auto* const w=bench.gun[0].weapon;
    if(const auto* const m=edf::MuzzleAt(w,0))edf::MuzzleFrame(w,m,cap.muzzle,dir);
    ReleaseSRWLockExclusive(&capLock);
}

// The look's target and the seat's own axes, radians; how many. False motion of either would read as the shot's.
int Aim(const unsigned char* h,float* aim) noexcept {
    aim[0]=At<float>(h,kHumanAimPitch);aim[1]=At<float>(h,kHumanAimYaw);aim[2]=aim[3]=0.0f;
    int axes=2;
    if(bench.cmd.verb!=Verb::foot) {
        auto* const v=bench.vehicle.Obj();
        const auto* const seat=edf::SeatAt(v,static_cast<unsigned>(bench.seat));
        const unsigned char* const axis=seat+kSeatAim+kAimAxes;
        aim[2]=At<float>(axis,kAxisAngle);aim[3]=At<float>(axis+kAxisStride,kAxisAngle);
        axes=4;
    }
    return axes;
}
bool AimStill(const unsigned char* h) noexcept {
    float aim[4];
    Aim(h,aim);
    bool still=true;
    for(int k=0;k<4;++k){still=still && std::fabs(aim[k]-bench.aim[k])<kAimStill;bench.aim[k]=aim[k];}
    return still;
}
// The bone gun `i`'s barrel runs back on: the plugin's own where the model has them (barrel_recoil.h; the nearer across,
// as BarrelBone there), else the one its muzzle hangs on.
const unsigned char* BarrelRecord(int i) noexcept {
    const auto* const m=edf::MuzzleAt(bench.gun[i].weapon,0);
    const auto* const v=bench.vehicle.Obj();
    if(!m)return nullptr;
    const unsigned char* leaf=nullptr;
    float best=0.0f;
    if(v)for(const wchar_t* name:recoil::kBarrelBones) {
        const auto* const inst=v+kModelInst506;
        const auto* const record=BoneRecord506(inst,name);
        float bind[16];
        if(!record || !BoneBind506(inst,record,bind))continue;
        const float off=std::fabs(bind[12]-At<float>(m,edf::kMuzzleLocal+12*4));
        if(!leaf || off<best){leaf=record;best=off;}
    }
    return leaf ? leaf : At<const unsigned char*>(m,0);
}
// One frame of the running set: what the shot did to the barrel, the drawn camera and the aim.
void LogFrame(const unsigned char* h) noexcept {
    LARGE_INTEGER t,f;
    QueryPerformanceCounter(&t);QueryPerformanceFrequency(&f);
    const ULONGLONG now=GameFrame();
    bool shot=false;
    for(int i=0;i<bench.guns;++i) {
        Gun& g=bench.gun[i];
        if(!Readable(g.weapon,kWeaponAmmo+4))continue;
        if(Left(g.ammo,g.weapon,At<std::int32_t>(g.weapon,kWeaponAmmo)))shot=true;
    }
    if(shot) {
        ++bench.shots;
        if(!bench.shotFrame)bench.shotFrame=now;
    }
    Line line;
    line.Add("{\"k\":\"f\",\"set\":%d,\"gf\":%llu,\"ms\":%.3f,\"shot\":%d,\"rel\":%lld",bench.set,now,
                 static_cast<double>(t.QuadPart)*1000.0/static_cast<double>(f.QuadPart),shot ? 1 : 0,
                 bench.shotFrame ? static_cast<long long>(now-bench.shotFrame) : -1LL);
    const auto& c=Cfg();
    const float ini[3]={c.gunShake,c.gunBarrelRecoil ? 1.0f : 0.0f,c.gunPunchFx ? 1.0f : 0.0f};
    line.Row("ini",ini,3);
    line.Add("%s",",\"bone\":[");
    for(int i=0;i<bench.guns;++i) {
        const auto* const record=BarrelRecord(i);
        const bool ok=record && Readable(record,kBoneWorld506+64);
        line.Add("%s",i ? "," : "");
        if(!ok){line.Add("%s","null");continue;}
        const float* const p=reinterpret_cast<const float*>(record+kBoneLocal506+48);
        line.Add("%c",'[');line.Number(p[0]);line.Add("%c",',');line.Number(p[1]);line.Add("%c",',');line.Number(p[2]);line.Add("%c",']');
    }
    line.Add("%c",']');
    float pos[3],dir[3];
    if(const auto* const m=edf::MuzzleAt(bench.gun[0].weapon,0);m && edf::MuzzleFrame(bench.gun[0].weapon,m,pos,dir)){line.Row("muzzle",pos,3);line.Row("dir",dir,3);}
    float vp[16],eye[3],look[3];
    if(hasDrawn) {
        const float top[3]={drawn[8]+drawn[4],drawn[9]+drawn[5],drawn[10]+drawn[6]};
        line.Row("eye",drawn+12,3);line.Row("look",drawn+8,3);line.Row("top",top,3);
        hasDrawn=false;
    }
    if(LastViewProj(vp) && screenview::Ray(vp,0.0,0.0,eye,look))line.Row("sight",look,3);   // the ray the plugin's own aims start on
    float aim[4];
    const int axes=Aim(h,aim);
    if(axes==4) {
        const auto* const v=bench.vehicle.Obj();
        line.Row("hull",reinterpret_cast<const float*>(v+kMatrix),12);
        line.Row("at",reinterpret_cast<const float*>(v+kPosition),3);
    }
    line.Row("aim",aim,axes);
    line.Write();
}

// The pictures' side, from the game thread: whether the shot's are all taken; a failure ends the set.
struct Taken { int before,next; const char* failed; };
Taken Progress() noexcept {
    AcquireSRWLockExclusive(&capLock);
    if(bench.shotFrame && !cap.shot)cap.shot=bench.shotFrame;
    const Taken t{cap.before,cap.next,cap.failed};
    ReleaseSRWLockExclusive(&capLock);
    return t;
}

// The command taken up once the mission has its player and a camera drawn (Phase::begin).
void Begin(unsigned char* h) noexcept {
    const Command& c=bench.cmd;
    if(c.verb==Verb::foot) {
        ViewOff();
        if(At<const void*>(h,kHumanRiding)){Fail("the player sits in a vehicle");return;}
        if(!PickHands(h)){Fail("no loaded hand weapon");return;}
        Go(Phase::view);
        return;
    }
    if(!bench.native){Fail("the stock ride is not the expected one");return;}
    if(!std::strcmp(bench.row,c.row) && objref::Alive(bench.vehicle)){bench.still=0;Go(Phase::settle);return;}
    ViewOff();
    if(!bench.origin) {   // the range drops its own vehicles from the sky: none may land on the bench's
        if(In()<120 || (GameFrame()-bench.fell<60 && In()<2400))return;
        if(GameFrame()-bench.fell<60)Log("GUNPUNCH vehicles still fall after 40 s: the run goes on all the same");
    }
    if(Place(h))Go(Phase::find);
}

void Tick() noexcept {
    if(bench.phase==Phase::idle)return;
    unsigned char* const h=PlayerHuman();
    if(bench.phase==Phase::finish) {
        AcquireSRWLockExclusive(&capLock);
        bool pending=queued.load(std::memory_order_acquire)!=0;
        for(const Slot& s:pool)pending=pending || s.pending;
        if(!pending && meta)std::fflush(meta);
        ReleaseSRWLockExclusive(&capLock);
        if(pending)return;
        Log("GUNPUNCH all pictures written: %ld (%ld lost) in %ls",written.load(),lost.load(),outDir);
        live.store(false,std::memory_order_release);
        bench.phase=Phase::idle;
        return;
    }
    if(bench.phase==Phase::begin) {
        float eye[3],dir[3];
        if(h && !h[kDead] && CameraRay(eye,dir))Begin(h);
        else if(In()>1800)Fail("no living player with a camera in 30 s");
        return;
    }
    if(!h || h[kDead]){Fail("no living player");return;}
    const bool foot=bench.cmd.verb==Verb::foot;
    unsigned char* const v=foot ? nullptr : bench.vehicle.Obj();
    if(!foot && bench.phase!=Phase::find) {
        if(!objref::Alive(bench.vehicle)){Fail("the vehicle is gone");return;}
        if(bench.phase!=Phase::ride && At<const void*>(h,kHumanRiding)!=v){Fail("the player left the vehicle");return;}
    }
    // The player's own look, the same for every set until it starts: a recoil or a round's hit moves it from set to set.
    if(!foot && (bench.phase==Phase::settle || bench.phase==Phase::view))
        *reinterpret_cast<float*>(h+kHumanAimPitch)=kSetPitch;
    switch(bench.phase) {
    case Phase::find:
        if(bench.vehicle){strcpy_s(bench.row,bench.cmd.row);Go(Phase::ride);}
        else if(In()>1800)Fail("the vehicle did not appear in 30 s");
        break;
    case Phase::ride:
        // Its mounts and rounds are there once its first steps have run.
        if(In()<30)break;
        if(!PickGuns(v)){if(In()>300)Fail("no loaded gun the round table knows");break;}
        if(At<unsigned char>(h,kHumanBusy)){if(In()>300)Fail("the player cannot board now");break;}
        if(!Ride(h,v,bench.seat)){Fail("the ride was refused");break;}
        Log("GUNPUNCH aboard %s seat %d, %d guns, %.1f mm",bench.row,bench.seat,bench.guns,static_cast<double>(bench.gun[0].calibre));
        bench.still=0;std::memcpy(bench.hull,v+kPosition,12);
        Go(Phase::settle);
        break;
    case Phase::settle: {
        // At rest on its springs and the last round's reload over: the recoil of the set before must be gone.
        const float* const p=reinterpret_cast<const float*>(v+kPosition);
        const float d=std::fabs(p[0]-bench.hull[0])+std::fabs(p[1]-bench.hull[1])+std::fabs(p[2]-bench.hull[2]);
        std::memcpy(bench.hull,p,12);
        bench.still=d<kStill ? bench.still+1 : 0;
        if(bench.cmd.verb==Verb::burst)ViewOff();   // the turret turns back to the player's own look
        if(In()<60 || (bench.still<30 && In()<600))break;
        if(bench.still<30)Log("GUNPUNCH the hull still moves after 10 s (%.4f m a frame): the set runs all the same",static_cast<double>(d));
        if(bench.cmd.verb==Verb::burst){ViewOff();Go(Phase::view);break;}
        if(!bench.side) {
            float pos[3],dir[3];
            const auto* const w=bench.gun[0].weapon;
            const auto* const m=edf::MuzzleAt(w,0);
            if(!m || !edf::MuzzleFrame(w,m,pos,dir) || !SideView(pos,dir,bench.gun[0].calibre,bench.eye,bench.look)) {
                Fail("the muzzle gives no side view");break;
            }
            bench.side=true;
        }
        if(!CamcorderScript(bench.eye,bench.look)){Fail("the side view was refused");break;}
        bench.held=true;
        Go(Phase::view);
        break;
    }
    case Phase::view:
        // The camera's own easing, the exposure's; then the turret and the look at rest, or their way there reads as the shot's.
        bench.aimStill=AimStill(h) ? bench.aimStill+1 : 0;
        if(In()<45 || (bench.aimStill<30 && In()<900))break;
        if(bench.aimStill<30)Log("GUNPUNCH the aim still moves after 15 s: the set runs all the same");
        bench.aimStill=0;
        BeginSet(foot ? "FOOT" : bench.row);
        if(bench.cmd.verb==Verb::burst){Log("GUNPUNCH ready burst row=%s tag=%s",bench.row,bench.cmd.tag);Go(Phase::burst);break;}
        BeginPictures(foot ? "FOOT" : bench.row);
        Go(Phase::before);
        break;
    case Phase::before: {
        LogFrame(h);
        const Taken t=Progress();
        if(t.failed){Fail(t.failed);break;}
        if(bench.shots){Fail("it fired before its trigger was pulled");break;}
        if(t.before<kBeforeCount){if(In()>300)Fail("no picture was taken in 5 s");break;}
        if(foot)Log("GUNPUNCH ready foot tag=%s",bench.cmd.tag);
        Go(Phase::fire);
        break;
    }
    case Phase::fire:
        LogFrame(h);
        if(bench.shots){Progress();Go(Phase::after);}
        else if(In()>600)Fail("its trigger held 10 s, no round left");
        break;
    case Phase::after: {
        LogFrame(h);
        const Taken t=Progress();
        if(t.failed)Fail(t.failed);
        else if(t.next>=kAfterCount)Done();
        else if(In()>600)Fail("the pictures were not all taken in 10 s");
        break;
    }
    case Phase::burst:
        LogFrame(h);
        if(In()>=static_cast<ULONGLONG>(bench.cmd.frames)){if(bench.shots)Done();else Fail("no round left in the burst");}
        break;
    default: break;
    }
}

bool Start(const Command& c) noexcept {
    if(!RangePlaceOn()){Log("GUNPUNCH FAILED not the test range with RangePlace=1");return false;}
    if(c.verb!=Verb::clear && c.verb!=Verb::finish && bench.phase!=Phase::idle){Log("GUNPUNCH FAILED a set is still running");return false;}
    if(!Open())return false;
    if(!renderrecord::Install()){Log("GUNPUNCH FAILED the render recording is not hooked: no drawn camera to log");return false;}
    renderrecord::SetProject(renderrecord::Slot::kGunPunchBench,&Drawn);
    live.store(true,std::memory_order_release);
    if(c.verb==Verb::clear || c.verb==Verb::finish) {
        CaptureOff();ViewOff();
        Go(c.verb==Verb::finish ? Phase::finish : Phase::idle);
        if(c.verb==Verb::clear)Log("GUNPUNCH done clear");
        return true;
    }
    bench.cmd=c;
    Go(Phase::begin);
    return true;
}
}  // namespace

bool GunPunchBench(const char* args) noexcept {
    Command c;
    if(!Parse(args,&c)){Log("GUNPUNCH FAILED not a command: %s",args ? args : "");return false;}
    __try { return Start(c); } __except(EXCEPTION_EXECUTE_HANDLER) {
        Log("GUNPUNCH FAILED a fault starting it");bench.phase=Phase::idle;return false;
    }
}

void GunPunchBenchInput(unsigned char* v) noexcept {
    if(!live.load(std::memory_order_relaxed) || bench.phase==Phase::idle)return;
    __try {
        See(v);
        if(bench.phase==Phase::find && !bench.vehicle && !v[kDead]) {
            if(!bench.made)bench.made=TakePlacedVehicle(RowOf(bench.cmd.row));
            if(bench.made==v)bench.vehicle=ObjRef::Of(v);
            return;
        }
        if(bench.cmd.verb!=Verb::shot || !bench.vehicle.Is(v) || bench.seat<0)return;
        if(bench.phase==Phase::fire)Put<float>(edf::SeatAt(v,static_cast<unsigned>(bench.seat)),kSeatTrigger,1.0f);
        else if(bench.phase==Phase::after)Put<float>(edf::SeatAt(v,static_cast<unsigned>(bench.seat)),kSeatTrigger,0.0f);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

void GunPunchBenchTick() noexcept {
    if(!live.load(std::memory_order_relaxed))return;
    __try { Tick(); } __except(EXCEPTION_EXECUTE_HANDLER) { Fail("a fault in its frame"); }
}

void ResetGunPunchBench() noexcept {
    if(!live.load(std::memory_order_relaxed))return;
    CaptureOff();
    ViewOff();
    const bool native=bench.native;
    const int set=bench.set;
    bench=Bench{};
    bench.native=native;bench.set=set;
    live.store(false,std::memory_order_release);
}
}  // namespace crew

extern "C" __declspec(dllexport) bool __cdecl EDF6VehicleCrew_GunPunchBenchV1(const char* args) {
    return crew::GunPunchBench(args);
}
