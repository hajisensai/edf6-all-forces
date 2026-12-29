// Active only under the explicit native mesh/field settings. The
// original Restore remains the authoritative end of one donor's loop.
// Adjacent donors can be held only in the verified opaque commander.
bool streaming=false;
struct StreamRunner {
    enum class Mode {skip,trial,live};
    Batch checker;
    LeafStream queue;
    const void* commander=nullptr;
    const Byte* ordered=nullptr;
    const Byte* object=nullptr;
    ID3D11DeviceContext* context=nullptr;
    Mode mode=Mode::skip;
    UINT view=0,expected=0,attempts=0,row=0,section=0;
    UINT64 announced=0,observed=0,proved=0,held=0,unclaimed=0;
    bool tested=false,halted=false,blocked=false,split=false;
    // This visibility result is only a scheduling hint. A partially
    // visible donor authorizes *nothing*. Later visible members have
    // independent triple proofs, bound to owner, length and ordinal.
    struct Hint {
        const Byte* leaf=nullptr;
        UINT length=0,retry[kMaxMeshes]{};
        bool separate=false;
    };
    Hint hints[64]{};
    unsigned nextHint=0;
    Hint* HintFor(const Byte* leaf,UINT length) noexcept {
        for(auto& entry:hints)if(entry.leaf==leaf && entry.length==length)return &entry;
        return nullptr;
    }
    void Delay(const BatchStats& proof) noexcept {
        auto* hint=HintFor(object,expected);
        if(!hint) {
            hint=&hints[nextHint++%64];
            *hint=Hint{};hint->leaf=object;hint->length=expected;
        }
        if(section && row && row<=kMaxMeshes) {
            hint->separate=true;hint->retry[row-1]=view+120;
        } else if(proof.screened && expected>1 && expected<=kMaxMeshes &&
                  proof.visibleMask && !proof.gpu.Invalid()) {
            hint->separate=true;
            for(UINT i=0;i<expected;++i)
                hint->retry[i]=(proof.visibleMask&(1u<<i)) ? 0u : view+120;
        } else {
            hint->separate=false;hint->retry[0]=view+120;
        }
    }
    void Report() noexcept {
        const auto& t=queue.Totals();
        Log("FIELDCOLOR12 leafTotals view=%u observed=%llu held=%llu unclaimed=%llu attempts=%u approved=%llu "
            "groups=%llu leaves=%llu draws=%llu indices=%llu packed=%llu merged=%llu peak=%u "
            "reusedLists=%llu replayed=%llu misses=%llu busy=%llu retired=%llu residentProofs=%u stopped=%d",
            view,observed,held,unclaimed,attempts,proved,t.groups,t.leaves,t.draws,t.indices,t.packed,t.merged,
            t.peak,t.reused,t.replayed,t.misses,t.busy,t.expired,t.registered,halted || t.stopped);
        announced=t.groups;
    }
    void Flush(bool abort) noexcept {
        const auto before=queue.Totals().leaves;
        queue.Flush(abort);
        activity.submitted+=unsigned(queue.Totals().leaves-before);
        if(queue.Totals().stopped)halted=true;
    }
    void Piece(bool abort) noexcept {
        if(mode==Mode::live) {
            if(abort || !queue.Close())Flush(true);
        } else if(mode==Mode::trial) {
            checker.Finish(abort);
            const auto& r=checker.Report();const auto& s=r.gpu;
            ++attempts;
            const bool kept=!abort && r.approved && queue.Keep(checker,attempts,view,section);
            if(kept){++activity.proved;++proved;}
            else Delay(r);
            if(checker.Stopped() || s.Invalid() || queue.Totals().stopped)halted=true;
            Log("FIELDCOLOR12 batchProof attempt=%u adapter=%04X/%04X extent=%ux%u draws=%u/%u indices=%u shaderMask=%u "
                "coverage=%llu bytes=%llu samples=%llu/%llu/%llu masks=%02X/%02X/%02X inputDiff=%X "
                "different=%llu/%llu/%llu ready=%02X input=%02X output=%02X approved=%d result=%s hr=%08lX "
                "ticket=%u view=%u screened=%d visible=%02X section=%u length=%u",
                attempts,r.adapter,r.device,r.width,r.height,r.recorded,r.expected,
                s.indices,r.programs,s.coverage,s.compared,s.liveSamples,s.privateSamples,s.samples,
                s.differentMask,s.privateMask,s.replayMask,s.inputs,s.differentBytes,s.privateBytes,s.replayBytes,
                s.availableTargets,s.sharedTextures,s.sharedTargets,kept,
                r.reason ? r.reason : kept ? "complete" : "rejected",s.status,kept ? attempts : 0u,
                view,r.screened,r.visibleMask,section,expected);
            checker.Retire();
        }
        mode=Mode::skip;
    }
    void Close(bool abort) noexcept {
        if(!object)return;
        abort=abort || (!blocked && row!=expected);
        Piece(abort);
        // A draw outside the recognized list is still independently
        // bounded by its return. It cannot carry a pending depth write
        // to an unverified call site.
        if(abort || object!=ordered)Flush(abort);
        object=nullptr;context=nullptr;ordered=nullptr;
        blocked=split=false;row=section=expected=0;
    }
    void Before(const void* list,const Byte* owner,bool linked) noexcept {
        if(object)Close(true);
        if(!linked || !owner || !list || list!=commander || !geometry12::Current())
            Flush(!geometry12::Current());
        commander=list;
        ordered=linked && commander ? owner : nullptr;
    }
    void Cancel() noexcept {
        if(mode==Mode::trial)checker.CancelSession();
        object=ordered=nullptr;commander=nullptr;context=nullptr;mode=Mode::skip;
        blocked=split=false;row=section=expected=0;
        Flush(true);
        pendingReset.store(true,std::memory_order_release);
    }
    void BeginView() noexcept {
        if(object)Close(true);
        Flush(true);ordered=nullptr;commander=nullptr;
        const bool reset=pendingReset.exchange(false,std::memory_order_acq_rel);
        const bool report=reset || (view && (!(view%120) || (!announced && queue.Totals().groups)));
        queue.BeginView(view,report);
        if(reset) {
            const bool idle=queue.Retire();
            if(!checker.Retire() || !idle)pendingReset.store(true,std::memory_order_release);
            for(auto& hint:hints)hint=Hint{};
        }
        if(report && (observed || attempts))Report();
        activity.Next(reset);
        if(geometry12::Current())++view;
        tested=false;
    }
    bool Reject(Input reason) noexcept {
        activity.Note(reason);++unclaimed;return false;
    }
    bool Take(ID3D11DeviceContext* dc,UINT count,const Byte* leaf) noexcept {
        if(!geometry12::Current() || pendingReset.load(std::memory_order_acquire)){Cancel();return false;}
        ++observed;
        if(halted || !leaf || !dc || !view){Close(true);Flush(true);return Reject(Input::blocked);}
        if(object && (object!=leaf || context!=dc)) {
            Close(true);return Reject(Input::invalid);
        }
        const bool first=!object;
        if(first) {
            object=leaf;context=dc;row=0;expected=0;section=0;
            if(leaf!=ordered)Flush(false);
        } else if(blocked || (!split && mode==Mode::skip))return Reject(Input::deferred);
        else if(split)Piece(false);
        UINT length=0;
        Input reason=Input::invalid;
        if(!Mesh(dc,leaf,count,row,length,reason,true) || (!first && length!=expected) || halted) {
            Piece(true);Flush(!first);blocked=true;return Reject(reason);
        }
        if(first) {
            expected=length;
            const auto* hint=HintFor(leaf,length);
            split=hint && hint->separate && !queue.Known(leaf);
        }
        section=split ? MeshSection(expected,row) : 0u;
        ++row;
        if(first || split) {
            const auto piece=split ? 1u : length;
            if(queue.Known(leaf,section)) {
                const auto before=queue.Totals().leaves;
                const bool started=queue.Open(dc,leaf,piece,view,section);
                activity.submitted+=unsigned(queue.Totals().leaves-before);
                if(!started)return Reject(Input::deferred);
                mode=Mode::live;
            } else {
                Flush(false);
                const auto* hint=HintFor(leaf,length);
                if(tested || (hint && view<hint->retry[split ? row-1 : 0]))return Reject(Input::deferred);
                if(!checker.Open(dc,leaf,piece,true)) {
                    if(checker.Stopped())halted=true;
                    return Reject(Input::blocked);
                }
                tested=true;mode=Mode::trial;
            }
            ++activity.opened;
        }
        activity.Note(Input::matched);
        if(mode==Mode::trial) {
            checker.Take(dc,count);
            if(!checker.Active())Piece(true);
            ++unclaimed;
            return false;
        }
        if(!queue.Take(dc,count)) {
            mode=Mode::skip;++unclaimed;return false;
        }
        ++held;
        return true;
    }
};
thread_local StreamRunner stream;
