#include "audio_mute.h"

#include <audioclient.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmreg.h>
#include <spatialaudioclient.h>
#include <wrl/client.h>

#include <atomic>
#include <vector>

namespace autopilot {
namespace {
using Microsoft::WRL::ComPtr;

AudioLog say=nullptr;
std::atomic<unsigned long long> packets{0};

// One virtual method taken in every vtable it is met in (several classes implement one interface): each vtable's own
// method is kept and found again by the object's vtable. Filled under a lock, read without (the audio threads).
class Method {
public:
    Method(int slot,void* hook) noexcept : slot_(slot),hook_(hook) {}

    bool Take(void* object) noexcept {
        void** const table=*static_cast<void***>(object);
        AcquireSRWLockExclusive(&lock_);
        const bool ok=Find(table) || Write(table);
        ReleaseSRWLockExclusive(&lock_);
        return ok;
    }
    void* Original(void* object) const noexcept {
        const Entry* const e=Find(*static_cast<void***>(object));
        return e ? e->original : nullptr;
    }

private:
    struct Entry { void** table; void* original; };
    static constexpr int kMost=32;

    const Entry* Find(void** table) const noexcept {
        const int n=count_.load(std::memory_order_acquire);
        for(int i=0;i<n;++i)if(entries_[i].table==table)return &entries_[i];
        return nullptr;
    }
    bool Write(void** table) noexcept {
        const int n=count_.load(std::memory_order_relaxed);
        if(n==kMost)return false;
        // AudioSes.dll / MMDevAPI.dll stay loaded: unloaded with COM and loaded again, their vtables would be clean.
        HMODULE owner=nullptr;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                               reinterpret_cast<LPCWSTR>(table),&owner))return false;
        void** const at=table+slot_;
        DWORD old=0;
        if(!VirtualProtect(at,sizeof(*at),PAGE_READWRITE,&old))return false;
        entries_[n]={table,*at};
        count_.store(n+1,std::memory_order_release);   // the original is found before the hook can be called
        InterlockedExchangePointer(at,hook_);
        VirtualProtect(at,sizeof(*at),old,&old);
        return true;
    }

    const int slot_;
    void* const hook_;
    SRWLOCK lock_=SRWLOCK_INIT;
    Entry entries_[kMost]{};
    std::atomic<int> count_{0};
};

HRESULT STDMETHODCALLTYPE Activate(IMMDevice*,REFIID,DWORD,PROPVARIANT*,void**);
HRESULT STDMETHODCALLTYPE GetService(IAudioClient*,REFIID,void**);
HRESULT STDMETHODCALLTYPE ReleaseBuffer(IAudioRenderClient*,UINT32,DWORD);

// The slots after IUnknown's three, in the interfaces' declared order (mmdeviceapi.h, audioclient.h; IAudioClient2 and
// IAudioClient3 only add after IAudioClient's).
Method activate{3,reinterpret_cast<void*>(&Activate)};
Method getService{14,reinterpret_cast<void*>(&GetService)};
Method releaseBuffer{4,reinterpret_cast<void*>(&ReleaseBuffer)};

bool IsAudioClient(REFIID iid) noexcept {
    return iid==__uuidof(IAudioClient) || iid==__uuidof(IAudioClient2) || iid==__uuidof(IAudioClient3);
}

