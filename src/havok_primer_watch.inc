// Called only on the game thread after a completed graph, or when
// PrimerDied has just observed the vehicle's native death flag. No
// calls into physics, writes to motion, ray queries or worker logging.
namespace primerwatchdata {
using namespace primerwatch;
Track tracked[64]{};
PartSlots slots[64]{};
unsigned count=0;
std::uintptr_t worldIdentity=0;

void NoteLimit(unsigned body,const Pass& pass) noexcept {
    if(!body)return;
    for(auto& slot:slots)if(!slot.Note(body,pass))break;
}
void Reset() noexcept {
    while(count)slots[--count].Clear();
}

const unsigned char* Body(const unsigned char* world,unsigned id) noexcept {
    const auto i=id&0xFFFFFFu;
    if(!id || i==0xFFFFFFu || i>=At<unsigned>(world,0x40))return nullptr;
    const auto* const bodies=At<const unsigned char*>(world,0x38);
    if(!bodies)return nullptr;
    const auto* const b=bodies+std::size_t{i}*0xB0;
    return At<unsigned>(b,0x50)==id && (At<unsigned>(b,0x54)&3) ? b : nullptr;
}
float Magnitude2(const float* v) noexcept {return v[0]*v[0]+v[1]*v[1]+v[2]*v[2];}
float Relative(const unsigned char* parent,const unsigned char* child,float* out) noexcept {
    float m[16],delta[3];
    std::memcpy(m,parent,sizeof m);
    std::memcpy(delta,child+0x30,sizeof delta);
    for(int j=0;j<3;++j)delta[j]-=m[12+j];
    for(int j=0;j<3;++j)out[j]=delta[0]*m[4*j]+delta[1]*m[4*j+1]+delta[2]*m[4*j+2];
    return Magnitude2(delta);
}
void ReportLeadIn(const Track& track) noexcept {
    for(unsigned ago=Track::kHistory;ago;--ago) {
        if(ago>track.age)continue;
        const auto& h=track.previous[(track.age-ago)%Track::kHistory];
        if(!h.valid || h.age!=track.age-ago)continue;
        Log("PERF PRIMERHISTORY owner=%08X mark=%.0f first_body=%X trigger_age=%u age=%u "
            "mask=%X fraction=%.5f least=%.5f part=%u hub_gap=%.4f tail_gap=%.4f speed=%.2f angular=%.2f "
            "com=%.4f,%.4f,%.4f peer=%X least_peer=%X",track.owner,track.mark,track.ids[0],track.age,h.age,h.mask,
            h.fraction,h.least,h.part,h.hub,h.tail,std::sqrt(h.speed2),std::sqrt(h.spin2),h.com[0],h.com[1],h.com[2],
            h.peer,h.leastPeer);
    }
}
bool Observe(const unsigned char* world,Track& track,Cutoffs cuts={}) noexcept {
    const auto* root=Body(world,track.ids[0]);
    // A killed vehicle can be reported in the same tick as its proxies
    // switch to dynamic. Allow late registration, never follow a new ID.
    if(!root)return track.age<6;
    const auto index=At<unsigned>(root,0x80);
    const auto* const motions=At<const unsigned char*>(world,0x178);
    if(!motions || index>=0x100000u)return track.age<6;
    const auto* const motion=motions+std::size_t{index}*0x80;
    float v[8];
    std::memcpy(v,motion+0x60,sizeof v);
    const auto speed=Magnitude2(v),spin=Magnitude2(v+4);
    const auto* hub=Body(world,track.ids[2]);
    const auto* tail=Body(world,track.ids[7]);
    float local[kBodies][3]{},extent2=0.f;
    if(hub)Relative(root,hub,local[2]);
    if(tail)Relative(root,tail,local[7]);
    const float hubGap=hub ? HingeGap(local[2],0.f,1.5601964f,0.f) : -1.f;
    const float tailGap=tail ? HingeGap(local[7],.4356f,1.6471372f,-7.150039f) : -1.f;
    unsigned events=0;
    const auto& pass=cuts.root;
    const bool report=track.Observe(speed,spin,events,pass.exhausted,hubGap>.05f || tailGap>.05f,
                                    (cuts.mask&0xFEu)!=0,hubGap>1.5f || tailGap>1.5f);
    if(events&(32u|64u))ReportLeadIn(track);
    auto& h=track.previous[track.age%Track::kHistory];
    h.age=track.age;h.mask=cuts.mask;h.part=cuts.part;h.fraction=pass.fraction;h.least=cuts.least;
    h.peer=pass.contacts.peer;h.leastPeer=cuts.leastPeer;
    h.hub=hubGap;h.tail=tailGap;h.speed2=speed;h.spin2=spin;
    std::memcpy(h.com,motion+0x10,sizeof h.com);
    h.valid=true;
    if(!report)return true;
    float center[3],bladeGap=-1.f,wheelGap=-1.f,travel=0.f;
    std::memcpy(center,root+0x30,sizeof center);
    unsigned live=1;
    for(unsigned i=1;i<kBodies;++i) {
        const auto* part=i==2 ? hub : i==7 ? tail : Body(world,track.ids[i]);
        if(!part)continue;
        live|=1u<<i;
        const auto range=i==2 || i==7 ? Magnitude2(local[i]) : Relative(root,part,local[i]);
        if(range>extent2)extent2=range;
        if(i==1)wheelGap=WheelGap(local[i],travel);
        if(i>=3 && i<=6 && hub) {
            constexpr float r=.51584369f,offset[][2]={{0.f,r},{-r,0.f},{0.f,-r},{r,0.f}};
            float blade[3];
            Relative(hub,part,blade);
            const float gap=HingeGap(blade,offset[i-3][0],0.f,offset[i-3][1]);
            if(gap>bladeGap)bladeGap=gap;
        }
    }
    Log("PERF PRIMERMOTION owner=%08X mark=%.0f first_body=%X age=%u events=%u quality=%u flags=%X "
        "xyz=%.3f,%.3f,%.3f velocity=%.2f,%.2f,%.2f speed=%.2f angular=%.2f live=%X span=%.3f "
        "limit_steps=%u exhausted_at=%u fraction=%.5f hub_gap=%.4f tail_gap=%.4f blade_gap=%.4f wheel_gap=%.4f slide=%.4f "
        "mask=%X least=%.5f part=%u consecutive=%u com=%.4f,%.4f,%.4f lookahead=%.4f peer=%X least_peer=%X",
        track.owner,track.mark,track.ids[0],track.age,events,unsigned(root[0x89]),At<unsigned>(root,0x54),
        center[0],center[1],center[2],v[0],v[1],v[2],std::sqrt(speed),std::sqrt(spin),live,std::sqrt(extent2),
        track.limits,pass.limit,pass.fraction,hubGap,tailGap,bladeGap,wheelGap,travel,
        cuts.mask,cuts.least,cuts.part,track.consecutive,h.com[0],h.com[1],h.com[2],At<float>(root,0x3C),h.peer,h.leastPeer);
    if(!track.age || events) {
        unsigned filters[kBodies]{};
        for(unsigned i=0;i<kBodies;++i) {
            if(const auto* part=Body(world,track.ids[i]))filters[i]=At<unsigned>(part,0x8C);
        }
        const auto& c=pass.contacts;
        const auto* peer=Body(world,c.peer);
        const auto* shape=peer ? At<const unsigned char*>(peer,0x78) : nullptr;
        Log("PERF PRIMERFILTER owner=%08X mark=%.0f first_body=%X age=%u live=%X "
            "filters=%X,%X,%X,%X,%X,%X,%X,%X peer=%X peer_part=%d other_peer=%X other_part=%d "
            "peer_key=%X self_key=%X matched=%u scanned=%u partial=%d peer_flags=%X peer_shape=%u peer_filter=%X "
            "least_peer=%X least_peer_part=%d",track.owner,track.mark,track.ids[0],track.age,live,
            filters[0],filters[1],filters[2],filters[3],filters[4],filters[5],filters[6],filters[7],
            c.peer,castcontact::PeerPart(track.ids,kBodies,c.peer),c.other,castcontact::PeerPart(track.ids,kBodies,c.other),
            c.peerKey,c.selfKey,c.matched,c.scanned,c.partial ? 1 : 0,peer ? At<unsigned>(peer,0x54) : 0u,
            shape ? unsigned(shape[0x18]) : 0xffu,peer ? At<unsigned>(peer,0x8C) : 0u,
            cuts.leastPeer,castcontact::PeerPart(track.ids,kBodies,cuts.leastPeer));
    }
    if(track.age<=1 || events)
        Log("PERF PRIMERPARTS owner=%08X first_body=%X age=%u local=%.3f,%.3f,%.3f/%.3f,%.3f,%.3f/"
            "%.3f,%.3f,%.3f/%.3f,%.3f,%.3f/%.3f,%.3f,%.3f/%.3f,%.3f,%.3f/%.3f,%.3f,%.3f",
            track.owner,track.ids[0],track.age,local[1][0],local[1][1],local[1][2],local[2][0],local[2][1],local[2][2],
            local[3][0],local[3][1],local[3][2],local[4][0],local[4][1],local[4][2],local[5][0],local[5][1],local[5][2],
            local[6][0],local[6][1],local[6][2],local[7][0],local[7][1],local[7][2]);
    return track.age<kLastStep;
}
bool SameWorld(const unsigned char* world) noexcept {
    return world && At<const void*>(world,0x20)==image+0x18BC9C0;
}
void Step(void* context) noexcept {
    __try {
        const auto* world=At<const unsigned char*>(context,0x58);
        if(!SameWorld(world) || worldIdentity!=reinterpret_cast<std::uintptr_t>(world)){Reset();return;}
        for(unsigned i=count;i-->0;) {
            ++tracked[i].age;
            if(!Observe(world,tracked[i],slots[i].Take(tracked[i].ids))) {
                tracked[i]=tracked[--count];
                slots[count].Clear();
                if(i!=count)slots[i].Set(tracked[i].ids);
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){Reset();}
}
void Begin(unsigned owner,float mark,const unsigned (&ids)[kBodies]) noexcept {
    __try {
        const auto* system=At<const unsigned char*>(image,0x20B2958);
        const auto* world=system ? At<const unsigned char*>(system,0x68) : nullptr;
        if(!SameWorld(world))return;
        if(worldIdentity!=reinterpret_cast<std::uintptr_t>(world)) {
            Reset();worldIdentity=reinterpret_cast<std::uintptr_t>(world);
        }
        if(!ids[0] || (ids[0]&0xFFFFFFu)==0xFFFFFFu || count>=std::size(tracked))return;
        auto& t=tracked[count];
        t={};t.owner=owner;t.mark=mark;
        std::memcpy(t.ids,ids,sizeof t.ids);
        if(Observe(world,t))slots[count++].Set(ids);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
} // namespace primerwatchdata
