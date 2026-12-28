// Included at the same after-HUD boundary as the origin observations.
// All the following values come from live native controls. Never call
// an activation, mutation, damage or input method.
namespace recover {
namespace proof=swshift::recovery;
std::atomic<bool> requested{false};
struct Bone {
    std::uint32_t id=0;
    std::uintptr_t wrapper=0;
    double relative[3]{};
    bool dynamic=false;
};
struct Watch {
    WeakRef player;
    const unsigned char* holder=nullptr;
    proof::Trace trace{};
    Bone bones[proof::kParts]{};
    bool active=false;
};
Watch watch;

void Finish(const char* why) noexcept {
    if(why)Log("SWRECOVER incomplete reason=%s",why);
    watch=Watch{};
}
bool Read(unsigned char* human,proof::Reading& frame) noexcept {
    auto* const world=Holder(0);
    if(!world || !human || !Readable(human,0x1181) || human[kDead] || (At<std::uint32_t>(human,0x380)&0x80u))return false;
    const dormant::Parts parts(human);
    if(parts.count!=proof::kParts)return false;
    const auto n=BodyCount(world);
    if(!n || !Matches(kBodyProperty,kPropertyHead,sizeof kPropertyHead) ||
       !Readable(image+kWorldVtbl+kPropertySlot*8,8) || At<const void*>(image,kWorldVtbl+kPropertySlot*8)!=image+kBodyProperty)return false;
    if(!watch.active) {
        watch.player=ObjRef::Of(human);watch.holder=world;
    }
    if(watch.holder!=world || !objref::ExistsHeld(watch.player) || !watch.player.Is(human))return false;
    frame.ms=GameMs();
    frame.hp=At<float>(human,0x2F8);frame.maximum=At<float>(human,0x2F4);
    frame.fallen=parts.fallen!=0;frame.support=human[0x711]!=0;
    for(unsigned i=0;i<parts.count;++i) {
        const auto* row=parts.rows+i*0xC0;
        const auto* wrapper=At<const unsigned char*>(row,0x50);
        if(!wrapper || !Readable(wrapper,kWrapperOwner+8))return false;
        const auto id=At<std::uint32_t>(wrapper,kWrapperId);
        const auto slot=id&0xFFFFFFu;
        const auto* body=slot<n ? BodyAt(world,slot) : nullptr;
        if(!body || At<std::uint32_t>(body,kBodyId)!=id)return false;
        const auto part=parts.Find(world,id,true);
        if(!part.property || part.index!=int(i) || !part.enabled)return false;
        auto& prior=watch.bones[i];
        if(!watch.active){prior.id=id;prior.wrapper=reinterpret_cast<std::uintptr_t>(wrapper);}
        if(prior.id!=id || prior.wrapper!=reinterpret_cast<std::uintptr_t>(wrapper))return false;
        const auto* instance=At<const unsigned char*>(row,0xB0);
        if(!At<const void*>(row,0xB8) || !instance || !Readable(instance,0xA1))return false;
        const bool added=body[0x88]!=0;
        const auto flags=At<std::uint32_t>(body,kBodyFlags);
        const bool live=part.mode==4 && added && (flags&7u)==2u;
        ++frame.verified;
        frame.joined+=added;
        frame.queued+=!added && standby::Pending(wrapper);
        frame.instances+=instance[0xA0]!=0;
        frame.standby+=part.mode==1;
        frame.dynamic+=live;
        if(live) {
            const auto* motion=dormant::MotionOf(world,At<std::uint32_t>(body,kBodyMotion));
            if(!motion || !motion[0x5F])return false;
            double distance=0.,speed=0.;
            for(unsigned j=0;j<3;++j) {
                const double offset=double(At<float>(body,kBodyPos+4*j))+At<float>(body,kBodyShift+4*j)-At<float>(human,kPosition+4*j);
                const double rate=At<float>(motion,kMotionVel+4*j);
                if(!std::isfinite(offset+rate))return false;
                const double delta=offset-prior.relative[j];
                distance+=delta*delta;speed+=rate*rate;
                prior.relative[j]=offset;
            }
            speed=std::sqrt(speed);distance=std::sqrt(distance);
            if(prior.dynamic && speed>.05 && distance>.005) {
                ++frame.animated;
                frame.movement=(std::max)(frame.movement,distance);
                frame.speed=(std::max)(frame.speed,speed);
            }
        }
        prior.dynamic=live;
    }
    return true;
}

void Poll() noexcept {
    if(!watch.active && !requested.load(std::memory_order_acquire))return;
    if(InSession() || !Cfg().debug || run.phase!=Phase::kIdle || creepRun.phase!=CreepPhase::kIdle ||
       pending.load(std::memory_order_acquire) || creepPending.load(std::memory_order_acquire)) {
        requested.store(false,std::memory_order_release);Finish("not_idle_offline_debug");return;
    }
    unsigned char* const human=PlayerHuman();
    if(!human && !watch.active)return;
    proof::Reading frame;
    if(!Read(human,frame)) {
        if(watch.active)Finish("changed_identity_or_unavailable");
        return;
    }
    if(!watch.active && (!frame.Standing() || !(frame.hp>0.)))return;
    watch.active=true;requested.store(false,std::memory_order_release);
    const auto stage=watch.trace.Record(frame);
    using E=proof::Event;
    if(stage==E::None)return;
    if(stage==E::Invalid){Finish("invalid_or_incomplete_sequence");return;}
    const char* const tag=stage==E::Ready ? "ready" : stage==E::Loss ? "loss" : stage==E::Fallen ? "fallen" :
        stage==E::Motion ? "motion" : stage==E::Rising ? "rising" : "recovered";
    const auto& evidence=watch.trace;
    Log("SWRECOVER %s ms=%llu same=1 verified=%u mode1=%u mode4=%u joined=%u queued=%u instances=%u "
        "fallen=%u support=%u hp=%.4f max=%.4f loss=%.4f hit_ms=%llu down_ms=%llu active_steps=%u moving_steps=%u "
        "speed=%.5f relative_m=%.6f standing_steps=%u stable_ms=%llu",
        tag,static_cast<unsigned long long>(frame.ms),frame.verified,frame.standby,frame.dynamic,frame.joined,frame.queued,
        frame.instances,frame.fallen ? 1u : 0u,frame.support ? 1u : 0u,frame.hp,frame.maximum,evidence.lastLoss,
        static_cast<unsigned long long>(evidence.hitAt),static_cast<unsigned long long>(evidence.downAt),evidence.activeSteps,
        evidence.motionSteps,evidence.peakSpeed,evidence.peakMovement,evidence.standingSteps,
        static_cast<unsigned long long>(evidence.upAt ? frame.ms-evidence.upAt : 0));
    if(stage==E::Recovered)Finish(nullptr);
}
} // namespace recover
