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
// Independent observation. These counters cannot promote a sample
// to a pass. In particular mode 4 without joined bodies, or airborne
// flinching with all 18 instances still present, is not a knockdown.
struct Details {
    unsigned modes[6]{},flagsOr=0,flagsAnd=~0u,motions=0,single=0,standingFlags=0,idle=0,stationary=0;
    unsigned joined=0,queued=0,instances=0,dynamic=0;
    bool fallen=false,support=false;
    bool configured=false,effective=false,gravityReady=false;
    unsigned block1=0,block2=0,block3=0,teamState=0,flinch=0;
    double speed=0.;
    bool Same(const Details& other) const noexcept {
        return !std::memcmp(modes,other.modes,sizeof modes) && flagsOr==other.flagsOr && flagsAnd==other.flagsAnd &&
               motions==other.motions && single==other.single && standingFlags==other.standingFlags &&
               idle==other.idle && stationary==other.stationary && joined==other.joined && queued==other.queued &&
               instances==other.instances && dynamic==other.dynamic && fallen==other.fallen && support==other.support &&
               configured==other.configured && effective==other.effective && gravityReady==other.gravityReady &&
               block1==other.block1 && block2==other.block2 && block3==other.block3 && teamState==other.teamState &&
               bool(flinch)==bool(other.flinch);
    }
};
struct Watch {
    WeakRef player;
    const unsigned char* holder=nullptr;
    proof::Trace trace{};
    Details details{};
    std::uint64_t sampled=0;
    Bone bones[proof::kParts]{};
    bool active=false;
};
Watch watch;

void Finish(const char* why) noexcept {
    if(why)Log("SWRECOVER incomplete reason=%s",why);
    watch=Watch{};
}
void Observe(const proof::Reading& frame,Details& state) noexcept {
    state.joined=frame.joined;state.queued=frame.queued;
    state.instances=frame.instances;state.dynamic=frame.dynamic;
    state.fallen=frame.fallen;state.support=frame.support;
    const bool hit=frame.hp<watch.trace.oldHp;
    if(watch.active && !hit && state.Same(watch.details) &&
       (!watch.trace.hitAt || frame.ms-watch.sampled<500 || frame.ms-watch.trace.hitAt>6000))return;
    watch.details=state;
    watch.sampled=frame.ms;
    Log("SWBONES state ms=%llu hp=%.4f hit=%u fallen=%u support=%u verified=%u raw0=%u raw1=%u raw2=%u raw3=%u raw4=%u "
        "other=%u dynamic=%u joined=%u queued=%u instances=%u flags_or=%u flags_and=%u motions=%u self=%u "
        "standby_flags=%u idle_status=%u stationary=%u peak_speed=%.6f ExplosionModel=%u effective=%u gravity_ready=%u "
        "gate1=%u gate2=%u gate3=%u gate39c=%u flinch_ticks=%u",
        static_cast<unsigned long long>(frame.ms),frame.hp,hit ? 1u : 0u,frame.fallen ? 1u : 0u,frame.support ? 1u : 0u,
        frame.verified,state.modes[0],state.modes[1],state.modes[2],state.modes[3],state.modes[4],state.modes[5],
        frame.dynamic,frame.joined,frame.queued,frame.instances,state.flagsOr,state.flagsAnd,state.motions,state.single,
        state.standingFlags,state.idle,state.stationary,state.speed,state.configured ? 1u : 0u,state.effective ? 1u : 0u,
        state.gravityReady ? 1u : 0u,state.block1,state.block2,state.block3,state.teamState,state.flinch);
}
bool Read(unsigned char* human,proof::Reading& frame,Details& state) noexcept {
    auto* const world=Holder(0);
    if(!world || !human || !Readable(human,0x11BC) || human[kDead] || (At<std::uint32_t>(human,0x380)&0x80u))return false;
    const dormant::Parts parts(human);
    if(parts.count!=proof::kParts)return false;
    const auto n=BodyCount(world);
    if(!n || !Matches(kBodyProperty,kPropertyHead,sizeof kPropertyHead) ||
       !Readable(image+kWorldVtbl+kPropertySlot*8,8) || At<const void*>(image,kWorldVtbl+kPropertySlot*8)!=image+kBodyProperty)return false;
    if(!watch.active) {
        watch.player=ObjRef::Of(human);watch.holder=world;
    }
    if(watch.holder!=world || !objref::ExistsHeld(watch.player) || !watch.player.Is(human))return false;
    // Same two read-only decisions as BlastWaveTick. A registered
    // hook alone says nothing about a particular mission's setting.
    state.configured=Cfg().explosionModel;
    state.effective=ExplosionModelInEffect();
    state.gravityReady=gravity::Ready();
    // Native human blow handler gates 0x571D5E..0x571D8C. A flinch
    // starts the 30-tick cooldown at 0x572303 instead of a ragdoll.
    state.block1=human[0x1181];state.block2=human[0x1182];state.block3=human[0x1183];
    state.teamState=At<std::uint32_t>(human,0x39C);state.flinch=At<std::uint32_t>(human,0x11B8);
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
        ++state.modes[part.mode>=0 && part.mode<=4 ? part.mode : 5];
        state.flagsAnd&=flags;state.flagsOr|=flags;
        state.single+=At<std::uint32_t>(body,dormant::kNextBody)==id;
        state.standingFlags+=flags==swshift::reserve::flags;
        const auto* motion=dormant::MotionOf(world,At<std::uint32_t>(body,kBodyMotion));
        if(motion) {
            ++state.motions;
            state.idle+=motion[0x5F]==1;
            const auto rate=std::hypot(double(At<float>(motion,kMotionVel)),double(At<float>(motion,kMotionVel+4)),
                                       double(At<float>(motion,kMotionVel+8)));
            state.stationary+=rate==0.;
            if(std::isfinite(rate))state.speed=(std::max)(state.speed,rate);
        }
        if(live) {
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
    Details state;
    if(!Read(human,frame,state)) {
        if(watch.active)Finish("changed_identity_or_unavailable");
        return;
    }
    if(!watch.active && (!frame.Standing() || !(frame.hp>0.)))return;
    Observe(frame,state);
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
