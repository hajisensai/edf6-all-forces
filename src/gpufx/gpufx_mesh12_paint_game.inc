// Acquire one uninterrupted opaque run from a real LOD. All ordinary
// draws remain live during discovery and qualification. A new LOD
// address alone can never authorise a native submission.
enum class Mode { off,proof,native };
Mode colourMode=Mode::off;
struct ColourChoice {
    const void* owner=nullptr;
    UINT first=0,count=0,program=0;
    UINT64 indices=0;
    bool Same(const ColourChoice& b) const noexcept {
        return owner && owner==b.owner && first==b.first && count==b.count && program==b.program && indices==b.indices;
    }
    bool Better(const ColourChoice& b) const noexcept {
        return count>b.count || (count==b.count && indices>b.indices);
    }
};
struct ColourControl {
    Renderer renderer;
    ColourChoice selected{},last{},best{},run{};
    const void* owner=nullptr;
    Stats stats{};
    UINT64 models=0,draws=0,indices=0,batches=0,native=0,nativeIndices=0,replays=0,reused=0;
    UINT ordinal=0,captured=0,proofs=0,approved=0,failed=0,missing=0;
    bool checking=false,active=false,stop=false,used=false,visible=false,found=false;

    static bool Hardware(ID3D11DeviceContext* dc) noexcept {
        using Microsoft::WRL::ComPtr;
        ComPtr<ID3D11Device> device;dc->GetDevice(&device);
        ComPtr<ID3D11On12Device> other;
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIAdapter1> base;
        DXGI_ADAPTER_DESC1 desc{};
        return device && FAILED(device.As(&other)) && SUCCEEDED(device.As(&dxgi)) &&
               SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter.As(&base)) &&
               SUCCEEDED(base->GetDesc1(&desc)) && !(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE);
    }
    void Report() const noexcept {
        Log("MESHCOLOR12 coverage views=%u models=%llu draws=%llu indices=%llu proof=%u approved=%u "
            "batches=%llu native=%llu nativeIndices=%llu replayed=%llu failed=%u stop=%d reusedLists=%llu",
            scene.views,models,draws,indices,proofs,approved,batches,native,nativeIndices,replays,failed,stop,reused);
    }
    void Abort(const char* reason,HRESULT hr=E_INVALIDARG) noexcept {
        if(active){renderer.End(stats,true);active=false;}
        replays+=stats.replayed ? captured : 0u;
        ++failed;stop=true;used=true;
        Log("MESHCOLOR12 stopped view=%u captured=%u replayed=%d reason=%s hr=%08lX",
            scene.views,captured,stats.replayed,reason,hr);
        Report();
    }
    void Invalidate() noexcept {
        if(active)Abort("unfinished model");
        if(selected.owner || renderer.ColourQualified())Report();
        selected=last=best=run={};
        ordinal=captured=missing=0;owner=nullptr;
        checking=active=used=visible=found=false;
        // A material or device failure stays latched. A previous
        // successful proof has no authority over a new mission.
        stop=failed!=0;
    }
    void BeginView() noexcept {
        if(active)Abort("unfinished model");
        renderer.RetireColour(stop);
        if(scene.views && scene.views%1200==0 && draws)Report();
        if(!stop && visible) {
            if(!selected.owner && best.owner) {
                // Do not submit from a transient load-screen draw.
                if(best.Same(last)) {
                    selected=best;
                    Log("MESHCOLOR12 candidate view=%u first=%u draws=%u indices=%llu firstPS=%08X",
                        scene.views,selected.first,selected.count,selected.indices,selected.program);
                }
                last=best;
            } else if(selected.owner) {
                if(found)missing=0;
                else if(++missing==2 && !renderer.ColourQualified()) {
                    // A camera cut before the first proof. No commands,
                    // snapshots or ownership are carried to the next LOD.
                    selected=last={};missing=0;
                }
            }
        }
        owner=nullptr;found=used=visible=false;best=run={};
    }
    void Open(const void* level) noexcept {
        owner=level;ordinal=0;run={};++models;
    }
    void Close() noexcept {
        if(active)Abort("short model run");
        owner=nullptr;run={};
    }
    void Finish() noexcept {
        active=false;used=true;
        renderer.End(stats);
        if(checking) {
            ++proofs;
            if(stats.qualified)++approved;
            Log("MESHCOLOR12 proof view=%u draws=%u indices=%u kinds=%02X textures=%u size=%ux%u "
                "bytes=%llu coverage=%llu different=%llu mask=%02X depth=%u/%u delta=%u "
                "first=%u/%u/%u qualified=%d status=%s hr=%08lX",
                scene.views,stats.draws,stats.indices,stats.kinds,stats.textures,stats.width,stats.height,
                stats.colourBytes+UINT64(stats.width)*stats.height*4,stats.colourChanges,stats.colourDifferent,
                stats.colourMask,stats.changed11,stats.changed12,stats.different,stats.colourSlot,stats.colourX,
                stats.colourY,stats.qualified,stats.failure ? stats.failure : stats.Exact() ? "identical" :
                stats.colourMask || stats.different ? "different" : "no coverage",stats.error);
            if(!stats.qualified){Abort(stats.failure ? stats.failure : "unqualified proof",stats.error);return;}
            if(colourMode==Mode::proof)stop=true;
            Report();
        } else {
            if(stats.failure || !stats.executed || !stats.copiedDepth || stats.replayed) {
                Abort(stats.failure ? stats.failure : "submission",stats.error);return;
            }
            ++batches;native+=stats.draws;nativeIndices+=stats.indices;reused+=stats.reusedCommands;
            if(batches<=3 || batches%600==0)
                Log("MESHCOLOR12 submitted view=%u draws=%u indices=%u textures=%u shared=7F directDepth=0 "
                    "packed=%u batches=%llu",scene.views,stats.draws,stats.indices,stats.textures,stats.bytes,batches);
        }
    }
    bool Take(ID3D11DeviceContext* dc,UINT count) noexcept {
        ++draws;indices+=count;visible=true;
        const auto draw=ordinal++;
        if(stop || used || !owner || (!active && !scene.Fresh()))return false;
        if(!selected.owner) {
            UINT id=0;
            if(!paint::Supported(dc,&id)){run={};return false;}
            if(!run.owner)run={owner,draw,0,id,0};
            ++run.count;run.indices+=count;
            if(run.Better(best))best=run;
            return false;
        }
        if(owner!=selected.owner || draw<selected.first)return false;
        if(!active) {
            if(draw!=selected.first)return false;
            found=true;captured=0;stats={};
            checking=!renderer.ColourQualified();
            if(checking && !Hardware(dc)){Abort("not a native hardware device");return false;}
            if(!renderer.BeginColour(dc,checking,stats)) {
                if(stats.error==DXGI_ERROR_WAS_STILL_DRAWING){used=true;return false;}
                Abort(stats.failure ? stats.failure : "begin",stats.error);return false;
            }
            active=true;
        }
        Stats problem{};
        if(!renderer.Capture(count,problem)) {
            UINT id=0;
            paint::Supported(dc,&id);
            Log("MESHCOLOR12 input view=%u ordinal=%u indices=%u ps=%08X format=%u viewFormat=%u "
                "size=%ux%u mips=%u",scene.views,draw,count,id,problem.failedFormat,problem.failedView,
                problem.failedWidth,problem.failedHeight,problem.failedMips);
            if(diagnose)census.Record(dc,count);
            Abort(problem.failure ? problem.failure : "capture",problem.error);
            return false;
        }
        ++captured;
        if(captured==selected.count)Finish();
        // Capture or the transaction's ordered replay owns this draw,
        // including an already-issued command on a removed device.
        return true;
    }
};
thread_local ColourControl paintControl;
