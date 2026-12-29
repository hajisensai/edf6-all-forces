// Included by streamworld_props.cpp after the native table setup.
// Always on the game thread. The read worker never publishes a table.
void ReplayEarthBlocks(EarthVisit& visit) {
    if(!table || visit.draining || !visit.replay.count)return;
    unsigned added=0;
    while(visit.replay.count) {
        const auto key=visit.replay.keys[--visit.replay.count];
        if(!table->Prepare(key))continue;
        const auto it=blocks.find(key);
        if(it==blocks.end())NewBlock(key,true);
        else {
            auto& b=*it->second;
            if(b.stage==Stage::kTearing)BringBack(b);
            if(!b.published){b.published=true;Published(b);b.readySaid=false;b.attachUs=0.;}
        }
        if(++added>=2 || TickUs()>=TickBudget()*.45)break;
    }
}
void ReportEmptySurvey() noexcept;
void EarthStep() {
    if(!originKnown || !earthVisit || pendingFresh.load(std::memory_order_acquire) || InSession())return;
    auto& visit=*earthVisit;
    ReplayEarthBlocks(visit);
    const auto now=GameMs();
    if(now<visit.nextCheck && !visit.next && !visit.draining)return;
    const auto* human=PlayerHuman();
    if(!human || !Readable(human,kPosition+12))return;
    const auto* pos=reinterpret_cast<const float*>(human+kPosition);
    const double x=origin[0]+pos[0],z=origin[2]+pos[2];
    if(!(std::abs(x)<sp::kMostCoord && std::abs(z)<sp::kMostCoord))return;
    visit.nextCheck=now+200;
    auto nearest=EarthSurvey(*visit.world,x,z);
    if(visit.failed.Same(nearest) && now<visit.retryAt)nearest={};
    const auto target=sw::site::DesiredSurvey(visit.active,nearest,x,z);
    if(!visit.next) {
        if(target.Same(visit.active))return;
        RequestEarth(visit,target,x,z);
    }
    auto& job=visit.next;
    if(!target.Same(job->requested))job->cancel.store(true,std::memory_order_release);
    if(!job->ready.load(std::memory_order_acquire))return;
    if(job->cancel.load(std::memory_order_acquire)) {
        // A second jump overtook this read. Do not publish it. If the
        // player returned, bring back the old units from their own state.
        if(visit.draining)visit.replay=visit.live;
        visit.draining=false;DropEarth(job);visit.nextCheck=0;
        return;
    }
    if(!job->index || (target && (!job->rows || !job->open))) {
        visit.failed=target;visit.retryAt=now+30000;
        if(!target)visit.nextCheck=now+5000;
        Log("SWPROP Earth prepare failed survey=%u retaining=%u",target.key,visit.active.key);
        DropEarth(job);
        return;
    }
    if(!visit.draining) {
        visit.draining=true;
        visit.replay.count=0;
        DropStart();
        for(auto& pair:blocks) {
            auto& b=*pair.second;
            b.published=false;b.heldUntil=0;
            if(b.stage!=Stage::kTearing)BeginTeardown(b);
        }
        Log("SWPROP Earth leaving=%u entering=%u blocks=%zu states=%zu",visit.active.key,target.key,blocks.size(),states.Count());
    }
    // Expire, FinalWatch and ReleaseRetired continue on their usual
    // per-frame budgets. Never block on a worker or a draw fence here.
    if(!sw::site::CanRebind(blocks.size(),jobsOn,left.Size(),retired.Size()))return;
    const double start=NowMs();
    AcquireSRWLockExclusive(&pendingLock);
    if(pendingEarth!=earthVisit || pendingTable!=table || pendingFresh.load(std::memory_order_acquire)) {
        ReleaseSRWLockExclusive(&pendingLock);
        return;
    }
    table.swap(job->rows);
    origins.swap(job->recipes);
    openGround.swap(job->open);
    pendingTable=table;
    ReleaseSRWLockExclusive(&pendingLock);
    visit.active=target;visit.draining=false;
    forecast.used=0;impactReplay=true;
    InstallTable(job->packs,job.get());
    if(table)visit.replay=visit.live;
    const auto before=job->rows ? job->rows->Props() : 0;
    const double preparedMs=job->indexMs;
    DropEarth(job);
    Log("SWPROP Earth active=%u props=%zu previous=%zu states=%zu ground_blocks=%zu worker_index_ms=%.3f activate_us=%.1f",
        target.key,table ? table->Props() : 0,before,states.Count(),visit.live.count,preparedMs,(NowMs()-start)*1000.);
    if(!target && !table && visit.world && visit.world->local)ReportEmptySurvey();
    ReplayEarthBlocks(visit);
}
