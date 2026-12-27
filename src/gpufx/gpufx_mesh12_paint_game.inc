// Acquire one uninterrupted opaque run from a real LOD. All ordinary
// draws remain live during discovery and qualification. A new LOD
// address alone can never authorise a native submission.
enum class Mode { off,proof,native };
Mode colourMode=Mode::off;
struct ColourChoice {
    const void* owner=nullptr;
    UINT first=0,count=0,program=0;
    UINT64 indices=0,signature=14695981039346656037ull;
    bool Same(const ColourChoice& b) const noexcept {
        return owner && owner==b.owner && first==b.first && count==b.count && program==b.program &&
               indices==b.indices && signature==b.signature;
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
    UINT rebinds=0,renewed=0,certified=0,pendingViews=0;
    bool retiring=false,waitForStream=false;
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
            "batches=%llu native=%llu nativeIndices=%llu replayed=%llu failed=%u stop=%d reusedLists=%llu "
            "rebinds=%u renewed=%u waiting=%d pendingViews=%u",
            scene.views,models,draws,indices,proofs,approved,batches,native,nativeIndices,replays,failed,stop,reused,
            rebinds,renewed,retiring || waitForStream || renewed!=rebinds,pendingViews);
    }
    void Abort(const char* reason,HRESULT hr=E_INVALIDARG) noexcept {
        if(active){renderer.End(stats,true);active=false;}
        replays+=stats.replayed ? captured : 0u;
        ++failed;stop=true;used=true;
        Log("MESHCOLOR12 stopped view=%u captured=%u replayed=%d reason=%s hr=%08lX",
            scene.views,captured,stats.replayed,reason,hr);
        Report();
    }
    void Rebind(const Stats& change,UINT draw,UINT count) noexcept {
        if(!active || checking || !change.rebind){Abort("unexpected rebind");return;}
        renderer.End(stats,true);active=false;
        // The original suffix starts at the first new binding. No
        // submitted write may be replayed, and every held prefix row
        // must have been restored before that first live draw.
        if(stats.executed || stats.copiedDepth || stats.failure || stats.draws!=captured ||
           stats.replayed!=(captured!=0)){Abort("incomplete rebinding replay");return;}
        replays+=captured;++rebinds;
        retiring=true;waitForStream=!std::strcmp(change.rebind,"texture");
        used=true;found=false;missing=0;selected=last=best=run={};
        Log("MESHCOLOR12 rebind view=%u ordinal=%u indices=%u reason=%s slot=%u old=%ux%u/%u "
            "new=%ux%u/%u captured=%u replayed=%u generation=%u",scene.views,draw,count,change.rebind,
            change.changedSlot,change.oldWidth,change.oldHeight,change.oldMips,
            change.newWidth,change.newHeight,change.newMips,captured,stats.replayed ? captured : 0u,rebinds);
        Report();
    }
    void Invalidate() noexcept {
        if(active)Abort("unfinished model");
        if(selected.owner || renderer.ColourQualified())Report();
        selected=last=best=run={};
        ordinal=captured=missing=0;owner=nullptr;
        checking=active=used=visible=found=false;retiring=waitForStream=false;
        // A material or device failure stays latched. A previous
        // successful proof has no authority over a new mission.
        stop=failed!=0;
    }
    void BeginView() noexcept {
        if(active)Abort("unfinished model");
        if(retiring) {
            if(!renderer.Retire()){++pendingViews;return;}
            retiring=false;
        }
        if(waitForStream) {
            // No sleeps, fence waits or queue edits. Continue drawing
            // normally while known HD work is still being dispatched.
            if(hdstream::Pending()){++pendingViews;return;}
            waitForStream=false;
            Log("MESHCOLOR12 discover view=%u generation=%u pendingViews=%u",scene.views,rebinds,pendingViews);
        }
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
        if(active) {
            if(checking)Abort("short model proof");
            else {Stats shape{};shape.rebind="draws";Rebind(shape,ordinal,0);}
        }
        owner=nullptr;run={};
    }
    void Finish() noexcept {
        active=false;used=true;
        renderer.End(stats);
        if(checking) {
            ++proofs;
            if(stats.qualified){++approved;certified=rebinds;}
            Log("MESHCOLOR12 proof view=%u draws=%u indices=%u kinds=%02X textures=%u size=%ux%u "
                "bytes=%llu coverage=%llu different=%llu mask=%02X depth=%u/%u delta=%u "
                "first=%u/%u/%u qualified=%d status=%s hr=%08lX generation=%u",
                scene.views,stats.draws,stats.indices,stats.kinds,stats.textures,stats.width,stats.height,
                stats.colourBytes+UINT64(stats.width)*stats.height*4,stats.colourChanges,stats.colourDifferent,
                stats.colourMask,stats.changed11,stats.changed12,stats.different,stats.colourSlot,stats.colourX,
                stats.colourY,stats.qualified,stats.failure ? stats.failure : stats.Exact() ? "identical" :
                stats.colourMask || stats.different ? "different" : "no coverage",stats.error,rebinds);
            if(!stats.qualified){Abort(stats.failure ? stats.failure : "unqualified proof",stats.error);return;}
            if(colourMode==Mode::proof)stop=true;
            Report();
        } else {
            if(stats.failure || !stats.executed || !stats.copiedDepth || stats.replayed) {
                Abort(stats.failure ? stats.failure : "submission",stats.error);return;
            }
            ++batches;native+=stats.draws;nativeIndices+=stats.indices;reused+=stats.reusedCommands;
            const bool resumed=renewed!=rebinds;
            if(resumed) {
                if(certified!=rebinds){Abort("submission before requalification");return;}
                renewed=rebinds;
            }
            if(resumed || batches<=3 || batches%600==0)
                Log("MESHCOLOR12 submitted view=%u draws=%u indices=%u textures=%u shared=7F directDepth=0 "
                    "packed=%u batches=%llu generation=%u",scene.views,stats.draws,stats.indices,stats.textures,
                    stats.bytes,batches,renewed);
            if(resumed)Report();
        }
    }
    bool Take(ID3D11DeviceContext* dc,UINT count) noexcept {
        ++draws;indices+=count;visible=true;
        const auto draw=ordinal++;
        if(stop || retiring || waitForStream || used || !owner || (!active && !scene.Fresh()))return false;
        if(!selected.owner) {
            UINT id=0;
            if(!paint::Supported(dc,&id,&run.signature)){run={};return false;}
            if(!run.owner){run.owner=owner;run.first=draw;run.program=id;}
            ++run.count;run.indices+=count;
            if(run.Better(best))best=run;
            return false;
        }
        if(owner!=selected.owner || draw<selected.first)return false;
        if(!active) {
            if(draw!=selected.first)return false;
            found=true;captured=0;stats={};
            checking=!renderer.ColourQualified();
            if(!checking && certified!=rebinds){Abort("stale generation");return false;}
            if(checking && !Hardware(dc)){Abort("not a native hardware device");return false;}
            if(!renderer.BeginColour(dc,checking,stats)) {
                if(stats.error==DXGI_ERROR_WAS_STILL_DRAWING){used=true;return false;}
                Abort(stats.failure ? stats.failure : "begin",stats.error);return false;
            }
            active=true;
        }
        Stats problem{};
        if(!renderer.Capture(count,problem)) {
            if(!checking && problem.rebind){Rebind(problem,draw,count);return false;}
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
