// Called under the stream lock. Keep the native contact pass for any
// object with no current actor witness. Authority never follows a slot
// through generation changes, dismounts, or a subsequent world.
namespace residence {
using Requests=sw::islands::Residence;
struct Counts {
    unsigned scans=0,shared=0,before=0,dual=0,failed=0,stale=0,latest=0;
    std::uint64_t routed=0,plain=0,riders=0,players=0;
};
Counts count;
bool Ready() noexcept {
    const auto& currentTable=priorDirectories[0];
    return thread==GetCurrentThreadId() && !fault && Eligible() && !loading::counts.halted &&
           currentTable.count && currentTable.frame.scene==session && currentTable.frame.step==originEpoch &&
           !currentTable.frame.world && ObjectQueryWindowIdle();
}
void Claim(Requests& transfer,const sw::Window& window,const unsigned char* object,double wx,double wz,bool playerActor) noexcept {
    const auto& table=priorDirectories[0];
    const auto* subject=handoff::active.Find(object);
    if(subject && subject->group<sw::islands::kLimit) {
        const auto& area=table.areas[subject->group];
        const auto* record=table.Find(table.frame,subject->witness);
        const auto* world=World();
        if(world && record && record->island==subject->group && handoff::Owns(handoff::active,*subject,world) &&
           handoff::Inside(area.bounds,wx,wz)) {
            transfer.Push(window,wx,wz,playerActor,record->island,&area,subject->seat!=handoff::noSeat);
            return;
        }
    }
    transfer.Push(window,wx,wz,playerActor,sw::islands::kLimit,nullptr,false);
}
void Commit(Requests& transfer,const sw::Window& window,sw::FootingScan& direct,sw::Occupancy& excess,bool pre) noexcept {
    ++count.scans;
    if(!Ready()){++count.stale;return;}
    const bool ok=transfer.Commit(window,direct,excess);
    if(!ok){if(transfer.invalid)++count.failed;else ++count.stale;}
    else {
        count.before+=pre;count.shared+=!pre;count.dual+=transfer.groups>1;
        count.routed+=transfer.routed;count.plain+=transfer.plain;
        count.riders+=transfer.riders;count.players+=transfer.players;
    }
    if(count.latest!=originEpoch || (!ok && count.failed<=12)) {
        Log("SWRESIDE batch epoch=%u groups=%u cells=%u routes=%u fallback=%u players=%u riders=%u "
            "physics=%d committed=%d",originEpoch,transfer.groups,transfer.blocks,transfer.routed,
            transfer.plain,transfer.players,transfer.riders,pre ? 1 : 0,ok ? 1 : 0);
        count.latest=originEpoch;
    }
}
void Stop() noexcept {
    if(installed.load(std::memory_order_acquire))
        Log("SWRESIDE done scans=%u shared=%u before=%u dual=%u routes=%llu fallback=%llu players=%llu riders=%llu "
            "failed=%u stale=%u",count.scans,count.shared,count.before,count.dual,
            static_cast<unsigned long long>(count.routed),static_cast<unsigned long long>(count.plain),
            static_cast<unsigned long long>(count.players),static_cast<unsigned long long>(count.riders),count.failed,count.stale);
    count={};
}
} // namespace residence
