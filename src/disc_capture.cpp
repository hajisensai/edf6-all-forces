// The CD accessory. Windows process loopback is the only source allowed here.
// There is no default endpoint, system-wide loopback or microphone fallback.
#include "disc_capture.h"
#include "plugin_log.h"
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <wrl.h>
#include <atomic>
#include <cstring>
#include <cwchar>

namespace disc_capture {
namespace {
using Microsoft::WRL::ComPtr;
using Frame=short[320];
constexpr unsigned kCapacity=4; // drop old music when the game falls behind
SRWLOCK lock=SRWLOCK_INIT;
Frame frames[kCapacity]{};
ULONGLONG recorded[kCapacity]{};
std::atomic<ULONGLONG> expires{0}; // renewed by a game frame with a nearby subscriber
unsigned first=0,count=0;
// Odd epochs are enabled. A quick unequip/re-equip must never reuse buffered
// audio or a pending activation from a previous room.
std::atomic<unsigned> epoch{0};
bool Active(unsigned stream) noexcept {
    return epoch.load()==stream && GetTickCount64()<expires.load();
}
INIT_ONCE once=INIT_ONCE_STATIC_INIT;
HANDLE changed=nullptr;

void ClearLocked() noexcept {
    first=count=0;
    SecureZeroMemory(frames,sizeof(frames));
}

void Push(unsigned stream,const Frame& data) noexcept {
    AcquireSRWLockExclusive(&lock);
    if(stream==epoch.load()) {
        recorded[(first+count)%kCapacity]=GetTickCount64();
        std::memcpy(frames[(first+count)%kCapacity],data,sizeof(Frame));
        if(count==kCapacity)first=(first+1)%kCapacity;
        else ++count;
    }
    ReleaseSRWLockExclusive(&lock);
}

struct Handle {
    HANDLE value;
    explicit Handle(HANDLE h) noexcept:value(h) {}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    ~Handle(){if(value)CloseHandle(value);}
};

// Match both the installed player's main window (also when hidden in the tray)
// and its executable. Keep the process handle open through activation and stop
// on exit. Do not choose a development instance, a CLI helper or another user.
HANDLE Fushi() noexcept {
    const HWND window=FindWindowW(L"FLUTTER_RUNNER_WIN32_WINDOW",L"Fushi");
    DWORD pid=0;
    if(!window || !GetWindowThreadProcessId(window,&pid) || !pid)return nullptr;
    HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid);
    if(!process)return nullptr;
    wchar_t path[MAX_PATH]{};
    DWORD length=MAX_PATH,owner=0;
    if(QueryFullProcessImageNameW(process,0,path,&length) && GetWindowThreadProcessId(window,&owner) && owner==pid) {
        const auto name=std::wcsrchr(path,L'\\');
        if(name && !_wcsicmp(name+1,L"fushi.exe"))return process;
    }
    CloseHandle(process);
    return nullptr;
}

// A cancelled activation can still call back. The operation owns a reference
// to this COM object and only the worker may start its returned audio client.
struct Activation final : Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
    IActivateAudioInterfaceCompletionHandler,Microsoft::WRL::FtmBase> {
    Handle ready{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    ComPtr<IAudioClient> client;
    HRESULT result=E_PENDING;
    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* op) noexcept override {
        ComPtr<IUnknown> object;
        HRESULT status=E_FAIL;
        result=op->GetActivateResult(&status,&object);
        if(SUCCEEDED(result))result=status;
        if(SUCCEEDED(result))result=object ? object.As(&client) : E_NOINTERFACE;
        SetEvent(ready.value);
        return S_OK;
    }
};

struct Packets {
    Frame data{};
    unsigned used=0;
    bool audible=false;
    ~Packets(){SecureZeroMemory(data,sizeof(data));}

