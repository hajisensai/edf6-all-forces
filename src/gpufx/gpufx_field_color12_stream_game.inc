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
    unsigned view=0,expected=0,attempts=0;
    UINT64 announced=0,observed=0,proved=0,held=0,unclaimed=0;
    bool tested=false,halted=false;
    // Scheduling evidence only. A pointer is never dereferenced or
    // sufficient for admission. A hidden leaf can be retried when the
    // camera moves, without blocking a different leaf's qualification.
    struct Miss {const Byte* leaf=nullptr;UINT retry=0;};
    Miss ignored[64]{};
    bool Delayed(const Byte* leaf) const noexcept {
        for(const auto& miss:ignored)if(miss.leaf==leaf && view<miss.retry)return true;
        return false;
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
    void Close(bool abort) noexcept {
        if(!object)return;
        if(mode==Mode::live) {
            if(abort || !queue.Close())Flush(true);
        } else if(mode==Mode::trial) {
            checker.Finish(abort);
            const auto& r=checker.Report();const auto& s=r.gpu;
            ++attempts;
            const bool kept=!abort && r.approved && queue.Keep(checker,attempts,view);
            if(kept){++activity.proved;++proved;}
            else ignored[attempts%64]={object,view+120};
            if(checker.Stopped() || s.Invalid() || queue.Totals().stopped)halted=true;
            Log("FIELDCOLOR12 batchProof attempt=%u adapter=%04X/%04X extent=%ux%u draws=%u/%u indices=%u shaderMask=%u "
                "coverage=%llu bytes=%llu samples=%llu/%llu/%llu masks=%02X/%02X/%02X inputDiff=%X "
                "different=%llu/%llu/%llu ready=%02X input=%02X output=%02X approved=%d result=%s hr=%08lX "
                "ticket=%u view=%u",attempts,r.adapter,r.device,r.width,r.height,r.recorded,r.expected,
                s.indices,r.programs,s.coverage,s.compared,s.liveSamples,s.privateSamples,s.samples,
                s.differentMask,s.privateMask,s.replayMask,s.inputs,s.differentBytes,s.privateBytes,s.replayBytes,
                s.availableTargets,s.sharedTextures,s.sharedTargets,kept,
                r.reason ? r.reason : kept ? "complete" : "rejected",s.status,kept ? attempts : 0u,view);
            checker.Retire();
        }
        // A draw outside the recognized list is still independently
        // bounded by its return. It cannot carry a pending depth write
        // to an unverified call site.
        if(abort || object!=ordered)Flush(abort);
        object=nullptr;context=nullptr;ordered=nullptr;mode=Mode::skip;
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
            for(auto& miss:ignored)miss={};
        }
        if(report && (observed || attempts))Report();
        activity.Next(reset);
        if(geometry12::Current())++view;
        tested=false;
    }
    bool Reject(Input reason,bool abort) noexcept {
        activity.Note(reason);++unclaimed;
        if(abort)Close(true);
        return false;
    }
    bool Take(ID3D11DeviceContext* dc,UINT count,const Byte* leaf) noexcept {
        if(!geometry12::Current() || pendingReset.load(std::memory_order_acquire)){Cancel();return false;}
        ++observed;
        if(halted || !leaf || !dc || !view){Flush(true);return Reject(Input::blocked,true);}
        if(object && (object!=leaf || context!=dc)) {
            Close(true);return Reject(Input::invalid,false);
        }
        const bool first=!object;
        if(first) {
            object=leaf;context=dc;
            if(leaf!=ordered)Flush(false);
        } else if(mode==Mode::skip)return Reject(Input::deferred,false);
        UINT length=0;
        const UINT row=first ? 0u : mode==Mode::live ? queue.Recorded() : checker.Report().recorded;
        Input reason=Input::invalid;
        if(!Mesh(dc,leaf,count,row,length,reason,true) || (!first && length!=expected)) {
            if(first)Flush(false);
            else Close(true);
            return Reject(reason,false);
        }
        if(first) {
            expected=length;
            const bool known=queue.Known(leaf);
            if(known) {
                const auto before=queue.Totals().leaves;
                const bool started=queue.Open(dc,leaf,length,view);
                activity.submitted+=unsigned(queue.Totals().leaves-before);
                if(!started)return Reject(Input::deferred,false);
                mode=Mode::live;
            } else {
                Flush(false);
                if(tested || Delayed(leaf))return Reject(Input::deferred,false);
                // No proof surfaces before all inputs are present. At
                // most one full comparison for this view, on the same
                // hardware and actual in-game draw order.
                if(!checker.Open(dc,leaf,length,true)) {
                    if(checker.Stopped())halted=true;
                    return Reject(Input::blocked,false);
                }
                tested=true;mode=Mode::trial;
            }
            ++activity.opened;
        }
        activity.Note(Input::matched);
        if(mode==Mode::trial) {
            checker.Take(dc,count);
            if(!checker.Active())Close(true);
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
