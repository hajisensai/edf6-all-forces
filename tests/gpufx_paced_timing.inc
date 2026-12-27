// Included by gpufx_gpu_test.cpp so the paced runs use the same rig, camera,
// targets and batches as the burst benchmark. No game or swap chain involved.
namespace {
bool ReadCount(const char* text,unsigned low,unsigned high,unsigned& result) {
    unsigned n=0;
    for(;*text;++text) {
        if(*text<'0' || *text>'9')return false;
        n=n*10+static_cast<unsigned>(*text-'0');
        if(n>high)return false;
    }
    if(n<low)return false;
    result=n;return true;
}

struct PaceClock {
    LARGE_INTEGER frequency{};
    HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                        TIMER_MODIFY_STATE|SYNCHRONIZE);
    PaceClock(){QueryPerformanceFrequency(&frequency);}
    ~PaceClock(){if(timer)CloseHandle(timer);}
    PaceClock(const PaceClock&)=delete;
    PaceClock& operator=(const PaceClock&)=delete;
    static LONGLONG Now() {
        LARGE_INTEGER counter{};QueryPerformanceCounter(&counter);return counter.QuadPart;
    }
    double Ms(LONGLONG ticks) const {
        return 1000.*static_cast<double>(ticks)/static_cast<double>(frequency.QuadPart);
    }
    LONGLONG Until(LONGLONG deadline) const {
        // Sleep for the long part of each slot. Never wait on the GPU here.
        for(;;) {
            const auto t=Now();
            if(t>=deadline)return t;
            const double left=Ms(deadline-t);
            if(timer && left>.4) {
                LARGE_INTEGER due{};due.QuadPart=-static_cast<LONGLONG>((left-.25)*10000.);
                if(SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE)) {
                    WaitForSingleObject(timer,100);continue;
                }
            }
            YieldProcessor();
        }
    }
};

struct FrameQueries {
    ComPtr<ID3D11Query> disjoint,begin,end;
    bool composed=false;
    bool Create(ID3D11Device* device) {
        D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
        if(FAILED(device->CreateQuery(&q,&disjoint)))return false;
        q.Query=D3D11_QUERY_TIMESTAMP;
        return SUCCEEDED(device->CreateQuery(&q,&begin)) && SUCCEEDED(device->CreateQuery(&q,&end));
    }
    bool Resolve(ID3D11DeviceContext* c,LONGLONG timeout,double& ms) const {
        auto get=[&](ID3D11Query* q,auto& value) {
            while(PaceClock::Now()<timeout) {
                const HRESULT hr=c->GetData(q,&value,sizeof(value),D3D11_ASYNC_GETDATA_DONOTFLUSH);
                if(hr!=S_FALSE)return hr==S_OK;
                Sleep(1);
            }
            return false;
        };
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
        UINT64 first=0,last=0;
        if(!get(disjoint.Get(),clock) || !get(begin.Get(),first) || !get(end.Get(),last))return false;
        ms=clock.Disjoint || !clock.Frequency || last<=first ? -1. :
            1000.*static_cast<double>(last-first)/static_cast<double>(clock.Frequency);
        return true;
    }
};

void PrintTiming(const char* metric,std::vector<double>& values,double budget=0.) {
    if(values.empty()){std::printf("  %s n=0\n",metric);return;}
    std::sort(values.begin(),values.end());
    const auto percentile=[&](unsigned p){return values[(values.size()*p+99)/100-1];};
    std::printf("  %s n=%zu p50=%.4f p95=%.4f p99=%.4f max=%.4f",
        metric,values.size(),percentile(50),percentile(95),percentile(99),values.back());
    if(budget>0.) {
        const auto over=std::count_if(values.begin(),values.end(),[&](double v){return v>budget;});
        std::printf(" overBudget=%zu",static_cast<std::size_t>(over));
    }
    std::printf("\n");
}

// Static scene. Compare a full-width scanline against each reference, not
// just a "submitted" bit. The test copies one distinct row per frame to the
// existing 2160-row staging texture and maps only once, after all submissions.
using Scanline=std::vector<std::uint16_t>;
constexpr float timingColor[]={.36f,.40f,.47f,.75f};
// The line passes through both the lower half of the puff and the puddle.
constexpr D3D11_BOX timingStrip{0,1300,0,3840,1301,1};