    HRESULT Drain(IAudioCaptureClient* input,unsigned stream) noexcept {
        while(Active(stream)) {
            BYTE* bytes=nullptr;
            UINT32 n=0;
            DWORD flags=0;
            HRESULT hr=input->GetBuffer(&bytes,&n,&flags,nullptr,nullptr);
            if(hr==AUDCLNT_S_BUFFER_EMPTY)return S_OK;
            if(FAILED(hr))return hr;
            if(flags&AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY){used=0;audible=false;}
            const auto pcm=reinterpret_cast<const short*>(bytes);
            for(UINT32 i=0;i<n;++i) {
                const short sample=(flags&AUDCLNT_BUFFERFLAGS_SILENT) || !pcm ? short{} : pcm[i];
                data[used++]=sample;
                audible=audible || sample!=0;
                if(used==320) {
                    if(audible)Push(stream,data);
                    used=0;
                    audible=false;
                }
            }
            hr=input->ReleaseBuffer(n);
            if(FAILED(hr) || !n)return hr;
        }
        return S_OK;
    }
};

HRESULT Capture(HANDLE process,unsigned stream) noexcept {
    const DWORD pid=GetProcessId(process);
    if(!pid || WaitForSingleObject(process,0)!=WAIT_TIMEOUT || !Active(stream))return S_FALSE;
    Handle samples{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    auto activation=Microsoft::WRL::Make<Activation>();
    if(!samples.value || !activation || !activation->ready.value)return E_OUTOFMEMORY;
    AUDIOCLIENT_ACTIVATION_PARAMS params{};
    params.ActivationType=AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams.TargetProcessId=pid;
    params.ProcessLoopbackParams.ProcessLoopbackMode=PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
    PROPVARIANT request{};
    request.vt=VT_BLOB;
    request.blob.cbSize=sizeof(params);
    request.blob.pBlobData=reinterpret_cast<BYTE*>(&params);
    ComPtr<IActivateAudioInterfaceAsyncOperation> op;
    HRESULT hr=ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,__uuidof(IAudioClient),
                                            &request,activation.Get(),&op);
    if(FAILED(hr))return hr;
    HANDLE waits[]={changed,process,activation->ready.value};
    if(WaitForMultipleObjects(3,waits,FALSE,1500)!=WAIT_OBJECT_0+2 || !Active(stream))return S_FALSE;
    if(FAILED(activation->result))return activation->result;
    auto* client=activation->client.Get();
    WAVEFORMATEX format{WAVE_FORMAT_PCM,1,16000,32000,2,16,0};
    constexpr DWORD flags=AUDCLNT_STREAMFLAGS_LOOPBACK|AUDCLNT_STREAMFLAGS_EVENTCALLBACK|
                          AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM|AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    hr=client->Initialize(AUDCLNT_SHAREMODE_SHARED,flags,0,0,&format,nullptr);
    if(FAILED(hr))return hr;
    hr=client->SetEventHandle(samples.value);
    if(FAILED(hr))return hr;
    ComPtr<IAudioCaptureClient> input;
    hr=client->GetService(IID_PPV_ARGS(&input));
    if(FAILED(hr))return hr;
    if(!Active(stream) || WaitForSingleObject(process,0)!=WAIT_TIMEOUT)return S_FALSE;
    hr=client->Start();
    if(FAILED(hr))return hr;
    waits[2]=samples.value;
    Packets packets;
    while(Active(stream)) {
        const DWORD result=WaitForMultipleObjects(3,waits,FALSE,100);
        if(result==WAIT_TIMEOUT)continue;
        if(result!=WAIT_OBJECT_0+2)break;
        hr=packets.Drain(input.Get(),stream);
        if(FAILED(hr))break;
    }
    client->Stop();
    return hr;
}

DWORD WINAPI Worker(void*) {
    unsigned reported=0;
    for(;;) {
        AcquireSRWLockShared(&lock);
        const unsigned stream=epoch.load();
        ResetEvent(changed);
        ReleaseSRWLockShared(&lock);
        if(!(stream&1)){WaitForSingleObject(changed,INFINITE);continue;}
        if(!Active(stream)){WaitForSingleObject(changed,250);continue;}
        Handle process{Fushi()};
        if(process.value) {
            HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            if(SUCCEEDED(hr)) {
                hr=Capture(process.value,stream);
                CoUninitialize();
            }
            AcquireSRWLockExclusive(&lock);
            ClearLocked();
            ReleaseSRWLockExclusive(&lock);
            if(FAILED(hr) && reported!=stream) {
                crew::Log("CD Fushi process loopback unavailable (0x%08lX)",static_cast<unsigned long>(hr));
                reported=stream;
            }
        }
        // A player can start or restart Fushi while the CD is equipped.
        if(epoch.load()==stream)WaitForSingleObject(changed,2000);
    }
}

BOOL CALLBACK Start(PINIT_ONCE,void*,void**) {
    HMODULE self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&Worker),&self))return FALSE;
    changed=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!changed)return FALSE;
    const HANDLE thread=CreateThread(nullptr,0,&Worker,nullptr,0,nullptr);
    if(!thread){CloseHandle(changed);changed=nullptr;return FALSE;}
    CloseHandle(thread);
    return TRUE;
}
} // namespace

void Enable(bool enabled) noexcept {
    const auto now=GetTickCount64();
    if(enabled && expires.load()<=now && (epoch.load()&1u))Enable(false);
    expires.store(enabled ? now+1500 : 0);
    if((epoch.load()&1u)==static_cast<unsigned>(enabled))return;
    if(enabled && !InitOnceExecuteOnce(&once,&Start,nullptr,nullptr))return;
    AcquireSRWLockExclusive(&lock);
    if((epoch.load()&1u)!=static_cast<unsigned>(enabled)) {
        ++epoch;
        ClearLocked();
        SetEvent(changed);
    }
    ReleaseSRWLockExclusive(&lock);
}

bool Pop(short (&samples)[320]) noexcept {
    if(!TryAcquireSRWLockExclusive(&lock))return false;
    const auto now=GetTickCount64();
    while(count && now-recorded[first]>100) {
        SecureZeroMemory(frames[first],sizeof(Frame));
        first=(first+1)%kCapacity;
        --count;
    }
    const bool available=count!=0;
    if(available) {
        std::memcpy(samples,frames[first],sizeof(Frame));
        SecureZeroMemory(frames[first],sizeof(Frame));
        first=(first+1)%kCapacity;
        --count;
    }
    ReleaseSRWLockExclusive(&lock);
    return available;
}
} // namespace disc_capture
