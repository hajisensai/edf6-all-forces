// One uninterrupted opaque run, within one LOD by default. The opt-in
// joint path may continue into the next verified AnimationModel.
// Discovery and qualification always leave the live DX11 draws in place.
enum class Mode { off,proof,native };
Mode colourMode=Mode::off;
struct ColourControl {
    Renderer renderer;
    opaque::Plan plan;
    opaque::Order order;
    const void* owner=nullptr;
    const void* actor=nullptr;
    ID3D11DeviceContext* context=nullptr;
    Stats stats{};
    UINT64 models=0,draws=0,indices=0,batches=0,native=0,nativeIndices=0,replays=0,reused=0;
    UINT64 merged=0,submittedModels=0,linkedDraws=0,linkedIndices=0;
    UINT ordinal=0,captured=0,proofs=0,approved=0,failed=0,departed=0,discarded=0;
    UINT rebinds=0,renewed=0,certified=0,pendingViews=0,emptyProofs=0;
    UINT partialProofs=0,scans=0;
    bool retiring=false,waitForStream=false,firstAfterProof=false;
    bool checking=false,active=false,stop=false,used=false,visible=false,found=false,linked=false;

    void Report() const noexcept {
        Log("MESHCOLOR12 coverage views=%u models=%llu draws=%llu indices=%llu proof=%u approved=%u "
            "batches=%llu native=%llu nativeIndices=%llu replayed=%llu failed=%u stop=%d reusedLists=%llu "
            "rebinds=%u renewed=%u waiting=%d pendingViews=%u merged=%llu submittedModels=%llu departed=%u "
            "linkedDraws=%llu linkedIndices=%llu discarded=%u emptyProofs=%u partialProofs=%u",
            scene.views,models,draws,indices,proofs,approved,batches,native,nativeIndices,replays,failed,stop,reused,
            rebinds,renewed,retiring || waitForStream || renewed!=rebinds,pendingViews,merged,submittedModels,departed,
            linkedDraws,linkedIndices,discarded,emptyProofs,partialProofs);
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
        if(!active || !change.rebind){Abort("unexpected rebind");return;}
        renderer.End(stats,true);active=false;
        // The original suffix starts at the first new binding. No
        // submitted write may be replayed, and every held prefix row
        // must have been restored before that first live draw.
        if(!opaque::Restored(checking,captured,stats.draws,stats.replayed,stats.executed,stats.copiedDepth,
                             stats.failure!=nullptr)){Abort("incomplete rebinding replay");return;}
        retiring=true;waitForStream=!std::strcmp(change.rebind,"texture");
        used=true;found=firstAfterProof=false;plan.Clear();
        if(checking) {
            // A short proof has no native ownership to revoke. Every
            // accepted row already ran on the live DX11 surfaces.
            ++discarded;
            Log("MESHCOLOR12 discarded view=%u original=%u replayed=0 generation=%u reason=%s",
                scene.views,captured,rebinds,change.rebind);
            return;
        }
        if(stats.replayed)replays+=captured;
        ++rebinds;
        Log("MESHCOLOR12 rebind view=%u ordinal=%u indices=%u reason=%s slot=%u old=%ux%u/%u "
            "new=%ux%u/%u captured=%u replayed=%u generation=%u",scene.views,draw,count,change.rebind,
            change.changedSlot,change.oldWidth,change.oldHeight,change.oldMips,
            change.newWidth,change.newHeight,change.newMips,captured,stats.replayed ? captured : 0u,rebinds);
        Report();
    }
    void Boundary(const char* reason) noexcept {
        if(active) {
            Stats shape{};shape.rebind=reason;
            Rebind(shape,captured,0);
        }
        plan.Boundary();
    }
    void Invalidate() noexcept {
        if(active)Abort("unfinished model");
        if(plan.selected.count || renderer.ColourQualified())Report();
        plan.Clear();order={};
        ordinal=captured=0;owner=actor=nullptr;context=nullptr;linked=false;
        checking=active=used=visible=found=false;retiring=waitForStream=firstAfterProof=false;
        // A material or device failure stays latched. A previous
        // successful proof has no authority over a new mission.
        stop=failed!=0;
    }
    void BeginView() noexcept {
        if(active)Abort("unfinished model");
        order={};plan.requireMultiple=joinedColour;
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
        if(joinedColour && visible && !stop && !used && !plan.selected.count) {
            plan.Boundary();
            if(++scans<=12 || scans%300==0) {
                const auto& profile=plan.census;
                Log("MESHCOLOR12 scan view=%u groups=%u single=%u multiple=%u excluded=%u maxModels=%u "
                    "maxDraws=%u barriers=%u unsupported=%u unlinked=%u empty=%u duplicates=%u best=%u/%u",
                    scene.views,profile.groups,profile.single,profile.multiple,profile.excluded,profile.maxModels,
                    profile.maxDraws,profile.barriers,profile.unsupported,profile.unlinked,profile.empty,
                    profile.duplicates,plan.best.models,plan.best.count);
            }
        }
        const auto change=plan.Observe(!stop && visible,found);
        if(change==opaque::Change::selected) {
            const auto& selected=plan.selected;
            Log("MESHCOLOR12 candidate view=%u first=%u draws=%u indices=%llu firstPS=%08X models=%u",
                scene.views,selected.rows[0].ordinal,selected.count,selected.indices,selected.program,selected.models);
        } else if(change==opaque::Change::departed && renderer.ColourQualified()) {
            ++departed;firstAfterProof=false;
            retiring=!renderer.Retire();
            Log("MESHCOLOR12 departed view=%u retired=%d total=%u",scene.views,!retiring,departed);
        }
        owner=actor=nullptr;context=nullptr;found=used=visible=linked=false;
    }
    void Open(const void* level,ID3D11DeviceContext* dc,const void* model) noexcept {
        if(!model || (context && context!=dc))Boundary("opaque context changed");
        if(model && !plan.selected.count)plan.EnterActor(model);
        owner=level;actor=model ? model : level;context=dc;linked=model!=nullptr;ordinal=0;++models;
    }
    void Close(bool ordered) noexcept {
        if(active && !(ordered && ordinal && plan.selected.NextModel(captured))) {
            if(checking && !joinedColour)Abort("short model proof");
            else Boundary("draws");
        }
        if(!ordinal)++plan.census.empty;
        if(!ordered || !ordinal)plan.Boundary();
        owner=actor=nullptr;linked=false;
    }
    static bool ComparedGroup(const Stats& s,const opaque::Choice& selected,UINT held) noexcept {
        // D3D12 wrote only private attachments. Require a complete
        // comparison and the exact split between distinct live models.
        return s.painting && !s.qualified && !s.failure && !s.rebind && s.error==S_OK &&
               s.executed && s.copiedDepth && !s.replayed && s.compared && !s.slice &&
               held && held==selected.count && held==s.draws && s.indices && s.indices==selected.indices &&
               s.kinds && s.textures && s.width && s.height &&
               s.width<=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION && s.height<=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION &&
               s.colourBytes==UINT64(s.width)*s.height*36 && !s.colourMask && !s.colourDifferent &&
               !s.different && s.changed11==s.changed12 && s.checkpoint && s.split && s.split<s.draws &&
               s.split==selected.Split() && UINT64(s.prefixPixels)+s.suffixPixels<=s.colourChanges &&
               s.colourChanges<=UINT64(s.width)*s.height;
    }
    static bool NoVisibleChange(const Stats& s,const opaque::Choice& selected,UINT held) noexcept {
        return ComparedGroup(s,selected,held) && !s.colourChanges && !s.changed11;
    }
    static bool OneSided(const Stats& s,const opaque::Choice& selected,UINT held) noexcept {
        return ComparedGroup(s,selected,held) && s.colourChanges && (!s.prefixPixels || !s.suffixPixels);
    }
    void Finish() noexcept {
        active=false;used=true;
        renderer.End(stats);
        if(checking) {
            ++proofs;
            if(stats.qualified && joinedColour && (!stats.BothVisible() || stats.split!=plan.selected.Split() ||
               plan.selected.models<2)){Abort("missing multi-model coverage");return;}
            if(stats.qualified){++approved;certified=rebinds;firstAfterProof=true;}
            const bool partial=joinedColour && OneSided(stats,plan.selected,captured);
            Log("MESHCOLOR12 proof view=%u draws=%u indices=%u kinds=%02X textures=%u size=%ux%u "
                "bytes=%llu coverage=%llu different=%llu mask=%02X depth=%u/%u delta=%u "
                "first=%u/%u/%u qualified=%d status=%s hr=%08lX generation=%u models=%u "
                "checkpoint=%d split=%u prefixPixels=%u suffixPixels=%u",
                scene.views,stats.draws,stats.indices,stats.kinds,stats.textures,stats.width,stats.height,
                stats.colourBytes+UINT64(stats.width)*stats.height*4,stats.colourChanges,stats.colourDifferent,
                stats.colourMask,stats.changed11,stats.changed12,stats.different,stats.colourSlot,stats.colourX,
                stats.colourY,stats.qualified,stats.failure ? stats.failure : stats.Exact() ? "identical" :
                stats.colourMask || stats.different ? "different" : partial ? "one-sided" : "no coverage",
                stats.error,rebinds,plan.selected.models,stats.checkpoint,stats.split,stats.prefixPixels,stats.suffixPixels);
            if(!stats.qualified) {
                if(!joinedColour || renderer.ColourQualified() || (!partial && !NoVisibleChange(stats,plan.selected,captured))) {
                    Abort(stats.failure ? stats.failure : "unqualified proof",stats.error);return;
                }
                if(partial)++partialProofs;
                else ++emptyProofs;
                plan.Exclude();retiring=true;found=firstAfterProof=false;
                Log("MESHCOLOR12 excluded view=%u generation=%u trials=%u hold=%u delay=%u partial=%d",
                    scene.views,rebinds,emptyProofs+partialProofs,opaque::Plan::exclusionViews,plan.delay,partial);
                Report();return;
            }
            if(colourMode==Mode::proof)stop=true;
            Report();
        } else {
            if(stats.failure || !stats.executed || !stats.copiedDepth || stats.replayed) {
                Abort(stats.failure ? stats.failure : "submission",stats.error);return;
            }
            ++batches;native+=stats.draws;nativeIndices+=stats.indices;reused+=stats.reusedCommands;
            merged+=plan.selected.models>1;submittedModels+=plan.selected.models;
            const bool resumed=renewed!=rebinds;
            if(resumed) {
                if(certified!=rebinds){Abort("submission before requalification");return;}
                renewed=rebinds;
            }
            if(firstAfterProof || resumed || batches<=3 || batches%600==0)
                Log("MESHCOLOR12 submitted view=%u draws=%u indices=%u textures=%u shared=7F directDepth=0 "
                    "packed=%u batches=%llu generation=%u models=%u",scene.views,stats.draws,stats.indices,stats.textures,
                    stats.bytes,batches,renewed,plan.selected.models);
            firstAfterProof=false;
            if(resumed)Report();
        }
    }
    bool Take(ID3D11DeviceContext* dc,UINT count) noexcept {
        ++draws;indices+=count;
        const auto draw=ordinal++;
        // Some later effects also request pass 1 on a temporary DSV.
        // Keep the original denominator but never select, publish to,
        // or age a verified cohort using such an unowned callback.
        if(joinedColour && !linked){++plan.census.unlinked;return false;}
        if(linked){++linkedDraws;linkedIndices+=count;}
        visible=true;
        if(stop || retiring || waitForStream || used || !owner || (!active && !scene.Fresh()))return false;
        const auto& selected=plan.selected;
        if(!selected.count) {
            UINT id=0;
            auto signature=plan.run.signature;
            if(!paint::Supported(dc,&id,&signature)){++plan.census.unsupported;plan.Boundary();return false;}
            plan.Add(owner,draw,count,id,signature,actor);
            return false;
        }
        if(!active) {
            if(!selected.Starts(owner,draw,actor))return false;
            found=true;captured=0;stats={};
            checking=!renderer.ColourQualified();
            const UINT split=joinedColour && checking ? selected.Split() : 0;
            if(joinedColour && (selected.models<2 || (checking && !split))) {
                Abort("single-model joint candidate");return false;
            }
            if(!checking && certified!=rebinds){Abort("stale generation");return false;}
            if(checking && !ColourHardware(dc)){Abort("not a native hardware device");return false;}
            if(!renderer.BeginColour(dc,checking,stats,split)) {
                if(stats.error==DXGI_ERROR_WAS_STILL_DRAWING){used=true;return false;}
                Abort(stats.failure ? stats.failure : "begin",stats.error);return false;
            }
            active=true;
        }
        if(joinedColour && !selected.Matches(captured,owner,draw,count,actor)) {
            Boundary("model order changed");return false;
        }
        Stats problem{};
        if(!renderer.Capture(count,problem)) {
            if(!checking && problem.rebind){Rebind(problem,captured,count);return false;}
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