// Exercise the production asynchronous path before asking the diagnostic
// synchronous mode for a reference. Only the harness waits between frames.
// Save the first fallback and the first real composition for pixel checks.
int WarmDxr(Rig& rig,Renderer& renderer,ViewParams view,const Batch* batches,unsigned hz,
            const Scanline* fallback=nullptr,Scanline* firstAsync=nullptr) {
    view.rayMode=1;
    const PaceClock clock;
    auto* c=rig.context.Get();
    const auto start=clock.Now();
    const float depth=DepthFromViewZ(view.proj,-12.f);
    double firstDraw=0,maxPending=0,attach=0,queuedAt=0;
    unsigned pending=0;
    while(clock.Ms(clock.Now()-start)<15000.) {
        const auto frame=clock.Now();
        c->ClearRenderTargetView(rig.rtv.Get(),timingColor);
        c->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,depth,0);
        Stats s{};
        const auto before=clock.Now();
        if(!renderer.Draw(c,rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,view,batches,2,&s))return 3;
        const auto after=clock.Now();
        if(s.rayFailure) {
            std::printf("DXR unavailable %s (0x%08lX)\n",s.rayFailure,s.rayError);
            return s.rayError==DXGI_ERROR_UNSUPPORTED || s.rayError==E_NOINTERFACE ? 77 : 3;
        }
        if(s.drawn!=2 || s.shapesDrawn!=1 || s.batches!=2)return 3;
        const double cpu=clock.Ms(after-before);
        if(!pending) {
            if(s.rayError!=S_FALSE){std::printf("missing DX11 cold-start fallback\n");return 6;}
            firstDraw=cpu;
            if(fallback)c->CopySubresourceRegion(rig.readColor.Get(),0,0,0,0,rig.color.Get(),0,&timingStrip);
        }
        if(s.rayError==S_FALSE) {
            if(s.rayQueued || s.rayComposed)return 6;
            maxPending=(std::max)(maxPending,cpu);++pending;
        }
        if(s.rayQueued && !queuedAt){queuedAt=clock.Ms(after-start);attach=cpu;}
        if(s.rayComposed && firstAsync)
            c->CopySubresourceRegion(rig.readColor.Get(),0,0,1,0,rig.color.Get(),0,&timingStrip);
        c->Flush();
        if(s.rayComposed) {
            if(!s.rayQueued || s.rayAge>2)return 6;
            std::printf("DXR cold firstDrawMs=%.4f pendingFrames=%u maxPendingMs=%.4f "
                        "firstQueuedAtMs=%.4f firstQueuedDrawMs=%.4f firstComposedAtMs=%.4f age=%u\n",
                        firstDraw,pending,maxPending,queuedAt,attach,clock.Ms(after-start),s.rayAge);
            if(fallback && firstAsync) {
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if(FAILED(c->Map(rig.readColor.Get(),0,D3D11_MAP_READ,0,&mapped)))return 4;
                const auto* first=static_cast<const std::uint16_t*>(mapped.pData);
                const auto* result=reinterpret_cast<const std::uint16_t*>(
                    static_cast<const unsigned char*>(mapped.pData)+mapped.RowPitch);
                const bool same=fallback->size()==3840*4 && std::equal(fallback->begin(),fallback->end(),first);
                firstAsync->assign(result,result+3840*4);
                c->Unmap(rig.readColor.Get(),0);
                if(!same){std::printf("DX11 fallback pixels changed during startup\n");return 6;}
            }
            return 0;
        }
        clock.Until(frame+clock.frequency.QuadPart/hz);
    }
    std::printf("DXR cold-start timeout after %u fallback frames\n",pending);
    return 6;
}

unsigned VerifyOutput(Rig& rig,const std::vector<FrameQueries>& samples,int mode,Scanline& base,Scanline& sync) {
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if(FAILED(rig.context->Map(rig.readColor.Get(),0,D3D11_MAP_READ,0,&mapped)))return 0;
    unsigned verified=0;
    for(std::size_t i=0;i<samples.size();++i) {
        const auto* row=reinterpret_cast<const std::uint16_t*>(
            static_cast<const unsigned char*>(mapped.pData)+i*mapped.RowPitch);
        constexpr unsigned words=3840*4;
        if(std::any_of(row,row+words,[](std::uint16_t h){return (h&0x7c00)==0x7c00;}))continue;
        if(mode==0 && base.empty())base.assign(row,row+words);
        if(mode==2 && samples[i].composed && sync.empty())sync.assign(row,row+words);
        const auto& reference=mode==0 ? base : sync;
        if((!mode || samples[i].composed) && reference.size()==words &&
           std::equal(reference.begin(),reference.end(),row))++verified;
    }
    rig.context->Unmap(rig.readColor.Get(),0);
    return verified;
}

