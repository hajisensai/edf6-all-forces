// Published colour packets belong to one complete, visibly covered
// AnimationModel call. Adjacent packets share the D32 transfer, even if
// their order differs each frame. No packet borrows another's approval.
struct ColourStream {
    using Certificate=Renderer::Certificate;
    struct Entry {
        const void* lod=nullptr;
        Certificate ticket;
        UINT64 hint=0;
        UINT serial=0,seen=0,draws=0,indices=0,stable=0,trial=0,hold=0;
        UINT uses=0,first=0,last=0;
    };
    struct Counts {
        UINT64 draws=0,indices=0,linked=0,original=0,tested=0,replayed=0;
        UINT64 batches=0,merged=0,models=0,native=0,nativeIndices=0,saved=0,lists=0;
        UINT64 busy=0,revoked=0,expired=0,hidden=0,unsupported=0,cancelled=0;
        unsigned tried=0,accepted=0,failed=0;
    } count;
    std::unordered_map<const void*,Entry> book;
    Renderer renderer;
    const void* lod=nullptr;
    const void* actor=nullptr;
    ID3D11DeviceContext* context=nullptr;
    ID3D11DeviceContext* runContext=nullptr;
    Entry* item=nullptr;
    Entry* chosen=nullptr;
    Entry* packets[opaque::Choice::capacity]{};
    UINT number=0,held=0,ordinal=0,turn=1,previous=0;
    UINT64 expected=0,indices=0,hint=opaque::Choice::basis;
    Stats result{};
    bool live=false,trial=false,tracking=false,reject=false,spent=false,seen=false;
    bool halted=false,presented=false;

