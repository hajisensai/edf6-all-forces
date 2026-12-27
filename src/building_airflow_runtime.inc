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
struct AirSlot {
    const void* owner=nullptr; // control-block identity only
    std::shared_ptr<const air::Observation> data;
};
struct AirState {
    std::uint64_t epoch=1,revision=0,stamp=0;
    Vec3 shift{};
    std::shared_ptr<const terraindig::Destruct> map;
    std::shared_ptr<const airgeo::Shapes> models;
    std::unordered_map<unsigned,AirSlot> slots;
    std::vector<unsigned> records,urgent,nearby;
    std::size_t cursor=0,nearCursor=0,probeCursor=0;
    ULONGLONG lastSend=0,lastSort=0,lastReport=0;
    std::uint64_t exhaustedRevision=0,exhaustedAt=0,nextSweep=0;
    bool dirty=false;
    unsigned pass=0;
    void Register(unsigned record) {
        if(slots.try_emplace(record).second)records.push_back(record);
    }
    void Reset() {
        const auto old=epoch;
        const auto version=revision;
        *this=AirState{};epoch=old+1;revision=version;
        if(airWorker) {
            auto job=std::make_unique<air::Job>();
            job->epoch=epoch;airWorker->Send(std::move(job));
        }
    }
    bool Inspect(unsigned record,AirSlot& slot,std::size_t& cost) {
        Strong ref;
        const bool placed=map && map->buildings.Find(record);
        if(placed ? !rayIndex.Lock(record,ref) : !StreamPropObject(record,ref.object,ref.control))return false;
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
        if(!Readable(event.preload,0x328) || event.Match(*found.model,false,&live))return false;
        ExcludeMovingBuildingParts(ref.object,live);
        live.resize(found.built);
        const auto id=placed ? std::uint64_t{record}+1 : (kStreamedBuilding|prop.id);
        auto old=slot.data;
        if(slot.owner!=ref.control || (old && (old->id!=id || old->present.size()!=found.built ||
                                                old->shapes!=prop.shapes)))old.reset();
        if(old && old->present==live && airgeo::Distance2(old->world.offset,world.offset)<.0001f &&
           airgeo::Distance2(old->world.axes.x,world.axes.x)<1.e-8f)return true;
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
        slot.owner=ref.control;slot.data=std::move(current);dirty=true;
        return true;
    }
    void Visit(unsigned record,std::size_t& cost) {
        const auto it=slots.find(record);
        if(it==slots.end())return;
        auto& slot=it->second;
        if(!Inspect(record,slot,cost) && slot.data) {
            slot=AirSlot{};dirty=true;
        }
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
        // Alternate a full-map sweep with the closest due inlet. At
        // most one physical aperture (eight short rays) per game step.
        const bool closest=(pass++&1u)!=0;
        const air::Ref* next=nullptr;
        if(closest)next=view.Closest(a,b,delta,now,probeCursor);
        else {
            if(exhaustedRevision==view.scene->revision && now>=exhaustedAt && now<nextSweep)return;
            auto due=now+5000;
            for(std::size_t i=0;i<view.probes.size();++i) {
                const auto& r=view.probes[(probeCursor+i)%view.probes.size()];
                const auto last=r.check->checked;
                if(!last || now<last || now-last>=5000) {
                    next=&r;probeCursor=(probeCursor+i+1)%view.probes.size();break;
                }
                due=(std::min)(due,last+5000);
            }
            // A local resurvey can only postpone the next deadline.
            // A new snapshot or a clock rewind always invalidates it.
            if(!next){exhaustedRevision=view.scene->revision;exhaustedAt=now;nextSweep=due;}
        }
        if(!next)return;
        const auto& hole=view.scene->openings[next->index];
        const auto status=air::InspectPassage(hole,delta,[](Vec3 p,Vec3 q,Vec3& hit) {
            float from[3]{},to[3]{},point[3]{};
            airgeo::Store(from,p);airgeo::Store(to,q);
            if(MapFixedRay(from,to,point)<0)return false;
            hit=V(point);return true;
        });
        next->check->checked=now;
        next->check->last=status;
        const bool clear=status==air::Passage::clear;
        if(clear!=next->check->clear.exchange(clear))dirty=true;
    }
    void Send(ULONGLONG now) {
        if(!dirty || (lastSend && now-lastSend<100))return;
        auto job=std::make_unique<air::Job>();
        job->stamp=stamp;job->epoch=epoch;job->revision=++revision;job->shift=shift;job->models=models;
        job->records.reserve(slots.size());
        for(const auto& slot:slots)if(slot.second.data)job->records.push_back(slot.second.data);
        airWorker->Send(std::move(job));
        dirty=false;lastSend=now;
    }
};
AirState airState;
std::mutex airStreamLock;
std::vector<unsigned> airStreaming;
std::vector<unsigned> airDamage;
void AirStreaming(unsigned record) noexcept {
    try {
        StreamPropView prop;
        if(!StreamPropViewOf(record,prop) || !prop.model)return;
        std::lock_guard<std::mutex> guard(airStreamLock);
        if(airStreaming.size()<16384)airStreaming.push_back(record);
    } catch(...) {}
}
void AirDirty(unsigned record) noexcept {
    try {
        std::lock_guard<std::mutex> guard(airStreamLock);
        if(airDamage.size()<512 && (airDamage.empty() || airDamage.back()!=record))airDamage.push_back(record);
    } catch(...) {}
}
void ClearAirBuildings() noexcept {
    try {
        airState.Reset();
        std::lock_guard<std::mutex> guard(airStreamLock);
        airStreaming.clear();airDamage.clear();
    } catch(...) {}
}
void ShiftAirBuildings(const float* off) noexcept {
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
            if(map)for(const auto& p:map->buildings.placements)state.Register(p.record);
        }
        std::vector<unsigned> streamed;
        {
            std::unique_lock<std::mutex> guard(airStreamLock,std::try_to_lock);
            if(guard.owns_lock()) {
                streamed.swap(airStreaming);
                if(state.urgent.empty())state.urgent.swap(airDamage);
            }
        }
        for(auto r:streamed)state.Register(r);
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
            Log("AIR buildings: %zu indexed, %zu blocks, %zu openings and fittings, %zu clear of %zu collision candidates",
                state.slots.size(),result->scene->blocks.size(),result->scene->openings.size(),clear,result->probes.size());
            if(result->streams)Log("AIR streamed buildings=%zu parts=%zu verified_mdb=%zu",
                                    result->streams,result->parts,result->measured);
            Log("AIR passages pending=%zu invalid=%zu jamb_missing=%zu jamb_offset=%zu blocked=%zu partial=%zu clear=%zu",
                counts[0],counts[1],counts[2],counts[3],counts[4],counts[5],counts[6]);
        }
        return result->scene;
    } catch(...) {return {};}
}
