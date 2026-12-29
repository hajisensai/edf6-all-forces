// One uninterrupted opaque run, within one LOD by default. The opt-in
// joint path may continue into the next verified AnimationModel.
// Discovery and qualification always leave the live DX11 draws in place.
enum class Mode { off,proof,native };
Mode colourMode=Mode::off;
// Both independent runs observe the same original row before either can
// own it. Read the live shader and resource identity at most once.
struct ColourSample {
    bool read=false,supported=false;
    UINT program=0;
    UINT64 signature=opaque::Choice::basis;
};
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
    // Generation is an identity, not a count of successful resumptions.
    // Save the publication counters at the proof so a replaced, never
    // published generation can be distinguished from a sparse log.
    UINT lane=0,resolved=0,superseded=0,proofView=0;
    UINT64 proofBatches=0,proofNative=0,proofIndices=0;
    UINT scanPause=0;
    bool* viewProof=nullptr;
    const ColourControl* primary=nullptr;
    UINT partialProofs=0,scans=0;
    UINT retiredMissing=0,lastCommit=0;
    bool isolatedSlot=false;
    struct Loss {
        UINT proof=0,attempts=0,discarded=0,streak=0;
    } loss;
    bool retiring=false,waitForStream=false,firstAfterProof=false;
    bool checking=false,active=false,stop=false,used=false,visible=false,found=false,linked=false;

    void Report() const noexcept {
        const auto& stream=primary ? *primary : *this;
        Log("MESHCOLOR12 coverage views=%u models=%llu draws=%llu indices=%llu proof=%u approved=%u "
            "batches=%llu native=%llu nativeIndices=%llu replayed=%llu failed=%u stop=%d reusedLists=%llu "
            "rebinds=%u renewed=%u waiting=%d pendingViews=%u merged=%llu submittedModels=%llu departed=%u "
            "linkedDraws=%llu linkedIndices=%llu discarded=%u emptyProofs=%u partialProofs=%u "
            "lane=%u superseded=%u resolved=%u streamDraws=%llu streamIndices=%llu retiredMissing=%u",
            scene.views,models,draws,indices,proofs,approved,batches,native,nativeIndices,replays,failed,stop,reused,
            rebinds,renewed,retiring || waitForStream || resolved!=rebinds,pendingViews,merged,submittedModels,departed,
            linkedDraws,linkedIndices,discarded,emptyProofs,partialProofs,lane,superseded,resolved,
            stream.draws,stream.indices,retiredMissing);
    }
    void Abort(const char* reason,HRESULT hr=E_INVALIDARG) noexcept {
        if(active){renderer.End(stats,true);active=false;}
        replays+=stats.replayed ? captured : 0u;
        ++failed;stop=true;used=true;
        Log("MESHCOLOR12 stopped view=%u captured=%u replayed=%d reason=%s hr=%08lX lane=%u",
            scene.views,captured,stats.replayed,reason,hr,lane);
        Report();
    }
    bool CloseGeneration(UINT held,UINT recorded,UINT restored,bool executed,bool copied) noexcept {
        if(certified!=rebinds || !proofView || scene.views<=proofView || executed || copied ||
           held!=recorded || held!=restored || batches<proofBatches || native<proofNative ||
           nativeIndices<proofIndices || (firstAfterProof!=(batches==proofBatches)))return false;
        if(firstAfterProof) {
            if(native!=proofNative || nativeIndices!=proofIndices)return false;
            ++superseded;resolved=certified;
            Log("MESHCOLOR12 superseded view=%u lane=%u generation=%u next=%u proofView=%u "
                "proofBatches=%llu proofNative=%llu proofIndices=%llu batches=%llu native=%llu nativeIndices=%llu "
                "captured=%u recorded=%u replayed=%u executed=%d copiedDepth=%d",
                scene.views,lane,certified,certified+1,proofView,proofBatches,proofNative,proofIndices,
                batches,native,nativeIndices,held,recorded,restored,executed,copied);
        }
        firstAfterProof=false;
        return resolved==rebinds;
    }
    void Rebind(const Stats& change,UINT draw,UINT count) noexcept {
        if(!active || !change.rebind){Abort("unexpected rebind");return;}
        if(!stats.interrupted)renderer.End(stats,true);
        active=false;
        // The original suffix starts at the first new binding. No
        // submitted write may be replayed, and every held prefix row
        // must have been restored before that first live draw.
        if(!opaque::Restored(checking,captured,stats.draws,stats.replayed,stats.executed,stats.copiedDepth,
                             stats.failure!=nullptr)){Abort("incomplete rebinding replay");return;}
        retiring=true;waitForStream=!std::strcmp(change.rebind,"texture");
        const bool churn=joinedColour && plan.selected.models>4 &&
            (!std::strcmp(change.rebind,"model order changed") || !std::strcmp(change.rebind,"opaque boundary") ||
             !std::strcmp(change.rebind,"draws"));
        used=true;found=false;plan.Clear();
        if(churn)plan.minimum=6;
        if(checking) {
            // A short proof has no native ownership to revoke. Every
            // accepted row already ran on the live DX11 surfaces.
            ++discarded;
            Log("MESHCOLOR12 discarded view=%u original=%u replayed=0 generation=%u reason=%s lane=%u",
                scene.views,captured,rebinds,change.rebind,lane);
            return;
        }
        const auto replayed=stats.replayed ? captured : 0u;
        if(!CloseGeneration(captured,stats.draws,replayed,stats.executed,stats.copiedDepth)) {
            Abort("unresolved generation");return;
        }
        if(stats.replayed)replays+=captured;
        // Only a previously published group broken by a real ordering
        // boundary can disappear. Material and image failures cannot
        // be reclassified as an empty scene.
        const bool lost=joinedColour && batches>proofBatches && !std::strcmp(change.rebind,"opaque boundary");
        loss=lost ? Loss{proofView,proofs,discarded,0} : Loss{};
        ++rebinds;
        Log("MESHCOLOR12 rebind view=%u ordinal=%u indices=%u reason=%s slot=%u old=%ux%u/%u "
            "new=%ux%u/%u captured=%u replayed=%u generation=%u lane=%u proofView=%u previous=%u "
            "recorded=%u executed=%d copiedDepth=%d batches=%llu native=%llu nativeIndices=%llu lostOrder=%d",
            scene.views,draw,count,change.rebind,
            change.changedSlot,change.oldWidth,change.oldHeight,change.oldMips,
            change.newWidth,change.newHeight,change.newMips,captured,replayed,rebinds,lane,proofView,certified,
            stats.draws,stats.executed,stats.copiedDepth,batches,native,nativeIndices,lost);
        proofView=0;
        Report();
    }
    void Boundary(const char* reason) noexcept {
        if(active) {
            Stats shape{};shape.rebind=reason;
            Rebind(shape,captured,0);
        }
        plan.Boundary();
    }
    void RetireBinding(const char* reason) noexcept {
        if(!proofView || stop)return;
        if(firstAfterProof) {
            if(!CloseGeneration(0,0,0,false,false)){Abort("unresolved retirement");return;}
            ++rebinds;
            Log("MESHCOLOR12 rebind view=%u ordinal=0 indices=0 reason=%s captured=0 replayed=0 "
                "generation=%u lane=%u proofView=%u previous=%u recorded=0 executed=0 copiedDepth=0 "
                "batches=%llu native=%llu nativeIndices=%llu",scene.views,reason,rebinds,lane,proofView,
                certified,batches,native,nativeIndices);
        } else {
            ++departed;
            Log("MESHCOLOR12 departed view=%u retired=%d total=%u lane=%u reason=%s generation=%u "
                "proofView=%u batches=%llu native=%llu nativeIndices=%llu",
                scene.views,!retiring,departed,lane,reason,certified,proofView,batches,native,nativeIndices);
        }
        proofView=0;
    }
    void Invalidate() noexcept {
        if(active)Abort("unfinished model");
        if(renderer.ColourQualified()){retiring=true;RetireBinding("device");}
        if(plan.selected.count || renderer.ColourQualified())Report();
        plan.Clear();order={};
        loss={};lastCommit=0;isolatedSlot=false;
        ordinal=captured=scanPause=0;owner=actor=nullptr;context=nullptr;linked=false;
        checking=active=used=visible=found=false;retiring=waitForStream=firstAfterProof=false;
        // A material or device failure stays latched. A previous
        // successful proof has no authority over a new mission.
        stop=failed!=0;
    }
    void BeginView(const opaque::Choice* reserved=nullptr) noexcept {
        if(active)Abort("unfinished model");
        order={};plan.requireMultiple=joinedColour;
        if(retiring) {
            if(!renderer.Retire()){++pendingViews;return;}
            retiring=false;
        }
        // Do not qualify a transient low-resolution set while the
        // original finite material queue is still replacing its views.
        // Already-approved submissions continue to validate each row.
        if(joinedColour && visible && !used && !stop && !plan.selected.count &&
           !waitForStream && hdstream::Pending()) {
            plan.ResetChoices();waitForStream=true;
        }
        if(waitForStream) {
            // No sleeps, fence waits or queue edits. Continue drawing
            // normally while known HD work is still being dispatched.
            if(hdstream::Pending()){++pendingViews;return;}
            waitForStream=false;
            Log("MESHCOLOR12 discover view=%u generation=%u pendingViews=%u lane=%u",scene.views,rebinds,pendingViews,lane);
        }
        renderer.RetireColour(stop);
        if(scene.views && scene.views%1200==0 && draws)Report();
        if(joinedColour && visible && !stop && !used && !plan.selected.count) {
            plan.Boundary();
            if(lane && scanPause)--scanPause;
            else {
                const auto& profile=plan.census;
                if(lane && !profile.multiple && resolved==rebinds && !isolatedSlot)scanPause=32;
                if(++scans<=12 || scans%300==0)
                    Log("MESHCOLOR12 scan view=%u groups=%u single=%u multiple=%u excluded=%u maxModels=%u "
                    "maxDraws=%u barriers=%u unsupported=%u unlinked=%u empty=%u duplicates=%u best=%u/%u lane=%u "
                    "pairs=%u stablePairs=%u minimum=%u",
                        scene.views,profile.groups,profile.single,profile.multiple,profile.excluded,profile.maxModels,
                        profile.maxDraws,profile.barriers,profile.unsupported,profile.unlinked,profile.empty,
                    profile.duplicates,plan.best.models,plan.best.count,lane,
                    plan.neighbours ? plan.neighbours->pairs : 0u,plan.neighbours ? plan.neighbours->stable : 0u,plan.minimum);
            }
        }
        const auto change=plan.Observe(!stop && visible,found,reserved);
        if(change==opaque::Change::selected) {
            isolatedSlot=false;
            const auto& selected=plan.selected;
            Log("MESHCOLOR12 candidate view=%u first=%u draws=%u indices=%llu firstPS=%08X models=%u lane=%u stable=%u",
                scene.views,selected.rows[0].ordinal,selected.count,selected.indices,selected.program,
                selected.models,lane,plan.selectedStreak);
        } else if(change==opaque::Change::departed && renderer.ColourQualified()) {
            retiring=!renderer.Retire();
            RetireBinding("departed");
        }
        owner=actor=nullptr;context=nullptr;found=used=visible=linked=false;
    }
    void Open(const void* level,ID3D11DeviceContext* dc,const void* model) noexcept {
        if(!model || (context && context!=dc))Boundary("opaque context changed");
        if(model && !plan.selected.count)plan.EnterActor(model);
        owner=level;actor=model ? model : level;context=dc;linked=model!=nullptr;ordinal=0;++models;
    }
    void ReviewMissing(const opaque::Visit& visit,UINT serial,const ColourControl* peer) noexcept {
        if(!loss.proof || resolved==rebinds)return;
        const auto& profile=plan.census;
        const bool assigned=profile.delegated && peer && peer->lastCommit==scene.views &&
            peer->proofView && !peer->firstAfterProof && peer->plan.selected.count==profile.delegated;
        if(!scene.Fresh() || !visible || stop || active || used || scanPause || retiring || waitForStream ||
           proofView || renderer.ColourQualified() || plan.selected.count || plan.run.count ||
           proofs!=loss.attempts || discarded!=loss.discarded || !visit.Complete() ||
           !profile.OnlySingles() || (profile.delegated && !assigned)) {
            loss.streak=0;return;
        }
        ++loss.streak;
        Log("MESHCOLOR12 absent view=%u lane=%u generation=%u proofView=%u serial=%u streak=%u "
            "lists=%u entries=%u expected=%u actors=%u consumed=%u groups=%u single=%u multiple=%u "
            "excluded=%u unsupported=%u duplicates=%u unlinked=%u delegated=%u peerView=%u peerCommit=%u peerBatches=%llu "
            "peerDraws=%llu peerIndices=%llu attempts=%u discarded=%u batches=%llu native=%llu nativeIndices=%llu",
            scene.views,lane,rebinds,loss.proof,serial,loss.streak,visit.lists,visit.entries,visit.expected,
            visit.actors,visit.consumed,profile.groups,profile.single,profile.multiple,profile.excluded,
            profile.unsupported,profile.duplicates,profile.unlinked,profile.delegated,assigned ? peer->proofView : 0u,
            assigned ? peer->lastCommit : 0u,assigned ? peer->batches : 0ull,assigned ? peer->native : 0ull,
            assigned ? peer->nativeIndices : 0ull,
            proofs,discarded,batches,native,nativeIndices);
        if(loss.streak<3)return;
        // Do not revoke the other run, transfer its proof, or claim a
        // resumption. The next group must start with fresh observations.
        resolved=rebinds;++retiredMissing;
        Log("MESHCOLOR12 retiredMissing view=%u lane=%u generation=%u proofView=%u serial=%u streak=%u "
            "retired=%u renewed=%u batches=%llu native=%llu nativeIndices=%llu",
            scene.views,lane,rebinds,loss.proof,serial,loss.streak,retiredMissing,renewed,batches,native,nativeIndices);
        loss={};plan.ResetChoices();isolatedSlot=true;Report();
    }
    bool Isolated(const opaque::Visit& visit,const ColourControl& peer) const noexcept {
        return isolatedSlot && retiredMissing && resolved==rebinds && visible && scene.Fresh() &&
               !stop && !active && !used && !scanPause && !retiring && !waitForStream && !proofView &&
               !renderer.ColourQualified() && !plan.selected.count && !plan.run.count &&
               visit.Complete() && plan.census.OnlySingles() && !peer.stop &&
               peer.lastCommit==scene.views && peer.proofView && !peer.firstAfterProof &&
               peer.plan.selected.models>=2;
    }
    void Close(bool ordered) noexcept {
        // A verified AnimationModel can have no opaque mesh at this LOD.
        // No ticket is carried beyond its callback. A masked, thermal
        // or otherwise unowned callback still ends the preceding run.
        const bool next=ordered && plan.selected.NextModel(captured) &&
                        (ordinal || plan.selected.rows[captured].actor!=actor);
        if(active && !next) {
            if(checking && !joinedColour)Abort("short model proof");
            else Boundary("draws");
        }
        if(!ordinal)++plan.census.empty;
        if(!ordered)plan.Boundary();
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
        if(!scene.Fresh()){Boundary("session");return;}
        used=true;
        renderer.End(stats);
        if(stats.interrupted){Boundary("session");return;}
        active=false;
        if(checking) {
            ++proofs;
            if(stats.qualified && joinedColour && (!stats.BothVisible() || stats.split!=plan.selected.Split() ||
               plan.selected.models<2)){Abort("missing multi-model coverage");return;}
            if(stats.qualified) {
                ++approved;certified=rebinds;firstAfterProof=true;proofView=scene.views;
                proofBatches=batches;proofNative=native;proofIndices=nativeIndices;
            }
            const bool partial=joinedColour && OneSided(stats,plan.selected,captured);
            Log("MESHCOLOR12 proof view=%u draws=%u indices=%u kinds=%02X textures=%u size=%ux%u "
                "bytes=%llu coverage=%llu different=%llu mask=%02X depth=%u/%u delta=%u "
                "first=%u/%u/%u qualified=%d status=%s hr=%08lX generation=%u models=%u "
                "checkpoint=%d split=%u prefixPixels=%u suffixPixels=%u lane=%u batches=%llu native=%llu nativeIndices=%llu",
                scene.views,stats.draws,stats.indices,stats.kinds,stats.textures,stats.width,stats.height,
                stats.colourBytes+UINT64(stats.width)*stats.height*4,stats.colourChanges,stats.colourDifferent,
                stats.colourMask,stats.changed11,stats.changed12,stats.different,stats.colourSlot,stats.colourX,
                stats.colourY,stats.qualified,stats.failure ? stats.failure : stats.Exact() ? "identical" :
                stats.colourMask || stats.different ? "different" : partial ? "one-sided" : "no coverage",
                stats.error,rebinds,plan.selected.models,stats.checkpoint,stats.split,stats.prefixPixels,stats.suffixPixels,
                lane,batches,native,nativeIndices);
            if(!stats.qualified) {
                if(!joinedColour || renderer.ColourQualified() || (!partial && !NoVisibleChange(stats,plan.selected,captured))) {
                    Abort(stats.failure ? stats.failure : "unqualified proof",stats.error);return;
                }
                if(partial)++partialProofs;
                else ++emptyProofs;
                plan.Exclude();retiring=true;found=firstAfterProof=false;
                Log("MESHCOLOR12 excluded view=%u generation=%u trials=%u hold=%u delay=%u partial=%d lane=%u",
                    scene.views,rebinds,emptyProofs+partialProofs,opaque::Plan::exclusionViews,plan.delay,partial,lane);
                Report();return;
            }
            if(colourMode==Mode::proof)stop=true;
            Report();
        } else {
            if(stats.failure || !stats.executed || !stats.copiedDepth || stats.replayed) {
                Abort(stats.failure ? stats.failure : "submission",stats.error);return;
            }
            ++batches;native+=stats.draws;nativeIndices+=stats.indices;reused+=stats.reusedCommands;lastCommit=scene.views;
            merged+=plan.selected.models>1;submittedModels+=plan.selected.models;
            const bool resumed=resolved!=rebinds;
            if(resumed) {
                if(certified!=rebinds || resolved+1!=rebinds || !firstAfterProof) {
                    Abort("submission before requalification");return;
                }
                ++renewed;resolved=rebinds;
            }
            if(firstAfterProof || resumed || batches<=3 || batches%600==0)
                Log("MESHCOLOR12 submitted view=%u draws=%u indices=%u textures=%u shared=7F directDepth=0 "
                    "packed=%u batches=%llu generation=%u models=%u lane=%u proofView=%u resumed=%d "
                    "native=%llu nativeIndices=%llu",scene.views,stats.draws,stats.indices,stats.textures,
                    stats.bytes,batches,rebinds,plan.selected.models,lane,proofView,resumed,native,nativeIndices);
            firstAfterProof=false;
            if(resumed)Report();
        }
    }
    bool Take(ID3D11DeviceContext* dc,UINT count,unsigned origin=0,ColourSample* shared=nullptr) noexcept {
        if(!scene.Fresh()){Boundary("session");return false;}
        ++draws;indices+=count;
        const auto draw=ordinal++;
        // Some later effects also request pass 1 on a temporary DSV.
        // Keep the original denominator but never select, publish to,
        // or age a verified cohort using such an unowned callback.
        if(joinedColour && !linked){++plan.census.unlinked;return false;}
        if(linked){++linkedDraws;linkedIndices+=count;}
        visible=true;
        if(stop || retiring || waitForStream || used || scanPause || !owner || (!active && !scene.Fresh()))return false;
        const auto& selected=plan.selected;
        if(!selected.count) {
            ColourSample local;
            auto& sample=shared ? *shared : local;
            if(!sample.read) {
                sample.supported=paint::Supported(dc,&sample.program,&sample.signature);
                sample.read=true;
            }
            if(!sample.supported){++plan.census.unsupported;plan.Boundary();return false;}
            plan.Add(owner,draw,count,sample.program,sample.signature,actor);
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
            if(!checking && (certified!=rebinds || !proofView || scene.views<=proofView ||
               (resolved!=rebinds && (!firstAfterProof || resolved+1!=rebinds)))) {
                Abort("stale generation");return false;
            }
            if(checking && viewProof && *viewProof){used=true;return false;}
            if(checking && viewProof)*viewProof=true;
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
        if(!renderer.Capture(count,problem,origin)) {
            if(!checking && problem.rebind){Rebind(problem,captured,count);return false;}
            UINT id=0;
            paint::Supported(dc,&id);
            Log("MESHCOLOR12 input view=%u ordinal=%u indices=%u ps=%08X format=%u viewFormat=%u "
                "size=%ux%u mips=%u lane=%u",scene.views,draw,count,id,problem.failedFormat,problem.failedView,
                problem.failedWidth,problem.failedHeight,problem.failedMips,lane);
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
#include "gpufx_mesh12_single.inc"
// At most one additional disjoint run. It has a separate seal, scratch
// ownership and fence lifetime, and cannot borrow the primary proof.
// The original callbacks still execute once, in the host's exact order.
struct ColourPass : ColourControl {
    std::unique_ptr<ColourControl> second;
    std::unique_ptr<SingleModel> single;
    UINT64 initialDraws=0,initialIndices=0;
    bool proofTaken=false,delegated=false;
    opaque::Visit visit;
    UINT serial=0;
    void EndList() noexcept {
        Boundary("opaque pass ended");
        visit.Finish(order);order={};
    }
    void BeginView() noexcept {
        if(single && scene.views && scene.views%1200==0)single->Report();
        if(visit.lists || order.started || visible) {
            ++serial;
            if(order.started)visit.known=false;
            ReviewMissing(visit,serial,second.get());
            if(second)second->ReviewMissing(visit,serial,this);
            const ColourControl* vacant=nullptr;
            const ColourControl* peer=nullptr;
            if(second) {
                if(Isolated(visit,*second)){vacant=this;peer=second.get();}
                else if(second->Isolated(visit,*this)){vacant=second.get();peer=this;}
            }
            if(!single && vacant)single.reset(new(std::nothrow) SingleModel);
            if(single)single->Prepare(vacant,peer,draws-initialDraws,indices-initialIndices);
        }
        initialDraws=draws;initialIndices=indices;
        visit={};
        proofTaken=single && !single->Retire();delegated=false;viewProof=&proofTaken;
        ColourControl::BeginView();
        if(!second && joinedColour && colourMode==Mode::native && batches && !stop) {
            second.reset(new(std::nothrow) ColourControl);
            if(second){second->lane=1;second->viewProof=&proofTaken;second->primary=this;}
        }
        if(second)second->BeginView(&plan.selected);
    }
    void Invalidate() noexcept {
        visit={};
        if(single)single->Release("reset");
        ColourControl::Invalidate();
        if(second)second->Invalidate();
    }
    bool Retire() noexcept {
        const bool ready=renderer.Retire();
        const bool secondaryReady=!second || second->renderer.Retire();
        return (!single || single->Retire()) && secondaryReady && ready;
    }
    void Open(const void* level,ID3D11DeviceContext* dc,const void* model) noexcept {
        const bool reserved=model && plan.selected.Contains(model);
        delegated=second && model && !reserved && second->plan.selected.Contains(model);
        // End a pending prefix before another slot can touch this draw.
        ColourControl::Open(level,dc,delegated ? nullptr : model);
        // Both lanes may need to rediscover after an ordering change.
        // Do not starve the second until the first wins a new proof.
        if(second)second->Open(level,dc,reserved ? nullptr : model);
        if(single)single->Open(level,dc,reserved || delegated ? nullptr : model);
    }
    bool Take(ID3D11DeviceContext* dc,UINT n,unsigned origin=0) noexcept {
        ColourSample sample;
        if(ColourControl::Take(dc,n,origin,&sample))return true;
        if(delegated){++linkedDraws;linkedIndices+=n;}
        const bool accepted=second && second->Take(dc,n,origin,&sample);
        if(accepted && delegated)++plan.census.delegated;
        return accepted || (single && single->Take(dc,n,origin,proofTaken));
    }
    void Close(bool ordered) noexcept {
        ColourControl::Close(ordered && linked);
        if(second)second->Close(ordered && second->linked);
        if(single)single->Close(ordered);
        delegated=false;
    }
    void Boundary(const char* reason) noexcept {
        if(single && single->active)single->Release("boundary");
        ColourControl::Boundary(reason);
        if(second)second->Boundary(reason);
    }
    void InvalidArguments() noexcept {
        Boundary("draw arguments changed");++ordinal;
        if(second)++second->ordinal;
    }
};
#include "gpufx_mesh12_stream.inc"
// Retain the historical diagnostic paths for the explicit proof and
// inspection fixtures. The release path owns a single streaming queue.
bool streamColour=false;
struct PaintDispatch : ColourPass {
    ColourStream stream;
    void EndList() noexcept {
        if(!streamColour)return ColourPass::EndList();
        stream.Boundary("opaque pass ended");order={};
    }
    void BeginView() noexcept {
        if(!streamColour)return ColourPass::BeginView();
        stream.BeginView();order={};
    }
    void Invalidate() noexcept {
        if(!streamColour)return ColourPass::Invalidate();
        stream.Invalidate();order={};
    }
    bool Retire() noexcept {return streamColour ? stream.Retire() : ColourPass::Retire();}
    void Open(const void* level,ID3D11DeviceContext* dc,const void* model) noexcept {
        if(streamColour)stream.Open(level,dc,model);else ColourPass::Open(level,dc,model);
    }
    bool Take(ID3D11DeviceContext* dc,UINT n,unsigned origin=0) noexcept {
        return streamColour ? stream.Take(dc,n,origin) : ColourPass::Take(dc,n,origin);
    }
    void Close(bool ordered) noexcept {
        if(streamColour)stream.Close(ordered);else ColourPass::Close(ordered);
    }
    void Boundary(const char* reason) noexcept {
        if(streamColour)stream.Boundary(reason);else ColourPass::Boundary(reason);
    }
    void InvalidArguments() noexcept {
        if(streamColour)stream.InvalidArguments();else ColourPass::InvalidArguments();
    }
};
thread_local PaintDispatch paintControl;
