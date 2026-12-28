// A render-thread scope around the existing native HUD producer. Order is
// sealed at any incompatible draw, every indexed call and every scope exit.
namespace hudgame {
constexpr UINT vertex=0x1A3EBF0,pixel=0x1A3D970,vertexBytes=3788,pixelBytes=840;
constexpr UINT vsStamp=0x86E32222,psStamp=0x9F4A7028;
bool active=false;
bool MatchShader(const void* p,SIZE_T n) noexcept {
    return active && ((n==vertexBytes && !std::memcmp(p,image+vertex,n)) ||
                      (n==pixelBytes && !std::memcmp(p,image+pixel,n)));
}
void Install() noexcept {
    wchar_t option[3]{};
    if(official || (selected!=Mode::Proof && selected!=Mode::Native) ||
       GetEnvironmentVariableW(L"EDF6_UI12_HUD",option,3)!=1 || option[0]!=L'1')return;
    const bool verified=Match(0xC2FB0,0x2C0,0xFFE1710E) && Match(vertex,vertexBytes,vsStamp) &&
                        Match(pixel,pixelBytes,psStamp) && Match(0x113D470,0x56,0x6BE7F834);
    active=verified && (trailgame::active || survey::InstallIndexed());
    Log("UI12 hud installed=%d verified=%d mode=%s offlineOnly=1",active,verified,
        selected==Mode::Native?"native":"proof");
}
void Count(const hud::BatchEvidence& e) noexcept {
    using coverage::Count;using coverage::Op;using coverage::Path;
    constexpr UINT source=kDraw+3;
    Count(source,Op::Draw,Path::Game11,e.reference);
    Count(source,Op::DrawInstanced,e.published?Path::Native12:e.proof?Path::Proof12:Path::Extra12,e.native);
    Count(source,Op::DrawInstanced,Path::Bridge12,e.bridge12);
    Count(source,Op::Draw,Path::Bridge11,e.returned);
    Count(source,Op::Dispatch,Path::Bridge11,e.bridge11);
    Count(source,Op::Dispatch,Path::Proof11,e.compared);
}
struct Run {
    hud::Collector renderer;
    UINT layer=0,generation=0;
    bool stopped=false,retiring=false;
    ID3D11DeviceContext* context=nullptr;
    UINT64 attempted=0,captured=0,published=0,stock=0,proofs=0,accepted=0,groups=0,native=0,refused=0;
    void Report() const noexcept {
        Log("UI12 hud summary generation=%u attempted=%llu captured=%llu published=%llu stock=%llu refused=%llu "
            "proofs=%llu accepted=%llu batches=%llu nativeDraws=%llu",
            generation,attempted,captured,published,stock,refused,proofs,accepted,groups,native);
    }
    void Flush() noexcept {
        if(!renderer.Pending())return;
        hud::BatchEvidence e{};
        renderer.Flush(selected==Mode::Native,e);
        Count(e);stock+=e.reference;
        if(e.proof) {
            ++proofs;accepted+=e.approved;
            Log("UI12 hud proof generation=%u extent=%ux%u count=%u samples=%u pixels=%u changed=%u visible=%u "
                "errors=%u/%u stencil=%d bands=%u/%u original=%u approved=%d hr=%08lX result=%s",
                generation,e.width,e.height,e.captured,e.samples,e.pixels,e.changed,e.affected,e.sampleErrors,
                e.pixelErrors,e.readOnlyStencil,e.returned,e.tiles,e.reference,e.approved,e.hr,e.error?e.error:"checked");
            if((e.approved && selected==Mode::Proof) || proofs>=5)stopped=true;
        }
        if(e.published) {
            published+=e.captured;native+=e.native;
            if(++groups==1 || !(groups%300))Report();
        } else if(e.error && FAILED(e.hr) && e.hr!=DXGI_ERROR_WAS_STILL_DRAWING) {
            Log("UI12 hud rejected generation=%u reason=%s hr=%08lX completedBands=%u stock=%u",
                generation,e.error,e.hr,e.returned,e.reference);
            stopped=true;
        }
        if(stopped){Report();retiring=!renderer.Reset();}
    }
    void Reset() noexcept {
        const auto now=epoch.load(std::memory_order_acquire);
        if(now!=generation) {
            Flush();
            if(attempted)Report();
            generation=now;retiring=!renderer.Reset();stopped=false;context=nullptr;
            attempted=captured=published=stock=proofs=accepted=groups=native=refused=0;
        } else if(retiring)retiring=!renderer.Reset();
    }
    void Begin(const Byte* owner) noexcept {
        Reset();
        if(layer++){Flush();return;}
        if(!owner || stopped || retiring || !Current(generation))return;
        if(Readable(owner,16))context=At<ID3D11DeviceContext*>(owner,8);
    }
    void End() noexcept {
        if(layer && !--layer) {
            Flush();context=nullptr;
            if(!Current(generation))Reset();
        }
    }
    bool Take(ID3D11DeviceContext* dc,UINT count,UINT first) noexcept {
        if(layer!=1 || !context || dc!=context || stopped || retiring ||
           count!=4 || first || !Current(generation)) {
            if(renderer.Pending())Flush();
            if(!layer && epoch.load(std::memory_order_acquire)!=generation)Reset();
            return false;
        }
        ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
        dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
        const auto v=Identity(vs.Get()),p=Identity(ps.Get());
        if(v.stamp!=vsStamp || p.stamp!=psStamp || v.bytes!=vertexBytes || p.bytes!=pixelBytes){Flush();return false;}
        ++attempted;
        const Pair code{{image+vertex,vertexBytes},{image+pixel,pixelBytes}};
        hud::BatchEvidence e{};
        if(renderer.Capture(dc,code,{Current,generation},e)){++captured;return true;}
        if(renderer.Pending()) {
            Flush();
            if(!stopped && e.hr==S_FALSE && renderer.Capture(dc,code,{Current,generation},e)){++captured;return true;}
        }
        ++refused;
        if(refused<=3 || !(refused%10000))
            Log("UI12 hud unavailable n=%llu extent=%ux%u reason=%s hr=%08lX",refused,e.width,e.height,
                e.error?e.error:"scope",e.hr);
        if(e.failedInit || e.hr==E_OUTOFMEMORY || e.hr==DXGI_ERROR_DEVICE_REMOVED){stopped=true;retiring=!renderer.Reset();}
        return false;
    }
};
thread_local Run state;
void Flush() noexcept {if(active)state.Flush();}
} // namespace hudgame
