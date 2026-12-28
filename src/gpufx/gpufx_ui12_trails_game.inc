// Included in the UI game adapter's private namespace. Only the two
// 52-byte ribbon producers and the 40-byte particle producer can opt in.
// Calls with empty streams, other materials or the occlusion geometry
// still reach the original terminal exactly once.
namespace trailgame {
constexpr UINT streamIndexed=0x113D470;
constexpr UINT ribbon=0x1154898,indexedRibbon=0x1154E1B,sprite=0x1155CDE;
struct Shipped {UINT vertex,vsBytes,vsHash,pixel,psBytes,psHash;};
constexpr Shipped programs[]={
    {0x1ABFC90,4340,0x9EE4C670,0x1ABE5F0,1220,0x79A141F5},
    {0x1A9CF60,4468,0xD906B61D,0x1A9B870,1308,0x9B82BBD5}};
bool active=false;
bool MatchShader(const void* bytes,SIZE_T n) noexcept {
    if(active)for(const auto& p:programs) {
        if((n==p.vsBytes && !std::memcmp(bytes,image+p.vertex,n)) ||
           (n==p.psBytes && !std::memcmp(bytes,image+p.pixel,n)))return true;
    }
    return false;
}
struct Request {
    const Byte* state;
    Trail geometry;
    UINT site,generation;
};
thread_local const Request* current=nullptr;
void Strip(Byte* state,UINT count,const void* points,UINT stride) {
    using Original=void(*)(Byte*,UINT,const void*,UINT);
    const auto original=reinterpret_cast<Original>(image+kStream);
    const Request r{state,{points,nullptr,count,stride,0},ribbon,epoch.load(std::memory_order_acquire)};
    const auto* saved=current;
    current=stride==52 && count>=3 && count<=1024?&r:nullptr;
    __try {original(state,count,points,stride);}
    __finally {current=saved;}
}
template<UINT Site>
void IndexedStrip(Byte* state,UINT count,const void* points,UINT stride,UINT format,UINT n,const UINT16* indices) {
    using Original=void(*)(Byte*,UINT,const void*,UINT,UINT,UINT,const UINT16*);
    const auto original=reinterpret_cast<Original>(image+streamIndexed);
    const Request r{state,{points,indices,count,stride,n},Site,epoch.load(std::memory_order_acquire)};
    const auto* saved=current;
    constexpr UINT size=Site==sprite?40:52;
    constexpr UINT limit=Site==sprite?4000:2000;
    current=!format && indices && count>=3 && count<=limit && n>=3 && n<=6000 && stride==size?&r:nullptr;
    __try {original(state,count,points,stride,format,n,indices);}
    __finally {current=saved;}
}
bool Hook(UINT site,UINT target,void* replacement) noexcept {
    bool changed=false;
    return RedirectCall(image+site,image+target,replacement,changed) && changed;
}
void Install() noexcept {
    wchar_t value[4]{};
    if(official || (selected!=Mode::Native && selected!=Mode::Proof) ||
       GetEnvironmentVariableW(L"EDF6_UI12_TRAILS",value,4)!=1 || value[0]!=L'1')return;
    // Preserve all original bytes except the two known five-byte calls
    // to 0x1151330. A replacement must be the pacer's registered exact
    // target, including all five owner claims and the sealed thunk.
    const bool plain=Match(0x11544F0,0x3F4,0x48FF0535);
    const bool indexed=Match(0x11548F0,0x540,0x31F9DD40);
    const bool first=plain || (FrameMaterialRedirect(0x1154736) &&
        Match(0x11544F0,0x246,0x769EC03C) && Match(0x115473B,0x1A9,0xAA71F6BC));
    const bool second=indexed || (FrameMaterialRedirect(0x1154B46) &&
        Match(0x11548F0,0x256,0x055B5F42) && Match(0x1154B4B,0x2E5,0xED344517));
    bool verified=first && second && Match(0x1151330,0x7D,0x30D1530E) &&
                  Match(0x1155ACC,0x243,0xE783F275) && Match(streamIndexed,0x56,0x6BE7F834);
    for(const auto& p:programs)
        verified=verified && Match(p.vertex,p.vsBytes,p.vsHash) && Match(p.pixel,p.psBytes,p.psHash);
    // The unindexed terminal already owns six bytes in the same helper.
    // Check the indexed API site independently through InstallIndexed.
    const bool terminal=verified && survey::InstallIndexed();
    active=terminal && Hook(ribbon,kStream,reinterpret_cast<void*>(&Strip)) &&
        Hook(indexedRibbon,streamIndexed,reinterpret_cast<void*>(&IndexedStrip<indexedRibbon>)) &&
        Hook(sprite,streamIndexed,reinterpret_cast<void*>(&IndexedStrip<sprite>));
    Log("UI12 trails installed=%d verified=%d indexed=%d mode=%s offlineOnly=1 original=%d/%d verifiedSites=%d/%d",
        active,verified,terminal,selected==Mode::Native?"native":"proof",plain,indexed,first,second);
}
void Count(const TrailEvidence& e,bool indexed) noexcept {
    using coverage::Count;using coverage::Op;using coverage::Path;
    const auto origin=indexed?survey::indexedSite+3:kDraw+3;
    if(e.proof && e.consumed)Count(origin,indexed?Op::DrawIndexed:Op::Draw,Path::Game11);
    if(e.submitted)Count(origin,indexed?Op::DrawIndexedInstanced:Op::DrawInstanced,
                           e.published?Path::Native12:e.proof?Path::Proof12:Path::Extra12);
    Count(origin,Op::Dispatch,Path::Bridge11,UINT(e.packed)+e.decodeDispatches);
    Count(origin,Op::Dispatch,Path::Proof11,e.checks);
}
struct Session {
    Trails backend;
    UINT generation=0;
    bool retiring=false,stopped=false;
    UINT64 requests=0,eligible=0,proofs=0,accepted=0,published=0,shared=0,stock=0,other=0;
    UINT64 indexed=0,particles=0,privateDepth=0,expanded=0,decoded=0;
    void Reset() noexcept {
        const auto now=epoch.load(std::memory_order_acquire);
        if(now!=generation) {
            if(eligible)Report("retire");
            generation=now;stopped=false;retiring=!backend.Reset();
            requests=eligible=proofs=accepted=published=shared=stock=other=0;
            indexed=particles=privateDepth=expanded=decoded=0;
        } else if(retiring)retiring=!backend.Reset();
    }
    void Report(const char* stage) const noexcept {
        Log("UI12 trails summary generation=%u stage=%s requests=%llu eligible=%llu other=%llu "
            "proofs=%llu accepted=%llu published=%llu indexed=%llu particles=%llu shared=%llu "
            "privateDepth=%llu expandedMips=%llu stock=%llu decodeDispatches=%llu",
            generation,stage,requests,eligible,other,proofs,accepted,published,indexed,particles,shared,
            privateDepth,expanded,stock,decoded);
    }
    bool Handle(ID3D11DeviceContext* dc,const Request& r) noexcept {
        if(stopped || retiring || !r.state || At<ID3D11DeviceContext*>(r.state,8)!=dc || !Current(r.generation))return false;
        ++requests;
        const auto& t=r.geometry;
        ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
        dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
        const auto v=Identity(vs.Get()),p=Identity(ps.Get());
        const auto& key=programs[t.Particle()?1:0];
        if(v.stamp!=key.vsHash || p.stamp!=key.psHash || v.bytes!=key.vsBytes || p.bytes!=key.psBytes) {
            ++other;
            if(other<=2)Log("UI12 trails different material site=%X vs=%08X ps=%08X",r.site,v.stamp,p.stamp);
            return false;
        }
        ++eligible;
        const Pair code{{image+key.vertex,key.vsBytes},{image+key.pixel,key.psBytes}};
        TrailEvidence e{};
        const bool taken=backend.Take(dc,code,t,selected==Mode::Native,e,{Current,r.generation});
        Count(e,t.Indexed());
        if(e.proof && e.consumed) {
            ++proofs;accepted+=e.Exact();
            Log("UI12 trails proof generation=%u site=%X key=%u extent=%ux%u fmt=%u mips=%u blend=%u/%u "
                "depthFunc=%u indexed=%d stride=%u vertices=%u indices=%u directEligible=%d pixels=%u "
                "changed=%u different=%u accepted=%d result=%s hr=%08lX",
                generation,r.site,e.variant,e.width,e.height,e.texture,e.mips,e.src,e.dst,e.depth,
                t.Indexed(),t.stride,t.count,t.elements,e.direct,e.pixels,e.changed,e.different,e.Exact(),
                e.failure?e.failure:e.Exact()?"exact":"empty",e.hr);
        }
        if(e.published) {
            ++published;indexed+=t.Indexed();particles+=t.Particle();shared+=e.direct;
            privateDepth+=e.depth!=0;expanded+=e.unpacked;decoded+=e.decodeDispatches;
        } else if(!taken) {
            ++stock;
            if(!e.waiting && (stock<=4 || !(stock%1000)))
                Log("UI12 trails fallback=%llu site=%X key=%u extent=%ux%u fmt=%u mips=%u depthFunc=%u "
                    "reason=%s hr=%08lX",stock,r.site,e.variant,e.width,e.height,e.texture,e.mips,e.depth,
                    e.failure?e.failure:"unapproved",e.hr);
        }
        if((e.published && published==1) || eligible==1 || !(eligible%1000))Report("active");
        if(e.hr==E_OUTOFMEMORY || e.hr==DXGI_ERROR_DEVICE_REMOVED || (e.failure && e.submitted && !e.proof)) {
            stopped=true;retiring=!backend.Reset();Report("stopped");
        }
        return taken;
    }
};
thread_local Session session;
bool Try(ID3D11DeviceContext* dc,UINT n,bool indexed) noexcept {
    const auto* r=current;
    if(!active || !r || r->geometry.Indexed()!=indexed || n!=(indexed?r->geometry.elements:r->geometry.count))
        return false;
    session.Reset();
    return session.Handle(dc,*r);
}
} // namespace trailgame
