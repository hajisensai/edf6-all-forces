// Publishes real actor/round ownership only after the ordinary game
// transaction has moved both physics worlds, roots and projectiles.
// No extra write to a game object, step, hit receiver or stale holder.
// Every stored object across steps is backed by its own WeakRef.
namespace handoff {
namespace island=sw::islands;
using Directory=island::Directory;
struct Actor {
    WeakRef life;
    unsigned group=island::kLimit;
    Id witness=sw::kNoBodyId;
    float next[3]{},hp=0.f;
    int team=0;
    bool retained=false;
    unsigned vehicle=~0u,seat=~0u;
};
struct Part {
    Id id=sw::kNoBodyId,motion=0,filter=0;
    unsigned owner=0;
    bool box=false;
    std::uintptr_t geometry=0;
    double expected[3]{};
    float extents[8]{};
    std::array<unsigned char,32> rates{};
};
struct Round {
    WeakRef life;
    unsigned owner=~0u,serial=0;
    int age=0,remaining=0,team=0;
    Id filters[2]{};
    bool tracked=false;
    float damage=0.f;
    float current[3]{},previous[3]{};
    std::array<unsigned char,32> rates{};
};
// The launcher's original age-zero record may be unavailable (for
// example a reinforcement was first seen after its own shot). These
// permits start at the *verified movement*, not a reconstructed birth.
// They retain no previous location, collector or command pointer.
struct InTransit {
    WeakRef round;
    unsigned owner=0,ordinal=0,epoch=0;
    int age=0,deadline=0,team=0;
    Id ray=0,shape=0;
    float damage=0;
};
struct Owners {
    std::map<const void*,InTransit> admitted;
    std::map<const void*,unsigned> index;
    std::vector<Actor> members;
    const Actor* Find(const void* object) const noexcept {
        const auto it=index.find(object);
        return it!=index.end() && it->second<members.size() ? &members[it->second] : nullptr;
    }
};
struct Exchange {
    Owners parties;
    std::vector<Part> parts;
    std::vector<Round> flights;
    unsigned epoch=0,participants=0,transfers=0,untagged=0,observed=0;
    unsigned riders=0,unresolved=0,currentOnly=0,independent=0,roster=0,retired=0;
    unsigned bodyConflicts=0,poseConflicts=0,velocityConflicts=0,actorConflicts=0,shotConflicts=0;
    bool prepared=false;
};
Owners active;
Exchange staged;
struct Stats {
    unsigned selections=0,owned=0,replayed=0,carried=0,switched=0,wrong=0,attempts=0,accepted=0,declined=0;
};
Stats counts;
const unsigned char* Rates(const unsigned char* world,Id motion) noexcept {
    const auto* list=At<const unsigned char*>(world,0x178);
    if(!motion || !list || motion>=At<Id>(world,0x180) || motion>=kMostBodies)return nullptr;
    const auto* data=list+std::size_t{motion}*0x80+0x60;
    return Readable(data,32) ? data : nullptr;
}
bool SavePart(Exchange& x,const unsigned char* world,const unsigned char* body,
              const sw::islands::Entry& row,unsigned index,const float* by) {
    const auto* shape=At<const unsigned char*>(body,kBodyShape);
    if(!shape || !Readable(shape,8))return false;
    auto& p=x.parts.emplace_back();
    p.id=row.id;p.owner=index;p.motion=At<Id>(body,0x80);p.filter=At<Id>(body,0x8C);
    p.geometry=reinterpret_cast<std::uintptr_t>(shape);
    p.box=At<const void*>(shape,0)==image+0x18B78C0;
    if(p.box) {
        if(!Readable(shape+0x40,32))return false;
        const auto* bounds=reinterpret_cast<const float*>(shape+0x40);
        if(!swshift::ShiftWorldBox(bounds,by,p.extents))std::memcpy(p.extents,bounds,sizeof p.extents);
    }
    for(unsigned i=0;i<3;++i) {
        p.expected[i]=double(At<float>(body,0x30+4*i))+At<float>(body,0x40+4*i)+(p.box ? 0.f : by[i]);
        if(!std::isfinite(p.expected[i]))return false;
    }
    if(p.motion) {
        const auto* rates=Rates(world,p.motion);
        if(!rates)return false;
        std::memcpy(p.rates.data(),rates,p.rates.size());
    }
    return true;
}
// A rider with no independent broadphase body remains a distinct
// gameplay object. Never substitute the vehicle's HP or control block.
// The carrier's native body is only its physical island witness.
constexpr unsigned noSeat=~0u;
unsigned SeatOf(const WeakRef& life,const Actor& carrier) noexcept {
    const auto* rider=life.Obj();
    const auto* vehicle=carrier.life.Obj();
    if(!objref::ExistsHeld(life) || !objref::ExistsHeld(carrier.life) || carrier.seat!=noSeat ||
       !IsPlayerClassSoldier(rider) || !Readable(rider,kHumanVehicleCtrl+8) ||
       !Readable(vehicle,kSeatCount+8) || At<const void*>(rider,kHumanVehicle)!=vehicle ||
       At<const void*>(rider,kHumanVehicleCtrl)!=carrier.life.Ctrl())return noSeat;
    const auto count=At<std::uint64_t>(vehicle,kSeatCount);
    const auto* seats=At<const unsigned char*>(vehicle,kSeats);
    if(!count || count>16 || !seats || !Readable(seats,count*kSeatStride))return noSeat;
    unsigned result=noSeat;
    for(unsigned i=0;i<count;++i) {
        const auto* seat=seats+std::size_t{i}*kSeatStride;
        if(At<const void*>(seat,kSeatRider)!=rider)continue;
        if(result!=noSeat || At<const void*>(seat,kSeatRiderCtrl)!=life.Ctrl())return noSeat;
        result=i;
    }
    return result;
}
bool Owns(const Owners& cohort,const Actor& a,const unsigned char* world) noexcept {
    if(!objref::ExistsHeld(a.life) || !Exact(world,a.witness))return false;
    const auto* bound=RearBodyOwner(a.witness);
    if(a.seat==noSeat)return bound==a.life.ObjPtr();
    if(a.vehicle>=cohort.members.size())return false;
    const auto& carrier=cohort.members[a.vehicle];
    return bound==carrier.life.ObjPtr() && carrier.group==a.group && carrier.witness==a.witness &&
        SeatOf(a.life,carrier)==a.seat;
}
bool Mounted(Exchange& x,const unsigned char* world,const float* by,const WeakRef& identity,bool original) {
    const auto* rider=identity.Obj();
    if(!objref::ExistsHeld(identity) || !IsPlayerClassSoldier(rider) || !Readable(rider,kHumanVehicleCtrl+8))return false;
    const auto vehicle=At<const void*>(rider,kHumanVehicle);
    const auto holder=x.parties.index.find(vehicle);
    if(!vehicle || holder==x.parties.index.end())return false;
    const auto& parent=x.parties.members[holder->second];
    Actor a;
    a.life=identity;a.group=parent.group;a.witness=parent.witness;
    a.vehicle=holder->second;a.seat=SeatOf(a.life,parent);
    if(a.seat==noSeat || !Owns(x.parties,a,world))return false;
    a.retained=original;a.team=At<int>(rider,kTeam);a.hp=At<float>(rider,kHp);
    if(!std::isfinite(a.hp))return false;
    for(unsigned i=0;i<3;++i) {
        a.next[i]=At<float>(rider,kPosition+i*4)+by[i];
        if(!std::isfinite(a.next[i]))return false;
    }
    const auto* old=active.Find(rider);
    if(old && old->life.Ctrl()==identity.Ctrl() && old->group!=a.group && Owns(active,*old,world))++x.transfers;
    if(!x.parties.index.emplace(rider,static_cast<unsigned>(x.parties.members.size())).second)return false;
    x.parties.members.push_back(std::move(a));++x.riders;
    x.participants+=original;
    return true;
}
bool Prepare(Exchange& x,const Directory& proposed,const unsigned char* world,const float* by,
             unsigned char* const* rounds,std::size_t amount) {
    const auto* human=PlayerHuman();
    for(const auto& row:proposed.entries) {
        const auto* body=Exact(world,row.id);
        if(!body || !body[0x88])return false;
        const auto* actor=static_cast<const unsigned char*>(RearBodyOwner(row.id));
        const auto it=probe.rear.find(actor);
        if(!actor || (actor!=human && it==probe.rear.end()))continue;
        const auto created=x.parties.index.emplace(actor,static_cast<unsigned>(x.parties.members.size()));
        const auto member=created.first->second;
        if(created.second) {
            auto& a=x.parties.members.emplace_back();
            if(!Readable(actor,kTeam+4))return false;
            a.life=ObjRef::Of(actor);
            if(!objref::ExistsHeld(a.life) || !a.life.Is(actor) ||
               (it!=probe.rear.end() && it->second.object.Ctrl()!=a.life.Ctrl()))return false;
            a.group=row.island;a.witness=row.id;
            a.hp=At<float>(actor,kHp);a.team=At<int>(actor,kTeam);
            if(!std::isfinite(a.hp))return false;
            for(unsigned i=0;i<3;++i) {
                a.next[i]=At<float>(actor,kPosition+4*i)+by[i];
                if(!std::isfinite(a.next[i]))return false;
            }
            a.retained=it!=probe.rear.end() && it->second.original;
            x.participants+=a.retained;
            const auto* old=active.Find(actor);
            if(old && old->group!=a.group && old->life.Ctrl()==a.life.Ctrl() &&
               objref::ExistsHeld(old->life) && Exact(world,old->witness) && RearBodyOwner(old->witness)==actor)
                ++x.transfers;
        }
        if(x.parties.members[member].group!=row.island || !SavePart(x,world,body,row,member,by))return false;
    }
    for(const auto& pair:probe.rear) {
        const auto& kept=pair.second;
        x.roster+=kept.original;
        if(x.parties.Find(pair.first))continue;
        if(!objref::ExistsHeld(kept.object)) {x.retired+=kept.original;continue;}
        if(!kept.object.Is(pair.first) || !Readable(pair.first,kTeam+4))return false;
        if(kept.object.Obj()[kDead]){x.retired+=kept.original;continue;}
        if(!Mounted(x,world,by,kept.object,kept.original)) {
            if(kept.original)++x.unresolved;
            if(x.epoch<=2)Log("SWTRANSFER_MEMBER epoch=%u original=%d soldier=%d team=%d",
                x.epoch,kept.original ? 1 : 0,IsPlayerClassSoldier(pair.first) ? 1 : 0,At<int>(kept.object.Obj(),kTeam));
        }
    }
    if(!x.participants || x.parts.empty() || x.unresolved || x.participants+x.retired!=x.roster)return false;
    for(std::size_t i=0;i<amount;++i) {
        const auto* core=rounds[i];
        if(!core || reinterpret_cast<std::uintptr_t>(core)<kBulletCore)continue;
        ShiftRound now;
        if(!StreamWorldReadFlying(core-kBulletCore,now) || now.mode!=0)continue;
        ++x.observed;
        const auto id=launched.find(now.object);
        const auto* owner=At<const void*>(core,0x9A8);
        const auto actor=x.parties.index.find(owner);
        if(!Readable(core+0xB80,0x40))return false;
        auto& shell=x.flights.emplace_back();
        shell.life=ObjRef::Of(now.object);
        if(!objref::ExistsHeld(shell.life) || !shell.life.Is(now.object))return false;
        if(actor!=x.parties.index.end()) {
            const auto& a=x.parties.members[actor->second];
            if(owner!=At<const void*>(core,0x740) || a.life.Ctrl()!=At<const void*>(core,0x748) ||
               a.life.Ctrl()!=At<const void*>(core,0x9B0))return false;
            shell.owner=actor->second;
            if(id!=launched.end()) {
                const auto& seed=id->second;
                if(!objref::ExistsHeld(seed.round) || !seed.round.Is(now.object) ||
                   shell.life.Ctrl()!=seed.round.Ctrl() || seed.shooter.Ctrl()!=a.life.Ctrl() ||
                   seed.shooter.ObjPtr()!=owner)return false;
                shell.serial=seed.serial;shell.tracked=true;
            } else ++x.currentOnly;
        } else ++x.independent;
        // A fresh or otherwise unregistered emitter has no launch
        // history. Check the physical round in this movement regardless,
        // without supplying it a fabricated origin or firing epoch.
        x.untagged+=!shell.tracked;
        shell.filters[0]=At<Id>(core,0x890);shell.filters[1]=At<Id>(core,0x894);
        shell.team=At<int>(core,0xA00);
        shell.age=now.age;shell.remaining=now.life;shell.damage=At<float>(core,kCoreDamage);
        for(unsigned axis=0;axis<3;++axis) {
            shell.current[axis]=At<float>(core,0xB80+axis*4)+by[axis];
            shell.previous[axis]=At<float>(core,0xBB0+axis*4)+by[axis];
            if(!std::isfinite(shell.current[axis]+shell.previous[axis]))return false;
        }
        std::memcpy(shell.rates.data(),core+0xB90,shell.rates.size());
        if(!shell.tracked && shell.owner<x.parties.members.size()) {
            InTransit permit;
            permit.round=shell.life;permit.epoch=x.epoch;permit.owner=shell.owner;
            permit.ordinal=x.currentOnly;permit.age=shell.age;permit.deadline=shell.remaining;
            permit.ray=shell.filters[0];permit.shape=shell.filters[1];permit.team=shell.team;permit.damage=shell.damage;
            if(!x.parties.admitted.emplace(now.object,std::move(permit)).second)return false;
        }
    }
    return true;
}
bool Verify(Exchange& x,const unsigned char* world) noexcept {
    for(const auto& a:x.parties.members) {
        if(!Owns(x.parties,a,world) || !a.life.Is(a.life.ObjPtr()) || !Readable(a.life.ObjPtr(),kTeam+4) ||
           a.hp!=At<float>(a.life.Obj(),kHp) || a.team!=At<int>(a.life.Obj(),kTeam) ||
           std::memcmp(a.next,a.life.Obj()+kPosition,sizeof a.next))++x.actorConflicts;
    }
    for(const auto& p:x.parts) {
        const auto* b=Exact(world,p.id);
        const auto& a=x.parties.members[p.owner];
        if(!b || !b[0x88] || At<Id>(b,0x80)!=p.motion || At<Id>(b,0x8C)!=p.filter ||
           RearBodyOwner(p.id)!=a.life.ObjPtr()) {++x.bodyConflicts;continue;}
        const auto* shape=At<const unsigned char*>(b,kBodyShape);
        if(!shape || reinterpret_cast<std::uintptr_t>(shape)!=p.geometry || !Readable(shape,p.box ? 0x60 : 8) || p.box!=(At<const void*>(shape,0)==image+0x18B78C0)) {
            ++x.bodyConflicts;continue;
        }
        if(p.box)for(unsigned i=0;i<8;++i)
            if(i%4!=3 && p.extents[i]!=At<float>(shape,0x40+4*i))++x.poseConflicts;
        for(unsigned i=0;i<3;++i) {
            const double value=double(At<float>(b,0x30+4*i))+At<float>(b,0x40+4*i);
            if(!(std::abs(p.expected[i]-value)<=.000001))++x.poseConflicts;
        }
        if(p.motion) {
            const auto* rates=Rates(world,p.motion);
            if(!rates || std::memcmp(p.rates.data(),rates,p.rates.size()))++x.velocityConflicts;
        }
    }
    for(const auto& f:x.flights) {
        const auto* core=f.life.Obj()+kBulletCore;
        const auto* a=f.owner<x.parties.members.size() ? &x.parties.members[f.owner] : nullptr;
        const auto seed=launched.find(f.life.ObjPtr());
        ShiftRound now;
        if(!objref::ExistsHeld(f.life) || !StreamWorldReadFlying(f.life.Obj(),now) ||
           now.age!=f.age || now.life!=f.remaining || now.mode!=0 ||
           (f.tracked && (seed==launched.end() || seed->second.serial!=f.serial ||
                           seed->second.round.Ctrl()!=f.life.Ctrl())) ||
           !Readable(core+0xB80,0x40) || At<float>(core,kCoreDamage)!=f.damage ||
           At<Id>(core,0x890)!=f.filters[0] || At<Id>(core,0x894)!=f.filters[1] || At<int>(core,0xA00)!=f.team ||
           (a && (At<const void*>(core,0x9A8)!=a->life.ObjPtr() || At<const void*>(core,0x9B0)!=a->life.Ctrl() ||
                  At<const void*>(core,0x740)!=a->life.ObjPtr() || At<const void*>(core,0x748)!=a->life.Ctrl())) ||
           std::memcmp(f.current,core+0xB80,sizeof f.current) || std::memcmp(f.previous,core+0xBB0,sizeof f.previous) ||
           std::memcmp(f.rates.data(),core+0xB90,f.rates.size()))++x.shotConflicts;
    }
    return !x.actorConflicts && !x.bodyConflicts && !x.poseConflicts && !x.velocityConflicts && !x.shotConflicts;
}
bool ExchangeOwned(bool commit,const Directory& proposed,const float* by,unsigned char* const* rounds,
                   std::size_t amount) noexcept {
    const auto* world=World();
    const bool allowed=world && thread==GetCurrentThreadId() && !fault && Eligible() && ObjectQueryWindowIdle() &&
        proposed.frame.scene==session && !proposed.frame.world && proposed.frame.step==originEpoch+1u;
    auto& x=staged;
    if(!commit) {
        ++counts.attempts;
        x={};
        x.epoch=static_cast<unsigned>(proposed.frame.step);
        try {x.prepared=allowed && Prepare(x,proposed,world,by,rounds,amount);}
        catch(...){x.prepared=false;}
        Log("SWTRANSFER prepare epoch=%u groups=%u actors=%zu original=%u bodies=%zu moved=%u active=%u "
            "unbound=%u rounds=%u ready=%d riders=%u unresolved=%u motion=%zu current=%u independent=%u roster=%u retired=%u",
            x.epoch,proposed.count,x.parties.members.size(),x.participants,
            x.parts.size(),x.transfers,x.observed,x.untagged,x.observed-x.untagged,x.prepared ? 1 : 0,
            x.riders,x.unresolved,x.flights.size(),x.currentOnly,x.independent,x.roster,x.retired);
        return x.prepared;
    }
    const bool valid=allowed && x.prepared && x.epoch==proposed.frame.step && Verify(x,world);
    Log("SWTRANSFER apply epoch=%u groups=%u actors=%zu original=%u bodies=%zu moved=%u rounds=%u "
        "actor_faults=%u body_faults=%u pose_faults=%u velocity_faults=%u shot_faults=%u published=%d riders=%u motion=%zu",
        x.epoch,proposed.count,x.parties.members.size(),x.participants,x.parts.size(),x.transfers,x.observed-x.untagged,
        x.actorConflicts,x.bodyConflicts,x.poseConflicts,x.velocityConflicts,x.shotConflicts,valid ? 1 : 0,x.riders,x.flights.size());
    if(valid) {
        ++counts.accepted;
        for(const auto& f:x.flights)if(f.tracked)launched.find(f.life.ObjPtr())->second.carried=x.epoch;
        for(auto& a:x.parties.members){a.hp=0.f;a.next[0]=a.next[1]=a.next[2]=0.f;}
        active=std::move(x.parties);
        counts.switched+=x.transfers;
    } else {++counts.declined;active={};}
    x={};
    return valid;
}
const InTransit* Admitted(const unsigned char* core,const unsigned char* world) noexcept {
    if(!core || reinterpret_cast<std::uintptr_t>(core)<kBulletCore || active.admitted.empty())return nullptr;
    const auto* object=core-kBulletCore;
    const auto found=active.admitted.find(object);
    if(found==active.admitted.end())return nullptr;
    const auto& permit=found->second;
    if(permit.epoch!=originEpoch || permit.owner>=active.members.size() || launched.count(object) ||
       !objref::ExistsHeld(permit.round) || !permit.round.Is(object))return nullptr;
    const auto& a=active.members[permit.owner];
    ShiftRound observed;
    if(!Owns(active,a,world) || !StreamWorldReadFlying(object,observed) || observed.mode!=0 ||
       observed.age<permit.age || observed.life!=permit.deadline || At<int>(core,0xA00)!=permit.team ||
       At<float>(core,kCoreDamage)!=permit.damage || At<Id>(core,0x890)!=permit.ray || At<Id>(core,0x894)!=permit.shape ||
       At<const void*>(core,0x9A8)!=a.life.ObjPtr() || At<const void*>(core,0x9B0)!=a.life.Ctrl() ||
       At<const void*>(core,0x740)!=a.life.ObjPtr() || At<const void*>(core,0x748)!=a.life.Ctrl())return nullptr;
    return &permit;
}
void Expire(const unsigned char* world) noexcept {
    for(auto it=active.admitted.begin();it!=active.admitted.end();) {
        const auto& permit=it->second;
        if(!world || permit.epoch!=originEpoch || !objref::ExistsHeld(permit.round) ||
           permit.owner>=active.members.size() || !objref::ExistsHeld(active.members[permit.owner].life) ||
           !Readable(permit.round.Obj(),kBulletCore+0xB00) || At<int>(permit.round.Obj(),kBulletCore+0xAF8)>=permit.deadline ||
           (At<Id>(permit.round.Obj(),kBulletCore+0xAF4)&1u))it=active.admitted.erase(it);
        else ++it;
    }
}
std::vector<Id> tickets;
bool Inside(const sw::Extent& area,double x,double z) noexcept {
    return area.any && x>=area.lo[0]-sw::kShiftRoom && x<=area.hi[0]+sw::kShiftRoom &&
           z>=area.lo[1]-sw::kShiftRoom && z<=area.hi[1]+sw::kShiftRoom;
}
// Supply the next stock *query* with the transferred physical IDs,
// preserving the game list's order and duplicates. Never hand out a
// partial cohort. The caller retains the untouched game path on any
// changed or external member. Birth and death need no special delay.
bool Bind(const WeakRef& shooter,const double* start,const double* finish,
          const unsigned char* world,const Id* ids,unsigned n,bool census) noexcept {
    const auto& table=priorDirectories[0];
    const auto frame=table.frame;
    if(!originEpoch || frame.step!=originEpoch || frame.scene!=session || frame.world || !table.count)return false;
    if(census)++counts.selections;
    const auto* owner=active.Find(shooter.ObjPtr());
    if(!owner || owner->life.Ctrl()!=shooter.Ctrl() || !Owns(active,*owner,world))return false;
    const auto* source=table.Find(frame,owner->witness);
    if(!source || source->island!=owner->group || source->island>=island::kLimit)return false;
    if(census)++counts.owned;
    const auto& area=table.areas[source->island].bounds;
    if(!Inside(area,start[0],start[2]) || !Inside(area,finish[0],finish[2]))return false;
    tickets.clear();
    try {tickets.reserve(n);}catch(...){return false;}
    for(unsigned i=0;i<n;++i) {
        const auto* actual=Exact(world,ids[i]);
        if(!actual)return false;
        const auto* row=table.Find(frame,ids[i]);
        if(row && actual[0x88]) {
            if(row->island!=source->island)return false;
            float low[3],high[3];
            swshift::AabbOf(reinterpret_cast<const float*>(actual+0x60),low,high);
            if(swshift::Empty(low,high) || !Inside(area,origin.x+low[0],origin.z+low[2]) ||
               !Inside(area,origin.x+high[0],origin.z+high[2]))return false;
            tickets.push_back(row->id);
        } else {
            if(row || actual[0x88])return false;
            const auto* parent=active.Find(RearBodyOwner(ids[i]));
            if(!parent || parent->group!=source->island || !objref::ExistsHeld(parent->life) ||
               !Exact(world,parent->witness) || RearBodyOwner(parent->witness)!=parent->life.ObjPtr())return false;
            tickets.push_back(ids[i]);
        }
    }
    if(!std::equal(tickets.begin(),tickets.end(),ids)){++counts.wrong;return false;}
    return true;
}
bool Select(const Flight& s,const unsigned char* world,const Id* ids,unsigned n,bool census=true) noexcept {
    return Bind(s.shooter,s.from,s.to,world,ids,n,census);
}
void Used(const Flight& s,unsigned n) noexcept {
    ++counts.replayed;
    if(s.carried)++counts.carried;
    if(counts.replayed<=8 || (s.carried && counts.carried<=24)) {
        const auto* owner=active.Find(s.shooter.ObjPtr());
        Log("SWTRANSFER cast epoch=%u fired=%u serial=%u step=%u group=%u witness=%u ids=%u carried=%d",
            s.epoch,s.fired,s.serial,s.step,owner->group,owner->witness,n,s.carried ? 1 : 0);
    }
}
void Reset(bool report) noexcept {
    active={};staged={};std::vector<Id>{}.swap(tickets);
    if(report)Log("SWTRANSFER done attempts=%u accepted=%u declined=%u switched=%u decisions=%u owned=%u "
        "dispatched=%u carried=%u fallback=%u wrong=%u clear=%d",counts.attempts,counts.accepted,counts.declined,
        counts.switched,counts.selections,counts.owned,counts.replayed,counts.carried,
        counts.selections-counts.replayed,counts.wrong,active.members.empty() && active.admitted.empty() && staged.parts.empty() && tickets.empty() ? 1 : 0);
    counts={};
}
} // namespace handoff
