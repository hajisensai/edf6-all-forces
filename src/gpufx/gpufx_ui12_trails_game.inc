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
bool active=false,prechecked=false;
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
    const lit12::Material* lit=nullptr;
};
thread_local const Request* current=nullptr;
bool Before(Byte*,const Request&) noexcept;
bool BeforeLit(Byte*,const lit12::Strip&,unsigned) noexcept;
void Strip(Byte* state,UINT count,const void* points,UINT stride) {
    using Original=void(*)(Byte*,UINT,const void*,UINT);
    const auto original=reinterpret_cast<Original>(image+kStream);
    const Request r{state,{points,nullptr,count,stride,0},ribbon,epoch.load(std::memory_order_acquire)};
    const auto* saved=current;
    current=stride==52 && count>=3 && count<=1024?&r:nullptr;
    __try {if(!current || !Before(state,r))original(state,count,points,stride);}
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
    __try {if(!current || !Before(state,r))original(state,count,points,stride,format,n,indices);}
    __finally {current=saved;}
}
bool Hook(UINT site,UINT target,void* replacement) noexcept {
    bool changed=false;
    return RedirectCall(image+site,image+target,replacement,changed) && changed;
}
bool Lit(ID3D11DeviceContext*,const Byte*,const lit12::Strip&,const lit12::Material&,unsigned) noexcept;
void Install(bool release=false) noexcept {
    wchar_t value[4]{};
    if(selected!=Mode::Native && selected!=Mode::Proof)return;
    if(!release && (official || GetEnvironmentVariableW(L"EDF6_UI12_TRAILS",value,4)!=1 || value[0]!=L'1'))return;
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
                  Match(0x1155ACC,0x243,0xE783F275) && Match(streamIndexed,0x56,0x6BE7F834) &&
                  Readable(image+billboardTable,billboardTableBytes) &&
                  MatchBillboardLayout(image+billboardTable,reinterpret_cast<std::uintptr_t>(image));
    for(const auto& p:programs)
        verified=verified && Match(p.vertex,p.vsBytes,p.vsHash) && Match(p.pixel,p.psBytes,p.psHash);
    // The unindexed terminal already owns six bytes in the same helper.
    // Check the indexed API site independently through InstallIndexed.
    const bool terminal=verified && survey::InstallIndexed();
    active=terminal && Hook(ribbon,kStream,reinterpret_cast<void*>(&Strip)) &&
        Hook(indexedRibbon,streamIndexed,reinterpret_cast<void*>(&IndexedStrip<indexedRibbon>)) &&
        Hook(sprite,streamIndexed,reinterpret_cast<void*>(&IndexedStrip<sprite>));
    using Profile=trails::StreamProfile;
    // Before installation, the common stream tail was verified by the
    // caller as one unit. Recheck both exact wrappers and state flusher.
    prechecked=active && selected==Mode::Native && Match(Profile::strip,0x66,0x118BA94C) &&
        Match(Profile::flush,Profile::flushSize,Profile::flushHash) &&
        Readable(image+Profile::formats,8) && Match(Profile::formats,8,Profile::shortIndexHash);
    if(active)lit12::SetReceiver(&Lit,&BeforeLit);
    Log("UI12 stream source=%d terminal=%d",prechecked,active);
    Log("UI12 trails installed=%d verified=%d indexed=%d mode=%s offlineOnly=1 original=%d/%d verifiedSites=%d/%d",
        active,verified,terminal,selected==Mode::Native?"native":"proof",plain,indexed,first,second);
}
void Count(const TrailEvidence& e,bool indexed) noexcept {
    using coverage::Count;using coverage::Op;using coverage::Path;
    const auto origin=indexed?survey::indexedSite+3:kDraw+3;
    if(e.proof && e.consumed)Count(origin,indexed?Op::DrawIndexed:Op::Draw,Path::Game11);
    if(e.submitted)Count(origin,indexed?Op::DrawIndexedInstanced:Op::DrawInstanced,
                           e.published?Path::Native12:e.proof?Path::Proof12:Path::Extra12);
    if(e.published)coverage::Published(origin,indexed?Op::DrawIndexedInstanced:Op::DrawInstanced,1,1);
    if(e.submitted)Count(origin,Op::Dispatch,Path::Bridge12,e.decodeDispatches);
    Count(origin,Op::Dispatch,Path::Proof11,e.checks);
}
struct Session {
    Trails backend;
    UINT generation=0;
    bool busy=false,stopped=false;
    UINT64 requests=0,eligible=0,proofs=0,accepted=0,published=0,shared=0,stock=0,other=0;
    UINT64 indexed=0,particles=0,privateDepth=0,expanded=0,decoded=0,exact=0,bounded=0;
    UINT64 appended=0,uploadBytes=0,inFlight=0,awaiting=0;
    UINT peakPage=0;
    UINT64 cachedSources=0,bridges11=0,early=0,savedMaps=0,savedBytes=0;
    struct LitCounts {UINT64 calls=0,proof=0,visible=0,native=0,fallback=0,extra=0,copies=0,loans=0;};
    LitCounts lights[2]{};
    // One receipt per accepted live material. A resize may reuse a key
    // within an epoch; the proof ordinal must still be different.
    struct Publication {
        UINT site=0,stride=0,profile=0;
        UINT64 ticket=0,published=0,early=0,reported=0;
        bool direct=false,depth=false,borrowed=false,indexed=false;
        void Emit(UINT generation,UINT key,const char* stage) noexcept {
            if(reported==published)return;
            Log("UI12 trails publish generation=%u stage=%s site=%X key=%u ticket=%llu "
                "indexed=%d stride=%u lighting=%u direct=%d depth=%d borrowed=%d published=%llu early=%llu",
                generation,stage,site,key,ticket,indexed,stride,profile,direct,depth,borrowed,published,early);
            reported=published;
        }
    } receipt[trails::materialSlots]{};
    bool TryRetire(ID3D11DeviceContext* dc) noexcept {
        if(busy || !backend.CanRetire(dc))return false;
        if(eligible)Report("retire");
        return true;
    }
    void Report(const char* stage) noexcept {
        for(UINT i=0;i<trails::materialSlots;++i)receipt[i].Emit(generation,i+1,stage);
        Log("UI12 trails summary generation=%u stage=%s requests=%llu eligible=%llu other=%llu "
            "proofs=%llu accepted=%llu published=%llu indexed=%llu particles=%llu shared=%llu "
            "privateDepth=%llu expandedMips=%llu stock=%llu decodeDispatches=%llu exact=%llu bounded=%llu",
            generation,stage,requests,eligible,other,proofs,accepted,published,indexed,particles,shared,
            privateDepth,expanded,stock,decoded,exact,bounded);
        Log("UI12 trailPages generation=%u stage=%s appended=%llu bytes=%llu peak=%u inFlight=%llu pendingProof=%llu "
            "cached=%llu copies11=%llu decode12=%llu",
            generation,stage,appended,uploadBytes,peakPage,inFlight,awaiting,cachedSources,bridges11,decoded);
        Log("UI12 trailStream generation=%u stage=%s early=%llu terminalPublished=%llu mappedBuffersSaved=%llu bytesSaved=%llu",
            generation,stage,early,published-early,savedMaps,savedBytes);
    }
    bool Handle(ID3D11DeviceContext* dc,const Request& r,bool before=false) noexcept {
        if(stopped || busy || generation!=r.generation || !r.state || At<ID3D11DeviceContext*>(r.state,8)!=dc || !Current(r.generation))return false;
        struct Guard {bool& flag;~Guard(){flag=false;}} guard{busy};
        busy=true;
        if(!before)++requests;
        const auto& t=r.geometry;
        ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
        dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
        Pair code{};
        if(r.lit) {
            if(lit12::Pair(lit12::Shader(vs.Get()),lit12::Shader(ps.Get()))!=r.lit){if(!before)++other;return false;}
            code={{image+r.lit->vs.rva,r.lit->vs.size},{image+r.lit->ps.rva,r.lit->ps.size}};
        } else {
            const auto v=Identity(vs.Get()),p=Identity(ps.Get());
            const auto& key=programs[t.Particle()?1:0];
            if(v.stamp!=key.vsHash || p.stamp!=key.psHash || v.bytes!=key.vsBytes || p.bytes!=key.psBytes) {
                if(before)return false;
                ++other;
                if(other<=2)Log("UI12 trails different material site=%X vs=%08X ps=%08X",r.site,v.stamp,p.stamp);
                return false;
            }
            code={{image+key.vertex,key.vsBytes},{image+key.pixel,key.psBytes}};
        }
        TrailEvidence e{};
        const Permit permit{Current,r.generation};
        const bool taken=before ? backend.BeforeUpload(dc,code,t,e,permit)
                                 : backend.Take(dc,code,t,selected==Mode::Native,e,permit);
        // Failed fast candidates still go through the sole terminal. They
        // do not represent a second input, a proof or a publication.
        if(before && !taken)return false;
        if(before) {
            ++requests;
            if(e.published && e.bypassed) {
                ++early;savedMaps+=1+UINT64(t.Indexed());savedBytes+=t.Size();
            }
        }
        ++eligible;
        Count(e,t.Indexed());
        if(e.submitted) {
            appended+=e.pageDraws>1;uploadBytes+=e.uploadBytes;
            cachedSources+=e.cached;bridges11+=e.copies11;
            peakPage=(std::max)(peakPage,e.pageDraws);
        } else if(!taken) {
            inFlight+=e.hr==DXGI_ERROR_WAS_STILL_DRAWING;awaiting+=e.waiting;
        }
        auto* token=e.variant && e.variant<=trails::materialSlots?&receipt[e.variant-1]:nullptr;
        if(e.proof && e.consumed) {
            ++proofs;accepted+=e.Accepted();exact+=e.Exact();bounded+=e.Accepted() && e.different;
            if(token) {
                token->Emit(generation,e.variant,"replace");
                *token={};
                if(e.Accepted()) {
                    token->ticket=proofs;token->site=r.site;token->stride=t.stride;token->profile=UINT(t.lighting);
                    token->direct=e.direct;token->depth=e.depth!=0;token->borrowed=e.borrowedShadow;token->indexed=t.Indexed();
                }
            }
            Log("UI12 trails proof generation=%u site=%X key=%u extent=%ux%u fmt=%u mips=%u blend=%u/%u "
                "depthFunc=%u indexed=%d stride=%u vertices=%u indices=%u directEligible=%d pixels=%u "
                "changed=%u different=%u accepted=%d result=%s hr=%08lX "
                "drawn=%u missing=%u extra=%u alphaDiff=%u nonfinite=%u leaks=%u "
                "peakAbs=%.9g peakRel=%.9g peakDisplay=%.9g noticeable=%u cluster=%u power=%u "
                "overflow=%u checks=%u ticket=%llu lighting=%u borrowed=%d reason=%s",
                generation,r.site,e.variant,e.width,e.height,e.texture,e.mips,e.src,e.dst,e.depth,
                t.Indexed(),t.stride,t.count,t.elements,e.direct,e.pixels,e.changed,e.different,e.Accepted(),
                e.Verdict(),e.hr,e.drawn,e.missing,e.extra,e.alpha,e.nonfinite,e.leaks,
                e.peakAbs,e.peakRel,e.peakDisplay,e.noticeable,e.cluster,e.power,e.overflow,e.checks,
                proofs,UINT(t.lighting),e.borrowedShadow,e.failure?e.failure:e.Verdict());
        }
        if(e.published) {
            if(token && token->ticket && token->site==r.site && token->stride==t.stride &&
               token->profile==UINT(t.lighting) && token->direct==e.direct &&
               token->depth==(e.depth!=0) && token->borrowed==e.borrowedShadow && token->indexed==t.Indexed()) {
                ++token->published;token->early+=e.bypassed;
                if(token->published==1)token->Emit(generation,e.variant,"first");
            } else {
                Log("UI12 trails invalid publication generation=%u key=%u site=%X",generation,e.variant,r.site);
            }
            ++published;indexed+=t.Indexed();particles+=t.Particle();shared+=e.direct;
            privateDepth+=e.depth!=0;expanded+=e.unpacked;decoded+=e.decodeDispatches;
        } else if(!taken) {
            ++stock;
            if(!e.waiting && (stock<=4 || !(stock%1000)))
                Log("UI12 trails fallback=%llu site=%X key=%u extent=%ux%u fmt=%u mips=%u depthFunc=%u "
                    "reason=%s hr=%08lX",stock,r.site,e.variant,e.width,e.height,e.texture,e.mips,e.depth,
                    e.failure?e.failure:"unapproved",e.hr);
        }
        if(r.lit) {
            const UINT profile=unsigned(r.lit->vertexLights);
            auto& group=lights[profile];
            ++group.calls;group.native+=e.published;group.proof+=e.proof && e.consumed;
            group.visible+=e.Accepted();group.fallback+=!taken;group.extra+=e.submitted && !e.proof && !e.published;
            group.copies+=e.shadowCopies;group.loans+=e.borrowedShadow && e.published;
            if(group.calls<=2 || e.proof || (group.native==1 && e.published) || !(group.calls%600) ||
               (e.failure && !taken && group.fallback<=4))
                Log("LIT12 draw=%u generation=%u key=%u calls=%llu proof=%llu accepted=%llu native=%llu "
                    "fallback=%llu extra=%llu texture=%u lights=%02X packed=%u shadows=%llu borrowed=%llu direct=%u status=%s hr=%08lX",
                    profile,generation,e.variant,group.calls,group.proof,group.visible,group.native,group.fallback,
                    group.extra,e.texture,e.lightMask,e.packedBytes,group.copies,group.loans,UINT(e.direct),
                    e.failure?e.failure:e.proof?e.Verdict():e.published?"active":"stock",e.hr);
        }
        if((e.published && published==1) || eligible==1 || !(eligible%1000))Report("active");
        if(e.hr==E_OUTOFMEMORY || e.hr==DXGI_ERROR_DEVICE_REMOVED || (e.failure && e.submitted && !e.proof)) {
            stopped=true;Report("stopped");
        }
        return taken;
    }
};
thread_local retire12::ThreadOwner<Session> session{"ui-trails"};
bool Before(Byte* host,const Request& source) noexcept {
    using Profile=trails::StreamProfile;
    const auto& t=source.geometry;
    auto* holder=session.Get();
    if(!prechecked || !holder || !holder->accepted || holder->stopped || holder->busy ||
       holder->generation!=source.generation || !Current(source.generation) ||
       !host || !Readable(host,Profile::end) || !t.Valid())return false;
    const auto ring=[&](UINT offset) {
        return Profile::Ring{At<UINT>(host,offset+8),At<UINT>(host,offset+12)};
    };
    if(!At<const void*>(host,Profile::vb) || !At<const void*>(host,Profile::ib) ||
       !Profile::Allows(ring(Profile::vb),ring(Profile::ib),t.count,t.stride,t.elements))return false;
    auto* dc=At<ID3D11DeviceContext*>(host,8);
    if(!dc || dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return false;
    hudgame::Flush();
    if(!Current(source.generation))return false;
    // Mirrors the original wrapper's only pre-upload operation. The
    // verified flusher consumes and clears the pending flag itself. When
    // reverting to the wrapper it therefore never reapplies a change.
    if(At<UINT>(host,Profile::dirty)) {
        using Flush=void(__fastcall*)(Byte*,ID3D11DeviceContext*);
        reinterpret_cast<Flush>(image+Profile::flush)(host+0x20,dc);
    }
    if(At<UINT>(host,Profile::dirty) || dc!=At<ID3D11DeviceContext*>(host,8) || !Current(source.generation) ||
       session.Get()!=holder)return false;
    Request r=source;
    if(r.site==lit12::producer) {
        ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
        dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
        r.lit=lit12::Pair(lit12::Shader(vs.Get()),lit12::Shader(ps.Get()));
        if(!r.lit)return false;
        r.geometry.lighting=r.lit->vertexLights?TrailLighting::Vertex:TrailLighting::Pixel;
        r.geometry.shadowAccess=&lighting12::BorrowShadow;
    }
    return holder->Handle(dc,r,true);
}
bool BeforeLit(Byte* host,const lit12::Strip& strip,unsigned generation) noexcept {
    const Request request{host,{strip.vertices,strip.indices,strip.count,sizeof(lit12::Vertex),strip.elements},
                          lit12::producer,generation};
    return Before(host,request);
}
bool Lit(ID3D11DeviceContext* dc,const Byte* host,const lit12::Strip& strip,const lit12::Material& profile,
         unsigned generation) noexcept {
    if(!active || !Current(generation))return false;
    const auto mode=profile.vertexLights?TrailLighting::Vertex:TrailLighting::Pixel;
    const Request r{host,{strip.vertices,strip.indices,strip.count,sizeof(lit12::Vertex),strip.elements,mode,&lighting12::BorrowShadow},
                    lit12::producer,generation,&profile};
    auto* state=Acquire(session,dc);
    return state && state->Handle(dc,r);
}
bool Try(ID3D11DeviceContext* dc,UINT n,bool indexed) noexcept {
    const auto* r=current;
    if(!active || !r || r->geometry.Indexed()!=indexed || n!=(indexed?r->geometry.elements:r->geometry.count))
        return false;
    if(!Current(r->generation))return false;
    auto* state=Acquire(session,dc);
    return state && state->Handle(dc,*r);
}
} // namespace trailgame