int PacedTiming(Rig& rig,Renderer& renderer,ViewParams view,const Batch* batches,unsigned hz,unsigned frames) {
    constexpr unsigned warmup=16;
    const double budget=1000./hz;
    const PaceClock clock;
    std::vector<FrameQueries> samples(frames);
    for(auto& frame:samples)if(!frame.Create(rig.device.Get()))return 2;
    auto* c=rig.context.Get();
    // Same surface, wet patch, four emitters, smoke and cloud shadow in all
    // three cases. A wall behind the camera exercises off-screen intersections.
    const rays::Triangle wall[]={
        {{-60,-60,2},{60,-60,2},{60,60,2},{.8f,.3f,.1f}},
        {{-60,-60,2},{60,60,2},{-60,60,2},{.8f,.3f,.1f}}
    };
    view.worldSnapshot=std::make_shared<const std::vector<rays::Triangle>>(wall,wall+2);
    view.geometry=view.worldSnapshot->data();view.triangleCount=2;view.wetness=.8f;
    view.cloud[0]=300;view.cloud[1]=180;view.cloud[2]=-.6f;view.cloud[3]=1100;
    view.bounceCount=4;
    for(auto& p:view.bounce){p[2]=-9;p[3]=9;p[4]=.6f;p[5]=.3f;p[6]=.1f;}
    const float depth=DepthFromViewZ(view.proj,-12.f);
    std::printf("paced target=%uHz budget=%.4fms warmup=%u frames=%u\n",hz,budget,warmup,frames);
    Scanline base,sync,firstAsync;
    bool complete=true;
    unsigned tick=0;
    for(int mode:{0,2,1}) {
        if(mode==2) {
            const int result=WarmDxr(rig,renderer,view,batches,hz,&base,&firstAsync);
            if(result)return result;
        }
        view.rayMode=mode;
        unsigned queued=0,composed=0,age[3]{},late=0,rebuilt=0;
        std::vector<double> cpu,submit,gpu,gap;
        cpu.reserve(frames);submit.reserve(frames);gap.reserve(frames);gpu.reserve(frames);
        LONGLONG epoch=0,slot=0,firstSlot=0,firstStart=0,lastStart=0;
        const auto target=[&](LONGLONG index){return epoch+index*clock.frequency.QuadPart/hz;};
        double firstCpu=0;
        // The first call may compile shaders. Start the
        // paced warmup after it, then measure without resetting history.
        for(unsigned draw=0;draw<1+warmup+frames;++draw) {
            const bool measure=draw>warmup;
            const unsigned index=measure ? draw-warmup-1 : 0;
            if(draw==1)epoch=clock.Now();
            const auto start=draw ? clock.Until(target(slot)) : clock.Now();
            if(draw) {
                // Keep wall-clock phase, skip missed slots instead of bursting.
                const auto elapsed=(start-epoch)*hz/clock.frequency.QuadPart;
                if(elapsed>slot){tick+=static_cast<unsigned>(elapsed-slot);slot=elapsed;}
                ++slot;
            }
            if(measure && !index){firstStart=start;firstSlot=slot-1;}
            view.clock=static_cast<float>(tick++)/static_cast<float>(hz);
            c->ClearRenderTargetView(rig.rtv.Get(),timingColor);
            c->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,depth,0);
            auto& q=samples[index];
            if(measure){c->Begin(q.disjoint.Get());c->End(q.begin.Get());}
            Stats s{};
            const auto before=clock.Now();
            if(!renderer.Draw(c,rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,view,batches,2,&s)) {
                std::printf("paced draw refused: %s\n",s.refused ? s.refused : "unknown");return 3;
            }
            const auto after=clock.Now();
            if(s.rayFailure){std::printf("DXR unavailable %s (0x%08lX)\n",s.rayFailure,s.rayError);return 77;}
            if(s.drawn!=2 || s.shapesDrawn!=1 || s.batches!=2 || s.rayAge>2)return 3;
            if(measure) {
                c->End(q.end.Get());c->End(q.disjoint.Get());
                c->CopySubresourceRegion(rig.readColor.Get(),0,0,index,0,rig.color.Get(),0,&timingStrip);
            }
            c->Flush();
            const auto finish=clock.Now();
            if(!draw)firstCpu=clock.Ms(after-before);
            if(!measure)continue;
            q.composed=s.rayComposed;
            queued+=s.rayQueued;composed+=s.rayComposed;rebuilt+=s.rayRebuilt;
            if(s.rayComposed)++age[s.rayAge];
            cpu.push_back(clock.Ms(after-before));submit.push_back(clock.Ms(finish-start));
            if(finish>target(slot))++late;
            if(index)gap.push_back(clock.Ms(start-lastStart));
            lastStart=start;
        }
        // Take no CPU readback or query wait in the measured submission loop.
        const auto timeout=clock.Now()+clock.frequency.QuadPart*10;
        for(const auto& q:samples) {
            double ms=0;
            if(!q.Resolve(c,timeout,ms)){std::printf("GPU timestamp read failed\n");return 4;}
            if(ms>=0)gpu.push_back(ms);
        }
        const auto verified=VerifyOutput(rig,samples,mode,base,sync);
        const auto skipped=slot-firstSlot-frames;
        const double rate=1000.*(frames-1)/clock.Ms(lastStart-firstStart);
        std::printf("paced %s firstDrawMs=%.4f submitHz=%.2f skippedSlots=%lld lateSubmits=%u "
                    "invalidGpu=%zu verified=%u/%u\n",
            !mode ? "raysOff" : mode==2 ? "dxrSync" : "dxrAsync",firstCpu,rate,skipped,late,
            samples.size()-gpu.size(),verified,frames);
        if(mode && queued>1) {
            std::printf("  static wall BLAS rebuilds=%u\n",rebuilt);
            if(rebuilt>1)return 9;
        }
        if(mode)std::printf("  queued=%u composed=%u queueMiss=%u historyMiss=%u age0/1/2=%u/%u/%u\n",
            queued,composed,frames-queued,queued-composed,age[0],age[1],age[2]);
        PrintTiming("cpuDrawMs",cpu,budget);
        PrintTiming("cpuSubmitMs",submit,budget);
        PrintTiming("gpuDrawMs",gpu,budget);
        PrintTiming("startGapMs",gap);
        if(mode==2) {
            unsigned changed=0;
            if(base.size()==sync.size())for(std::size_t i=0;i<sync.size();i+=4)
                if(std::memcmp(&base[i],&sync[i],3*sizeof(std::uint16_t)))++changed;
            std::printf("  dxrChangedRgbPixels=%u/3840 firstAsyncMatchesSync=%d\n",changed,firstAsync==sync);
            if(!changed || firstAsync!=sync)complete=false;
        }
        if(verified!=frames || gpu.size()!=frames || (mode && queued!=frames))complete=false;
    }
    // Out of the timing window, move a single oriented instance between
    // the observer and the off-camera wall. Its existing BLAS must remain
    // byte-for-byte reusable. Removing the instance restores the old row.
    if(complete) {
        rays::Actor actor{};
        actor.axis[0][0]=actor.axis[1][1]=50.f;
        actor.axis[2][2]=.35f;actor.centre[2]=1.f;actor.material=1;
        view.rayMode=2;
        Scanline rows[3];
        for(unsigned i=0;i<3;++i) {
            view.actors=i==2 ? nullptr : &actor;
            view.actorCount=i==2 ? 0u : 1u;
            actor.centre[0]=i==1 ? 1000.f : 0.f;
            c->ClearRenderTargetView(rig.rtv.Get(),timingColor);
            c->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,depth,0);
            Stats state{};
            if(!renderer.Draw(c,rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,view,batches,2,&state) ||
               !state.rayComposed || state.rayRebuilt || state.rayAge)return 9;
            c->CopySubresourceRegion(rig.readColor.Get(),0,0,0,0,rig.color.Get(),0,&timingStrip);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if(FAILED(c->Map(rig.readColor.Get(),0,D3D11_MAP_READ,0,&mapped)))return 4;
            const auto* p=static_cast<const std::uint16_t*>(mapped.pData);
            rows[i].assign(p,p+3840*4);
            c->Unmap(rig.readColor.Get(),0);
        }
        unsigned changed=0;
        for(std::size_t i=0;i<sync.size();i+=4)
            if(std::memcmp(&rows[0][i],&sync[i],3*sizeof(std::uint16_t)))++changed;
        std::printf("  off-camera actor changed=%u movedClear=%d removedClear=%d worldRebuilds=0\n",
                    changed,rows[1]==sync,rows[2]==sync);
        if(!changed || rows[1]!=sync || rows[2]!=sync)return 9;
    }
    return complete ? 0 : 6;
}
} // namespace
