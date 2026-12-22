// The autopilot's silence (tests/autopilot/audio_mute.cpp) offline: made-up devices, clients and render clients of
// several classes stand in for Windows' ones. No real audio device is opened and nothing is played.
#include "audio_mute.h"

#include <audioclient.h>
#include <spatialaudioclient.h>

#include <cstdarg>
#include <cstdio>
#include <string>

namespace {
int failures=0;
void Check(bool ok,const char* what) {
    std::printf("%s: %s\n",ok ? "ok" : "FAILED",what);
    if(!ok)++failures;
}
std::string said;
void Say(const char* format,...) noexcept {
    char line[512];
    va_list args;va_start(args,format);std::vsnprintf(line,sizeof(line),format,args);va_end(args);
    said+=line;said+='\n';
}
bool Said(const char* what){return said.find(what)!=std::string::npos;}

// What the last ReleaseBuffer reaching a made-up implementation was given.
struct Seen { const void* self; int kind; UINT32 frames; DWORD flags; } seen{};

template<class I> struct Unknown : I {
    STDMETHODIMP QueryInterface(REFIID,void** out) override {*out=nullptr;return E_NOINTERFACE;}
    STDMETHODIMP_(ULONG) AddRef() override {return 2;}
    STDMETHODIMP_(ULONG) Release() override {return 1;}
};
template<int Kind> struct Render : Unknown<IAudioRenderClient> {
    STDMETHODIMP GetBuffer(UINT32,BYTE**) override {return S_OK;}
    STDMETHODIMP ReleaseBuffer(UINT32 frames,DWORD flags) override {seen={this,Kind,frames,flags};return 0x1000+Kind;}
};
Render<1> render1;Render<2> render2;Render<3> render3;

int started=0;
bool refuseRender=false;
template<int Kind> struct Client : Unknown<IAudioClient3> {
    explicit Client(IAudioRenderClient* r) : render(r) {}
    IAudioRenderClient* render;
    STDMETHODIMP Initialize(AUDCLNT_SHAREMODE,DWORD,REFERENCE_TIME,REFERENCE_TIME,const WAVEFORMATEX*,LPCGUID) override {return S_OK;}
    STDMETHODIMP GetBufferSize(UINT32*) override {return E_NOTIMPL;}
    STDMETHODIMP GetStreamLatency(REFERENCE_TIME*) override {return E_NOTIMPL;}
    STDMETHODIMP GetCurrentPadding(UINT32*) override {return E_NOTIMPL;}
    STDMETHODIMP IsFormatSupported(AUDCLNT_SHAREMODE,const WAVEFORMATEX*,WAVEFORMATEX**) override {return E_NOTIMPL;}
    STDMETHODIMP GetMixFormat(WAVEFORMATEX** out) override {
        *out=static_cast<WAVEFORMATEX*>(CoTaskMemAlloc(sizeof(WAVEFORMATEX)));
        if(!*out)return E_OUTOFMEMORY;
        **out=WAVEFORMATEX{};
        return S_OK;
    }
    STDMETHODIMP GetDevicePeriod(REFERENCE_TIME*,REFERENCE_TIME*) override {return E_NOTIMPL;}
    STDMETHODIMP Start() override {++started;return S_OK;}
    STDMETHODIMP Stop() override {return S_OK;}
    STDMETHODIMP Reset() override {return S_OK;}
    STDMETHODIMP SetEventHandle(HANDLE) override {return E_NOTIMPL;}
    STDMETHODIMP GetService(REFIID iid,void** out) override {
        *out=nullptr;
        if(refuseRender || iid!=__uuidof(IAudioRenderClient))return AUDCLNT_E_NOT_INITIALIZED;
        *out=render;
        return S_OK;
    }
    STDMETHODIMP IsOffloadCapable(AUDIO_STREAM_CATEGORY,BOOL*) override {return E_NOTIMPL;}
    STDMETHODIMP SetClientProperties(const AudioClientProperties*) override {return E_NOTIMPL;}
    STDMETHODIMP GetBufferSizeLimits(const WAVEFORMATEX*,BOOL,REFERENCE_TIME*,REFERENCE_TIME*) override {return E_NOTIMPL;}
    STDMETHODIMP GetSharedModeEnginePeriod(const WAVEFORMATEX*,UINT32*,UINT32*,UINT32*,UINT32*) override {return E_NOTIMPL;}
    STDMETHODIMP GetCurrentSharedModeEnginePeriod(WAVEFORMATEX**,UINT32*) override {return E_NOTIMPL;}
    STDMETHODIMP InitializeSharedAudioStream(DWORD,UINT32,const WAVEFORMATEX*,LPCGUID) override {return E_NOTIMPL;}
};
Client<1> client1{&render1};
Client<2> client2{&render2};
Client<3> client3{&render3};   // a class not there when the mute is installed

struct Device : Unknown<IMMDevice> {
    bool later=false;
    STDMETHODIMP Activate(REFIID iid,DWORD,PROPVARIANT*,void** out) override {
        *out=later ? static_cast<IAudioClient3*>(&client3) : iid==__uuidof(IAudioClient) ?
            static_cast<IAudioClient3*>(&client1) : static_cast<IAudioClient3*>(&client2);
        return S_FALSE;   // a success of its own, to be passed on
    }
    STDMETHODIMP OpenPropertyStore(DWORD,IPropertyStore**) override {return E_NOTIMPL;}
    STDMETHODIMP GetId(LPWSTR*) override {return E_NOTIMPL;}
    STDMETHODIMP GetState(DWORD*) override {return E_NOTIMPL;}
} device;

// The object as the compiler cannot know its class: every call goes through the vtable, as the game's do.
template<class T> T* Opaque(T* p){T* volatile v=p;return v;}
bool Released(IAudioRenderClient* r,int kind,DWORD flags,DWORD expected) {
    r=Opaque(r);
    const HRESULT hr=r->ReleaseBuffer(480,flags);
    return hr==0x1000+kind && seen.self==r && seen.kind==kind && seen.frames==480 && seen.flags==expected;
}
}  // namespace

