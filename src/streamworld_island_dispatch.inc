// Only handles the two synchronous native argument loads enclosed by
// a matching real Build. The jobs own their own arrays of body pointers.
// Keep the previous ordering (including duplicates); a shape sweep can
// affect several targets, and equal-fraction ray ties use native order.
namespace loading {
struct Counters {
    unsigned offers=0,issued=0,loaded=0,ray=0,ball=0,carried=0,full=0,reduced=0,removed=0;
    unsigned verified=0,blocked=0,errors=0,unclaimed=0,changed=0,peak=0;
    unsigned clear=0,terrain=0,high=0,miss=0,extra=0,continued=0;
    bool halted=false;
};
Counters counts;
struct Receipt {
    bool active=false,carried=false;
    unsigned group=0,serial=0,step=0;
    Id witness=sw::kNoBodyId;
    std::array<Id,20> state{};
    bool clear=false;
    unsigned admission=0;
    int firstAge=-1,actualAge=-1;
};
Receipt current;
std::array<Id,20> State(const unsigned char* core) noexcept {
    std::array<Id,20> words{};
    words[0]=At<Id>(core,kCoreDamage);words[1]=At<Id>(core,0xA08);
    words[2]=At<Id>(core,0xAF4);words[3]=At<Id>(core,0xAF8);
    std::memcpy(words.data()+4,core+0xB80,64);
    return words;
}
bool Command(const Emission& r,const unsigned char* world) noexcept {
    const auto* core=r.core;
    const auto* cmd=r.command;
    if(!world || !r.wrapper || !Readable(r.wrapper,0x60) || At<const void*>(r.wrapper,0x58)!=world ||
       !core || !Readable(core,0xBC5) || !core[0x8C1] || !r.count || r.count>kMostIds ||
       !cmd || !Readable(cmd,r.sphere ? 0xB0 : 0x70) || !r.ids || !Readable(r.ids,r.count*sizeof(Id)))return false;
    const auto input=r.sphere ? 0x80u : 0x40u;
    const auto list=r.sphere ? 0x8D8u : 0x8C8u;
    if(r.ids!=At<const Id*>(core,list) || r.count!=At<Id>(core,list+8) ||
       std::memcmp(cmd+input,core+0x8A0,32) || At<Id>(cmd,input+0x20)!=At<Id>(core,r.sphere ? 0x894 : 0x890))return false;
    if(!r.sphere)return core[0x8C0] && At<const void*>(cmd,0x10)==core+0x8F0;
    const auto* shape=sphere::Shape(core,At<float>(core,0xBE0));
    return shape && At<const void*>(cmd,0x40)==shape && At<Id>(cmd,0xA4)==0x32 &&
           At<const void*>(cmd,0x10)==At<const void*>(core,0x990);
}
bool AboveFloor(const unsigned char* world,const direct::scan::Request& query,Id id) noexcept {
    const auto* body=Exact(world,id);
    if(!body || !(At<Id>(body,kBodyFlags)&1u))return false;
    for(const auto& block:blocks)if(block.resolved && block.bodyId==id) {
        if(!block.live || !block.storage || !Readable(block.storage,sw::kSamples*sw::kSamples*sizeof(std::uint16_t)))return false;
        ++counts.terrain;
        Key cell;
        if(!Destination(world,id,cell) || cell!=block.at)return false;
        for(unsigned i=0;i<3;++i)for(unsigned j=0;j<3;++j)
            if(At<float>(body,i*16+j*4)!=(i==j ? 1.f : 0.f))return false;
        float a[3],b[3];
        for(unsigned i=0;i<3;++i) {
            const float offset=i==1 ? 0.f : At<float>(body,kBodyPos+4*i);
            a[i]=query.start[i]-offset;b[i]=query.finish[i]-offset;
        }
        return sw::dispatch::Above(block.storage,block.bodyY,a,b);
    }
    return false;
}
bool Same(const direct::scan::Hit& a,const direct::scan::Hit& b) noexcept {
    return a.id==b.id && (a.id==sw::kNoBodyId || (direct::scan::SameFace(a,b) &&
           a.fraction==b.fraction && !std::memcmp(a.point,b.point,sizeof a.point)));
}
unsigned Continue(const Emission& r,Id* out,const unsigned char* world) noexcept {
    const auto* permit=handoff::Admitted(r.core,world);
    if(!permit)return 0;
    const auto& sender=handoff::active.members[permit->owner];
    const auto* all=At<const Id*>(r.core,0x818);
    const unsigned size=At<unsigned>(r.core,0x820);
    if(!all || !size || size>kMostIds || !Readable(all,size*sizeof(Id)) ||
       !sw::dispatch::Ordered(all,size,r.ids,r.count))return 0;
    const auto offset=r.sphere ? 0x80u : 0x40u;
    const double base[]={origin.x,origin.y,origin.z};
    double a[3],b[3];
    for(unsigned i=0;i<3;++i) {
        a[i]=base[i]+At<float>(r.command,offset+i*4);
        b[i]=base[i]+At<float>(r.command,offset+16+i*4);
    }
    // Without an observed birth, never apply the terrain clearance
    // shortcut. Use the current live ownership and every checked ID.
    if(!handoff::Bind(sender.life,a,b,world,r.ids,r.count,false) || !ObjectQueryWindowIdle() ||
       handoff::tickets.size()!=r.count || !Command(r,world))return 0;
    std::copy(handoff::tickets.begin(),handoff::tickets.end(),out);
    current={true,false,sender.group,0,r.step,sender.witness,State(r.core)};
    current.admission=permit->ordinal;
    current.firstAge=permit->age;current.actualAge=At<int>(r.core,0xAF8);
    ++counts.issued;
    counts.peak=(std::max)(counts.peak,r.count);
    return r.count;
}
unsigned Select(const Emission& r,Id* out) noexcept {
    ++counts.offers;
    const auto* world=World();
    if(current.active || counts.halted || !ObjectQueryWindowIdle() || !Command(r,world))return 0;
    for(unsigned i=0;i<used;++i) {
        const auto& s=batch[i];
        if(s.step!=r.step || !s.round.ObjPtr() || r.core!=s.round.Obj()+kBulletCore || !Live(s,r.core))continue;
        if(!sw::dispatch::Ordered(s.offered.data(),static_cast<unsigned>(s.offered.size()),r.ids,r.count) ||
           !handoff::Select(s,world,r.ids,r.count,false))return 0;
        const auto* actor=handoff::active.Find(s.shooter.ObjPtr());
        if(!actor || handoff::tickets.size()!=r.count)return 0;
        const auto* request=handoff::tickets.data();
        unsigned kept=0;
        direct::scan::Request ray;
        if(!r.sphere) {
            std::memcpy(ray.start,r.command+0x40,12);std::memcpy(ray.finish,r.command+0x50,12);
            ray.filter=At<Id>(r.command,0x60);
            counts.extra+=At<Id>(r.command,0x64)!=0;
        }
        for(unsigned j=0;j<r.count;++j) {
            const auto id=request[j];
            // Never truncate shape hits, actors or buildings. Only a
            // published pool tile can pass this elevation proof. Pair
            // the proof with a real no-contact result on the same ID.
            if(!r.sphere && At<Id>(r.command,0x64)==0 && AboveFloor(world,ray,id)) {
                ++counts.high;
                direct::scan::Hit check;
                if(!direct::Stock(world,ray,&id,1,check))return 0;
                if(check.id==sw::kNoBodyId){++counts.miss;continue;}
            }
            out[kept++]=id;
        }
        // 0x11AA620 first clears the command count. The native task
        // 0x11AA7D0 forwards zero to 0x11A7807, which returns without
        // reading a previous body. 0x23873F and 0x234D20 also preserve
        // the empty ray and leave the following shape sweep untouched.
        const bool empty=!kept && !r.sphere;
        if(!empty && !sw::dispatch::Ordered(r.ids,r.count,out,kept))return 0;
        if(kept!=r.count) {
            direct::scan::Hit full,selected;
            if(!direct::Stock(world,ray,r.ids,r.count,full) ||
               (kept && !direct::Stock(world,ray,out,kept,selected)) ||
               !Same(full,selected)){++counts.blocked;return 0;}
        }
        if(world!=World() || !ObjectQueryWindowIdle() || !Command(r,world))return 0;
        current={true,s.carried,actor->group,s.serial,s.step,actor->witness,State(r.core)};
        current.clear=empty;
        ++counts.issued;counts.verified+=kept!=r.count;
        counts.peak=(std::max)(counts.peak,r.count);
        return empty ? kVerifiedEmpty : kept;
    }
    if(const auto resumed=Continue(r,out,world))return resumed;
    ++counts.unclaimed;
    return 0;
}
unsigned Route(const Emission& r,Id* out) noexcept {
    if(!TryAcquireSRWLockShared(&lock))return 0;
    const unsigned result=out && GetCurrentThreadId()==thread && !fault && Eligible() &&
        islandprobe::installed.load(std::memory_order_acquire) ? Select(r,out) : 0;
    ReleaseSRWLockShared(&lock);
    return result;
}
bool Retained(const Emission& r,const Id* sent,unsigned n) noexcept {
    const auto* world=World();
    if(!current.active || current.step!=r.step || !Command(r,world) ||
       (current.clear ? (r.sphere || n!=0) : !sw::dispatch::Ordered(r.ids,r.count,sent,n)) ||
       At<Id>(r.command,0x38)!=n ||
       (At<Id>(r.command,0x3C)&0x3FFFFFFFu)<n)return false;
    const auto* storage=At<const unsigned char*>(r.command,0x30);
    if((n && (!storage || !Readable(storage,n*8))) || storage==reinterpret_cast<const unsigned char*>(sent) ||
       storage==reinterpret_cast<const unsigned char*>(r.ids))return false;
    for(unsigned i=0;i<n;++i) {
        const auto* body=Exact(world,sent[i]);
        if(!body || At<const void*>(storage,i*8)!=body)return false;
    }
    if(current.admission) {
        const auto* permit=handoff::Admitted(r.core,world);
        if(!permit || permit->ordinal!=current.admission || n!=r.count || !std::equal(sent,sent+n,r.ids))return false;
    }
    if(current.state!=State(r.core)){++counts.changed;return false;}
    return true;
}
void Loaded(const Emission& r,const Id* sent,unsigned n) noexcept {
    if(!TryAcquireSRWLockShared(&lock))return;
    if(GetCurrentThreadId()==thread) {
        const bool checked=Eligible() && !fault && Retained(r,sent,n);
        if(!checked){++counts.errors;counts.halted=true;}
        ++counts.loaded;counts.clear+=current.clear;
        counts.carried+=current.carried;
        counts.ball+=r.sphere;counts.ray+=!r.sphere;
        counts.full+=n==r.count;counts.reduced+=n<r.count;counts.removed+=r.count-n;
        if(current.admission) {
            if(++counts.continued<=12 || !checked)
                Log("SWDISPATCH transfer epoch=%u token=%u step=%u group=%u witness=%u sphere=%d source=%u "
                    "command=%u first_age=%d current_age=%d checked=%d",originEpoch,current.admission,current.step,
                    current.group,current.witness,r.sphere ? 1 : 0,r.count,n,current.firstAge,current.actualAge,checked ? 1 : 0);
        } else if(!checked || counts.loaded-counts.continued<=8 || (n<r.count && counts.reduced<=16) || (current.carried && counts.carried<=8))
            Log("SWDISPATCH load epoch=%u serial=%u step=%u group=%u witness=%u sphere=%d carried=%d "
                "source=%u command=%u checked=%d clear=%d",originEpoch,current.serial,current.step,current.group,
                current.witness,r.sphere ? 1 : 0,current.carried ? 1 : 0,r.count,n,checked ? 1 : 0,current.clear ? 1 : 0);
        current={};
    }
    ReleaseSRWLockShared(&lock);
}
void Stop() noexcept {
    if(islandprobe::installed.load(std::memory_order_acquire))
        Log("SWDISPATCH done offers=%u issued=%u loaded=%u ray=%u sphere=%u carried=%u full=%u reduced=%u "
            "removed=%u verified=%u blocked=%u errors=%u changed=%u unclaimed=%u peak=%u pending=%d "
            "empty=%u ground=%u above=%u no_hit=%u extra=%u continued=%u",
            counts.offers,counts.issued,counts.loaded,counts.ray,counts.ball,counts.carried,counts.full,counts.reduced,
            counts.removed,counts.verified,counts.blocked,counts.errors,counts.changed,counts.unclaimed,counts.peak,
            current.active ? 1 : 0,counts.clear,counts.terrain,counts.high,counts.miss,counts.extra,counts.continued);
    current={};counts={};
}
} // namespace loading
