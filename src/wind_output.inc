// Keep wind generation off both the game thread and XAudio's callback.
// The existing sound watchdog is the single owner of these three chunks.
SRWLOCK environmentLock=SRWLOCK_INIT;
wind::Frame environmentFrame{};
ULONGLONG environmentAt=0;
struct WindStream {
    static constexpr unsigned frames=wind::kRate/100;
    wind::Synth synth;
    IXAudio2SourceVoice* v=nullptr;
    unsigned next=0;
    std::uint32_t generation=0;
    std::int16_t pcm[3][frames*2]{};
    ULONGLONG retryAt=0;
    void Stop() noexcept {
        if(v){v->Stop(0);v->DestroyVoice();v=nullptr;}
        next=0;
    }
    bool Retry(const char* message) noexcept {
        Stop();
        if(!retryAt)Log("WIND %s; retrying after a second",message);
        retryAt=GetTickCount64()+1000;
        return false;
    }
    bool Update(bool paused) noexcept {
        wind::Frame controls{};
        AcquireSRWLockShared(&environmentLock);
        if(!paused && GetTickCount64()-environmentAt<=kQuietMs)controls=environmentFrame;
        ReleaseSRWLockShared(&environmentLock);
        if(!controls.listeners){Stop();retryAt=0;return false;}
        if(generation!=controls.generation){Stop();generation=controls.generation;retryAt=0;}
        if(GetTickCount64()<retryAt)return false;
        const bool fresh=!v;
        if(!v) {
            WAVEFORMATEX format{};
            format.wFormatTag=WAVE_FORMAT_PCM;format.nChannels=2;format.nSamplesPerSec=wind::kRate;
            format.wBitsPerSample=16;format.nBlockAlign=4;format.nAvgBytesPerSec=4*wind::kRate;
            if(FAILED(engine->CreateSourceVoice(&v,&format,XAUDIO2_VOICE_NOPITCH,1.f)))
                return Retry("source voice unavailable");
            synth={};
        }
        XAUDIO2_VOICE_STATE state{};v->GetState(&state,XAUDIO2_VOICE_NOSAMPLESPLAYED);
        for(UINT32 count=state.BuffersQueued;count<3;++count) {
            auto& samples=pcm[next];
            synth.Render(controls,samples,frames);
            XAUDIO2_BUFFER b{};
            b.AudioBytes=sizeof(samples);b.pAudioData=reinterpret_cast<const BYTE*>(samples);
            if(FAILED(v->SubmitSourceBuffer(&b)))return Retry("stream submission refused");
            next=(next+1)%3;
        }
        if(fresh) {
            if(FAILED(v->Start(0)))return Retry("stream start failed");
            Log("WIND stereo stream ready %u Hz, %u listener(s)",wind::kRate,controls.listeners);
            retryAt=0;
        }
        return true;
    }
};
