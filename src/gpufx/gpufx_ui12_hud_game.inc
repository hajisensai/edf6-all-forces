// A render-thread scope around the existing native HUD producer. Order is
// sealed at any incompatible draw, every indexed call and every scope exit.
namespace hudgame {
constexpr UINT vertex=0x1A3EBF0,pixel=0x1A3D970,vertexBytes=3788,pixelBytes=840;
constexpr UINT vsStamp=0x86E32222,psStamp=0x9F4A7028;
bool active=false,radarActive=false;
void InstallRadar() noexcept;
#include "gpufx_ui12_hud_glyph_game.inc"
bool MatchShader(const void* p,SIZE_T n) noexcept {
    return glyphgame::Recognize(p,n) || (active && ((n==vertexBytes && !std::memcmp(p,image+vertex,n)) ||
                       (n==pixelBytes && !std::memcmp(p,image+pixel,n)))) ||
           (radarActive && ((n==composite::vsBytes && !std::memcmp(p,image+composite::vertex,n)) ||
                            (n==composite::psBytes && !std::memcmp(p,image+composite::pixel,n))));
}
void Install() noexcept {
    wchar_t option[3]{};
    if(!officialHud && (official || (selected!=Mode::Proof && selected!=Mode::Native) ||
       GetEnvironmentVariableW(L"EDF6_UI12_HUD",option,3)!=1 || option[0]!=L'1'))return;
    const bool verified=Match(0xC2FB0,0x2C0,0xFFE1710E) && Match(vertex,vertexBytes,vsStamp) &&
                        Match(pixel,pixelBytes,psStamp) && Match(0x113D470,0x56,0x6BE7F834);
    active=verified && survey::InstallIndexed();
    Log("UI12 hud installed=%d verified=%d mode=%s offlineOnly=1",active,verified,
        selected==Mode::Native?"native":"proof");
    InstallRadar();
    if(active)glyphgame::Install();
}
void Count(const hud::BatchEvidence& e) noexcept {
    using coverage::Count;using coverage::Op;using coverage::Path;
    constexpr UINT source=kDraw+3;
    Count(source,Op::Draw,Path::Game11,e.reference);
    Count(source,Op::ExecuteIndirect,e.published?Path::Native12:e.proof?Path::Proof12:Path::Extra12,e.indirect);
    if(e.published && e.indirect)coverage::Published(source,Op::ExecuteIndirect,e.captured,e.indirect);
    Count(source,Op::ExecuteIndirect,Path::Bridge12,e.bridge12);
    Count(source,Op::Dispatch,Path::Bridge12,e.plans);
    Count(source,Op::DrawInstancedIndirect,Path::Bridge11,e.returned);
    Count(source,Op::DispatchIndirect,Path::Bridge11,e.bridge11);
    Count(source,Op::Dispatch,Path::Proof11,e.compared);
}
struct Run {
    hud::Collector renderer;
    UINT layer=0,generation=0;
    bool stopped=false,retiring=false,radar=false;
    bool proven[hud::families]{},denied[hud::families]{};
    UINT trials[hud::families]{};
    UINT64 markers=0,markerBatches=0,labels=0,labelBatches=0,vertices=0,snapshots=0;
    bool Complete() const noexcept {
        const auto done=[&](UINT k) {return denied[k] || (selected==Mode::Proof && proven[k]);};
        return done(0) && (!radarActive || done(1)) && (!glyphgame::active || (done(2) && done(3)));
    }
    ID3D11DeviceContext* context=nullptr;
    UINT64 attempted=0,captured=0,published=0,stock=0,proofs=0,accepted=0,groups=0,indirect=0,refused=0;
    UINT64 checked=0,inputs=0,draws=0,dirty=0,full=0,broad=0;
    UINT64 plans=0,streamTiles=0,imports=0,exports=0;
    UINT64 outlines=0,plain=0;
    void Report(bool retired=false) const noexcept {
        if(!telemetry)return;
        Log("UI12 hud summary generation=%u attempted=%llu captured=%llu published=%llu stock=%llu refused=%llu "
            "proofs=%llu accepted=%llu batches=%llu indirect=%llu checkedBatches=%llu checkedInputs=%llu "
            "actualDraws=%llu occupiedCells=%llu totalCells=%llu conservative=%llu radar=%llu radarBatches=%llu "
            "glyph=%llu glyphBatches=%llu glyphVertices=%llu copies=%llu "
            "plans12=%llu streamTiles=%llu packIndirect11=%llu returnIndirect11=%llu "
            "panel=%llu outline=%llu plain=%llu retired=%d",
            generation,attempted,captured,published,stock,refused,proofs,accepted,groups,indirect,
            checked,inputs,draws,dirty,full,broad,markers,markerBatches,labels,labelBatches,vertices,snapshots,
            plans,streamTiles,imports,exports,published-markers-labels,outlines,plain,retired);
    }
    void Flush() noexcept {
        if(!renderer.Pending())return;
        hud::BatchEvidence e{};
        renderer.Flush(selected==Mode::Native,e,telemetry);
        Count(e);stock+=e.reference;snapshots+=e.copies;
        plans+=e.plans;streamTiles+=e.streamTiles;imports+=e.bridge11;exports+=e.returned;
        checked+=e.countedBatches;inputs+=e.countedInputs;draws+=e.countedDraws;
        dirty+=e.dirty;full+=e.full;broad+=e.uncertain;
        if(e.proof) {
            ++proofs;accepted+=e.approved;
            if(telemetry)Log("UI12 hud proof generation=%u extent=%ux%u count=%u samples=%u pixels=%u changed=%u visible=%u "
                "errors=%u/%u stencil=%d bands=%u/%u original=%u approved=%d hr=%08lX result=%s "
                "actualDraws=%u occupiedCells=%u totalCells=%u radar=%d "
                "rounding=%u/%u outside=%u alphaDiff=%u peakRGB=%u family=%u textVertices=%u copies=%u",
                generation,e.width,e.height,e.captured,e.samples,e.pixels,e.changed,e.affected,e.sampleErrors,
                e.pixelErrors,e.readOnlyStencil,e.returned,e.tiles,e.reference,e.approved,e.hr,e.error?"rejected":"checked",
                e.proofDraws,e.proofCells,e.proofFull,e.radar,
                e.roundedSamples,e.roundedPixels,e.outside,e.alpha,e.peakRGB,e.family,e.letters,e.copies);
            if(e.approved)proven[e.family]=true;
            if(++trials[e.family]>=5 && !e.approved)denied[e.family]=true;
            if(Complete())stopped=true;
        }
        if(e.published) {
            published+=e.captured;indirect+=e.indirect;
            if(e.radar){markers+=e.captured;++markerBatches;}
            if(e.letters) {
                labels+=e.captured;vertices+=e.letters;++labelBatches;
                if(e.family==2)outlines+=e.captured;else plain+=e.captured;
            }
            ++groups;
            if(groups<=2 || !(groups%300) || (e.radar && markerBatches==1) || (e.letters && labelBatches==1) ||
               (!e.radar && !e.letters && groups-markerBatches-labelBatches==1))Report();
        } else if(e.error && FAILED(e.hr) && e.hr!=DXGI_ERROR_WAS_STILL_DRAWING) {
            Log("UI12 hud rejected generation=%u reason=%s hr=%08lX completedBands=%u stock=%u",
                generation,e.error,e.hr,e.returned,e.reference);
            denied[e.family]=true;
            stopped=e.hr!=E_FAIL || Complete();
        }
        if(stopped){Report();retiring=!renderer.Reset();}
    }
    bool TryRetire(ID3D11DeviceContext* dc) noexcept {
        if(layer || context || renderer.Pending() || !renderer.TryRetire(dc))return false;
        if(attempted)Report(true);
        return true;
    }
    void Begin(const Byte* owner) noexcept {
        if(retiring)retiring=!renderer.Reset();
        if(layer++){Flush();return;}
        if(!owner || stopped || retiring || !Current(generation))return;
        if(Readable(owner,16))context=At<ID3D11DeviceContext*>(owner,8);
    }
    void End() noexcept {
        if(layer && !--layer) {
            Flush();context=nullptr;radar=false;
        }
    }
    bool Take(ID3D11DeviceContext* dc,UINT count,UINT first) noexcept {
        const bool text=!radar && glyphgame::Applies(dc,count);
        if(layer!=1 || !context || dc!=context || stopped || retiring ||
           (!text && count!=4 && (!radar || count!=2)) || first || !Current(generation)) {
            if(renderer.Pending())Flush();
            return false;
        }
        ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;
        dc->VSGetShader(&vs,nullptr,nullptr);dc->PSGetShader(&ps,nullptr,nullptr);
        const auto v=Identity(vs.Get()),p=Identity(ps.Get());
        auto part=!radar?hud::Part::Panel:count==4?hud::Part::Icon:hud::Part::Line;
        Pair code{};
        UINT64 revision=0;
        if(text) {
            const auto* pair=glyphgame::MatchProgram(v,p);
            if(!pair){Flush();return false;}
            code={{image+pair->vs,pair->vsBytes},{image+pair->ps,pair->psBytes}};
            part=pair->part;revision=glyphgame::ticket->version;
        } else if(part==hud::Part::Icon) {
            if(v.stamp!=composite::vsStamp || p.stamp!=composite::psStamp ||
               v.bytes!=composite::vsBytes || p.bytes!=composite::psBytes){Flush();return false;}
            code={{image+composite::vertex,composite::vsBytes},{image+composite::pixel,composite::psBytes}};
        } else {
            if(v.stamp!=vsStamp || p.stamp!=psStamp || v.bytes!=vertexBytes || p.bytes!=pixelBytes){Flush();return false;}
            code={{image+vertex,vertexBytes},{image+pixel,pixelBytes}};
        }
        const UINT group=hud::Family(part);
        if(denied[group] || (selected==Mode::Proof && proven[group])){Flush();return false;}
        ++attempted;
        hud::BatchEvidence e{};
        const auto take=[&]() {
            return (!text || glyphgame::Applies(dc,count)) &&
                   renderer.Capture(dc,code,{Current,generation},e,part,text?count:0,revision);
        };
        if(take()){++captured;return true;}
        if(renderer.Pending()) {
            Flush();
            if(!stopped && !denied[group] && !(selected==Mode::Proof && proven[group]) &&
               e.hr==S_FALSE && take()){++captured;return true;}
        }
        ++refused;
        if(telemetry && (refused<=3 || !(refused%10000)))
            Log("UI12 hud unavailable n=%llu extent=%ux%u reason=%s hr=%08lX radar=%d part=%u",refused,e.width,e.height,
                e.error?e.error:"scope",e.hr,radar,unsigned(part));
        if(e.failedInit || e.hr==E_OUTOFMEMORY || e.hr==DXGI_ERROR_DEVICE_REMOVED){stopped=true;retiring=!renderer.Reset();}
        return false;
    }
};
thread_local retire12::ThreadOwner<Run> state{"ui-hud"};
void Flush() noexcept {if(active && state)state->Flush();}
// Only the eight renderer-loop calls below. The radar still builds every
// team, observer and marker list itself. Preserve all six native arguments.
// Its separately submitted stencil writer (0x82C58E), map gestures, and
// any unknown material remain outside this scope.
void Markers(Byte* hud,Byte* ctx,const Byte* list,const void* pose,const void* colour,const void* scale) {
    using Original=void(*)(Byte*,Byte*,const Byte*,const void*,const void*,const void*);
    const auto original=reinterpret_cast<Original>(image+0x82A890);
    if(!radarActive || !NeedsHudSource() || !offline.load(std::memory_order_acquire) ||
       !list || !Readable(list,0x20) || At<UINT64>(list,0x18)<2) {
        original(hud,ctx,list,pose,colour,scale);return;
    }
    BeginHud(ctx);
    if(state && state->layer==1)state->radar=true;
    __try {original(hud,ctx,list,pose,colour,scale);}
    __finally {EndHud();}
}
void InstallRadar() noexcept {
    wchar_t option[3]{};
    if(!active || (!officialHud && (GetEnvironmentVariableW(L"EDF6_UI12_RADAR",option,3)!=1 || option[0]!=L'1')))return;
    constexpr UINT calls[]={0x82B8F6,0x82B932,0x82B975,0x82BB3D,0x82BB7B,0x82BBDC,0x82BC18,0x82BD2E};
    constexpr UINT fingerprints[]={0xD1651262,0x01DA66C6,0xEAB1A531,0x12554D7F,
                                   0x5E0D5919,0x3B66D28D,0x9980BEF1,0x3F6CD9DE};
    static_assert(std::size(calls)==std::size(fingerprints));
    bool verified=Match(0x82A890,0x53F,0x8687FA2B) && Match(0x1154E50,0x115,0xC6A4D2F5) &&
                  Match(0x28F7A0,0x2C3,0x43DC72CC) &&
                  Match(composite::vertex,composite::vsBytes,composite::vsStamp) &&
                  Match(composite::pixel,composite::psBytes,composite::psStamp);
    for(UINT i=0;i<std::size(calls);++i)verified=verified && Match(calls[i]-16,21,fingerprints[i]);
    UINT installed=0;
    if(verified)for(auto site:calls) {
        bool changed=false;
        if(!RedirectCall(image+site,image+0x82A890,reinterpret_cast<void*>(&Markers),changed) || !changed)break;
        ++installed;
    }
    radarActive=verified && installed==std::size(calls);
    Log("UI12 radar installed=%d verified=%d calls=%u mode=%s offlineOnly=1",radarActive,verified,installed,
        selected==Mode::Native?"native":"proof");
}
} // namespace hudgame
