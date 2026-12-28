// Explicit read-only survey. Compare each original OM request against
// immediate API state, and the renderer's cached target at the HUD draw.
// Saved addresses are labels only. Never dereference a cached view.
namespace bindings {
bool active=false;
struct Trace {
    UINT64 calls=0,composites=0,hud=0,empty=0,shadow=0,mismatch=0;
    UINT site=0,parent=0,requested=0;
    const void* previous=nullptr;
    const void* final=nullptr;
    const void* context=nullptr;
    bool after=false;
};
thread_local Trace trace;
UINT Parent(const void* slot,UINT distance) noexcept {
    if(!distance)return 0;
    __try {
        const auto p=At<std::uintptr_t>(static_cast<const Byte*>(slot),distance);
        const auto r=p-reinterpret_cast<std::uintptr_t>(image);
        return r<0x1800000?UINT(r):0;
    } __except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
template<UINT Site,UINT Offset>
void STDMETHODCALLTYPE Bind(ID3D11DeviceContext* dc,UINT n,ID3D11RenderTargetView* const* views,
                            ID3D11DepthStencilView* z) {
    dc->OMSetRenderTargets(n,views,z);
    if(!active || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE || n>8)return;
    auto& t=trace;
    auto* first=views && n?views[0]:nullptr;
    ComPtr<ID3D11RenderTargetView> r;
    ComPtr<ID3D11DepthStencilView> d;
    dc->OMGetRenderTargets(1,&r,&d);
    const bool mismatch=first!=r.Get() || z!=d.Get();
    const auto parent=Parent(_AddressOfReturnAddress(),Offset);
    const bool leaving=t.final && t.previous==t.final && first!=t.final;
    const bool entering=t.final && first==t.final;
    ++t.calls;t.mismatch+=mismatch;
    if((mismatch && t.mismatch<=8) || (t.after && t.composites<=3) ||
       ((leaving || entering) && (t.composites<=3 || !(t.composites%600)))) {
        const auto a=Shape(first),b=Shape(z);
        Log("UI12 binding OM site=%X parent=%X n=%u want=%p/%p got=%p/%p dest=%ux%u/%u samples=%u/%u "
            "depth=%ux%u/%u samplesZ=%u/%u final=%d leaving=%d mismatch=%d calls=%llu composites=%llu",
            Site,parent,n,first,z,r.Get(),d.Get(),a.Width,a.Height,unsigned(a.Format),a.SampleDesc.Count,a.SampleDesc.Quality,
            b.Width,b.Height,unsigned(b.Format),b.SampleDesc.Count,b.SampleDesc.Quality,entering,leaving,mismatch,t.calls,t.composites);
    }
    t.previous=r.Get();t.context=dc;t.site=Site;t.parent=parent;t.requested=n;t.after=false;
}
template<UINT Site,UINT Offset>
bool Hook() noexcept {
    constexpr Byte expected[]={0xFF,0x90,0x08,0x01,0x00,0x00};
    Byte jump[]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto fn=reinterpret_cast<std::uintptr_t>(&Bind<Site,Offset>);
    std::memcpy(jump+2,&fn,sizeof(fn));
    return edf::RedirectToCode(image+Site,expected,sizeof(expected),jump,sizeof(jump))!=nullptr;
}
void Install() noexcept {
    wchar_t value[4]{};
    if(selected!=Mode::Survey || GetEnvironmentVariableW(L"EDF6_UI12_BINDINGS",value,4)!=1 || value[0]!=L'1')return;
    const bool verified=Match(0x113D150,0xDE,0xA91CD1EA) && Match(0x113E5D2,0x42,0xB4D16381) &&
        Match(0x113E710,0x129,0xBE093B32) && Match(0x1158DD0,0x7E,0x55DA72BE) && Match(0x1159190,0x43,0xBEA42D24);
    active=verified && Hook<0x113D1EF,0x30>() && Hook<0x113E603,0>() && Hook<0x113E7F1,0xD0>() &&
        Hook<0x1158E27,0x30>() && Hook<0x11591B1,0x30>();
    Log("UI12 binding installed=%d verified=%d",active,verified);
}
void Inspect(ID3D11DeviceContext* dc,const Byte* state,UINT caller,UINT shader,UINT samples) noexcept {
    if(!active || !state || At<ID3D11DeviceContext*>(state,8)!=dc)return;
    const bool composite=caller==0x1152022 && samples==8;
    if(!composite && shader!=0x86E32222 && shader!=0x839C0D55 && shader!=0x383B40A2)return;
    auto& t=trace;
    const auto n=At<UINT>(state,0x600),m=At<UINT>(state,0x28);
    const auto* a=n?At<void*>(state,0x608):nullptr;
    const auto* b=m?At<void*>(state,0x30):nullptr;
    const auto* z=At<void*>(state,0x688);
    ComPtr<ID3D11RenderTargetView> r;
    ComPtr<ID3D11DepthStencilView> d;
    dc->OMGetRenderTargets(1,&r,&d);
    if(composite) {
        t.final=r.Get();t.after=true;++t.composites;
    } else {
        ++t.hud;t.empty+=!r;t.shadow+=(a!=r.Get());
    }
    if((composite && (t.composites<=3 || !(t.composites%300))) || (!composite &&
       (t.hud<=5 || (t.after && t.composites<=3 && t.hud%128==1) || !(t.hud%60000))))
        Log("UI12 binding draw site=%X vs=%08X got=%p/%p samples=%u native=%u/%p/%p mirror=%u/%p "
            "OM=%X parent=%X n=%u previous=%p final=%p sameContext=%d composites=%llu HUD=%llu "
            "missing=%llu drift=%llu bindFailed=%llu",caller,shader,r.Get(),d.Get(),samples,n,a,z,m,b,
            t.site,t.parent,t.requested,t.previous,t.final,t.context==dc,t.composites,t.hud,t.empty,t.shadow,t.mismatch);
}
} // namespace bindings
