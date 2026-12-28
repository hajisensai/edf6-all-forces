// At the same post-update barrier as SWMOTION. All native objects are
// read in this call. The session retains only generation numbers, layer
// rows and absolute bounds. No body, mask or tree is changed.
namespace islandaudit {
namespace ledger=streamworld::islands;
using Id=std::uint32_t;
struct Native {
    Id id;
    const unsigned char* shape;
    std::uintptr_t owner;
    MotionLink link;
};
struct Report {
    unsigned slots=0,added=0,inactive=0,fixed=0,boxes=0,empty=0,attached=0;
    unsigned unlisted=0,independent=0,anonymous=0,bad=0,masks=0,checked=0;
    unsigned overlap=0,handoffs=0,areas=0,layerCount=0;
    double maxReach=0.;
    ledger::Status status=ledger::Status::Invalid;
};
bool Layers(const unsigned char* world,Report& r) noexcept {
    const auto* broadphase=At<const unsigned char*>(world,0x4E0);
    if(!broadphase || !Readable(broadphase,0x20) || At<const void*>(broadphase,0)!=image+0x1C21450)return false;
    const auto* rows=At<const unsigned char*>(broadphase,0x10);
    r.layerCount=At<Id>(broadphase,0x18);
    if(r.layerCount!=ledger::kLayers || !rows || !Readable(rows,8*ledger::kLayers))return false;
    using Read=void(__fastcall*)(const void*,unsigned char,void*);
    const auto layer=reinterpret_cast<Read>(image+0x1062A0);
    for(unsigned i=0;i<ledger::kLayers;++i) {
        const auto* tree=At<const unsigned char*>(rows,i*8);
        if(!tree || !Readable(tree+0x1AE0,12))return false;
        alignas(16) unsigned char desc[16]{};
        layer(nullptr,static_cast<unsigned char>(i),desc);
        const Id actual=At<Id>(tree,0x1AE4);
        if(At<Id>(desc,4)!=actual)return false;
        for(unsigned group=0;group<ledger::kLimit;++group) {
            Id shifted=0;
            const auto row=group*ledger::kLayers;
            if(!ledger::Mask(row+i,actual,shifted) || (shifted>>row)!=actual ||
               (shifted&~(127u<<row)))return false;
        }
        ++r.masks;
    }
    return true;
}
bool Extents(const unsigned char* body,bool box,const void* actor,double x,double z,
             streamworld::Extent& bounds,Report& r) noexcept {
    const auto add=[&](double px,double pz) {
        if(!(std::abs(px)<1.e9 && std::abs(pz)<1.e9))return false;
        bounds.Add(px,pz);
        return true;
    };
    if(!box && !add(x+At<float>(body,kBodyPos)+At<float>(body,kBodyShift),
                    z+At<float>(body,kBodyPos+8)+At<float>(body,kBodyShift+8)))return false;
    if(actor) {
        const auto* object=static_cast<const unsigned char*>(actor);
        if(!Readable(object,kPosition+12) ||
           !add(x+At<float>(object,kPosition),z+At<float>(object,kPosition+8)))return false;
    }
    float lo[3],hi[3];
    swshift::AabbOf(reinterpret_cast<const float*>(body+kBodyAabb),lo,hi);
    for(int i=0;i<3;++i)if(!std::isfinite(lo[i]) || !std::isfinite(hi[i]))return false;
    if(swshift::Empty(lo,hi))++r.empty;
    else if(!add(x+lo[0],z+lo[2]) || !add(x+hi[0],z+hi[2]))return false;
    return bounds.any;
}
bool Census(const unsigned char* world,ledger::Frame frame,double x,double z,
            const std::vector<std::uintptr_t>& roots,const ledger::Directory& before,
            ledger::Directory& made,Report& r,std::vector<ledger::Body>& input) {
    if(!world || Holder(static_cast<int>(frame.world))!=world)return false;
    const auto* base=At<const unsigned char*>(world,kBodies);
    r.slots=BodyCount(world);
    if(r.slots!=At<Id>(world,kBodyCount))return false;
    if(!r.slots){r.status=ledger::Status::Ready;return true;}
    const bool stock=Layers(world,r);
    std::vector<Native> refs;
    std::vector<Id> ids;
    std::map<std::uintptr_t,unsigned> owners;
    for(unsigned i=0;i<r.slots;++i) {
        const auto* body=base+std::size_t{i}*kBodySize;
        const auto flags=At<Id>(body,kBodyFlags);
        if(!(flags&3u))continue;
        if(!body[0x88]){++r.inactive;continue;}
        ++r.added;
        const Id id=streamworld::ActiveBodyId(i,At<Id>(body,kBodyId),flags,true);
        if(id==streamworld::kNoBodyId){++r.bad;continue;}
        const auto* shape=At<const unsigned char*>(body,kBodyShape);
        if(shape && !Readable(shape,8)){++r.bad;continue;}
        const bool box=WorldBoxOf(body)!=nullptr,fixed=(flags&1u)!=0;
        r.boxes+=box;r.fixed+=fixed;
        const void* actor=nullptr;
        std::uintptr_t owner=0;
        const auto link=ObserveLink(world,body,id,roots,true,&actor,&owner);
        if(link==MotionLink::Stale || link==MotionLink::Unknown ||
           (link==MotionLink::NoWrapper && !fixed)){++r.bad;continue;}
        r.attached+=link==MotionLink::Listed;
        r.unlisted+=link==MotionLink::Unlisted;
        r.independent+=link==MotionLink::NoOwner;
        r.anonymous+=link==MotionLink::NoWrapper;
        ledger::Body entry;
        entry.id=id;
        if(owner)entry.owner=owners.emplace(owner,static_cast<unsigned>(owners.size())+1).first->second;
        entry.motion=At<Id>(body,kBodyMotion);
        if((entry.motion && entry.motion>=At<Id>(world,0x180)) ||
           !Extents(body,box,actor,x,z,entry.bounds,r)){++r.bad;continue;}
        refs.push_back({id,shape,owner,link});
        input.push_back(entry);
        ids.push_back(id);
    }
    if(r.bad || !stock || input.size()!=r.added)return false;
    if(!r.added){r.status=ledger::Status::Ready;return true;}
    std::vector<unsigned char> original(r.added),selected(r.added);
    using Classify=void(__fastcall*)(const void*,const Id*,int,const void*,unsigned char*);
    reinterpret_cast<Classify>(image+0x106370)(nullptr,ids.data(),static_cast<int>(r.added),base,original.data());
    for(unsigned i=0;i<r.added;++i)input[i].layer=original[i];
    r.status=ledger::Build(frame,input,before,made);
    if(r.status!=ledger::Status::Ready || !made.Rows(frame,ids.data(),original.data(),r.added,selected.data()))return false;
    r.handoffs=made.moved;
    r.areas=made.count;
    for(unsigned i=0;i<ledger::kLimit;++i) {
        const auto& a=made.areas[i];
        if(!a.size)continue;
        r.maxReach=(std::max)(r.maxReach,a.bounds.Reach(a.x,a.z));
        for(unsigned j=0;j<i;++j)if(made.areas[j].size) {
            const auto& b=made.areas[j].bounds;
            bool isolated=false;
            for(unsigned k=0;k<2;++k)
                isolated|=a.bounds.lo[k]-b.hi[k]>2.*streamworld::kShiftRoom ||
                          b.lo[k]-a.bounds.hi[k]>2.*streamworld::kShiftRoom;
            r.overlap+=!isolated;
        }
    }
    if(r.overlap || r.maxReach>ledger::kReach || world!=Holder(static_cast<int>(frame.world)) ||
       base!=At<const unsigned char*>(world,kBodies) || BodyCount(world)!=r.slots)return false;
    for(unsigned i=0;i<r.added;++i) {
        const auto& ref=refs[i];
        const auto* body=BodyAt(world,ref.id&0xFFFFFFu);
        std::uintptr_t owner=0;
        if(!body || !body[0x88] || At<Id>(body,kBodyId)!=ref.id || At<const void*>(body,kBodyShape)!=ref.shape ||
           At<Id>(body,kBodyMotion)!=input[i].motion || selected[i]%ledger::kLayers!=original[i] ||
           ObserveLink(world,body,ref.id,roots,true,nullptr,&owner)!=ref.link || owner!=ref.owner)return false;
        ++r.checked;
    }
    return true;
}
struct Pending {
    const islandprobe::Observer* observer=nullptr;
    ledger::Directory proposed[2];
    ledger::Directory* current=nullptr;
    bool ready=false;
    void Prepare(const float* by,const RoundTargets& rounds) noexcept {
        if(!current || !observer)return;
        ready=observer->exchange(false,proposed[0],by,rounds.cores.data(),rounds.cores.size());
    }
    void Publish(const float* by,const RoundTargets& rounds) noexcept {
        if(!current || !observer)return;
        const bool transferred=observer->exchange(true,proposed[0],by,rounds.cores.data(),rounds.cores.size());
        for(unsigned i=0;i<2;++i) {
            if(ready && transferred)current[i]=std::move(proposed[i]);
            else current[i]={};
        }
    }
};
void Observe(Pending& handover,unsigned char* const* holders,const float* by,const streamworld::OriginEpoch& dest,
             const std::vector<std::uintptr_t>& roots,bool rootCheck) noexcept {
    const auto* profile=islandprobe::observer.load(std::memory_order_acquire);
    if(!profile)return;
    std::uint64_t sessionID=0;
    auto* const previous=profile->directories(sessionID);
    if(!previous)return;
    auto& next=handover.proposed;
    Report reports[2];
    std::vector<ledger::Body> roster[2];
    const bool stable=rootCheck && ObjectQueryWindowIdle() && holders[0] && holders[1] && holders[0]!=holders[1];
    bool complete=stable;
    for(unsigned w=0;stable && w<2;++w) {
        try {
            if(!Census(holders[w],{sessionID,dest.epoch,w},dest.x+by[0],dest.z+by[2],roots,previous[w],next[w],reports[w],roster[w]))
                complete=false;
        } catch(...) {reports[w].status=ledger::Status::NoMemory;complete=false;}
    }
    complete=complete && ObjectQueryWindowIdle() && reports[0].added;
    if(complete)profile->trace(holders[0],next[0],roster[0].data(),reports[0].added);
    for(unsigned w=0;w<2;++w) {
        const auto& r=reports[w];
        Log("SWISLAND_DIR epoch=%u world=%u slots=%u added=%u inactive=%u fixed=%u boxes=%u empty=%u linked=%u "
            "unlisted=%u independent=%u anonymous=%u bad=%u layers=%u masks=%u checked=%u overlap=%u "
            "groups=%u handoffs=%u reach=%.4f status=%u complete=%d",
            dest.epoch,w,r.slots,r.added,r.inactive,r.fixed,r.boxes,r.empty,r.attached,r.unlisted,r.independent,r.anonymous,
            r.bad,r.layerCount,r.masks,r.checked,r.overlap,r.areas,r.handoffs,r.maxReach,static_cast<unsigned>(r.status),complete ? 1 : 0);
        if(!complete)previous[w]={};
    }
    // Only the post-shift callback can publish the new roster.
    if(complete){handover.current=previous;handover.observer=profile;}
}
} // namespace islandaudit
