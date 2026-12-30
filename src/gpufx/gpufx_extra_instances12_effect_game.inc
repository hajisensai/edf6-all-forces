// efs::common::ren::quad::Texture::Draw can also be observed earlier by
// the game's EFS buffer pool. Own just its terminal call. A pass consumed
// by the old effect layer never reaches this site and is never counted.
namespace quad {
namespace effect=instance12::effect;
std::atomic<bool> installed{};
bool publish=false;
thread_local retire12::SessionOwner<effect::Pass> session{"efs-quad"};
struct Report {
    UINT64 epoch=0,calls=0,stock=0,approved=0,proofs=0,native=0,images=0,fallback=0,other=0;
    UINT last=0,next=0,failures=0;
    UINT64 activeReceipt=0;
    bool halted=false;
    bool Try(ID3D11DeviceContext* dc,UINT count,UINT copies) noexcept {
        if(!dc || !geometry12::ticket || !geometry12::Current())return false;
        if(epoch!=geometry12::ticket){*this={};epoch=geometry12::ticket;}
        last=view;++calls;
        if(halted || view<next){++stock;return false;}
        effect::Result result{};
        const bool taken=session.Use(dc,epoch,[&](effect::Pass& state) {
            return state.Take(dc,count,copies,publish,result);
        });
        const auto& e=result.packet;
        const auto& q=result.hdr;
        if(e.proof && result.consumed)++proofs;
        const bool first=e.published && activeReceipt!=approved;
        if(e.qualified){++approved;failures=0;halted=!publish;}
        else if(e.published){++native;images+=copies;activeReceipt=approved;}
        else if(e.submitted && !e.proof)++other;
        if(!taken)++fallback;
        if(!e.published)++stock;
        if(e.proof && !e.qualified && e.hr!=DXGI_ERROR_WAS_STILL_DRAWING) {
            // The stock frame is already final on a failed comparison.
            // Never keep testing a visible disagreement in this scene.
            if((result.checked && q.Reject()) || ++failures>=8)halted=true;
            next=view+7;
        }
        if(e.proof || calls<=3 || !(calls%120) || first) {
            Log("EFS12 draw epoch=%llu view=%u profile=%u count=%u copies=%u calls=%llu original=%llu native=%llu "
                "proofs=%llu approved=%llu fallback=%llu extra=%llu instances=%llu proof=%d checked=%d "
                "submitted=%u published=%d width=%u height=%u topology=%u ib=%u mask=%X format=%u depth=%X "
                "blend=%X constants=%u/%u/%u/%u/%u streams=%u/%u/%u/%u lights=%u/%u/%u/%u maps=%u packed=%u "
                "pixels=%u changed=%u drawn=%u delta=%u missing=%u added=%u alpha=%u nonfinite=%u "
                "leaks=%u peak=%.9g peakAbs=%.9g peakRel=%.9g noticeable=%u energy=%u cluster=%u overflow=%u "
                "checks=%u stopped=%d status=%s hr=%08X",
                epoch,view,result.profile,count,copies,calls,stock,native,proofs,approved,fallback,other,images,
                e.proof,result.checked,e.submitted,e.published,e.width,e.height,result.topology,result.indexWidth,
                result.mask,result.format,result.depthFlags,result.blend,
                result.cb[0],result.cb[1],result.cb[2],result.cb[3],result.cb[4],
                result.structured[0],result.structured[1],result.structured[2],result.structured[3],
                result.structured[4],result.structured[5],result.structured[6],result.structured[7],result.images,
                e.packedBytes,q.pixels,q.changed,q.drawn,q.different,q.missing,q.extra,q.alpha,q.nonfinite,
                q.leaks,double(q.peakDisplay),double(q.peakAbs),double(q.peakRel),q.noticeable,q.power,q.cluster,
                q.overflow,q.checks,halted,e.failure?e.failure:e.published?"active":e.qualified?
                q.Verdict():"not captured",UINT(e.hr));
        }
        return taken;
    }
};
thread_local Report report{};
void Sweep(ID3D11DeviceContext* dc) noexcept {
    const auto live=geometry12::Current() && !report.halted && view-report.last<=120;
    session.Collect(dc,live?geometry12::ticket:0);
}
void STDMETHODCALLTYPE DrawQuad(ID3D11DeviceContext* dc,UINT n,UINT copies,UINT first,INT base,UINT start) {
    if(active)active->Abort();
    if(installed.load(std::memory_order_acquire) && effect::Request(n,copies,first,base,start) &&
       report.Try(dc,n,copies))return;
    dc->DrawIndexedInstanced(n,copies,first,base,start);
    coverage::Count(effect::site,coverage::Op::DrawIndexedInstanced,coverage::Path::Game11);
}
bool Verify() noexcept {
    if(!image || !Readable(image+effect::table,sizeof(void*)) || At<void*>(image,effect::table)!=image+effect::draw)
        return false;
    for(const auto& r:effect::control)
        if(!Readable(image+r.start,r.bytes) || Stamp(image+r.start,r.bytes)!=r.identity)return false;
    for(const auto& p:effect::profiles)for(const auto* program:{&p.vs,&p.ps})
        if(!Readable(image+program->rva,program->id.bytes) ||
           Stamp(image+program->rva,program->id.bytes)!=program->id.stamp)return false;
    return true;
}
void Attach(bool diagnostic,bool release) noexcept {
    if(installed.load(std::memory_order_acquire))return;
    if(release)publish=true;
    else {
        if(!diagnostic)return;
        wchar_t value[12]{};
        const auto length=GetEnvironmentVariableW(L"EDF6_EFS12",value,12);
        if(length==5 && !std::wcscmp(value,L"proof"))publish=false;
        else if(length==6 && !std::wcscmp(value,L"native"))publish=true;
        else return;
    }
    constexpr Byte expected[]{0xFF,0x90,0xA0,0,0,0};
    Byte entry[]{0x48,0xB8,0,0,0,0,0,0,0,0,0xff,0xe0};
    const auto fn=reinterpret_cast<std::uintptr_t>(&DrawQuad);
    std::memcpy(entry+2,&fn,sizeof(fn));
    const bool verified=Verify();
    const bool owns=verified && retire12::Listen(&Sweep) &&
        edf::RedirectToCode(image+effect::site,expected,sizeof(expected),entry,sizeof(entry));
    if(owns)coverage::Owner(effect::site);
    installed.store(owns,std::memory_order_release);
    Log("EFS12 installed=%d verified=%d offlineOnly=1 mode=%s",owns,verified,publish?"native":"proof");
}
} // namespace quad
