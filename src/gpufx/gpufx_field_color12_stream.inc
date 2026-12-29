// The private comparison belongs to an individual donor. Published
// leaves share one engine, the same ordered atlas and one returned D32.
// Never infer a visible mesh from the visibility of a neighbouring leaf.
struct LeafStream::State {
    using Engine=Renderer::State;
    struct Leaf {
        std::unique_ptr<Saved[]> rows;
        UINT64 ticket=0;
        UINT count=0,indices=0,height=0,offset=0,seen=0,uses=0,first=0;
        void Relocate(UINT base) noexcept {
            // Every saved draw already has its in-leaf alignment. Moving
            // the whole leaf by an 80- and 256-byte multiple preserves it.
            if(base==offset)return;
            for(UINT i=0;i<count;++i)
                for(UINT j=0;j<10;++j) {
                    auto& input=BufferAt(rows[i].draw,j);
                    input.begin=input.begin-offset+base;
                }
            offset=base;
        }
        void Report() noexcept {
            if(!uses)return;
            Log("FIELDCOLOR12 leafUses ticket=%llu first=%u last=%u uses=%u draws=%llu indices=%llu",
                ticket,first,seen,uses,UINT64(uses)*count,UINT64(uses)*indices);
            uses=first=0;
        }
    };
    struct Key {
        const void* owner=nullptr;
        UINT section=0;
        bool operator==(const Key& b) const noexcept {return owner==b.owner && section==b.section;}
    };
    struct KeyHash {
        std::size_t operator()(const Key& k) const noexcept {
            return std::hash<const void*>{}(k.owner) ^ std::size_t(k.section)*0x9e3779b9u;
        }
    };
    std::unordered_map<Key,Leaf,KeyHash> records;
    retire12::ThreadOwner<Engine,6> engine{"terrain-batch-engine"};
    ID3D11DeviceContext* dc=nullptr;
    Bindings baseline{};
    ComPtr<ID3D12PipelineState> programs[2];
    Work work{};
    Leaf* owners[Work::capacity]{};
    Saved* held[Work::capacity]{};
    Key pending{};
    Leaf* current=nullptr;
    UINT index=0,view=0,leaves=0,resident=0;
    bool started=false,retiring=false;
    UINT64 ticket=0,epoch=0;

