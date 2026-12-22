// The shared disc. Windows process loopback of the one app picked (disc_source.h) is the only source allowed here.
// There is no default endpoint, system-wide loopback or microphone fallback.
#include "disc_capture.h"
#include "disc_source.h"
#include "plugin_log.h"
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <mferror.h>
#include <wrl.h>
#include <atomic>
#include <cstring>
#include <cwchar>

namespace disc_capture {
namespace {
using Microsoft::WRL::ComPtr;
using disc_codec::Packet;
using disc_codec::Pcm;
constexpr unsigned kCapacity=8;          // drop old music when the game falls behind
constexpr ULONGLONG kKeepMs=200;
constexpr int kTail=4;                   // silent frames still sent: the codec's own delay, and no click at a rest
SRWLOCK lock=SRWLOCK_INIT;
Packet frames[kCapacity]{};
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

void Push(unsigned stream,const Packet& data) noexcept {
    AcquireSRWLockExclusive(&lock);
    if(stream==epoch.load()) {
        recorded[(first+count)%kCapacity]=GetTickCount64();
        frames[(first+count)%kCapacity]=data;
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
    Pcm data{};
    Packet packet;
    disc_codec::Encoder encoder;
    int used=0,silent=kTail;
    bool audible=false;
    ~Packets(){SecureZeroMemory(data,sizeof(data));SecureZeroMemory(packet.data,sizeof(packet.data));}

    HRESULT Encode(unsigned stream) noexcept {
        HRESULT hr=encoder.Put(data);
        if(FAILED(hr))return hr;
        while((hr=encoder.Take(&packet))!=S_FALSE) {
            if(hr==MF_E_BUFFERTOOSMALL)continue;   // over a message: that frame is lost, as a dropped packet's would be
            if(FAILED(hr))return hr;
            if(packet.size)Push(stream,packet);
        }
        return S_OK;
    }
    HRESULT Drain(IAudioCaptureClient* input,unsigned stream) noexcept {
        while(Active(stream)) {
            BYTE* bytes=nullptr;
            UINT32 n=0;
            DWORD flags=0;
            HRESULT hr=input->GetBuffer(&bytes,&n,&flags,nullptr,nullptr);
            if(hr==AUDCLNT_S_BUFFER_EMPTY)return S_OK;
            if(FAILED(hr))return hr;
            const auto pcm=reinterpret_cast<const short*>(bytes);
            HRESULT coded=S_OK;
            for(UINT32 i=0;i<n*disc_codec::kChannels && SUCCEEDED(coded);++i) {
                const short sample=(flags&AUDCLNT_BUFFERFLAGS_SILENT) || !pcm ? short{} : pcm[i];
                data[used++]=sample;
                audible=audible || sample!=0;
                if(used==disc_codec::kSamples*disc_codec::kChannels) {
                    silent=audible ? 0 : silent+1;
                    if(silent<=kTail)coded=Encode(stream);
                    else silent=kTail+1;   // a pause sends nothing
                    used=0;
                    audible=false;
                }
            }
            hr=input->ReleaseBuffer(n);
            if(FAILED(coded))return coded;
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
    WAVEFORMATEX format{WAVE_FORMAT_PCM,disc_codec::kChannels,disc_codec::kRate,disc_codec::kRate*disc_codec::kChannels*2,
                        disc_codec::kChannels*2,16,0};
    constexpr DWORD flags=AUDCLNT_STREAMFLAGS_LOOPBACK|AUDCLNT_STREAMFLAGS_EVENTCALLBACK|
                          AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM|AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    hr=client->Initialize(AUDCLNT_SHAREMODE_SHARED,flags,0,0,&format,nullptr);
    if(FAILED(hr))return hr;
    hr=client->SetEventHandle(samples.value);
    if(FAILED(hr))return hr;
    ComPtr<IAudioCaptureClient> input;
    hr=client->GetService(IID_PPV_ARGS(&input));
    if(FAILED(hr))return hr;
    Packets packets;
    hr=packets.encoder.Open();
    if(FAILED(hr))return hr;
    if(!Active(stream) || WaitForSingleObject(process,0)!=WAIT_TIMEOUT)return S_FALSE;
    hr=client->Start();
    if(FAILED(hr))return hr;
    waits[2]=samples.value;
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
    const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if(FAILED(com)){crew::Log("DISC capture: COM failed (0x%08lX)",static_cast<unsigned long>(com));return 0;}
    for(;;) {
        AcquireSRWLockShared(&lock);
        const unsigned stream=epoch.load();
        ResetEvent(changed);
        ReleaseSRWLockShared(&lock);
        if(!(stream&1)){WaitForSingleObject(changed,INFINITE);continue;}
        if(!Active(stream)){WaitForSingleObject(changed,250);continue;}
        Handle process{disc_source::Open()};
        if(process.value) {
            const HRESULT hr=Capture(process.value,stream);
            AcquireSRWLockExclusive(&lock);
            ClearLocked();
            ReleaseSRWLockExclusive(&lock);
            if(FAILED(hr) && reported!=stream) {
                crew::Log("DISC the app's sound cannot be captured (0x%08lX)",static_cast<unsigned long>(hr));
                reported=stream;
            }
        }
        // The app can be started again while the disc is equipped.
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

bool Pop(disc_codec::Packet* out) noexcept {
    if(!TryAcquireSRWLockExclusive(&lock))return false;
    const auto now=GetTickCount64();
    while(count && now-recorded[first]>kKeepMs) {
        SecureZeroMemory(&frames[first],sizeof(Packet));
        first=(first+1)%kCapacity;
        --count;
    }
    const bool available=count!=0;
    if(available) {
        *out=frames[first];
        SecureZeroMemory(&frames[first],sizeof(Packet));
        first=(first+1)%kCapacity;
        --count;
    }
    ReleaseSRWLockExclusive(&lock);
    return available;
}
} // namespace disc_capture