int main() {
    constexpr DWORD kSilent=AUDCLNT_BUFFERFLAGS_SILENT,kOther=AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR;
    // --audible: nothing is touched.
    Check(autopilot::StartAudioMute(true,&Say) && Said("AUDIO audible"),"audible: started, and said");
    Check(Released(&render1,1,0,0) && Released(&render2,2,kOther,kOther) && !autopilot::MutedPackets(),
          "audible: the packets as they were");
    // No render client to take: said, and not taken for a success.
    refuseRender=true;
    Check(!autopilot::MuteDevice(Opaque(&device),&Say) && Said("AUDIO mute FAILED"),"no render client: failed");
    refuseRender=false;
    Check(autopilot::MuteDevice(Opaque(&device),&Say),"muted");
    Check(!started,"no client started");
    Check(Released(&render1,1,0,kSilent) && Released(&render2,2,0,kSilent),
          "each class: marked silent, its own method called with the frames, its result returned");
    Check(Released(&render1,1,kOther,kOther|kSilent) && Released(&render1,1,kSilent,kSilent),"the other flags kept");
    Check(autopilot::MutedPackets()==4,"packets counted");
    Check(autopilot::MuteDevice(Opaque(&device),&Say) && Released(&render1,1,0,kSilent) && autopilot::MutedPackets()==5,
          "muted twice: hooked once");
    // A client class first met later, through the device and then its render client.
    device.later=true;
    Check(Released(&render3,3,0,0),"a class not met yet is not taken");
    IAudioClient* client=nullptr;
    Check(Opaque(&device)->Activate(__uuidof(IAudioClient3),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(&client))==S_FALSE &&
          client==&client3,"Activate passes the client and its result on");
    IAudioRenderClient* render=nullptr;
    Check(client && SUCCEEDED(client->GetService(IID_PPV_ARGS(&render))) && render==&render3,"GetService passes it on");
    Check(Released(&render3,3,0,kSilent),"the class met later is silent");
    void* other=&other;
    Check(client && client->GetService(__uuidof(IAudioClock),&other)==AUDCLNT_E_NOT_INITIALIZED && !other,
          "a failed service passed on");
    Check(Opaque(&device)->Activate(__uuidof(ISpatialAudioClient),CLSCTX_ALL,nullptr,&other)==E_NOINTERFACE && !other,
          "spatial sound (no silent flag) refused");
    std::printf("%d failure(s)\n",failures);
    return failures ? 1 : 0;
}
