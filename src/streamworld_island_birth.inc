// 0x2349D6 skips the native cast when +0xBC0==1 and the step's
// collision phase is nonzero. Age increments before the next visit.
// Capture a delayed birth while the real source and age zero still
// coexist. Do not invent a launch position from a later trajectory.
namespace early {
struct Counts {
    unsigned batches=0,seen=0,eligible=0,delayed=0,adopted=0,discarded=0,failed=0,lines=0;
    double ms=0.;
} stats;
void Birth(const unsigned char* core,unsigned step) noexcept {
    if(!core || reinterpret_cast<std::uintptr_t>(core)<kBulletCore || !Readable(core,0xBC5) ||
       At<Id>(core,0xAF0)!=0 || At<Id>(core,0xAF8)!=0 || At<Id>(core,0xBC0)!=1 ||
       At<Id>(core,kCoreFlags)&0x8001u)return;
    ++stats.seen;
    const ObjRef who{At<const void*>(core,0x9A8),At<const void*>(core,0x9B0)};
    if(!who || who.obj!=At<const void*>(core,0x740) || who.ctrl!=At<const void*>(core,0x748) ||
       !Shooter(who) || !Readable(who.obj,kPosition+12))return;
    ShiftRound shot;
    if(!StreamWorldReadFlying(core-kBulletCore,shot) || shot.age!=0 || shot.mode!=0)return;
    ++stats.eligible;
    const auto* actor=static_cast<const unsigned char*>(who.obj);
    const double x=origin.x+At<float>(actor,kPosition),z=origin.z+At<float>(actor,kPosition+8);
    if(!(std::abs(x)<1.e9 && std::abs(z)<1.e9)){++stats.failed;return;}
    auto found=launched.find(shot.object);
    if(found!=launched.end() && objref::ExistsHeld(found->second.round) && found->second.round.Is(shot.object))return;
    if(found!=launched.end() && !found->second.serial)++stats.discarded;
    Launch seed;
    seed.round=ObjRef::Of(shot.object);seed.shooter=who;
    if(!objref::ExistsHeld(seed.round) || !objref::ExistsHeld(seed.shooter)){++stats.failed;return;}
    seed.source=sw::BlockOf(x,z);seed.epoch=originEpoch;seed.lastStep=step;
    seed.filter=At<Id>(core,0x890);
    try {launched.insert_or_assign(shot.object,std::move(seed));++stats.delayed;}
    catch(...){++stats.failed;}
}
void Begin(const void* manager,const void* mode,unsigned step) noexcept {
    if(!manager || !mode || !TryAcquireSRWLockShared(&lock))return;
    if(thread==GetCurrentThreadId() && !fault && Eligible() &&
       At<const void*>(image,kBulletSystem)==manager && Readable(mode,12) &&
       At<Id>(static_cast<const unsigned char*>(mode),4)!=0) {
        const double start=NowMs();
        ++stats.batches;
        const auto* sys=static_cast<const unsigned char*>(manager);
        do {
            if(!Readable(sys,sw::kRoundListSize+8)){++stats.failed;break;}
            const auto n=At<std::uint64_t>(sys,sw::kRoundListSize);
            if(!n)break;
            const auto* stop=At<const unsigned char*>(sys,kSystemSentinel);
            if(!stop || !Readable(stop,16)){++stats.failed;break;}
            sw::RoundWalk path(n);
            auto* cursor=At<const unsigned char*>(stop,0);
            std::uint64_t visited=0;
            for(;cursor && cursor!=stop && path.Next(cursor);cursor=At<const unsigned char*>(cursor,0)) {
                if(!Readable(cursor,kNodeCore+8))break;
                Birth(At<const unsigned char*>(cursor,kNodeCore),step);
                ++visited;
            }
            if(cursor!=stop || visited!=n || path.Truncated())++stats.failed;
        } while(false);
        stats.ms+=NowMs()-start;
    }
    ReleaseSRWLockShared(&lock);
}
void End() noexcept {
    unsigned remaining=0;
    for(const auto& p:launched)remaining+=p.second.serial==0;
    Log("SWBIRTH done batches=%u seen=%u eligible=%u delayed=%u adopted=%u discarded=%u remaining=%u failed=%u ms=%.4f",
        stats.batches,stats.seen,stats.eligible,stats.delayed,stats.adopted,stats.discarded,remaining,stats.failed,stats.ms);
    stats={};
}
} // namespace early
