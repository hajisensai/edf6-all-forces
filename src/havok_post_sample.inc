namespace postdata {
struct Body {
    unsigned id=0,flags=0,quality=0,shape=0xFF,material=0,filter=0,owner=0,table=0;
    float xyz[3]{},mark=0;
    int part=-1;
};
struct Burst {
    LONGLONG time=0;
    unsigned count=0,ranges=0,largest=0;
    postsample::Sample sample{};
    Body bodies[postsample::kSamples][2]{};
};
Burst peak{};
std::atomic<unsigned> largestSeen{0};

void Describe(void* stream,const unsigned char* world,unsigned id,Body& out) noexcept {
    const auto* b=primerwatchdata::Body(world,id);
    if(!b)return;
    out.id=id;out.flags=At<unsigned>(b,0x54);out.quality=b[0x89];
    out.material=At<unsigned short>(b,0x8A);out.filter=At<unsigned>(b,0x8C);
    std::memcpy(out.xyz,b+0x30,sizeof out.xyz);
    MotionSeries s;
    s.firstBody=id;s.motion=At<unsigned>(b,0x80);
    if(s.motion>=0x100000u)return;
    ClassifySlowMotion(stream,s);
    out.shape=s.shape;out.owner=s.ownerTag;out.table=s.ownerTable;out.mark=s.mark;out.part=s.part;
}

// Called only on extreme post-collide bursts, before the dispatcher
// consumes them. Copy numbers under the existing reporting lock. Never
// log on this worker or keep a native reference beyond the original call.
__declspec(noinline) void Collect(void* store,void* stream,void* dispatcher,const unsigned char* first,
                                  unsigned ranges,unsigned total) noexcept {
    if(total<=largestSeen.load(std::memory_order_relaxed) || !Cfg().debug || !Cfg().perfCombat)return;
    Burst data{};
    __try {
        const auto* world=At<const unsigned char*>(stream,8);
        if(!primerwatchdata::SameWorld(world) || At<void*>(world,0x990)!=store ||
           !dispatcher || At<void*>(world,0x980)!=dispatcher)return;
        const auto* dispatch=At<const unsigned char*>(world,0x878);
        if(!dispatch || At<void*>(dispatch,8+4*8)!=dispatcher)return;
        const auto* table=At<const unsigned char*>(dispatcher,0);
        if(table!=image+0x18C1628 && table!=image+0x18C1678)return;
        data.time=Qpc();data.count=total;data.ranges=ranges;
        const auto* chosen=first;
        for(unsigned i=0;i<ranges;++i) {
            const auto* range=first+i*0x20;
            const auto count=At<unsigned>(range,0xC);
            if(count>data.largest){data.largest=count;chosen=range;}
        }
        data.sample=postsample::Inspect(chosen);
        for(unsigned i=0;i<data.sample.count;++i) {
            const auto& command=data.sample.selected[i];
            if(!command.Pair())continue;
            for(unsigned side=0;side<2;++side)Describe(stream,world,command.ids[side],data.bodies[i][side]);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){return;}
    AcquireSRWLockExclusive(&longLock);
    if(total>peak.count){peak=data;largestSeen.store(total,std::memory_order_relaxed);}
    ReleaseSRWLockExclusive(&longLock);
}

void Report(const Burst& data) noexcept {
    if(!data.count)return;
    for(unsigned i=0;i<data.sample.count;++i) {
        const auto& c=data.sample.selected[i];
        const auto& a=data.bodies[i][0];
        const auto& b=data.bodies[i][1];
        Log("PERF PHYSBURST qpc=%lld total=%u ranges=%u largest=%u blocks=%u samples=%u ordinal=%u "
            "bytes=%u channel=%u type=%u flags=%X ids=%X,%X valid=%u,%u owner=%08X,%08X vt=%X,%X "
            "mark=%.0f,%.0f part=%d,%d body_flags=%X,%X quality=%u,%u shape=%u,%u material=%u,%u "
            "filter=%X,%X a=%.2f,%.2f,%.2f b=%.2f,%.2f,%.2f",data.time,data.count,data.ranges,data.largest,
            data.sample.blocks,data.sample.count,c.ordinal,c.bytes,c.channel,c.type,c.flags,c.ids[0],c.ids[1],
            unsigned(a.id!=0),unsigned(b.id!=0),a.owner,b.owner,a.table,b.table,a.mark,b.mark,a.part,b.part,
            a.flags,b.flags,a.quality,b.quality,a.shape,b.shape,a.material,b.material,a.filter,b.filter,
            a.xyz[0],a.xyz[1],a.xyz[2],b.xyz[0],b.xyz[1],b.xyz[2]);
    }
}
} // namespace postdata
