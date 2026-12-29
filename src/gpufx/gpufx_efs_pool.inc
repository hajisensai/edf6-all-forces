// Included by gpufx.cpp. Native EFS draws and transient compute inputs. See docs/re/gpufx-re.md.
// Ktaro's EfsBufferPool v1.0.0 suggested these draw families and sites.
// Keep real EDF shared owners and DEFAULT buffers. No fake control block,
// no global creator detour and no change to the renderer's release path.
namespace nativepool {
using namespace efspool;
constexpr unsigned kCreate=0x1116820,kDestroy=0x11167E0,kRenderer=0x2136FF0;
constexpr unsigned kSites[3][3]={{0x10DD422,0x10DD447,0x10DD4BB},{0x10DC252,0x10DC277,0x10DC2EB},
                                  {0x10DEA1E,0x10DEA41,0x10DEAA2}};
constexpr unsigned kDraws[]={kEfsQuadDraw,0x10DC020,0x10DE520};
constexpr unsigned kSlotsDraw[]={kEfsQuadSlot,0x19DC0B0,0x1A39DA0};
constexpr unsigned char kCreateSig[]={0x40,0x53,0x55,0x56,0x57,0x41,0x56,0x48,0x83,0xEC,0x60};
constexpr unsigned char kAliasSig[]={0x48,0x8B,0x47,0x08,0x48,0x85,0xC0,0x74,0x08,0x48,0x89,0x47,0x20,0xB0,0x01};
constexpr unsigned char kDtorSig[]={0x48,0x8D,0x05,0xF9,0x2D,0x65,0x00,0x48,0x89,0x01,0xE9,0x31,0x99,0x04,0x00};
constexpr unsigned char kRetainSig[]={0xF0,0xFF,0x41,0x08};
using CreateFn=bool(__fastcall*)(Native*,void*,unsigned,unsigned,const void*);
using DestroyFn=void(__fastcall*)(Native*);
struct Entry { Native held{};ID3D11Buffer* buffer=nullptr; };
struct Variants {
    Entry entry[kVariants]{};
    Contents contents{};
};
LazyRows<Variants,kSmall> variants;
struct Counts {
    unsigned calls[kInputs]{},hits[kInputs]{},created=0,rejected=0;
    unsigned unchanged=0;
    unsigned long long bytes=0;
    long long stockTicks=0,uploadTicks=0;
};
struct Cache {
    ID3D11DeviceContext* context=nullptr;
    ID3D11Device* device=nullptr;
    efspool::Key keys[kInputs][kSlots]{};
    Entry entries[kInputs][kSlots]{};
    std::uint64_t order=0;
    unsigned frames=0;
    Counts stats{},compute{};
};
Cache cache;
std::atomic<bool> enabled{false},clearRequested{false};
bool poolOn=false;
thread_local bool renderThread=false;
thread_local ID3D11DeviceContext* drawing=nullptr;
thread_local int family=-1;
bool installedPool=false;

void Drop(Entry& e) noexcept {
    if(e.held.ctrl)reinterpret_cast<DestroyFn>(image+kDestroy)(&e.held);
    e={};
}
void Clear() noexcept {
    for(auto& group:cache.entries)for(auto& e:group)Drop(e);
    for(auto& row:variants) {
        for(auto& entry:row.entry)Drop(entry);
        row.contents.Clear();
    }
    cache={};
}
bool Compatible() noexcept {
    return !GetModuleHandleW(L"EfsBufferPool.dll") && Matches(kCreate,kCreateSig,sizeof(kCreateSig)) &&
           Matches(0x1116953,kAliasSig,sizeof(kAliasSig)) && Matches(kDestroy,kDtorSig,sizeof(kDtorSig)) &&
           Matches(0x15E657,kRetainSig,sizeof(kRetainSig));
}
// Called on the recording's rendering context. It is already held in
// worldContext. Never make a deferred context share an immediate buffer.
void Begin(ID3D11DeviceContext* dc) noexcept {
    renderThread=false;
    if(!installedPool)return;
    static const bool clean=Compatible(); // catches a plugin loaded after ours
    const bool wanted=enabled.load(std::memory_order_relaxed);
    const bool measure=optPackingStats.load(std::memory_order_relaxed) || optProbe.load(std::memory_order_relaxed);
    if(clearRequested.exchange(false,std::memory_order_acq_rel) || wanted!=poolOn)Clear();
    poolOn=wanted;
    if(!clean || (!wanted && !measure) || dc!=worldContext.Get() || !dc) {
        if(cache.context)Clear();
        return;
    }
    if(cache.context!=dc) {
        Clear();
        ComPtr<ID3D11Device> dev;
        dc->GetDevice(&dev);
        if(!dev || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return;
        cache.context=dc;cache.device=dev.Get();
    }
    renderThread=true;
    if(++cache.frames<300)return;
    const auto& s=cache.stats;
    if((measure || s.created) && (s.calls[0] || s.calls[1] || s.calls[2])) {
        LARGE_INTEGER hz;QueryPerformanceFrequency(&hz);
        const double ms=1000.0/static_cast<double>(hz.QuadPart);
        Log("EFSPOOL views=%u quad=%u/%u ring=%u/%u distortion=%u/%u created=%u fallback=%u bytes=%llu upload_ms=%.3f stock_ms=%.3f enabled=%d",
            cache.frames,s.hits[0],s.calls[0],s.hits[1],s.calls[1],s.hits[2],s.calls[2],s.created,s.rejected,s.bytes,
            static_cast<double>(s.uploadTicks)*ms,static_cast<double>(s.stockTicks)*ms,poolOn ? 1 : 0);
    }
    const auto& c=cache.compute;
    if(c.calls[kComputeInput] && (measure || c.created)) {
        LARGE_INTEGER hz;QueryPerformanceFrequency(&hz);
        const double ms=1000.0/static_cast<double>(hz.QuadPart);
        Log("FXINPUT views=%u reuse=%u/%u unchanged=%u created=%u fallback=%u bytes=%llu reuse_ms=%.3f stock_ms=%.3f enabled=%d",
            cache.frames,c.hits[kComputeInput],c.calls[kComputeInput],c.unchanged,c.created,c.rejected,c.bytes,
            static_cast<double>(c.uploadTicks)*ms,
            static_cast<double>(c.stockTicks)*ms,poolOn ? 1 : 0);
    }
    cache.stats={};cache.compute={};cache.frames=0;
}

template<unsigned Kind,unsigned Input>
bool __fastcall Create(Native* dst,void* rendererObject,unsigned stride,unsigned count,const void* data) {
    const auto stock=reinterpret_cast<CreateFn>(image+kCreate);
    if(!renderThread || family!=static_cast<int>(Kind) || !drawing || drawing!=cache.context)
        return stock(dst,rendererObject,stride,count,data);
    auto& stats=Kind==kComputeInput ? cache.compute : cache.stats;
    ++stats.calls[Kind];
    if(!Eligible(Input,stride,count,data) || !dst || dst->ctrl || dst->resource || dst->renderer || dst->alias ||
       rendererObject!=image+kRenderer || At<void*>(rendererObject,0x80)!=cache.device) {
        ++stats.rejected;
        return stock(dst,rendererObject,stride,count,data);
    }
    const bool timed=optPackingStats.load(std::memory_order_relaxed) || optProbe.load(std::memory_order_relaxed);
    LARGE_INTEGER start{},end{};
    if(timed)QueryPerformanceCounter(&start);
    if(!poolOn) {
        // A/B probe only. With diagnostics off the disabled path bypasses
        // the pool entirely and does not query a timer or keep resources.
        const bool result=stock(dst,rendererObject,stride,count,data);
        if(timed){QueryPerformanceCounter(&end);stats.stockTicks+=end.QuadPart-start.QuadPart;}
        if(result)++stats.created;else ++stats.rejected;
        return result;
    }
    const auto pick=Pick(cache.keys[Input],count);
    Contents* contents=nullptr;
    Entry* selected=&cache.entries[Input][pick.slot];
    if constexpr(Input==kComputeInput) {
        if(count<=kSmall && variants.Allocate("compute input contents")) {
            auto& row=variants[count-1];
            contents=&row.contents;
            const int same=contents->Find(count,data);
            if(same>=0 && dst->vt==row.entry[same].held.vt) {
                Copy(*dst,row.entry[same].held);
                ++stats.unchanged;++stats.hits[Kind];
                if(timed){QueryPerformanceCounter(&end);stats.uploadTicks+=end.QuadPart-start.QuadPart;}
                return true;
            }
            selected=&row.entry[contents->next];
        }
    }
    auto& e=*selected;
    if(e.buffer && (contents || pick.hit) && dst->vt==e.held.vt) {
        // UpdateSubresource takes its own copy before returning. The
        // immediate context orders it after the preceding draw. Reuse
        // only identically sized SRVs on the very same native context.
        Upload(drawing,e.buffer,*dst,e.held,data);
        if(contents)contents->Store(count,data);
        else cache.keys[Input][pick.slot].last=++cache.order;
        ++stats.hits[Kind];stats.bytes+=stride*count;
        if(timed){QueryPerformanceCounter(&end);stats.uploadTicks+=end.QuadPart-start.QuadPart;}
        return true;
    }
    const bool ok=stock(dst,rendererObject,stride,count,data);
    if(timed){QueryPerformanceCounter(&end);stats.stockTicks+=end.QuadPart-start.QuadPart;}
    if(!ok || !dst->resource || dst->resource!=dst->alias || !dst->ctrl || dst->renderer!=rendererObject ||
       At<void*>(dst->ctrl,0x10)!=dst->resource) {++stats.rejected;return ok;}
    auto* buffer=At<ID3D11Buffer*>(dst->resource,0);
    if(!buffer || !At<void*>(dst->resource,8)){++stats.rejected;return ok;}
    if(!MatchesBuffer(buffer,stride,count)){++stats.rejected;return ok;}
    Drop(e);
    Copy(e.held,*dst);e.buffer=buffer;
    if(contents)contents->Store(count,data);
    else cache.keys[Input][pick.slot]={count,++cache.order};
    ++stats.created;
    return true;
}
struct Scope {
    ID3D11DeviceContext* previous=drawing;
    int outer=family;
    Scope(unsigned kind,ID3D11DeviceContext* dc) noexcept {
        family=outer==-1 ? static_cast<int>(kind) : -2;
        drawing=dc;
    }
    ~Scope(){drawing=previous;family=outer;}
};
template<unsigned Kind> void __fastcall Draw(void* self,void* ctx,const float* world,const unsigned char* desc) {
    Scope active(Kind,ctx ? At<ID3D11DeviceContext*>(ctx,kCtxDevice) : nullptr);
    reinterpret_cast<EfsDrawFn>(image+kDraws[Kind])(self,ctx,world,desc);
}
template<unsigned Kind> unsigned InstallGroup() noexcept {
    if(!Matches(kDraws[Kind],kEfsQuadCode,16))return 0;
    if constexpr(Kind==0) {
        if(!efsDrawNext)return 0;
    } else {
        auto** slot=reinterpret_cast<void**>(image+kSlotsDraw[Kind]);
        if(*slot!=image+kDraws[Kind] || !PatchVtableSlot(slot,image+kDraws[Kind],reinterpret_cast<void*>(&Draw<Kind>)))return 0;
    }
    const CreateFn hooks[]={&Create<Kind,0>,&Create<Kind,1>,&Create<Kind,2>};
    unsigned total=0;
    for(unsigned i=0;i<3;++i) {
        const auto site=kSites[Kind][i];
        const unsigned char args[]={0x41,0xB8,static_cast<unsigned char>(kStride[i]),0,0,0};
        if(!Matches(site-17,args,sizeof(args)))continue;
        bool changed=false;
        if(RedirectCall(image+site,image+kCreate,reinterpret_cast<void*>(hooks[i]),changed))++total;
    }
    return total;
}
// This native pass creates a stack-local 32-byte structured input,
// binds CS t5, dispatches, clears t5 and destroys the local owner.
// Its 80-byte output lives on the object and is never pooled here.
constexpr unsigned kCompute=0x16AE40,kComputeCall=0x16C9B1,kInputCall=0x16AF29;
using ComputeFn=void(__fastcall*)(void*,void*,void*);
void __fastcall Compute(void* self,void* ctx,void* arg) {
    Scope active(kComputeInput,ctx ? At<ID3D11DeviceContext*>(ctx,kCtxDevice) : nullptr);
    reinterpret_cast<ComputeFn>(image+kCompute)(self,ctx,arg);
}
bool InstallCompute() noexcept {
    // Check the whole binding lifetime before changing either call.
    constexpr unsigned char args[]={0x48,0x8D,0x4B,0xF0,0x4D,0x8B,0xC6,0x48,0x8B,0xD5};
    if(!Matches(kComputeCall-sizeof(args),args,sizeof(args)) ||
       Fnv(image+kCompute,0x16B369-kCompute)!=0x86130D0Cu)return false;
    bool input=false,scope=false;
    // Without the outer scope Create always forwards to the game.
    return RedirectCall(image+kInputCall,image+kCreate,reinterpret_cast<void*>(&Create<kComputeInput,kComputeInput>),input) && input &&
           RedirectCall(image+kComputeCall,image+kCompute,reinterpret_cast<void*>(&Compute),scope) && scope;
}
void InstallPool() noexcept {
    if(!Compatible()){Log("EFSPOOL disabled: external pool or native signature mismatch");return;}
    const auto quad=InstallGroup<0>(),ring=InstallGroup<1>(),dist=InstallGroup<2>();
    const bool compute=InstallCompute();
    installedPool=quad+ring+dist>0 || compute;
    Log("FXINPUT native compute transient=%d",compute);
    Log("EFSPOOL native structured buffers: quad=%u ring=%u distortion=%u sites",quad,ring,dist);
}
} // namespace nativepool
