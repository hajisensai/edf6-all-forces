// Inside gpufx_ui12_game.cpp. Only the image2d strip from the confirmed
// composition producer is eligible. Keep the stock upload, material cache,
// resource bindings and every preceding/following draw intact.
namespace composite {
constexpr UINT caller=0x115201D,submit=0x28F7A0;
constexpr UINT vertex=0x1A79D40,pixel=0x1A78940,vsBytes=3896,psBytes=1120;
constexpr UINT vsStamp=0x839C0D55,psStamp=0xA98615E9;
bool active=false;
struct Record {
    const Byte* state;
    const FullVertex* points;
    const float* world;
};
thread_local const Record* current=nullptr;

void Image(Byte* material,Byte* state,const float* world,const float* colour,
           UINT topology,const FullVertex* points,UINT count,const void* option) {
    using Original=void(*)(Byte*,Byte*,const float*,const float*,UINT,const FullVertex*,UINT,const void*);
    const auto original=reinterpret_cast<Original>(image+submit);
    const Record record{state,points,world};
    const auto* previous=current;
    current=state && points && world && topology==5 && count==4 && !option?&record:nullptr;
    __try {original(material,state,world,colour,topology,points,count,option);}
    __finally {current=previous;}
}
bool MatchShader(const void* bytes,SIZE_T n) noexcept {
    return active && ((n==vsBytes && !std::memcmp(bytes,image+vertex,n)) ||
                      (n==psBytes && !std::memcmp(bytes,image+pixel,n)));
}
void Install() noexcept {
    wchar_t value[4]{};
    if(!official && ((selected!=Mode::Proof && selected!=Mode::Native) ||
       GetEnvironmentVariableW(L"EDF6_UI12_MS",value,4)!=1 || value[0]!=L'1'))return;
    const bool verified=Match(0x1151F00,0x150,0x7B74DB7D) && Match(submit,0x2C3,0x43DC72CC) &&
        Match(vertex,vsBytes,vsStamp) && Match(pixel,psBytes,psStamp);
    bool changed=false;
    active=verified && RedirectCall(image+caller,image+submit,reinterpret_cast<void*>(&Image),changed) && changed;
    Log("UI12 MS installed=%d verified=%d mode=%s rows=256",active,verified,selected==Mode::Native?"native":"proof");
}
void Count(const SampleEvidence& e) noexcept {
    using coverage::Count;using coverage::Op;using coverage::Path;
    constexpr unsigned source=kDraw+3;
    if(e.proof && e.consumed)Count(source,Op::Draw,Path::Game11);
    Count(source,Op::Dispatch,Path::Bridge11,e.packed);
    Count(source,Op::Dispatch,Path::Proof11,e.comparisons);
    Count(source,Op::DrawInstanced,e.committed?Path::Native12:e.proof?Path::Proof12:Path::Extra12,e.issued);
    Count(source,Op::DrawInstanced,Path::Bridge12,e.issued);
    Count(source,Op::Draw,Path::Bridge11,e.returned);
}
struct Session {
    SampleCompositor compositor;
    unsigned generation=0;
    bool retiring=false,stopped=false;
    UINT64 requests=0,tests=0,published=0,tiles=0,refused=0;
    void Reset() noexcept {
        const auto now=epoch.load(std::memory_order_acquire);
        if(generation!=now) {
            generation=now;
            requests=tests=published=tiles=refused=0;stopped=false;
            retiring=!compositor.Reset();
        } else if(retiring)retiring=!compositor.Reset();
    }
    bool Handle(ID3D11DeviceContext* dc,const Record& r) noexcept {
        if(retiring || stopped || At<ID3D11DeviceContext*>(r.state,8)!=dc)return false;
        if(telemetry)++requests;
        ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
        dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
        const auto v=Identity(vs.Get()),p=Identity(ps.Get());
        if(v.stamp!=vsStamp || p.stamp!=psStamp || v.bytes!=vsBytes || p.bytes!=psBytes) {
            if(telemetry && !refused++)Log("UI12 MS other program vs=%08X ps=%08X",v.stamp,p.stamp);
            return false;
        }
        SampleGeometry geometry{};
        std::memcpy(geometry.points,r.points,sizeof(geometry.points));
        std::memcpy(geometry.world,r.world,sizeof(geometry.world));
        const Pair code{{image+vertex,vsBytes},{image+pixel,psBytes}};
        SampleEvidence e{};
        const bool taken=compositor.Take(dc,code,geometry,selected==Mode::Native,e,{Current,generation});
        Count(e);
        if(e.proof) {
            ++tests;
            if(telemetry)Log("UI12 MS proof=%llu extent=%ux%u samples=%u pixels=%u changed=%u different=%u resolvedDifferent=%u "
                "accepted=%d consumed=%d tiles=%u/%u result=%s hr=%08lX",tests,e.width,e.height,e.samples,e.pixels,
                e.changed,e.different,e.resolvedDifferent,e.Exact(),e.consumed,e.returned,e.tiles,
                e.failure?e.failure:e.Exact()?"exact":"empty",e.hr);
            if(e.failure || tests>=5 || (selected==Mode::Proof && e.Exact()))stopped=true;
        }
        if(telemetry && e.committed) {
            ++published;tiles+=e.returned;
            if(published==1 || !(published%300))
                Log("UI12 MS published=%llu requests=%llu extent=%ux%u samples=8 bandRows=%u nativeDraws=%llu "
                    "reused=%d proofs=%llu fallback=%llu transferBytes=%llu readback=0",published,requests,
                    e.width,e.height,e.rows,tiles,e.reused,tests,refused,UINT64(e.width)*e.rows*64);
        } else if(!taken) {
            ++refused;
            if(telemetry && (refused<=3 || !(refused%600)))
                Log("UI12 MS fallback=%llu extent=%ux%u issued=%u returned=%u reason=%s hr=%08lX",refused,
                    e.width,e.height,e.issued,e.returned,e.failure?e.failure:"uncertified",e.hr);
            if(e.hr!=DXGI_ERROR_WAS_STILL_DRAWING && (e.issued || e.proof || (FAILED(e.hr) && e.hr!=E_INVALIDARG)))
                stopped=true;
        }
        if(stopped)retiring=!compositor.Reset();
        return taken;
    }
};
thread_local Session session;
} // namespace composite
