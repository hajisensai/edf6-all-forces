#include "disc_output.h"
#include "disc_codec.h"
#include "lazy_rows.h"
#include <xaudio2.h>
#include <cmath>
#include <cstring>
#include <new>

namespace disc_output {
namespace {
constexpr int kSources=16,kDepth=16;
// Music: a tenth of a second kept ahead (a sender's game frame, the network's jitter) is worth its delay.
constexpr int kConceal=2;
constexpr ULONGLONG kPrimeMs=100,kIdleMs=400;
struct Frame { disc_codec::Packet packet; float gain; };
struct Stream {
    int player=-1;
    ULONGLONG first=0,last=0;
    unsigned run=0;        // another one: the decoder starts over
    bool playing=false;    // past its first kPrimeMs; ran dry: gathers them again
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
void Queue(int player,unsigned short seq,const void* bytes,std::size_t size,float gain) noexcept {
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
        s.player=player;s.next=seq;s.pending=0;s.first=now;s.playing=false;++s.run;ahead=0;
    }
    if(s.pending&(1u<<ahead))return;
    Frame& f=s.frames[seq%kDepth];
    std::memcpy(f.packet.data,bytes,size);
    f.packet.size=static_cast<unsigned>(size);
    f.gain=gain;
    if(!s.pending && !s.playing)s.first=now;
    s.last=now;s.pending|=1u<<ahead;
    changed=true;
}

constexpr int kFloats=disc_codec::kSamples*disc_codec::kChannels;

// Only the playback thread touches the device or the PCM referenced by XAudio2.
// Buffers complete in submission order, so a free slot makes the next ring entry safe.
struct Output {
    static constexpr UINT32 kBuffers=3;
    IXAudio2* engine=nullptr;
    IXAudio2MasteringVoice* master=nullptr;
    IXAudio2SourceVoice* voice=nullptr;
    disc_codec::Pcm buffers[kBuffers]{};
    UINT32 index=0;

