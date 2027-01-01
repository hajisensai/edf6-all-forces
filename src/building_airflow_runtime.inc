// Included from building_structure_runtime.cpp in namespace crew.
// Native references and collision calls never leave the simulation step.
namespace {
namespace air=buildingair::geometry;
namespace airgeo=gpufx::worldgeo;

struct AirWorker {
    std::mutex lock;
    std::condition_variable wake;
    std::unique_ptr<air::Job> pendingJob;
    std::shared_ptr<const air::Published> published;
    std::atomic<std::uint64_t> epoch{0};
    std::atomic<bool> stop{false};
    HANDLE thread=nullptr;
    static DWORD WINAPI Run(void* context) noexcept {
        auto& worker=*static_cast<AirWorker*>(context);
        air::Compiler compiler;
        for(;;) {
            std::unique_ptr<air::Job> job;
            {
                std::unique_lock<std::mutex> guard(worker.lock);
                worker.wake.wait(guard,[&]{return worker.pendingJob || worker.stop.load();});
                if(worker.stop.load())return 0;
                job=std::move(worker.pendingJob);
            }
            try {
                const auto abort=[&]{return worker.stop.load() || worker.epoch.load()!=job->epoch;};
                const auto readyView=compiler.Build(*job,abort);
                if(!abort() && readyView)std::atomic_store(&worker.published,readyView);
            } catch(...) {compiler=air::Compiler{};}
        }
    }
    void Send(std::unique_ptr<air::Job> job) {
        epoch.store(job->epoch);
        {
            std::lock_guard<std::mutex> guard(lock);
            pendingJob=std::move(job); // only the newest state is of interest
        }
        wake.notify_one();
    }
};
AirWorker* airWorker=nullptr;
bool airStopped=false;
void StopAirBuildings() noexcept {
    airStopped=true;
    if(!airWorker)return;
    {
        std::lock_guard<std::mutex> guard(airWorker->lock);
        airWorker->stop.store(true);
    }
    airWorker->wake.notify_one();
    workerend::WaitOver(airWorker->thread);
    delete airWorker;airWorker=nullptr;
}
bool StartAirBuildings() {
    if(airStopped)return false;
    if(airWorker)return true;
    auto worker=std::make_unique<AirWorker>();
    worker->thread=CreateThread(nullptr,0,&AirWorker::Run,worker.get(),0,nullptr);
    if(!worker->thread)return false;
    SetThreadPriority(worker->thread,THREAD_PRIORITY_BELOW_NORMAL);
    airWorker=worker.release();
    return true;
}
struct AirSlot : air::ObservationSlot<std::array<const void*,5>> {
    std::shared_ptr<gpufx::rays::ObservedOwner> rayOwner;
};
struct AirState {
    std::uint64_t epoch=1,revision=0,stamp=0;
    Vec3 shift{};
    std::shared_ptr<const terraindig::Destruct> map;
    std::shared_ptr<const airgeo::Shapes> models;
    std::unordered_map<unsigned,AirSlot> slots;
    std::vector<unsigned> records,urgent,nearby,streamed;
    std::size_t cursor=0,nearCursor=0,staticCursor=0,streamCursor=0,retries=0;
    ULONGLONG lastSend=0,lastSort=0,lastReport=0;
    std::size_t attempts=0,locked=0,positioned=0,matched=0;
    const char* lastMismatch=nullptr;
    air::ProbeSweep survey;
    std::shared_ptr<const air::Job::Records> frozen;
    bool dirty=false,openingsChanged=false;
    void Register(unsigned record) {
        try {
            const auto entry=slots.try_emplace(record);
            if(!entry.second)return;
            try {records.push_back(record);}
            catch(...) {slots.erase(entry.first);throw;}
        } catch(...) {++retries;throw;}
    }
    void Reset() {
        gpufx::rays::ObservationStamp::Reset();
        const auto old=epoch;
        const auto version=revision;
        *this=AirState{};epoch=old+1;revision=version;
        if(airWorker) {
            auto job=std::make_unique<air::Job>();
            job->epoch=epoch;airWorker->Send(std::move(job));
        }
    }
    void Forget(unsigned record) noexcept {
        // Streamed records can be reused even at the same addresses.
        // The native unregistration is the end of this generation.
        auto it=slots.find(record);
        if(it!=slots.end()) {
            if(it->second.rayOwner)gpufx::rays::ObservationStamp::Revoke(record);
            it->second.rayOwner.reset();
            if(it->second.Forget())dirty=true;
        }
    }
    bool Inspect(unsigned record,AirSlot& slot,std::size_t& cost) {
        ++attempts;
        Strong ref;
        const bool placed=map && map->buildings.Find(record);
        if(placed ? !rayIndex.Lock(record,ref) : !StreamPropObject(record,ref.object,ref.control))return false;
        ++locked;
        unsigned actual=0;
        if(!Record(ref.object,actual) || actual!=record || !Readable(ref.object,0x1f8) ||
           At<Byte>(ref.object,0x188))return false;
        StreamPropView prop;
        if(!placed && !StreamPropViewOf(record,prop))return false;
        const auto found=placed ? ModelOf(map,record) : Found{prop.model,prop.built};
        if(!found.model || !found.built || found.built>4096)return false;
        Vec3 at{};float yaw=0;
        if(!Placement(ref.object,at,yaw))return false;
        auto world=airgeo::Placement{at-shift,buildingmotion::Orientation({0,yaw,0})};
        Event event{};event.object=ref.object;event.preload=At<Byte*>(ref.object,0x190);event.built=found.built;
        cost+=found.built;
        std::vector<unsigned char> live;
        ++positioned;
        if(!Readable(event.preload,0x328))return false;
        if(const char* problem=event.Match(*found.model,false,&live)) {
            lastMismatch=problem;
            return false;
        }
        ++matched;
        live.resize(found.built);
        const auto id=placed ? std::uint64_t{record}+1 : (kStreamedBuilding|prop.id);
        const AirSlot::Binding binding{ref.control,ref.object,event.preload,At<const Byte*>(ref.object,0x1c0),found.model};
        const auto old=slot.Matches(binding,id,found.built,prop.shapes) ? slot.data : nullptr;
        if(old && air::SamePose(old->world,world,at,shift)) {
            if(old->present==live)return true;
            world=old->world;
        }
        auto current=std::make_shared<air::Observation>();
        current->present=std::move(live);current->world=world;current->id=id;
        current->streamed=!placed;current->shapes=std::move(prop.shapes);
        if(old)current->parts=old->parts;
        else {
            auto descriptors=std::make_shared<std::vector<air::Part>>(found.built);
            for(std::size_t i=0;i<found.built;++i) {
                auto& d=(*descriptors)[i];d.bounds=found.model->parts[i];
                wchar_t key[128]{};
                if(RayDescriptor(event.native[i],d.frame,key))d.name=key;
            }
            current->parts=std::move(descriptors);
        }
        slot.binding=binding;slot.data=std::move(current);dirty=true;
        return true;
    }
    void Visit(unsigned record,std::size_t& cost) {
        const auto it=slots.find(record);
        if(it==slots.end())return;
        auto& slot=it->second;
        auto sourceStamp=gpufx::rays::ObservationStamp::Read(record);
        const auto prior=slot.data;
        bool ok=false;
        try {ok=Inspect(record,slot,cost);}
        catch(...) {
            gpufx::rays::ObservationStamp::Revoke(record);
            slot.rayOwner.reset();throw;
        }
        if(!ok) {
            if(slot.rayOwner)gpufx::rays::ObservationStamp::Revoke(record);
            if(slot.data){slot=AirSlot{};dirty=true;}
            return;
        }
        // Only the simulation thread owns these slots. Any concurrent
        // removal or damage invalidates this observation independently
        // of the air solver's pending record queue.
        if(prior && prior!=slot.data) {
            slot.rayOwner.reset();
            if(!sourceStamp.Replace())return;
        }
        if(!Cfg().gpuFx || !Cfg().gpuFxRayTracing) {
            if(slot.rayOwner)gpufx::rays::ObservationStamp::Revoke(record);
            slot.rayOwner.reset();return;
        }
        if(!slot.data || slot.data->streamed || !sourceStamp.Current())return;
        try {
            const auto clockMs=GetTickCount64();
            if(!slot.rayOwner || !slot.rayOwner->Current(clockMs))
                slot.rayOwner=std::make_shared<gpufx::rays::ObservedOwner>(sourceStamp);
            slot.rayOwner->Confirm(clockMs,true);
        } catch(...) {slot.rayOwner.reset();}
    }
    void Prioritize(const float* a,const float* b,ULONGLONG now) {
        if(lastSort && now-lastSort<450)return;
        nearby.clear();nearCursor=0;lastSort=now;
        for(const auto* eye:{a,b})if(eye && Finite(V3(eye))) {
            airgeo::Candidates targets;
            const auto local=V3(eye)-shift;
            if(map)for(const auto& p:map->buildings.placements)
                targets.Offer(p.record,airgeo::Distance2(local,V(p.pos)));
            targets.Order();
            for(unsigned k=0;k<targets.count && k<8;++k)nearby.push_back(targets.rows[k].record);
        }
    }
    static Vec3 V3(const float* v) noexcept {return airgeo::Point(v);}
    void Check(const air::Published& view,const float* a,const float* b,ULONGLONG now) {
        if(view.probes.empty() || !MapRayReady())return;
        const auto delta=shift-V(view.scene->origin);
        survey.Step(view,a,b,delta,now,[&](const air::Ref& next) {
            const auto& hole=view.scene->openings[next.index];
            const auto status=air::InspectPassage(hole,delta,[](Vec3 p,Vec3 q,Vec3& hit) {
                float from[3]{},to[3]{},point[3]{};
                airgeo::Store(from,p);airgeo::Store(to,q);
                if(MapFixedRay(from,to,point)<0)return false;
                hit=V(point);return true;
            });
            next.check->checked=now;
            next.check->last=status;
            const bool clear=status==air::Passage::clear;
            if(clear!=next.check->clear.exchange(clear))openingsChanged=true;
        },[] {return std::chrono::steady_clock::now();});
    }
    void Send(ULONGLONG now) {
        if((!dirty && !openingsChanged) || (lastSend && now-lastSend<100))return;
        auto job=std::make_unique<air::Job>();
        job->stamp=stamp;job->epoch=epoch;job->revision=++revision;job->shift=shift;job->models=models;
        if(dirty || !frozen) {
            auto batch=std::make_shared<air::Job::Records>();
            batch->reserve(slots.size());
            for(const auto& slot:slots)if(slot.second.data)batch->push_back(slot.second.data);
            frozen=std::move(batch);
        }
        job->records=frozen;
        airWorker->Send(std::move(job));
        dirty=openingsChanged=false;lastSend=now;
    }
};
AirState airState;
std::mutex airStreamLock;
air::PendingRecords airStreaming,airDamage;
void AirStreaming(unsigned record) noexcept {
    try {
        StreamPropView prop;
        if(!StreamPropViewOf(record,prop) || !prop.model)return;
        std::lock_guard<std::mutex> guard(airStreamLock);
        airStreaming.Push(record);
    } catch(...) {}
}
void AirDirty(unsigned record) noexcept {
    // Can be called off the game thread. Never read a slot here.
    gpufx::rays::ObservationStamp::Revoke(record);
    try {
        std::lock_guard<std::mutex> guard(airStreamLock);
        airDamage.Push(record);
    } catch(...) {}
}
void ClearAirBuildings() noexcept {
    try {
        airState.Reset();
        std::lock_guard<std::mutex> guard(airStreamLock);
        airStreaming.Reset();airDamage.Reset();
    } catch(...) {}
}
void ShiftAirBuildings(const float* off) noexcept {
    gpufx::rays::ObservationStamp::Reset();
    airState.shift=airState.shift+airgeo::Point(off);airState.dirty=true;
}
OriginShiftHook airHook(&ShiftAirBuildings);
}  // namespace

