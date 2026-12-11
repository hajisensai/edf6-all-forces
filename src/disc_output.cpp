#include "disc_output.h"
#include "lazy_rows.h"
#include <xaudio2.h>
#include <cmath>
#include <cstring>

namespace disc_output {
namespace {
constexpr int kSources=16,kDepth=8,kSamples=320;
constexpr ULONGLONG kPrimeMs=40,kIdleMs=250;
struct Frame { short pcm[kSamples]; float gain; };
struct Stream {
    int player=-1;
    ULONGLONG first=0,last=0;
    unsigned short next=0;
    unsigned pending=0;    // bit i: frame next+i is present
    Frame frames[kDepth];
};
crew::LazyRows<Stream,kSources> streams;
SRWLOCK lock=SRWLOCK_INIT;
CONDITION_VARIABLE ready=CONDITION_VARIABLE_INIT;
INIT_ONCE once=INIT_ONCE_STATIC_INIT;
bool changed=false;
unsigned generation=0;

// Under lock. An overloaded peer can only drop its own backlog. An idle sender
// may restart its sequence, e.g. after taking off and re-equipping the disc.
void Queue(int player,unsigned short seq,const short (&pcm)[kSamples],float gain) noexcept {
    const auto now=GetTickCount64();
    Stream* slot=nullptr;
    for(auto& s:streams) {
        if(s.player==player) { slot=&s;break; }
        if(!slot && (s.player<0 || now-s.last>=kIdleMs))slot=&s;
    }
    if(!slot)return;
    auto& s=*slot;
    const bool fresh=s.player!=player || now-s.last>=kIdleMs;
    unsigned ahead=static_cast<unsigned short>(seq-s.next);
    if(!fresh && ahead>=0x8000u)return;   // already played
    if(fresh || ahead>=kDepth) {
        s.player=player;s.next=seq;s.pending=0;s.first=now;ahead=0;
    }
    if(s.pending&(1u<<ahead))return;
    Frame& f=s.frames[seq%kDepth];
    std::memcpy(f.pcm,pcm,sizeof(f.pcm));
    f.gain=gain;
    s.last=now;s.pending|=1u<<ahead;
    changed=true;
}

// Only the playback thread touches the device or the PCM referenced by XAudio2.
// Buffers complete in submission order, so a free slot makes the next ring entry safe.
struct Output {
    static constexpr UINT32 kBuffers=3;
    IXAudio2* engine=nullptr;
    IXAudio2MasteringVoice* master=nullptr;
    IXAudio2SourceVoice* voice=nullptr;
    short buffers[kBuffers][kSamples]{};
    UINT32 index=0;

    bool Open() noexcept {
        if(voice)return true;
        const WAVEFORMATEX format{WAVE_FORMAT_PCM,1,16000,32000,2,16,0};
        return SUCCEEDED(XAudio2Create(&engine)) && SUCCEEDED(engine->CreateMasteringVoice(&master)) &&
               SUCCEEDED(engine->CreateSourceVoice(&voice,&format)) && SUCCEEDED(voice->Start());
    }
    void Close() noexcept {
        if(voice){voice->DestroyVoice();voice=nullptr;}
        if(master){master->DestroyVoice();master=nullptr;}
        if(engine){engine->Release();engine=nullptr;}
        index=0;
    }
    bool Full() const noexcept {
        XAUDIO2_VOICE_STATE state{};
        if(voice)voice->GetState(&state,XAUDIO2_VOICE_NOSAMPLESPLAYED);
        return state.BuffersQueued>=kBuffers;
    }
    bool Play(const Frame* frames,int n) noexcept {
        auto& pcm=buffers[index];
        for(int i=0;i<kSamples;++i) {
            float sum=0;
            for(int j=0;j<n;++j)sum+=frames[j].gain*frames[j].pcm[i];
            pcm[i]=static_cast<short>(sum>32767.f ? 32767.f : sum< -32768.f ? -32768.f : sum);
        }
        XAUDIO2_BUFFER b{};
        b.AudioBytes=static_cast<UINT32>(sizeof(pcm));
        b.pAudioData=reinterpret_cast<const BYTE*>(pcm);
        index=(index+1)%kBuffers;
        return SUCCEEDED(voice->SubmitSourceBuffer(&b));
    }
};

DWORD WINAPI Worker(void*) {
    if(FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))){crew::Log("DISC output: COM failed");return 0;}
    Output output;
    unsigned active=0;
    bool failed=false;
    DWORD wait=INFINITE;
    for(;;) {
        Frame mix[kSources];
        int count=0;
        if(wait) {
            AcquireSRWLockExclusive(&lock);
            if(!changed)SleepConditionVariableSRW(&ready,&lock,wait,0);
            ReleaseSRWLockExclusive(&lock);
        }
        const bool full=output.Full();
        AcquireSRWLockExclusive(&lock);
        if(generation!=active) {
            active=generation;
            ReleaseSRWLockExclusive(&lock);
            output.Close();
            failed=false;wait=0;
            continue;
        }
        wait=INFINITE;changed=false;
        bool step=false;
        const auto now=GetTickCount64();
        if(!failed)for(auto& s:streams) {
            if(!s.pending)continue;
            if(now-s.last>=kIdleMs){s.pending=0;continue;}
            if(full || now-s.first<kPrimeMs){wait=10;continue;}
            if(s.pending&1u)mix[count++]=s.frames[s.next%kDepth];
            // A missing packet followed by a later one occupies one silent frame.
            ++s.next;s.pending>>=1;step=true;
        }
        ReleaseSRWLockExclusive(&lock);
        if(!step)continue;
        wait=0;
        if(output.Open()) {
            // Opening the audio endpoint can take longer than a mission transition.
            AcquireSRWLockShared(&lock);
            const bool current=generation==active;
            ReleaseSRWLockShared(&lock);
            if(!current || output.Play(mix,count))continue;
        }
        output.Close();
        failed=true;
        crew::Log("DISC output: XAudio2 unavailable, muted until mission reset");
    }
}

BOOL CALLBACK Start(PINIT_ONCE,void*,void**) {
    if(!streams.Allocate("DISC output"))return TRUE;
    HMODULE self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&Worker),&self))return FALSE;
    const HANDLE t=CreateThread(nullptr,0,&Worker,nullptr,0,nullptr);
    if(!t)return FALSE;
    CloseHandle(t);
    return TRUE;
}
}  // namespace

void Submit(int player,unsigned short seq,const short (&samples)[320],float gain) noexcept {
    if(player<0 || !std::isfinite(gain) || gain<=0.f)return;
    if(!InitOnceExecuteOnce(&once,&Start,nullptr,nullptr) || !streams.Allocated())return;
    if(!TryAcquireSRWLockExclusive(&lock))return;
    Queue(player,seq,samples,gain>1.f ? 1.f : gain);
    ReleaseSRWLockExclusive(&lock);
    WakeConditionVariable(&ready);
}

void Reset() noexcept {
    if(!streams.Allocated())return;
    AcquireSRWLockExclusive(&lock);
    for(auto& s:streams){s.player=-1;s.pending=0;}
    ++generation;changed=true;
    ReleaseSRWLockExclusive(&lock);
    WakeConditionVariable(&ready);
}
}  // namespace disc_output