    bool TryRetire(ID3D11DeviceContext* context) noexcept {
        return !current && !work.count && dc==context && engine.Retire(context);
    }
    bool Initialize(const Bindings& first) noexcept {
        auto* e=engine.Acquire(dc);
        if(!e)return false;
        e->owner=dc;e->key=first.key;e->verification=false;
        e->vsKey=first.vs;e->psKey=first.ps;
        if(!e->Init(first) || (e->availableTargets&127u)!=127u || e->sharedTextures!=3 ||
           e->sharedTargets!=127 || !e->z.host || !e->depth || e->z.gpu ||
           e->z.host.Get()==first.depth.Get())return false;
        e->retirement.touched=true;baseline=first;
        // SameTargets needs no source VB, IB, table or constant buffer.
        for(UINT i=0;i<10;++i)BufferAt(baseline,i).buffer.Reset();
        programs[FieldProgram(first.key.shader)-1]=e->pso;
        return true;
    }
    void Forget(Key key,LeafTotals& total) noexcept {
        const auto it=records.find(key);
        if(it==records.end())return;
        // No reusable slot may retain a pointer key across deallocation.
        // Its actual GPU resources stay pinned by the engine and slots.
        if(engine)for(auto& slot:engine->slots)slot.pinned=nullptr;
        it->second.Report();
        resident-=it->second.height;
        Log("FIELDCOLOR12 leafRetired ticket=%llu",it->second.ticket);
        records.erase(it);++total.expired;
    }
    bool Store(Batch::Impl& trial,UINT64 id,UINT section,LeafTotals& total) {
        const auto& b=trial.result;
        const Key key{trial.owner,section};
        if(retiring || epoch!=geometry12::ticket || !id || id<=ticket || !trial.certificateOnly || trial.dc!=dc || !trial.owner ||
           !trial.approved || trial.stopped || trial.open || !b.proof || !b.complete ||
           !b.approved || b.submitted || b.held || b.gpu.Invalid() ||
           !b.gpu.coverage || !b.gpu.samples || b.recorded!=b.expected || b.recorded!=trial.validated ||
           !b.recorded || b.recorded>kMaxMeshes || !trial.work.rows || !trial.visible ||
           !ValidSection(section,b.recorded) || b.screened || b.visibleMask!=(1u<<b.recorded)-1 ||
           records.find(key)!=records.end() ||
           UINT64(resident+trial.work.rows)*kPitch>kCopyBudget)return false;
        if(!engine && !Initialize(trial.packets[0].draw)){total.stopped=true;return false;}
        for(UINT i=0;i<b.recorded;++i) {
            const auto& binding=trial.packets[i].draw;
            const auto program=FieldProgram(binding.key.shader);
            if(!program || !SameTargets(baseline,binding))return false;
            if(!programs[program-1] && !engine->BuildPSO(binding,programs[program-1])) {
                total.stopped=true;return false;
            }
        }
        Leaf leaf{};
        leaf.rows=std::make_unique<Saved[]>(b.recorded);
        leaf.count=b.recorded;leaf.indices=b.gpu.indices;leaf.height=trial.work.rows;
        leaf.ticket=id;leaf.seen=view;
        for(UINT i=0;i<leaf.count;++i)leaf.rows[i]=std::move(trial.packets[i]);
        records.emplace(key,std::move(leaf));
        resident+=trial.work.rows;ticket=id;
        trial.approved=false;
        ++total.registered;
        return true;
    }
    void Replay() noexcept {
        auto& e=*engine.Get();
        Scope restore(e.context.Get(),e.isolated.Get());
        for(UINT i=0;i<work.count;++i) {
            auto& row=*held[i];
            ID3D11RenderTargetView* rt[7]{};
            for(UINT j=0;j<7;++j)rt[j]=row.targets[j].Get();
            row.Play(dc,rt,row.dsv.Get());
            coverage::geometry::Original(coverage::geometry::field);
        }
    }
    void Clear() noexcept {
        current=nullptr;pending={};index=leaves=0;
        work.count=work.indices=work.rows=0;work.submitted=false;
    }
    bool Flush(LeafTotals& total,bool abort=false) noexcept {
        if(!work.count){Clear();return !total.stopped;}
        Stats s{};
        const bool attempt=!abort && !total.stopped && !current && leaves && geometry12::Current();
        const bool ok=attempt && engine->Execute(*work.items[0],s,false,&work);
        if(ok && !engine->fault && work.submitted && s.sharedTextures==3 && s.sharedTargets==127 &&
           !s.compared && s.depthCopies==2 && s.indices==work.indices) {
            for(UINT i=0;i<leaves;++i) {
                auto& leaf=*owners[i];
                if(!leaf.uses)leaf.first=view;
                ++leaf.uses;leaf.seen=view;
            }
            ++total.groups;total.draws+=work.count;total.indices+=work.indices;
            total.packed+=s.transferBytes;total.leaves+=leaves;total.merged+=leaves>1;
            total.peak=(std::max)(total.peak,leaves);total.reused+=s.reusedCommands;
            if(!started || (leaves>1 && total.merged==1)) {
                started=true;
                Log("FIELDCOLOR12 delivery view=%u first=%llu second=%llu leaves=%u draws=%u "
                    "indices=%u depthCopies=%u input=%02X output=%02X readback=%llu",
                    view,owners[0]->ticket,leaves>1 ? owners[1]->ticket : 0ull,
                    leaves,work.count,work.indices,s.depthCopies,s.sharedTextures,s.sharedTargets,s.compared);
            }
        } else {
            if(!work.submitted) {
                Replay();total.replayed+=work.count;
                Log("FIELDCOLOR12 leafReplay view=%u held=%u replayed=%u submitted=0",view,work.count,work.count);
            }
            if(work.submitted || engine->fault) {
                total.stopped=true;
                Log("FIELDCOLOR12 streamFailure submitted=%d fault=%s hr=%08lX",work.submitted,
                    engine->fault ? engine->fault : "publication",engine->error);
            } else if(attempt)++total.busy;
        }
        Clear();return ok && !total.stopped;
    }
    bool Open(Key owner,UINT count,UINT serial,LeafTotals& total) noexcept {
        const auto it=records.find(owner);
        if(!serial || !ValidSection(owner.section,count) || retiring || epoch!=geometry12::ticket || total.stopped ||
           !geometry12::Current() || current || it==records.end() ||
           it->second.count!=count || serial<=it->second.seen) {
            Flush(total,current!=nullptr);
            if(it!=records.end() && it->second.count!=count)Forget(owner,total);
            return false;
        }
        auto& leaf=it->second;
        // A duplicate base pointer cannot share two mutable snapshots
        // in one submission. Drain before the second callback starts.
        for(UINT i=0;i<leaves;++i)if(owners[i]==&leaf){Flush(total);return false;}
        UINT offset=(work.rows+4)/5*5;
        if(serial!=view || work.count+count>Work::capacity || work.indices>UINT_MAX-leaf.indices ||
           UINT64(offset+leaf.height)*kPitch>kCopyBudget) {
            Flush(total);offset=0;
        }
        if(total.stopped || !geometry12::Current())return false;
        view=serial;
        if(!work.count) {
            const auto done=engine->done->GetCompletedValue();
            if(done==UINT64_MAX){total.stopped=true;return false;}
            bool available=false;
            for(auto& slot:engine->slots)available|=slot.complete<=done;
            if(!available){++total.busy;return false;}
        }
        pending=owner;current=&leaf;index=0;
        leaf.Relocate(offset*kPitch);
        return true;
    }
    bool Take(UINT count,LeafTotals& total) noexcept {
        if(!current)return false;
        Bindings live{};
        if(index>=current->count || work.count>=Work::capacity || !geometry12::Current() ||
           live.Capture(dc,count) || !ApprovedLayout(live) || !current->rows[index].Same(live,dc)) {
            const auto bad=pending;
            Flush(total,true);Forget(bad,total);++total.misses;return false;
        }
        ComPtr<ID3D11UnorderedAccessView> uav;
        dc->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,7,1,&uav);
        ID3D11Buffer* streams[D3D11_SO_BUFFER_SLOT_COUNT]{};
        dc->SOGetTargets(D3D11_SO_BUFFER_SLOT_COUNT,streams);
        bool stream=false;
        for(auto* b:streams)if(b){stream=true;b->Release();}
        if(stream || uav){Flush(total,true);return false;}
        auto& saved=current->rows[index++];
        saved.Freeze(dc);
        held[work.count]=&saved;
        work.items[work.count]=&saved.draw;
        work.pipelines[work.count]=programs[FieldProgram(live.key.shader)-1].Get();
        ++work.count;work.indices+=count;
        work.rows=current->offset/kPitch+current->height;
        return true;
    }
    bool Close(LeafTotals& total) noexcept {
        if(!current)return false;
        if(!geometry12::Current() || index!=current->count || leaves>=Work::capacity) {
            Flush(total,true);return false;
        }
        owners[leaves++]=current;index=0;current=nullptr;pending={};
        return true;
    }
};
LeafStream::LeafStream() noexcept=default;
LeafStream::~LeafStream() noexcept=default;
void LeafStream::Collect(ID3D11DeviceContext* context) noexcept {decltype(state_)::Collect(context);}
bool LeafStream::Known(const void* owner,UINT section) const noexcept {
    return state_ && state_->records.find({owner,section})!=state_->records.end();
}
bool LeafStream::Keep(Batch& trial,UINT64 ticket,UINT view,UINT section) noexcept {
    if(!view || !trial.Approved() || !trial.Report().proof || !geometry12::Current() || totals_.stopped)return false;
    auto* dc=trial.state_->dc;
    if(!state_) {
        if(!state_.Acquire(dc))return false;
        state_->dc=dc;state_->epoch=geometry12::ticket;
    }
    if(dc!=state_->dc || state_->current || state_->work.count)return false;
    state_->view=view;
    try {return state_->Store(*trial.state_.Get(),ticket,section,totals_);}
    catch(...){return false;}
}
bool LeafStream::Open(ID3D11DeviceContext* dc,const void* owner,UINT count,UINT view,UINT section) noexcept {
    if(!state_)return false;
    if(!dc || dc!=state_->dc || !owner){Flush(true);return false;}
    return state_->Open({owner,section},count,view,totals_);
}
bool LeafStream::Take(ID3D11DeviceContext* dc,UINT count) noexcept {
    if(!state_)return false;
    if(dc!=state_->dc){Flush(true);return false;}
    return state_->Take(count,totals_);
}
bool LeafStream::Close() noexcept {return state_ && state_->Close(totals_);}
bool LeafStream::Flush(bool abort) noexcept {return !state_ || state_->Flush(totals_,abort);}
bool LeafStream::Active() const noexcept {return state_ && state_->current;}
UINT LeafStream::Recorded() const noexcept {return state_ ? state_->index : 0u;}
void LeafStream::BeginView(UINT view,bool report) noexcept {
    if(!state_)return;
    auto& queue=*state_.Get();
    if(queue.retiring || queue.epoch!=geometry12::ticket){Retire();return;}
    queue.Flush(totals_,true);
    queue.view=view;
    for(auto it=queue.records.begin();it!=queue.records.end();) {
        auto& leaf=it->second;
        if(report)leaf.Report();
        const auto owner=it->first;
        ++it;
        if(view>leaf.seen && view-leaf.seen>120)queue.Forget(owner,totals_);
    }
    if(queue.records.empty())Retire();
}
bool LeafStream::Retire() noexcept {
    if(!state_)return true;
    Flush(true);
    state_->retiring=true;
    while(!state_->records.empty())state_->Forget(state_->records.begin()->first,totals_);
    return state_.Retire(state_->dc);
}
