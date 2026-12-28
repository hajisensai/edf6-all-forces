// Offline streamed worlds only. A standing AssultSoldier has one live
// controller plus 18 reserve bodies. Mode 1 writes its instance-group
// pose; modes 2..4 write a new bone transform BEFORE AddToWorld.
// Refuse the complete set on any change, including a queued add.
namespace standby {
namespace rs=swshift::reserve;
struct Entry {
    rs::Identity identity{};
    rs::Pose pose{};
    const unsigned char* row=nullptr;
    const void* shape=nullptr;
    const void* wrapper=nullptr;
    const void* holder=nullptr;
    const void* instance=nullptr;
    const void* group=nullptr;
    std::uint32_t filter=0;
    unsigned char rates[32]{};
    unsigned char* body=nullptr;
    unsigned char* motion=nullptr;
    float* prior=nullptr;
    bool Same(const Entry& b) const noexcept {
        return identity.Same(b.identity) && row==b.row && shape==b.shape && wrapper==b.wrapper &&
               holder==b.holder && instance==b.instance && group==b.group && filter==b.filter &&
               body==b.body && motion==b.motion && prior==b.prior &&
               !std::memcmp(rates,b.rates,sizeof rates);
    }
};
bool Pending(const unsigned char* wrapper) noexcept {
    __try {return reinterpret_cast<bool(__fastcall*)(const void*)>(image+0x17E720)(wrapper);}
    __except(EXCEPTION_EXECUTE_HANDLER){return true;}
}
struct Set {
    Entry entries[rs::count]{};
    unsigned found=0,active=0,conflict=0;
    const unsigned char* pool=nullptr;
    std::uint32_t slots=0;
    bool Read(unsigned char* world,const WeakRef& human) noexcept {
        if(!world || Holder(0)!=world || !objref::ExistsHeld(human) || PlayerHuman()!=human.Obj() ||
           !human.Is(PlayerHuman()) || !Readable(human.Obj(),0x1181) || human.Obj()[kDead] ||
           (At<std::uint32_t>(human.Obj(),0x380)&0x80u))return false;
        const dormant::Parts parts(human.Obj());
        if(parts.fallen!=0 || parts.count!=rs::count)return false;
        std::vector<std::uintptr_t> roots;
        try {if(!MotionRoots(roots))return false;} catch(...) {return false;}
        const auto n=BodyCount(world);
        if(!n)return false;
        pool=At<const unsigned char*>(world,kBodies);slots=n;
        rs::MotionUsers users;
        for(unsigned i=0;i<rs::count;++i) {
            const auto* row=parts.rows+std::size_t{i}*0xC0;
            const auto* wrapper=At<const unsigned char*>(row,0x50);
            if(!wrapper || !Readable(wrapper,kWrapperOwner+8))return false;
            const auto id=At<std::uint32_t>(wrapper,kWrapperId);
            const auto slot=id&0xFFFFFFu;
            auto* const b=slot<n ? const_cast<unsigned char*>(BodyAt(world,slot)) : nullptr;
            if(!b || At<std::uint32_t>(b,kBodyId)!=id){++conflict;return false;}
            const auto part=parts.Find(world,id,true);
            if(part.index!=int(i) || !part.property){++conflict;return false;}
            if(b[0x88] || Pending(wrapper) || part.mode!=1){++active;return false;}
            const void* owner=nullptr;
            if(ObserveLink(world,b,id,roots,false,&owner)!=MotionLink::Listed || owner!=human.Obj())return false;
            const auto mid=At<std::uint32_t>(b,kBodyMotion);
            auto* const m=const_cast<unsigned char*>(dormant::MotionOf(world,mid));
            auto* const box=const_cast<float*>(dormant::PreviousOf(world,slot));
            if(!m || !box || !Readable(b+kBodyPos,0x48,true) || !Readable(m+0x10,24,true) ||
               !Readable(box,24,true) || WorldBoxOf(b))return false;
            const auto* instance=At<const unsigned char*>(row,0xB0);
            const bool group=At<const void*>(row,0xB8) && instance && Readable(instance,0xA1) && instance[0xA0]!=0;
            auto& item=entries[i];
            item.identity={id,mid,At<std::uint32_t>(b,dormant::kNextBody),At<std::uint32_t>(b,kBodyFlags),
                           part.index,part.mode,int(m[0x5F]),0,At<std::uint32_t>(b,0x8C)&31u,
                           part.enabled!=0,false,false,true,true,true,group};
            item.shape=At<const void*>(b,kBodyShape);
            if(!item.shape || !Readable(item.shape,0x19) || !rs::Resting(m))return false;
            item.row=row;item.wrapper=wrapper;item.holder=At<const void*>(wrapper,kWrapperOwner);
            item.instance=instance;item.group=At<const void*>(row,0xB8);
            item.filter=At<std::uint32_t>(b,0x8C);
            item.body=b;item.motion=m;item.prior=box;
            item.pose.Read(b,m,box);
            std::memcpy(item.rates,m+kMotionVel,sizeof item.rates);
            if(!users.Add(i,mid)){++conflict;return false;}
        }
        for(std::uint32_t j=0;j<n;++j) {
            const auto* b=pool+std::size_t{j}*kBodySize;
            if(!(At<std::uint32_t>(b,kBodyFlags)&3u))continue;
            if((At<std::uint32_t>(b,kBodyId)&0xFFFFFFu)!=j){++conflict;return false;}
            users.Visit(At<std::uint32_t>(b,kBodyMotion));
        }
        for(unsigned i=0;i<rs::count;++i) {
            entries[i].identity.users=users.uses[i];
            if(entries[i].identity.Eligible())++found;
            if(users.uses[i]!=1)++conflict;
        }
        return found==rs::count && pool==At<const unsigned char*>(world,kBodies) && n==At<std::uint32_t>(world,kBodyCount);
    }
};
struct Transaction {
    WeakRef human;
    Set before;
    bool requested=false,journey=false,ready=false;
    unsigned mismatch=0,exposed=0;
    bool verifiedGate=false;
    // Only the 18 candidate bodies. No team walk, allocations, native
    // calls or full motion census for a harmless ordinary translation.
    bool AtRisk(const unsigned char* world,const float* by,const Bounds& bounds) const noexcept {
        const dormant::Parts parts(human.Obj());
        if(parts.fallen!=0 || parts.count!=rs::count)return false;
        const auto n=BodyCount(world);
        if(!n)return false;
        for(unsigned i=0;i<rs::count;++i) {
            const auto* row=parts.rows+std::size_t{i}*0xC0;
            const auto* wrapper=At<const unsigned char*>(row,0x50);
            if(At<int>(row,0x9C)!=1 || !row[0xA4] || !wrapper || !Readable(wrapper,kWrapperOwner+8))return false;
            const auto id=At<std::uint32_t>(wrapper,kWrapperId),slot=id&0xFFFFFFu;
            const auto* b=slot<n ? BodyAt(world,slot) : nullptr;
            if(!b || At<std::uint32_t>(b,kBodyId)!=id || b[0x88] || At<std::uint32_t>(b,kBodyFlags)!=rs::flags)return false;
            const auto* motion=dormant::MotionOf(world,At<std::uint32_t>(b,kBodyMotion));
            const auto* prior=dormant::PreviousOf(world,slot);
            if(!prior || !rs::Resting(motion))return false;
            rs::Pose pose;
            pose.Read(b,motion,prior);
            if(pose.Plan(by,bounds.lo,bounds.hi,streamworld::kShiftRoom)==rs::Placement::Hold)return true;
        }
        return false;
    }
    bool Verified() noexcept {
        mismatch=rs::Mismatch(image);
        verifiedGate=false;
        if(mismatch==rs::kPoseEntry) {
            unsigned char original[9]{};
            if(!VerifyObjectPoseGate(original))return false;
            mismatch=rs::Mismatch(image,&original);
            verifiedGate=mismatch==0;
        }
        return mismatch==0;
    }
    void Begin(unsigned char* world,const float* by,const Bounds& bounds,bool audit) noexcept {
        if(InSession())return;
        journey=audit;requested=audit;
        const auto* soldier=PlayerHuman();
        if(!soldier || !Readable(soldier,0x1181) || soldier[kDead] || (At<std::uint32_t>(soldier,0x380)&0x80u))return;
        human=ObjRef::Of(soldier);
        if(!objref::ExistsHeld(human) || (!audit && !AtRisk(world,by,bounds)))return;
        requested=true;
        if(!Verified() || !before.Read(world,human))return;
        rs::Envelope envelope;
        for(const auto& item:before.entries)
            envelope.Include(item.pose.Plan(by,bounds.lo,bounds.hi,streamworld::kShiftRoom));
        exposed=envelope.exposed;
        ready=envelope.Needed(journey,InSession());
    }
    void End(unsigned char* world,const float* by,unsigned epoch) noexcept {
        Set after;
        unsigned matched=0,kept=0;
        double error=0.;
        const bool gate=verifiedGate;
        if(ready && !InSession() && Verified() && verifiedGate==gate && after.Read(world,human) &&
           before.pool==after.pool && before.slots==after.slots) {
            for(unsigned i=0;i<rs::count;++i) {
                const auto& old=before.entries[i];
                const auto& now=after.entries[i];
                if(!old.Same(now)){++after.conflict;break;}
                if(!old.pose.NativeTranslation(now.pose,by))break;
                ++matched;
            }
            if(matched==rs::count && !InSession()) {
                for(unsigned i=0;i<rs::count;++i) {
                    const auto& to=after.entries[i];
                    before.entries[i].pose.Horizontal(to.body,to.motion,to.prior);
                }
                for(unsigned i=0;i<rs::count;++i) {
                    const auto& to=after.entries[i];
                    rs::Pose actual;actual.Read(to.body,to.motion,to.prior);
                    const auto& original=before.entries[i].pose;
                    for(int a=0;a<3;++a)error=(std::max)(error,std::abs(double(actual.high[a])+actual.low[a]-
                                                              (double(original.high[a])+original.low[a])));
                    if(!std::memcmp(&original,&actual,sizeof actual))++kept;
                }
                if(kept!=rs::count) {
                    for(const auto& to:after.entries)to.pose.Horizontal(to.body,to.motion,to.prior);
                    kept=0;
                }
            }
        }
        if(journey || Cfg().debug)
            Log("SWSTANDBY epoch=%u eligible=%u matched=%u kept=%u activated=%u conflict=%u pose_mm=%.6f code=0x%X objmt_verified=%d journey=%d exposed=%u",
                epoch,before.found,matched,kept,before.active+after.active,before.conflict+after.conflict,error*1000.,mismatch,
                verifiedGate ? 1 : 0,journey ? 1 : 0,exposed);
    }
};
} // namespace standby
