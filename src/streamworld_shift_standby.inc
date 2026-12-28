// Offline journey only. A standing AssultSoldier has one live
// controller plus 18 reserve bodies. Mode 1 writes its instance-group
// pose; modes 2..4 write a new bone transform BEFORE AddToWorld.
// Refuse the complete set on any change, including a queued add.
namespace standby {
namespace rs=swshift::reserve;
struct Entry {
    rs::Identity identity{};
    rs::Pose pose{};
    std::uintptr_t shape=0,wrapper=0;
    unsigned char* body=nullptr;
    unsigned char* motion=nullptr;
    float* prior=nullptr;
};
bool Pending(const unsigned char* wrapper) noexcept {
    __try {return reinterpret_cast<bool(__fastcall*)(const void*)>(image+0x17E720)(wrapper);}
    __except(EXCEPTION_EXECUTE_HANDLER){return true;}
}
struct Set {
    Entry entries[rs::count]{};
    unsigned found=0,active=0,conflict=0;
    bool Read(unsigned char* world,const WeakRef& human) noexcept {
        if(!world || Holder(0)!=world || !objref::ExistsHeld(human) || PlayerHuman()!=human.Obj())return false;
        const dormant::Parts parts(human.Obj());
        if(parts.fallen!=0 || parts.count!=rs::count)return false;
        std::vector<std::uintptr_t> roots;
        try {if(!MotionRoots(roots))return false;} catch(...) {return false;}
        const auto n=BodyCount(world);
        if(!n)return false;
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
            item.shape=At<std::uintptr_t>(b,kBodyShape);
            if(!item.shape)return false;
            item.wrapper=reinterpret_cast<std::uintptr_t>(wrapper);
            item.body=b;item.motion=m;item.prior=box;
            item.pose.Read(b,m,box);
            for(int a=0;a<3;++a)if(At<float>(m,kMotionVel+a*4)!=0.f)return false;
        }
        for(std::uint32_t j=0;j<n;++j) {
            const auto* b=BodyAt(world,j);
            if(!b || (At<std::uint32_t>(b,kBodyFlags)&1u))continue;
            const auto id=At<std::uint32_t>(b,kBodyMotion);
            for(auto& item:entries)item.identity.users+=item.identity.motion==id;
        }
        for(const auto& item:entries)if(item.identity.Eligible())++found;
        return found==rs::count;
    }
};
struct Transaction {
    WeakRef human;
    Set before;
    bool ready=false;
    unsigned mismatch=0;
    bool verifiedGate=false;
    void Begin(unsigned char* world) noexcept {
        mismatch=rs::Mismatch(image);
        if(mismatch==rs::kPoseEntry) {
            unsigned char original[9]{};
            if(!VerifyObjectPoseGate(original))return;
            mismatch=rs::Mismatch(image,&original);
            verifiedGate=mismatch==0;
        }
        if(mismatch)return;
        human=ObjRef::Of(PlayerHuman());
        ready=before.Read(world,human);
    }
    void End(unsigned char* world,const float* by,unsigned epoch) noexcept {
        Set after;
        unsigned matched=0,kept=0;
        double error=0.;
        if(ready && after.Read(world,human)) {
            for(unsigned i=0;i<rs::count;++i) {
                const auto& old=before.entries[i];
                const auto& now=after.entries[i];
                if(!old.identity.Same(now.identity) || old.wrapper!=now.wrapper || old.shape!=now.shape ||
                   old.body!=now.body || old.motion!=now.motion || old.prior!=now.prior){++after.conflict;break;}
                if(!old.pose.NativeTranslation(now.pose,by))break;
                ++matched;
            }
            if(matched==rs::count) {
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
        Log("SWSTANDBY epoch=%u eligible=%u matched=%u kept=%u activated=%u conflict=%u pose_mm=%.6f code=0x%X objmt_verified=%d",
            epoch,before.found,matched,kept,before.active+after.active,before.conflict+after.conflict,error*1000.,mismatch,verifiedGate ? 1 : 0);
    }
};
} // namespace standby