    void Emit(Entry& e) const noexcept {
        if(!e.uses)return;
        Log("MESHCOLOR12 receipts ticket=%u first=%u last=%u uses=%u draws=%llu indices=%llu",
            e.trial,e.first,e.last,e.uses,UINT64(e.uses)*e.draws,UINT64(e.uses)*e.indices);
        e.first=e.last=e.uses=0;
    }
    void Report() noexcept {
        for(auto& row:book)Emit(row.second);
        const auto& totals=count;
        Log("MESHCOLOR12 stream views=%u epoch=%u draws=%llu indices=%llu linked=%llu "
            "original=%llu tested=%llu replayed=%llu batches=%llu merged=%llu submittedModels=%llu "
            "native=%llu nativeIndices=%llu savedTransfers=%llu reusedLists=%llu busy=%llu revoked=%llu "
            "expired=%llu hidden=%llu unsupported=%llu cancelled=%llu attempts=%u approved=%u "
            "failed=%u stopped=%d",scene.views,turn,totals.draws,totals.indices,totals.linked,totals.original,totals.tested,
            totals.replayed,totals.batches,totals.merged,totals.models,totals.native,totals.nativeIndices,totals.saved,totals.lists,totals.busy,
            totals.revoked,totals.expired,totals.hidden,totals.unsupported,totals.cancelled,totals.tried,totals.accepted,totals.failed,halted);
    }
    void Stop(const char* reason) noexcept {
        if(!halted)Log("MESHCOLOR12 streamFailure view=%u held=%u records=%u submitted=%d "
                       "copied=%d reason=%s hr=%08lX",scene.views,held,number,result.executed,
                       result.copiedDepth,reason,result.error);
        halted=true;++count.failed;
    }
    void Drop(Entry& e,bool absent) noexcept {
        if(e.trial) {
            Emit(e);
            Log("MESHCOLOR12 release ticket=%u view=%u absent=%d",e.trial,scene.views,absent);
            if(absent)++count.expired;else ++count.revoked;
        }
        e=Entry{};
    }
    // End consumes the whole prefix once. If submission has already
    // written the live MRTs it must not be played back, even on an error.
    void Finish(bool cancel=false) noexcept {
        if(!live)return;
        live=false;
        renderer.End(result,cancel || !scene.Fresh());
        if(!result.executed) {
            if(!opaque::Restored(false,held,result.draws,result.replayed,
                                 result.executed,result.copiedDepth,false))Stop("prefix not recovered");
            else {
                count.replayed+=held;++count.cancelled;
                Log("MESHCOLOR12 recovered view=%u captured=%u recorded=%u replayed=%u executed=0 copiedDepth=0",
                    scene.views,held,result.draws,result.replayed ? held : 0u);
                if(result.failure && result.error!=DXGI_ERROR_WAS_STILL_DRAWING)Stop(result.failure);
            }
        } else if(!held || !number || !result.copiedDepth || result.replayed || result.failure ||
                  result.error!=S_OK || result.compared || result.colourBytes || result.slice ||
                  result.draws!=held || result.indices!=expected || !result.textures) {
            Stop("incomplete publication");
        } else {
            for(UINT i=0;i<number;++i) {
                auto& e=*packets[i];
                if(!e.uses)e.first=scene.views;
                ++e.uses;e.last=scene.views;
            }
            ++count.batches;count.merged+=number>1;count.models+=number;
            count.native+=held;count.nativeIndices+=expected;count.lists+=result.reusedCommands;
            count.saved+=number-1;
            if(number>1 && !presented) {
                presented=true;
                Log("MESHCOLOR12 adjacent view=%u first=%u second=%u models=%u draws=%u indices=%u "
                    "directDepth=0 depthCopies=2 shared=7F readback=0",
                    scene.views,packets[0]->trial,packets[1]->trial,number,held,result.indices);
            }
        }
        number=held=0;expected=0;runContext=nullptr;
    }
    void Discard() noexcept {
        if(trial) {
            renderer.End(result,true);trial=false;++count.cancelled;
            if(result.executed || result.copiedDepth || result.replayed)Stop("trial submission");
        }
        Finish(true);
        if(item)Drop(*item,false);
        item=nullptr;reject=true;
    }
    void Boundary(const char*) noexcept {
        if(item || trial)Discard();else Finish();
        actor=lod=nullptr;context=nullptr;tracking=false;
    }
    void Invalidate() noexcept {
        if(live || trial || item)Discard();
        if(count.draws) {
            for(auto& row:book)Drop(row.second,true);
            Report();
        }
        book.clear();chosen=nullptr;context=runContext=nullptr;actor=lod=nullptr;
        spent=seen=presented=tracking=reject=false;
    }
    bool Retire() noexcept {return renderer.Retire();}
    void BeginView() noexcept {
        Boundary("view");
        // A camera's colour list can be separated by several depth or
        // shadow views. They have no opaque stream and cannot consume
        // the next trial, clear its winner, or age the owner's lease.
        if(!seen)return;
        seen=false;chosen=nullptr;spent=false;
        // Age on a genuine opaque view only. A shadow viewport is not
        // evidence of an absent owner. Stale entries retain no COM here.
        const bool settled=!hdstream::Pending();
        for(auto at=book.begin();at!=book.end();) {
            auto& e=at->second;
            if(turn-e.seen>=2) {
                Drop(e,true);at=book.erase(at);continue;
            }
            if(settled && !halted && e.seen==turn && !e.trial && e.stable>=2 && e.draws &&
               e.draws<=opaque::Choice::capacity && turn>=e.hold &&
               (!chosen || e.draws>chosen->draws || (e.draws==chosen->draws && e.indices>chosen->indices)))
                chosen=&e;
            ++at;
        }
        ++turn;
        renderer.RetireColour(halted);
        if(presented && (!previous || scene.views-previous>=240)) {Report();previous=scene.views;}
        else if(!presented && !(turn%120))Report();
    }
    void Open(const void* level,ID3D11DeviceContext* dc,const void* model) noexcept {
        if(item || trial)Discard();
        if(!level || !model || !dc || (live && runContext!=dc))Finish();
        lod=level;actor=model;context=dc;ordinal=0;indices=0;
        hint=opaque::Choice::basis;tracking=true;
        reject=!level || !model || !dc || halted;
    }
    void InvalidArguments() noexcept {
        if(actor)++count.linked;
        ++count.draws;++count.original;
        if(item || trial)Discard();else Finish();
        reject=true;
    }
    bool Start(ID3D11DeviceContext* dc) noexcept {
        auto at=book.find(actor);
        if(at==book.end()) {
            if(book.size()>=opaque::Order::maxLength)return false;
            try {at=book.try_emplace(actor).first;}
            catch(...){return false;}
        }
        auto& e=at->second;
        // A second encounter of one actor in this view may be a
        // different material variant. Never reuse that entry twice in
        // the same transaction or infer two independent contributions.
        if(e.serial==scene.views)return false;
        if(e.lod && e.lod!=lod)Drop(e,false);
        e.serial=scene.views;e.lod=lod;item=&e;
        if(e.trial) {
            if(live && (held+e.draws>opaque::Choice::capacity || expected>UINT_MAX-e.indices ||
                        !renderer.AppendVerified(e.ticket)))
                Finish();
            if(halted)return false;
            if(!live) {
                result={};
                if(!renderer.BeginVerified(dc,e.ticket,result)) {
                    if(result.error==DXGI_ERROR_WAS_STILL_DRAWING)++count.busy;
                    else Drop(e,false);
                    item=nullptr;return false;
                }
                live=true;runContext=dc;
            }
            return true;
        }
        Finish();
        if(!halted && !spent && chosen==&e && e.stable>=2 && e.seen+1==turn && ColourHardware(dc)) {
            spent=true;result={};
            if(!renderer.BeginColour(dc,true,result,0)) {
                if(result.error==DXGI_ERROR_WAS_STILL_DRAWING)++count.busy;
                return true;
            }
            trial=true;
        }
        return true;
    }
    bool Take(ID3D11DeviceContext* dc,UINT n,unsigned origin) noexcept {
        ++count.draws;count.indices+=n;
        if(actor) {++count.linked;seen=true;}
        if(!tracking || reject || dc!=context || !scene.Fresh()) {
            if(item || trial)Discard();else Finish();
            ++count.original;return false;
        }
        if(!ordinal && !Start(dc)) {
            Finish();reject=true;++count.original;return false;
        }
        if(!item || halted || ordinal>=opaque::Choice::capacity || !n || indices>UINT_MAX-n) {
            Discard();++count.original;return false;
        }
        ++ordinal;indices+=n;
        if(!item->trial) {
            UINT program=0;
            if(!paint::Supported(dc,&program,&hint)) {
                ++count.unsupported;Discard();++count.original;return false;
            }
            hint=opaque::Neighbours::Mix(opaque::Neighbours::Mix(hint,n),program);
            if(!trial){++count.original;return false;}
        }
        Stats trouble{};
        if((!trial && ordinal>item->draws) || !renderer.Capture(n,trouble,origin)) {
            // A rejected row remains with its real caller. Earlier
            // suppressed rows are restored before that caller executes.
            Discard();++count.original;return false;
        }
        if(trial)++count.tested;
        else ++held;
        return true;
    }
    void Check(Entry& e) noexcept {
        trial=false;renderer.End(result);
        if(result.interrupted && !result.executed && !result.copiedDepth && !result.replayed) {
            ++count.cancelled;return;
        }
        const auto size=UINT64(result.width)*result.height;
        const bool complete=result.executed && result.copiedDepth && !result.replayed && result.painting &&
            result.compared && !result.slice && !result.failure && result.error==S_OK &&
            !result.colourMask && !result.colourDifferent && !result.different &&
            result.changed11==result.changed12 && result.changed11<=size &&
            result.draws==ordinal && result.indices==indices && result.textures && size &&
            result.colourBytes==size*36 && result.colourChanges<=size && !result.checkpoint && !result.split;
        if(!complete || result.qualified!=result.Exact()) {Stop("image mismatch");return;}
        ++count.tried;
        if(!result.qualified) {
            ++count.hidden;e.hold=turn+opaque::Plan::exclusionViews;
        } else {
            if(!renderer.SaveColour(e.ticket)){Stop("lost proof");return;}
            e.trial=++count.accepted;
        }
        Log("MESHCOLOR12 certified view=%u ticket=%u draws=%u indices=%u textures=%u size=%ux%u bytes=%llu "
            "coverage=%llu depth=%u/%u mask=%02X different=%llu delta=%u hr=%08lX",
            scene.views,e.trial,result.draws,result.indices,result.textures,result.width,result.height,
            result.colourBytes+4*size,result.colourChanges,result.changed11,result.changed12,
            result.colourMask,result.colourDifferent,result.different,result.error);
    }
    void Close(bool ordered) noexcept {
        if(item) {
            auto& e=*item;
            if(!ordered || !scene.Fresh())Discard();
            else if(e.trial) {
                if(!live || ordinal!=e.draws || indices!=e.indices || number>=opaque::Choice::capacity)Discard();
                else {e.seen=turn;packets[number++]=&e;expected+=indices;}
            } else {
                const bool same=e.draws==ordinal && e.indices==indices && e.hint==hint && e.seen+1==turn;
                if(!same)e.hold=0;
                e.stable=same ? e.stable+1 : 1;e.seen=turn;e.draws=ordinal;e.indices=UINT(indices);e.hint=hint;
                if(trial)Check(e);
            }
        }
        item=nullptr;actor=lod=nullptr;context=nullptr;tracking=false;
    }
};