HRESULT STDMETHODCALLTYPE Activate(IMMDevice* self,REFIID iid,DWORD context,PROPVARIANT* parameters,void** out) {
    const auto real=reinterpret_cast<decltype(&Activate)>(activate.Original(self));
    if(iid==__uuidof(ISpatialAudioClient) || iid==__uuidof(ISpatialAudioClient2)) {
        // Spatial streams have their own buffers and no silent flag: refused, as on a device without spatial sound.
        if(out)*out=nullptr;
        say("AUDIO a spatial audio client refused while muted");
        return E_NOINTERFACE;
    }
    const HRESULT hr=real(self,iid,context,parameters,out);
    if(SUCCEEDED(hr) && out && *out && IsAudioClient(iid) && !getService.Take(*out)) {
        static_cast<IUnknown*>(*out)->Release();
        *out=nullptr;
        say("AUDIO an audio client could not be muted: refused");
        return E_FAIL;
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE GetService(IAudioClient* self,REFIID iid,void** out) {
    const HRESULT hr=reinterpret_cast<decltype(&GetService)>(getService.Original(self))(self,iid,out);
    if(SUCCEEDED(hr) && out && *out && iid==__uuidof(IAudioRenderClient) && !releaseBuffer.Take(*out)) {
        static_cast<IUnknown*>(*out)->Release();
        *out=nullptr;
        say("AUDIO a render client could not be muted: refused");
        return E_FAIL;
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE ReleaseBuffer(IAudioRenderClient* self,UINT32 frames,DWORD flags) {
    packets.fetch_add(1,std::memory_order_relaxed);
    return reinterpret_cast<decltype(&ReleaseBuffer)>(releaseBuffer.Original(self))(
        self,frames,flags|AUDCLNT_BUFFERFLAGS_SILENT);
}

// One client of `device` asked for as `iid`, opened in shared mode and never started, for its classes' vtables.
HRESULT TakeClasses(IMMDevice* device,REFIID iid) noexcept {
    ComPtr<IAudioClient> client;
    HRESULT hr=device->Activate(iid,CLSCTX_ALL,nullptr,reinterpret_cast<void**>(client.GetAddressOf()));   // the hook
    if(FAILED(hr))return hr;
    if(!getService.Take(client.Get()))return E_ACCESSDENIED;
    WAVEFORMATEX* format=nullptr;
    hr=client->GetMixFormat(&format);
    if(FAILED(hr))return hr;
    hr=client->Initialize(AUDCLNT_SHAREMODE_SHARED,0,1000000,0,format,nullptr);
    CoTaskMemFree(format);
    if(FAILED(hr))return hr;
    ComPtr<IAudioRenderClient> render;
    hr=client->GetService(IID_PPV_ARGS(&render));
    if(FAILED(hr))return hr;
    return releaseBuffer.Take(render.Get()) ? S_OK : E_ACCESSDENIED;
}

// This process's session meters on every active output, the ones there now.
std::vector<ComPtr<IAudioMeterInformation>> Meters(IMMDeviceEnumerator* devices) {
    std::vector<ComPtr<IAudioMeterInformation>> found;
    ComPtr<IMMDeviceCollection> outputs;
    UINT count=0;
    if(FAILED(devices->EnumAudioEndpoints(eRender,DEVICE_STATE_ACTIVE,&outputs)) || FAILED(outputs->GetCount(&count)))
        return found;
    for(UINT i=0;i<count;++i) {
        ComPtr<IMMDevice> device;
        ComPtr<IAudioSessionManager2> manager;
        ComPtr<IAudioSessionEnumerator> sessions;
        int n=0;
        if(FAILED(outputs->Item(i,&device)) ||
           FAILED(device->Activate(__uuidof(IAudioSessionManager2),CLSCTX_ALL,nullptr,
                                   reinterpret_cast<void**>(manager.GetAddressOf()))) ||
           FAILED(manager->GetSessionEnumerator(&sessions)) || FAILED(sessions->GetCount(&n)))continue;
        for(int s=0;s<n;++s) {
            ComPtr<IAudioSessionControl> control;
            ComPtr<IAudioSessionControl2> owner;
            ComPtr<IAudioMeterInformation> meter;
            DWORD pid=0;
            if(SUCCEEDED(sessions->GetSession(s,&control)) && SUCCEEDED(control.As(&owner)) &&
               SUCCEEDED(owner->GetProcessId(&pid)) && pid==GetCurrentProcessId() && SUCCEEDED(control.As(&meter)))
                found.push_back(meter);
        }
    }
    return found;
}

[[noreturn]] void Watch(IMMDeviceEnumerator* devices) {
    std::vector<ComPtr<IAudioMeterInformation>> meters;
    std::size_t most=0;
    unsigned long long reads=0;
    ULONGLONG nextLook=0,nextRow=0;
    for(;;Sleep(50)) {
        const ULONGLONG now=GetTickCount64();
        if(now>=nextLook) {
            meters=Meters(devices);
            if(meters.size()>most){most=meters.size();nextRow=0;}
            nextLook=now+1000;
        }
        for(const auto& meter:meters) {
            float peak=0;
            if(FAILED(meter->GetPeakValue(&peak)))continue;
            ++reads;
            if(peak==0.f)continue;
            say("AUDIO LEAK peak=%.3e: sound got past the mute, the game is ended",peak);
            TerminateProcess(GetCurrentProcess(),1);
        }
        if(now>=nextRow) {
            say("AUDIO muted peak=0.000 sessions=%zu reads=%llu packets=%llu",most,reads,MutedPackets());
            nextRow=now+10000;
        }
    }
}

struct Start { HANDLE done; bool ok; };

DWORD WINAPI Run(void* parameter) {
    auto* const start=static_cast<Start*>(parameter);
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> device;
    HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);   // for the process's life, as this thread
    if(SUCCEEDED(hr))hr=CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices));
    if(SUCCEEDED(hr))hr=devices->GetDefaultAudioEndpoint(eRender,eConsole,&device);
    if(FAILED(hr))say("AUDIO mute FAILED: no default audio output to take the classes from (0x%08lX)",hr);
    const bool ok=SUCCEEDED(hr) && MuteDevice(device.Get(),say);
    start->ok=ok;
    SetEvent(start->done);
    if(ok)Watch(devices.Get());
    return 0;
}
}  // namespace

bool MuteDevice(IMMDevice* device,AudioLog log) noexcept {
    say=log;
    if(!activate.Take(device)){say("AUDIO mute FAILED: IMMDevice::Activate not taken");return false;}
    // Windows 10 and later has all three; each may be a class (a vtable) of its own.
    for(const IID& iid:{__uuidof(IAudioClient),__uuidof(IAudioClient2),__uuidof(IAudioClient3)}) {
        const HRESULT hr=TakeClasses(device,iid);
        if(FAILED(hr)){say("AUDIO mute FAILED: no render client taken (0x%08lX)",hr);return false;}
    }
    return true;
}

unsigned long long MutedPackets() noexcept {return packets.load(std::memory_order_relaxed);}

bool StartAudioMute(bool audible,AudioLog log) noexcept {
    say=log;
    if(audible){say("AUDIO audible: asked for with --audible");return true;}
    // The classes are taken on the thread that keeps watching (its COM apartment, not the game's boot thread's); the
    // plugins are loaded in CPP_OnBoot, outside the loader lock, so it can be waited for.
    static Start start{};   // static: a thread later than the wait below still has it
    start.done=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    const HANDLE thread=start.done ? CreateThread(nullptr,0,&Run,&start,0,nullptr) : nullptr;
    if(!thread){say("AUDIO mute FAILED: no thread (error %lu)",GetLastError());return false;}
    CloseHandle(thread);
    if(WaitForSingleObject(start.done,20000)!=WAIT_OBJECT_0){say("AUDIO mute FAILED: not ready in 20 s");return false;}
    return start.ok;
}
}  // namespace autopilot
