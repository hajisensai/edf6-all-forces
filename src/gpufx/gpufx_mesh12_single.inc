// A large isolated model can use one already retired transfer slot.
// It gets no joint proof, seal, counters or publication authority.
// Any reappearing multi-model run has priority over this supplement.
struct SingleModel {
    Renderer renderer;
    opaque::Choice selected,last;
    Stats stats{};
    UINT lane=0,generation=0,trial=0,proofView=0,firstView=0,peerProof=0;
    UINT held=0,wait=0,width=0,height=0;
    UINT64 batches=0,native=0,indices=0,replayed=0;
    bool checking=false,open=false,active=false,spent=false,stopped=false,retiring=false;
    const void* actor=nullptr;
    const void* owner=nullptr;
    const ColourControl* stream=nullptr;
    ID3D11DeviceContext* context=nullptr;
    void Stop(const char* reason) noexcept {
        stopped=true;active=open=false;retiring=true;
        Log("MESHCOLOR12 singleStopped view=%u lane=%u generation=%u trial=%u reason=%s",
            scene.views,lane,generation,trial,reason);
    }
    void Release(const char* reason) noexcept {
        last.Clear();firstView=0;
        if(stopped || !selected.count)return;
        unsigned rows=0,restored=0;
        if(active) {
            // The interrupted view can mix both material generations.
            // It cannot be one of the two fresh complete observations.
            wait=1;
            if(!stats.interrupted)renderer.End(stats,true);
            if(!opaque::Restored(checking,held,stats.draws,stats.replayed,stats.executed,
                                stats.copiedDepth,stats.failure!=nullptr)){Stop("replay");return;}
            rows=held;restored=stats.replayed ? held : 0u;
            replayed+=restored;
        }
        Log("MESHCOLOR12 singleRetired view=%u lane=%u generation=%u trial=%u proofView=%u "
            "captured=%u recorded=%u replayed=%u private=%d executed=0 copiedDepth=0 "
            "batches=%llu native=%llu nativeIndices=%llu observedDraws=%llu observedIndices=%llu reason=%s",
            scene.views,lane,generation,trial,proofView,rows,rows,restored,checking,batches,native,indices,
            stream->draws,stream->indices,reason);
        active=open=false;spent=true;retiring=true;proofView=0;selected.Clear();
    }
    bool Retire() noexcept {
        if(!retiring)return true;
        if(!renderer.Retire())return false;
        retiring=false;return true;
    }
    void Prepare(const ColourControl* vacant,const ColourControl* peer,UINT64 total,UINT64 workload) noexcept {
        if(active)Release("missing-close");
        open=false;spent=false;
        if(!vacant || !peer || !scene.Fresh() || !vacant->plan.isolated.Majority(total,workload)) {
            Release("ineligible");return;
        }
        if(!Retire() || stopped)return;
        if(wait){--wait;return;}
        if(!selected.count && hdstream::Pending()){last.Clear();return;}
        const auto& observed=vacant->plan.isolated;
        const bool same=vacant->lane==lane && vacant->rebinds==generation && peer->proofView==peerProof;
        if(selected.count) {
            if(!same || !selected.Same(observed))Release("changed");
            return;
        }
        if(!same || !last.Same(observed)) {
            last.Save(observed);firstView=scene.views;
            lane=vacant->lane;generation=vacant->rebinds;peerProof=peer->proofView;
            return;
        }
        selected.Save(last);last.Clear();++trial;checking=true;
        stream=vacant->primary ? vacant->primary : vacant;
        Log("MESHCOLOR12 singleCandidate view=%u lane=%u generation=%u trial=%u first=%u models=1 "
            "draws=%u indices=%llu streamDraws=%llu streamIndices=%llu peerProof=%u peerBatches=%llu "
            "peerNative=%llu peerIndices=%llu",
            scene.views,lane,generation,trial,firstView,selected.count,selected.indices,total,workload,
            peerProof,peer->batches,peer->native,peer->nativeIndices);
    }
    void Open(const void* level,ID3D11DeviceContext* dc,const void* model) noexcept {
        if(active)Release("nested");
        open=!spent && !stopped && !retiring && model && selected.Starts(level,0,model) && scene.Fresh();
        if(open){held=0;actor=model;owner=level;context=dc;}
    }
    bool Take(ID3D11DeviceContext* dc,UINT count,unsigned origin,bool& proofTaken) noexcept {
        if(!open)return false;
        if(!scene.Fresh() || context!=dc || !selected.Matches(held,owner,held,count,actor)) {
            Release("shape");return false;
        }
        if(!active) {
            checking=!renderer.ColourQualified();
            if(checking && proofTaken){open=false;spent=true;return false;}
            if(!checking && (!proofView || scene.views<=proofView)){Stop("stale");return false;}
            if(checking && !ColourHardware(dc)){Stop("device");return false;}
            if(checking)proofTaken=true;
            stats={};
            if(!renderer.BeginColour(dc,checking,stats,0)) {
                open=false;spent=true;
                if(stats.error!=DXGI_ERROR_WAS_STILL_DRAWING)Stop("begin");
                return false;
            }
            active=true;
        }
        Stats problem{};
        if(!renderer.Capture(count,problem,origin)) {
            Release(problem.rebind ? "binding" : "capture");
            if(!problem.rebind && !stopped)Stop("capture");
            return false;
        }
        ++held;
        return true;
    }
    void Close(bool ordered) noexcept {
        if(!open)return;
        if(!ordered || !active || !scene.Fresh() || held!=selected.count) {
            Release("incomplete");return;
        }
        renderer.End(stats);
        if(stats.interrupted){Release("session");return;}
        active=open=false;spent=true;
        if(stats.failure || !stats.executed || !stats.copiedDepth || stats.replayed ||
           stats.draws!=selected.count || stats.indices!=selected.indices || !stats.textures ||
           !stats.width || !stats.height || stats.slice) {Stop("publication");return;}
        const auto pixels=UINT64(stats.width)*stats.height;
        if(checking) {
            if(!stats.painting || !stats.compared || stats.error!=S_OK || stats.colourMask ||
               stats.colourDifferent || stats.different || stats.changed11!=stats.changed12 ||
               stats.colourBytes!=pixels*36 || stats.colourChanges>pixels || stats.checkpoint || stats.split) {
                Stop("comparison");return;
            }
            if(!stats.qualified && (stats.colourChanges || stats.changed11 || renderer.ColourQualified())) {
                Stop("qualification");return;
            }
            if(stats.qualified && (!stats.Exact() || !renderer.ColourQualified())){Stop("missing-seal");return;}
            width=stats.width;height=stats.height;
            Log("MESHCOLOR12 singleProof view=%u lane=%u generation=%u trial=%u models=1 draws=%u indices=%u "
                "textures=%u size=%ux%u bytes=%llu coverage=%llu mask=%02X different=%llu depth=%u/%u "
                "delta=%u qualified=%d status=%s hr=%08lX batches=%llu native=%llu nativeIndices=%llu budget=%llu",
                scene.views,lane,generation,trial,stats.draws,stats.indices,stats.textures,width,height,pixels*40,
                stats.colourChanges,stats.colourMask,stats.colourDifferent,stats.changed11,stats.changed12,
                stats.different,stats.qualified,stats.qualified ? "identical" : "invisible",stats.error,batches,
                native,indices,crew::mesh12::ColourProofBytes(width,height,false));
            if(!stats.qualified){wait=opaque::Plan::exclusionViews;Release("invisible");return;}
            proofView=scene.views;
        } else {
            if(width!=stats.width || height!=stats.height || stats.compared || stats.colourBytes) {
                Stop("surface");return;
            }
            ++batches;native+=stats.draws;indices+=stats.indices;
            if(publishedTrial!=trial || batches%300==0) {
                publishedTrial=trial;
                Log("MESHCOLOR12 singleSubmitted view=%u lane=%u generation=%u trial=%u proofView=%u models=1 "
                    "draws=%u indices=%u textures=%u shared=7F directDepth=0 depthCopies=2 depthBytes=%llu "
                    "readback=0 batches=%llu native=%llu nativeIndices=%llu observedDraws=%llu observedIndices=%llu",
                    scene.views,lane,generation,trial,proofView,stats.draws,stats.indices,stats.textures,
                    pixels*8,batches,native,indices,stream->draws,stream->indices);
            }
        }
    }
    void Report() const noexcept {
        if(!proofView || publishedTrial!=trial || stopped)return;
        Log("MESHCOLOR12 singleCoverage view=%u lane=%u generation=%u trial=%u proofView=%u "
            "batches=%llu native=%llu nativeIndices=%llu replayed=%llu observedDraws=%llu observedIndices=%llu",
            scene.views,lane,generation,trial,proofView,batches,native,indices,replayed,stream->draws,stream->indices);
    }
    UINT publishedTrial=0;
};
