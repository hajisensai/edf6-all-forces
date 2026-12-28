// Called only on the game thread after a completed graph, or when
// PrimerDied has just observed the vehicle's native death flag. No
// calls into physics, writes to motion, ray queries or worker logging.
namespace primerwatchdata {
using namespace primerwatch;
HistoryStore histories;
PartSlots slots[RootIndex::kCapacity]{};
unsigned count=0;
std::uintptr_t worldIdentity=0;

void NoteLimit(unsigned body,const Pass& pass) noexcept {
    if(!body)return;
    for(auto& slot:slots)if(!slot.Note(body,pass))break;
}

const unsigned char* Body(const unsigned char* world,unsigned id) noexcept {
    const auto i=id&0xFFFFFFu;
    if(!id || i==0xFFFFFFu || i>=At<unsigned>(world,0x40))return nullptr;
    const auto* const bodies=At<const unsigned char*>(world,0x38);
    if(!bodies)return nullptr;
    const auto* const b=bodies+std::size_t{i}*0xB0;
    return At<unsigned>(b,0x50)==id && (At<unsigned>(b,0x54)&3) ? b : nullptr;
}
#include "havok_primer_approach.inc"

void Reset() noexcept {
    while(count)approach::Disarm(--count);
    histories.Clear();
    worldIdentity=0;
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
// Keep the original hkHalf high words and enough digits to round-trip
// the motion vectors. In the full-cast path 0xEC4F1A..0xEC503D writes
// angular XYZ and linear ZXY displacement per step to +28/+34.
// 0xEC4F80..9A scatters linear XY to +38/+3C. Point velocity
// (0xDF6A50) instead uses the final +60/+70 values. Sample both; do
// not substitute either set of values in the solver.
void Kinematics(const unsigned char* world,const Track& track,unsigned part,
                const unsigned char* body,bool peer,const Capture* capture=nullptr) noexcept {
    __try {
        const auto index=At<unsigned>(body,0x80);
        const auto* motions=At<const unsigned char*>(world,0x178);
        if(!motions || !index || index>=At<unsigned>(world,0x180) || index>=0x100000u)return;
        const auto* motion=motions+std::size_t{index}*0x80;
        float q[4],v[8],integrated[6],point[3];
        double center[3];
        unsigned short inv[4];
        std::memcpy(q,motion,sizeof q);std::memcpy(center,motion+0x10,sizeof center);
        std::memcpy(integrated,motion+0x28,sizeof integrated);std::memcpy(inv,motion+0x40,sizeof inv);
        std::memcpy(v,motion+0x60,sizeof v);std::memcpy(point,body+0x30,sizeof point);
        char before[160]{};
        if(capture && capture->status.called) {
            const auto* a=capture->linear;
            const auto* b=capture->angular;
            std::snprintf(before,sizeof before," cast_phase=%u cast_v=%.9g,%.9g,%.9g cast_w=%.9g,%.9g,%.9g",
                          capture->status.phase,a[0],a[1],a[2],b[0],b[1],b[2]);
        }
        Log("PERF PRIMERKIN owner=%08X mark=%.0f first_body=%X age=%u part=%u side=%s id=%X motion=%u "
            "root=%X flags=%X dt=%.9g origin=%.9g,%.9g,%.9g com=%.17g,%.17g,%.17g q=%.9g,%.9g,%.9g,%.9g "
            "inverse=%04X,%04X,%04X,%04X v=%.9g,%.9g,%.9g w=%.9g,%.9g,%.9g "
            "step_v=%.9g,%.9g,%.9g step_w=%.9g,%.9g,%.9g step_order=xyz%s",
            track.owner,track.mark,track.ids[0],track.age,part,peer ? "peer" : "self",At<unsigned>(body,0x50),index,
            At<unsigned>(motion,0x48),At<unsigned>(body,0x54),At<float>(world,0x560),point[0],point[1],point[2],
            center[0],center[1],center[2],q[0],q[1],q[2],q[3],unsigned(inv[0]),unsigned(inv[1]),unsigned(inv[2]),
            unsigned(inv[3]),v[0],v[1],v[2],v[4],v[5],v[6],integrated[4],integrated[5],integrated[3],
            integrated[0],integrated[1],integrated[2],before);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
// Contact IDs and keys are captured in the native worker's event.
// Resolve a peer only after graph completion, using its complete ID.
// The two transforms below are the post-step poses, not TOI poses.
void ReportPeer(const unsigned char* world,const Track& track,unsigned part,
                const castcontact::Contacts& c) noexcept {
    if(!c.peer || part>=kBodies)return;
    __try {
        const auto* peer=Body(world,c.peer);
        const auto* self=Body(world,track.ids[part]);
        if(!peer || !self)return;
        Kinematics(world,track,part,peer,true);
        const auto* shape=At<const unsigned char*>(peer,0x78);
        const auto* owner=CollisionOwner(world,c.peer&0xFFFFFFu);
        const auto vt=owner ? At<std::uintptr_t>(owner,0)-reinterpret_cast<std::uintptr_t>(image) : 0u;
        const auto index=At<unsigned>(peer,0x80);
        const auto* motions=At<const unsigned char*>(world,0x178);
        float p[16],s[16],speed[8]{},box[8]{},local[3];
        std::memcpy(p,peer,sizeof p);std::memcpy(s,self,sizeof s);
        Relative(peer,self,local);
        if(motions && index && index<0x100000u)std::memcpy(speed,motions+std::size_t{index}*0x80+0x60,sizeof speed);
        const bool compound=shape && shape[0x18]==11;
        if(compound)std::memcpy(box,shape+0x70,sizeof box);
        unsigned first=0,n=0,mode=0;
        if(vt==0x17C6900) {
            // MovingFortress constructor 0x4C130F. Its hull and hatches
            // belong to the ragdoll at +0xB00. Record the actual root ID.
            n=static_cast<unsigned>(At<std::size_t>(owner,0xB88));
            const auto* parts=At<const unsigned char*>(owner,0xB78);
            if(parts && n && n<1024) {
                if(const auto* w=At<const unsigned char*>(parts,0x50))first=At<unsigned>(w,0xF0);
            }
            mode=At<unsigned>(owner,0x1A8C);
        }
        Log("PERF PRIMERPEER owner=%08X mark=%.0f first_body=%X age=%u part=%u body=%X peer=%X "
            "self_key=%X peer_key=%X peer_owner=%08X vt=%X peer_root=%X parts=%u mode=%u flags=%X filter=%X "
            "shape=%u key_bits=%u estimated_keys=%u lo=%.3f,%.3f,%.3f hi=%.3f,%.3f,%.3f "
            "xyz=%.4f,%.4f,%.4f axes=%.6f,%.6f,%.6f/%.6f,%.6f,%.6f/%.6f,%.6f,%.6f "
            "velocity=%.3f,%.3f,%.3f local_spin=%.4f,%.4f,%.4f relative=%.4f,%.4f,%.4f "
            "self_xyz=%.4f,%.4f,%.4f self_axes=%.6f,%.6f,%.6f/%.6f,%.6f,%.6f/%.6f,%.6f,%.6f "
            "event10=%.4f,%.4f,%.4f event20=%.5f,%.5f,%.5f",
            track.owner,track.mark,track.ids[0],track.age,part,track.ids[part],c.peer,c.selfKey,c.peerKey,
            static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(owner)),vt<contactImageSize ? unsigned(vt) : 0u,
            first,n,mode,At<unsigned>(peer,0x54),At<unsigned>(peer,0x8C),shape ? unsigned(shape[0x18]) : 0xffu,
            shape ? unsigned(shape[0x1C]) : 0u,compound ? At<unsigned>(shape,0x98) : 0u,
            box[0],box[1],box[2],box[4],box[5],box[6],p[12],p[13],p[14],p[0],p[1],p[2],p[4],p[5],p[6],p[8],p[9],p[10],
            speed[0],speed[1],speed[2],speed[4],speed[5],speed[6],local[0],local[1],local[2],
            s[12],s[13],s[14],s[0],s[1],s[2],s[4],s[5],s[6],s[8],s[9],s[10],
            c.hit[0],c.hit[1],c.hit[2],c.normal[0],c.normal[1],c.normal[2]);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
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
bool Observe(const unsigned char* world,Track& track,Cutoffs cuts={},Capture capture={}) noexcept {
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
    // The first moving counterpart may follow an earlier terrain hit.
    // Keep its endpoint even when no ordinary checkpoint was due.
    const bool approachReported=pass.exhausted && approach::Report(track,pass.contacts.peer);
    if(track.age)approach::Snapshot(world,root,track.trail,capture.status);
    const bool report=track.Observe(speed,spin,events,pass.exhausted,hubGap>.05f || tailGap>.05f,
                                    (cuts.mask&0xFEu)!=0,hubGap>1.5f || tailGap>1.5f);
    if(events&(32u|64u))ReportLeadIn(track);
    auto& h=track.previous[track.age%Track::kHistory];
    h.age=track.age;h.mask=cuts.mask;h.part=cuts.part;h.fraction=pass.fraction;h.least=cuts.least;
    h.peer=pass.contacts.peer;h.leastPeer=cuts.leastPeer;
    h.hub=hubGap;h.tail=tailGap;h.speed2=speed;h.spin2=spin;
    std::memcpy(h.com,motion+0x10,sizeof h.com);
    h.valid=true;
    if(!report && !approachReported)return true;
    float center[3],bladeGap=-1.f,wheelGap=-1.f,travel=0.f;
    std::memcpy(center,root+0x30,sizeof center);
    const bool showFilters=!track.age || events || track.age==900 || track.age==kLastStep;
    // At most four full snapshots per tracked death. Otherwise only
    // the existing PRIMERPEER endpoints, in the existing part walk.
    const bool jointSample=cuts.mask && (events&(2u|4u|32u|64u));
    if(jointSample || pass.contacts.peer)Kinematics(world,track,0,root,false,&capture);
    unsigned live=1,filters[kBodies]{};
    if(showFilters)filters[0]=At<unsigned>(root,0x8C);
    for(unsigned i=1;i<kBodies;++i) {
        const auto* part=i==2 ? hub : i==7 ? tail : Body(world,track.ids[i]);
        if(!part)continue;
        live|=1u<<i;
        if(jointSample || (cuts.part==i && cuts.helper.peer))Kinematics(world,track,i,part,false);
        if(showFilters)filters[i]=At<unsigned>(part,0x8C);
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
    if(pass.contacts.peer)ReportPeer(world,track,0,pass.contacts);
    if(cuts.part && cuts.helper.peer)ReportPeer(world,track,cuts.part,cuts.helper);
    if(showFilters) {
        const auto& c=pass.contacts;
        const auto* peer=Body(world,c.peer);
        const auto* shape=peer ? At<const unsigned char*>(peer,0x78) : nullptr;
        Log("PERF PRIMERFILTER owner=%08X mark=%.0f first_body=%X age=%u live=%X "
            "filters=%X,%X,%X,%X,%X,%X,%X,%X peer=%X peer_part=%d other_peer=%X other_part=%d "
            "peer_key=%X self_key=%X matched=%u scanned=%u partial=%d peer_flags=%X peer_shape=%u peer_filter=%X "
            "least_peer=%X least_peer_part=%d keys=2",track.owner,track.mark,track.ids[0],track.age,live,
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
        approach::SampleTargets(world);
        for(unsigned i=count;i-->0;) {
            ++histories->tracked[i].age;
            const auto sweep=approach::sweeps[i].Take();
            if(!Observe(world,histories->tracked[i],slots[i].Take(histories->tracked[i].ids),sweep)) {
                approach::Disarm(i);
                if(i!=--count) {
                    approach::Disarm(count);
                    histories->tracked[i]=histories->tracked[count];
                    approach::Arm(i);
                }
            }
        }
        if(!count)Reset();
    } __except(EXCEPTION_EXECUTE_HANDLER){Reset();}
}
void Begin(unsigned owner,float mark,const unsigned (&ids)[kBodies]) noexcept {
    __try {
        const auto* system=At<const unsigned char*>(image,0x20B2958);
        const auto* world=system ? At<const unsigned char*>(system,0x68) : nullptr;
        if(!SameWorld(world)){Reset();return;}
        const auto now=stepfresh::Now();
        if(worldIdentity!=reinterpret_cast<std::uintptr_t>(world) || histories.Expired(true,now)) {
            Reset();worldIdentity=reinterpret_cast<std::uintptr_t>(world);
        }
        if(!ids[0] || (ids[0]&0xFFFFFFu)==0xFFFFFFu || count>=RootIndex::kCapacity)return;
        const bool first=!histories.Pending();
        if(!histories.Ensure(now)) {
            if(first)Log("MEMORY Primer death diagnostics: cannot allocate %zu bytes, skipping this mission",sizeof(Histories));
            return;
        }
        auto& t=histories->tracked[count];
        t={};t.owner=owner;t.mark=mark;
        std::memcpy(t.ids,ids,sizeof t.ids);
        if(Observe(world,t))approach::Arm(count++);
        else if(!count)Reset();
    } __except(EXCEPTION_EXECUTE_HANDLER){if(!count)Reset();}
}
} // namespace primerwatchdata
