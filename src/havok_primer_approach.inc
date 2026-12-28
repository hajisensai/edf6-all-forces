// Called after a completed graph on the game thread, except the root
// lookup and sweep publication made by the existing timed worker hook.
// Never retain a wrapper, shape, actor, world or body pointer.
namespace approach {
struct Counterpart {
    unsigned id=0,owner=0,table=0;
    Trail poses{};
};
Counterpart targets[64]{};
std::uint64_t step=0;
RootIndex roots{};
std::atomic<unsigned> stage{2};
std::atomic<std::uint64_t> sweeps[RootIndex::kCapacity]{};
static_assert(std::size(slots)==RootIndex::kCapacity);

void Arm(unsigned index) noexcept {
    const auto& t=tracked[index];
    slots[index].Set(t.ids);
    sweeps[index].store(0,std::memory_order_relaxed);
    roots.Add(t.ids[0],index);
}
void Disarm(unsigned index) noexcept {
    roots.Remove(tracked[index].ids[0],index);
    slots[index].Clear();
}
void ClearTargets() noexcept {for(auto& v:targets)v.id=0;}
unsigned Lookup(unsigned id) noexcept {
    auto bits=roots.Candidates(id);
    for(unsigned i=0;bits;++i,bits>>=1)
        if((bits&1) && slots[i].parts[0].value.load(std::memory_order_relaxed)>>32==id)return i;
    return RootIndex::kCapacity;
}

bool Snapshot(const unsigned char* world,const unsigned char* b,Trail& poses,Sweep sweep={}) noexcept {
    if(!b)return false;
    const auto index=At<unsigned>(b,0x80);
    const auto* motions=At<const unsigned char*>(world,0x178);
    if(!motions || !index || index>=At<unsigned>(world,0x180) || index>=0x100000u)return false;
    const auto* m=motions+std::size_t{index}*0x80;
    Approach r{};
    r.id=At<unsigned>(b,0x50);
    if(At<unsigned>(m,0x48)!=r.id)return false;
    r.step=step;r.motion=index;r.sweep=sweep;
    r.flags=At<unsigned>(b,0x54);r.quality=b[0x89];r.material=At<unsigned short>(b,0x8A);
    r.filter=At<unsigned>(b,0x8C);
    const auto* filter=At<const unsigned char*>(world,0x4D8);
    if(filter && At<const void*>(filter,0)==image+0x18BBFC0) {
        r.known=true;
        r.layers=At<unsigned>(filter,0x24+4*(r.filter&31));
    }
    std::memcpy(r.transform,b,sizeof r.transform);
    std::memcpy(r.linear,m+0x60,sizeof r.linear);
    std::memcpy(r.angular,m+0x70,sizeof r.angular);
    // 0xE53A54 and 0xE84797: max XYZ, min ZXY; six floats, not
    // the split-coordinate low word at +40 or a quantized AABB.
    std::memcpy(r.box,b+0x60,sizeof r.box);
    const auto i=r.id&0xffffffu;
    const auto* old=At<const unsigned char*>(world,0x80);
    if(old && i<=At<unsigned>(world,0x5C)) {
        std::memcpy(r.previous,old+std::size_t{i}*24,sizeof r.previous);r.prior=true;
    }
    poses.Record(r);
    return true;
}

// 0x4C7332 passes MovingFortress + B00 to 0x6ED800. The existing
// vehicle tail call 0x62E81A passes Vehicle + 1320. The same
// ordered sync sites supply the live container on the game thread.
void Register(const unsigned char* container,bool vehicle) noexcept {
    if(!count || !container)return;
    __try {
        if(At<std::size_t>(container,0x88)!=(vehicle ? kBodies : 77u))return;
        const auto* owner=container-(vehicle ? 0x1320 : 0xB00);
        const unsigned table=vehicle ? 0x17DB238u : 0x17C6900u;
        if(At<const void*>(owner,0)!=image+table)return;
        if(vehicle) {
            const float mark=At<float>(owner,0x162C);
            if(owner[0x2E8] || (mark!=7012.f && mark!=7013.f && mark!=7031.f && mark!=7032.f && mark!=7033.f))return;
        }
        const auto* parts=At<const unsigned char*>(container,0x78);
        const auto* wrapper=parts ? At<const unsigned char*>(parts,0x50) : nullptr;
        const auto* holder=wrapper ? At<const unsigned char*>(wrapper,0x100) : nullptr;
        const auto* world=holder ? At<const unsigned char*>(holder,0x58) : nullptr;
        if(!world || reinterpret_cast<std::uintptr_t>(world)!=worldIdentity)return;
        const auto id=At<unsigned>(wrapper,0xF0);
        if(!id || (id&0xffffffu)==0xffffffu)return;
        Counterpart* empty=nullptr;
        for(auto& v:targets) {
            if(v.id==id)return;
            if(!v.id && !empty)empty=&v;
        }
        const auto* b=Body(world,id);
        if(!empty || !b || !(At<unsigned>(b,0x54)&4) || CollisionOwner(world,id&0xffffffu)!=owner)return;
        *empty={id,static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(owner)),table};
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
void SampleTargets(const unsigned char* world) noexcept {
    ++step;
    for(auto& v:targets)if(v.id) {
        const auto* b=Body(world,v.id);
        const auto* owner=b ? CollisionOwner(world,v.id&0xffffffu) : nullptr;
        if(!owner || static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(owner))!=v.owner ||
           At<const void*>(owner,0)!=image+v.table || !(At<unsigned>(b,0x54)&4) ||
           !Snapshot(world,b,v.poses))v.id=0;
    }
}

void Row(const Track& track,unsigned peer,unsigned ago,const Approach& r,bool self) noexcept {
    const auto* p=r.transform;
    const auto* v=r.linear;
    const auto* w=r.angular;
    const auto* b=r.box;
    const auto* a=r.previous;
    const auto& s=r.sweep;
    Log("PERF PRIMERAPPROACH owner=%08X first_body=%X age=%u peer=%X ago=%u step=%llu side=%s "
        "id=%X motion=%u flags=%X quality=%u material=%u filter=%X known=%d layers=%X phase=%u called=%d passes=%u checked=%d "
        "partial=%d exhausted=%d contact=%X xyz=%.9g,%.9g,%.9g "
        "axes=%.9g,%.9g,%.9g/%.9g,%.9g,%.9g/%.9g,%.9g,%.9g "
        "v=%.9g,%.9g,%.9g w=%.9g,%.9g,%.9g box=%.9g,%.9g,%.9g,%.9g,%.9g,%.9g "
        "prior=%d previous=%.9g,%.9g,%.9g,%.9g,%.9g,%.9g",track.owner,track.ids[0],track.age,peer,ago,
        static_cast<unsigned long long>(r.step),self ? "self" : "peer",r.id,r.motion,r.flags,r.quality,r.material,
        r.filter,int(r.known),r.layers,s.phase,int(s.called),s.iterations,int(s.checked),int(s.partial),int(s.exhausted),s.peer,p[12],p[13],p[14],
        p[0],p[1],p[2],p[4],p[5],p[6],p[8],p[9],p[10],v[0],v[1],v[2],w[0],w[1],w[2],
        b[4],b[5],b[3],b[0],b[1],b[2],int(r.prior),a[4],a[5],a[3],a[0],a[1],a[2]);
}
void Report(Track& track,unsigned peer) noexcept {
    if(!peer || track.trail.reported || castcontact::PeerPart(track.ids,kBodies,peer)!=-1)return;
    const Trail* other=nullptr;
    for(const auto& v:targets)if(v.id==peer){other=&v.poses;break;}
    if(!other)for(unsigned i=0;i<count;++i)if(tracked[i].ids[0]==peer){other=&tracked[i].trail;break;}
    // A terrain or incidental prop contact must never consume the
    // one full history reserved for a matched moving counterpart.
    if(!other)return;
    track.trail.reported=true;
    for(unsigned ago=Trail::kLead;ago;--ago) {
        if(ago>track.age || ago>step)continue;
        if(const auto* self=track.trail.Find(track.ids[0],step-ago)) {
            Row(track,peer,ago,*self,true);
            if(const auto* p=other->Find(peer,step-ago))Row(track,peer,ago,*p,false);
        }
    }
}
} // namespace approach