    bool Open() noexcept {
        if(voice)return true;
        const WAVEFORMATEX format{WAVE_FORMAT_PCM,disc_codec::kChannels,disc_codec::kRate,
            disc_codec::kRate*disc_codec::kChannels*2,disc_codec::kChannels*2,16,0};
        return SUCCEEDED(XAudio2Create(&engine)) && SUCCEEDED(engine->CreateMasteringVoice(&master)) &&
               SUCCEEDED(engine->CreateSourceVoice(&voice,&format)) && SUCCEEDED(voice->Start());
    }
    void Close() noexcept {
        if(voice){voice->DestroyVoice();voice=nullptr;}
        if(master){master->DestroyVoice();master=nullptr;}
        if(engine){engine->Release();engine=nullptr;}
        index=0;
    }
    UINT32 Queued() const noexcept {
        XAUDIO2_VOICE_STATE state{};
        if(voice)voice->GetState(&state,XAUDIO2_VOICE_NOSAMPLESPLAYED);
        return state.BuffersQueued;
    }
    bool Play(const float (&mix)[kFloats]) noexcept {
        auto& pcm=buffers[index];
        for(int i=0;i<kFloats;++i)pcm[i]=static_cast<short>(mix[i]>32767.f ? 32767.f : mix[i]<-32768.f ? -32768.f : mix[i]);
        XAUDIO2_BUFFER b{};
        b.AudioBytes=static_cast<UINT32>(sizeof(pcm));
        b.pAudioData=reinterpret_cast<const BYTE*>(pcm);
        index=(index+1)%kBuffers;
        return SUCCEEDED(voice->SubmitSourceBuffer(&b));
    }
};

// The playback thread's own: each stream's decoder, and the frame taken out from under the lock.
struct Voice {
    disc_codec::Decoder decoder;
    unsigned run=0;
    bool taken=false;
    int missed=0;
    Frame frame;           // the last one there was
};
struct Work {
    Voice voices[kSources];
    float mix[kFloats];
    disc_codec::Pcm pcm;
};
// False: Windows has no AAC decoder.
bool Mix(Work& w) noexcept {
    std::memset(w.mix,0,sizeof(w.mix));
    for(auto& v:w.voices) {
        if(!v.taken)continue;
        v.taken=false;
        if(!v.decoder.Opened()) {
            const HRESULT hr=v.decoder.Open();
            if(FAILED(hr)){crew::Log("DISC output: no AAC decoder (0x%08lX)",static_cast<unsigned long>(hr));return false;}
        }
        if(!v.decoder.Decode(v.frame.packet.data,v.frame.packet.size,w.pcm))continue;
        for(int i=0;i<kFloats;++i)w.mix[i]+=v.frame.gain*w.pcm[i];
    }
    return true;
}

void Run(Work& w) noexcept {
    Output output;
    unsigned active=0;
    bool failed=false;
    DWORD wait=INFINITE;
    for(;;) {
        if(wait) {
            AcquireSRWLockExclusive(&lock);
            if(!changed)SleepConditionVariableSRW(&ready,&lock,wait,0);
            ReleaseSRWLockExclusive(&lock);
        }
        const UINT32 queued=output.Queued();
        const bool full=queued>=Output::kBuffers;
        AcquireSRWLockExclusive(&lock);
        if(generation!=active) {
            active=generation;
            ReleaseSRWLockExclusive(&lock);
            output.Close();
            for(auto& v:w.voices){v.decoder.Close();v.taken=false;}
            failed=false;wait=0;
            continue;
        }
        wait=INFINITE;changed=false;
        bool step=false;
        const auto now=GetTickCount64();
        int at=-1;
        unsigned stepped=0;
        if(!failed)for(auto& s:streams) {
            Voice& v=w.voices[++at];
            if(s.pending && now-s.last>=kIdleMs)s.pending=0;
            // Nothing left of it in the device either: what comes next is gathered first, or every late packet is heard.
            if(s.playing && !queued && s.pending<8u){s.playing=false;s.first=now;}
            if(!s.pending)continue;
            if(!s.playing && now-s.first<kPrimeMs){wait=10;continue;}
            if(full){wait=10;continue;}
            s.playing=true;
            if(v.run!=s.run){v.run=s.run;v.missed=kConceal;v.decoder.Restart();}
            if(s.pending&1u){v.frame=s.frames[s.next%kDepth];v.missed=0;v.taken=true;}
            // A missing packet followed by a later one: the one before it once more, a hole in the music is heard and
            // that is not. A longer gap is silent.
            else v.taken=++v.missed<=kConceal;
            ++s.next;s.pending>>=1;step=true;stepped|=1u<<at;
        }
        // The same for one that ran dry while others keep the device busy.
        at=0;
        if(step)for(auto& s:streams){if(!(stepped>>at&1u) && !s.pending)s.playing=false;++at;}
        ReleaseSRWLockExclusive(&lock);
        if(!step)continue;
        wait=0;
        if(output.Open()) {
            // Opening the audio endpoint can take longer than a mission transition.
            AcquireSRWLockShared(&lock);
            const bool current=generation==active;
            ReleaseSRWLockShared(&lock);
            if(!current || (Mix(w) && output.Play(w.mix)))continue;
        }
        output.Close();
        failed=true;
        crew::Log("DISC output: muted until mission reset");
    }
}

DWORD WINAPI Worker(void*) {
    if(FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))){crew::Log("DISC output: COM failed");return 0;}
    Work* const work=new(std::nothrow) Work;
    if(work)Run(*work);
    else crew::Log("DISC output: out of memory");
    return 0;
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

void Submit(int player,unsigned short seq,const void* bytes,std::size_t size,float gain) noexcept {
    if(player<0 || !bytes || !size || size>disc_codec::kMostPacket || !std::isfinite(gain) || gain<=0.f)return;
    if(!InitOnceExecuteOnce(&once,&Start,nullptr,nullptr) || !streams.Allocated())return;
    if(!TryAcquireSRWLockExclusive(&lock))return;
    Queue(player,seq,bytes,size,gain>1.f ? 1.f : gain);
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