std::shared_ptr<const buildingair::Scene> buildingair::Update(const float* eye0,const float* eye1) noexcept {
    try {
        if(!ready.load() || !currentMap || !Cfg().enabled || airStopped)return {};
        const auto map=currentMap();
        auto& state=airState;
        if(state.map!=map) {
            const auto shift=state.shift;
            state.Reset();state.map=map;state.shift=shift;
        }
        // The cursor advances only after registration succeeds. A
        // transient allocation failure cannot strand a partially drained
        // map or leave an ID indexed but missing from the survey order.
        if(map)while(state.staticCursor<map->buildings.placements.size()) {
            state.Register(map->buildings.placements[state.staticCursor].record);
            ++state.staticCursor;
        }
        {
            std::unique_lock<std::mutex> guard(airStreamLock,std::try_to_lock);
            if(guard.owns_lock()) {
                airStreaming.Take(state.streamed);
                airDamage.Take(state.urgent);
            }
        }
        while(state.streamCursor<state.streamed.size()) {
            state.Register(state.streamed[state.streamCursor]);++state.streamCursor;
        }
        state.streamed.clear();state.streamCursor=0;
        if(state.records.empty() || !MapRayReady() || !StartAirBuildings())return {};
        state.stamp=map ? map->hash : ~state.epoch;
        const auto now=GameMs();
        rayIndex.Tick();
        if(!state.models && map && !rayIndex.slots.empty()) {
            state.models=gpufx::worldgeo::BuildingMeshes(map->hash);
            if(state.models)state.dirty=true;
        }
        state.Prioritize(eye0,eye1,now);
        std::size_t cost=0;
        if(!state.urgent.empty()) {
            state.Visit(state.urgent.back(),cost);state.urgent.pop_back();
        }
        if(!state.nearby.empty() && cost<120)
            state.Visit(state.nearby[state.nearCursor++%state.nearby.size()],cost);
        for(unsigned i=0;i<8 && i<state.records.size() && cost<200;++i) {
            state.Visit(state.records[state.cursor],cost);
            state.cursor=(state.cursor+1)%state.records.size();
        }
        const auto result=std::atomic_load(&airWorker->published);
        const bool known=result && result->epoch==state.epoch && result->scene && result->scene->stamp==state.stamp;
        if(known)state.Check(*result,eye0,eye1,now);
        state.Send(now);
        if(!known)return {};
        if(Cfg().debug && (!state.lastReport || now-state.lastReport>=5000)) {
            state.lastReport=now;
            std::size_t clear=0;
            std::size_t counts[static_cast<unsigned>(air::Passage::count)]{};
            for(const auto& r:result->probes) {
                ++counts[static_cast<unsigned>(r.check->last)];
                if(result->scene->openings[r.index].open)++clear;
            }
            Log("AIR survey slots=%zu visited=%zu locked=%zu positioned=%zu matched=%zu last_mismatch=%s",
                rayIndex.slots.size(),state.attempts,state.locked,state.positioned,state.matched,
                state.lastMismatch ? state.lastMismatch : "none");
            Log("AIR buildings: %zu indexed, %zu blocks, %zu openings and fittings, %zu clear of %zu collision candidates",
                state.slots.size(),result->scene->blocks.size(),result->scene->openings.size(),clear,result->probes.size());
            air::PendingRecords::Counts streams{},damage{};
            {
                std::unique_lock<std::mutex> guard(airStreamLock,std::try_to_lock);
                if(guard.owns_lock()){streams=airStreaming.counts;damage=airDamage.counts;}
            }
            if(streams.peak || damage.peak || streams.lost || damage.lost || state.retries)
                Log("AIR records stream_peak=%zu damage_peak=%zu combined=%zu fallback=%zu lost=%zu retries=%zu",
                    streams.peak,damage.peak,streams.combined+damage.combined,streams.fallback+damage.fallback,
                    streams.lost+damage.lost,state.retries);
            if(result->streams)Log("AIR streamed buildings=%zu parts=%zu verified_mdb=%zu",
                                    result->streams,result->parts,result->measured);
            Log("AIR passages pending=%zu invalid=%zu jamb_missing=%zu jamb_offset=%zu blocked=%zu partial=%zu clear=%zu",
                counts[0],counts[1],counts[2],counts[3],counts[4],counts[5],counts[6]);
            auto& sweep=state.survey.counts;
            if(sweep.regular || sweep.warm)Log("AIR sweep regular=%zu extra=%zu initial=%zu warm=%zu "
                "budget_us=%llu mean_us=%.3f peak_us=%.3f",sweep.regular,sweep.extra,sweep.initial,sweep.warm,
                static_cast<unsigned long long>(air::ProbeSweep::budgetUs),sweep.warm ? sweep.elapsedUs/sweep.warm : 0.,sweep.peakUs);
            sweep={};
        }
        return result->scene;
    } catch(...) {return {};}
}
