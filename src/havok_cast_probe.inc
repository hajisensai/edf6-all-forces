// Only the SolveFinalize callback can enable the pair filter on its
// current thread. It never modifies the native graph, bodies or input
// data. The rest of the world, including casts from other workers, is stock.
namespace solvepairs {
constexpr unsigned kCastCall=0xEB34C6,kCastPair=0x1484C40;
constexpr unsigned kSolveSlot=0x18C2008,kSolveProcess=0xE820A0;
using CastFn=bool(*)(const float*,unsigned,const float*,unsigned,const castbounds::Query*,castbounds::Result*,castbounds::Result*);
struct BodySample {
    unsigned id=0,quality=0,calls=0,visits=0,apart=0;
    float pos[3]{},speed2=0;
};
struct Report {
    BodySample peak{},fastest{};
    unsigned moves=0,invalid=0;
    castbounds::LastFace cache;
    unsigned supports=0,more=0;
    unsigned calls=0,eligible=0,apart=0,checked=0,wrong=0,dual=0,dualApart=0,dualChecks=0,planes=0;
};
struct Totals {
    std::atomic<unsigned> calls{0},eligible{0},apart{0},checked{0},wrong{0};
    std::atomic<unsigned> dual{0},dualApart{0},dualChecks{0},planes{0},seen{0},reused{0},supports{0},more{0};
} totals;
std::atomic<bool> disabled{false};
std::atomic<unsigned> mode{0};   // 0 disabled, 1 normal, 2 periodic audit, 3 full comparison
thread_local Report* current=nullptr;
thread_local unsigned active=0,ticket=0,supportTicket=0;
bool installed=false;

// Debug only. Identify which native quality preset and moving body
// produced the largest group of pair queries. Keep values, not pointers.
BodySample bodies[256]{};
SRWLOCK sampleLock=SRWLOCK_INIT;
using MoveFn=std::uintptr_t(*)(void*,void*,void*,void*);
constexpr unsigned kMoveCall=0xDE2BC3,kMove=0xE8C400;
std::uintptr_t Move(void* world,void* info,void* query,void* result) {
    auto original=reinterpret_cast<MoveFn>(image+kMove);
    if(active<2 || !current)return original(world,info,query,result);
    auto* const body=At<const unsigned char*>(info,0x38);
    if(!body)return original(world,info,query,result);
    BodySample s;
    s.id=At<unsigned>(body,0x50);
    s.quality=body[0x89];
    std::memcpy(s.pos,body+0x30,12);
    // 0xDE2993 accesses the motion array through world+0x178,
    // using the body's +0x80 index * 0x80. The same motion's +0x60
    // is its current linear velocity (0x11B134A). Observe only.
    const auto* motions=At<const unsigned char*>(world,0x178);
    const auto motion=At<unsigned>(body,0x80);
    if(motions && motion<(1u<<20)) {
        const auto* v=reinterpret_cast<const float*>(motions+std::size_t{motion}*0x80+0x60);
        s.speed2=v[0]*v[0]+v[1]*v[1]+v[2]*v[2];
        if(!std::isfinite(s.speed2)){++current->invalid;s.speed2=-1.f;}
    }
    const auto before=current->calls,apart=current->apart;
    const auto ret=original(world,info,query,result);
    s.calls=current->calls-before;s.apart=current->apart-apart;
    ++current->moves;
    if(s.calls>current->peak.calls)current->peak=s;
    if(s.speed2>current->fastest.speed2)current->fastest=s;
    if(active==3 && s.calls>=16) {
        AcquireSRWLockExclusive(&sampleLock);
        for(auto& slot:bodies) {
            if(!slot.visits || slot.id==s.id) {
                s.calls+=slot.calls;s.apart+=slot.apart;s.visits=slot.visits+1;
                slot=s;break;
            }
        }
        ReleaseSRWLockExclusive(&sampleLock);
    }
    return ret;
}
void BodyReport() noexcept {
    if(mode.load()!=3)return;
    BodySample top[6]{};
    unsigned total=0;
    AcquireSRWLockExclusive(&sampleLock);
    for(auto& s:bodies) {
        if(!s.visits)break;
        total+=s.calls;
        for(auto& t:top)if(t.calls<s.calls){auto tmp=t;t=s;s=tmp;}
        s={};
    }
    ReleaseSRWLockExclusive(&sampleLock);
    for(const auto& s:top)if(s.calls)
        Log("PERF MOVING id=%X quality=%u xyz=%.1f,%.1f,%.1f calls=%u/%u visits=%u apart=%u",
            s.id,s.quality,s.pos[0],s.pos[1],s.pos[2],s.calls,total,s.visits,s.apart);
}

bool Cast(const float* a,std::uint64_t taggedCount,const float* b,unsigned nb,const castbounds::Query* query,
          castbounds::Result* hit,castbounds::Result* second) {
    const auto native=reinterpret_cast<CastFn>(image+kCastPair);
    const unsigned na=static_cast<unsigned>(taggedCount);
    const unsigned bits=static_cast<unsigned>(taggedCount>>32);
    float threshold;
    std::memcpy(&threshold,&bits,sizeof(threshold));
    const unsigned policy=active;
    if(!policy)return native(a,na,b,nb,query,hit,second);
    Report* r=policy>=2 ? current : nullptr;
    if(r)++r->calls;
    if(r && second)++r->dual;
    if(nb!=8 || (na!=3 && na!=4))return native(a,na,b,nb,query,hit,second);
    if(r)++r->eligible;
    bool plane=false;
    if(!castbounds::Apart(a,na,b,nb,*query,hit->fraction,second!=nullptr,threshold,&plane,&current->cache)) {
        // On native fallbacks sample tighter support bounds in debug
        // builds. Native owns the answer for all such queries.
        if(!r || (policy==2 && (++supportTicket&63)!=0))return native(a,na,b,nb,query,hit,second);
        ++r->supports;
        const bool extra=castbounds::Apart<true>(a,na,b,nb,*query,hit->fraction,second!=nullptr,threshold);
        const bool answer=native(a,na,b,nb,query,hit,second);
        if(extra) {
            ++r->more;
            if(answer || hit->hit || (second && castbounds::StartAccepted(*second,threshold))) {
                ++r->wrong;
                disabled.store(true,std::memory_order_release);
                active=0;
            }
        }
        return answer;
    }
    if(r && plane)++r->planes;
    if(r){++r->apart;if(second)++r->dualApart;}
    if(policy==3 || (policy==2 && (++ticket&63)==0)) {
        ++r->checked;
        if(second)++r->dualChecks;
        const bool answer=native(a,na,b,nb,query,hit,second);
        if(answer || hit->hit || (second && castbounds::StartAccepted(*second,threshold))) {
            ++r->wrong;
            disabled.store(true,std::memory_order_release);
            active=0;
        }
        return answer;
    }
    // The sole consumer checks +0x40 first for both outputs. A distant
    // start point would be discarded before invoking the second collector.
    if(second)second->hit=0;
    hit->hit=0;
    return false;
}

// Workers publish only outlier values, never native pointers. A small
// fixed buffer keeps the longest finalizations until the game thread
// drains it. Normal tasks use no lock. Times overlap the graph caller.
struct SlowTask {
    LONGLONG begin=0,end=0;
    unsigned calls=0,apart=0,eligible=0,moves=0;
    BodySample peak{},fastest{};
    unsigned invalid=0;
};
constexpr unsigned kLongest=8;
SlowTask longest[kLongest]{};
unsigned slowCount=0;
LONGLONG slowLimit=0;
void RecordSlow(const Report& r,LONGLONG begin,LONGLONG end) noexcept {
    if(end-begin<slowLimit)return;
    AcquireSRWLockExclusive(&sampleLock);
    ++slowCount;
    auto* least=&longest[0];
    for(auto& entry:longest)if(entry.end-entry.begin<least->end-least->begin)least=&entry;
    if(end-begin>least->end-least->begin)*least={begin,end,r.calls,r.apart,r.eligible,r.moves,r.peak,r.fastest,r.invalid};
    ReleaseSRWLockExclusive(&sampleLock);
}
void DrainSlow() noexcept {
    SlowTask samples[kLongest]{};
    AcquireSRWLockExclusive(&sampleLock);
    const auto count=slowCount;
    slowCount=0;
    for(unsigned i=0;i<kLongest;++i){samples[i]=longest[i];longest[i]={};}
    ReleaseSRWLockExclusive(&sampleLock);
    for(const auto& s:samples)if(s.end) {
        const auto& b=s.peak;
        Log("PERF FINALIZE begin=%lld end=%lld period_slow=%u calls=%u eligible=%u apart=%u moves=%u peak_id=%X quality=%u xyz=%.2f,%.2f,%.2f peak_calls=%u peak_apart=%u "
            "peak_speed=%.2f fastest_id=%X max_speed=%.2f invalid=%u",
            s.begin,s.end,count,s.calls,s.eligible,s.apart,s.moves,b.id,b.quality,b.pos[0],b.pos[1],b.pos[2],b.calls,b.apart,
            b.speed2>=0 ? std::sqrt(b.speed2) : -1.f,s.fastest.id,std::sqrt(s.fastest.speed2),s.invalid);
    }
}
std::uintptr_t Finalize(void* task,void* context,void* a3,void* a4) {
    const auto original=reinterpret_cast<TaskProcessFn>(image+kSolveProcess);
    const auto policy=mode.load(std::memory_order_acquire);
    if(!policy || disabled.load(std::memory_order_acquire))return original(task,context,a3,a4);
    auto* const previous=current;
    const unsigned before=active;
    Report report{};
    LARGE_INTEGER begin{};
    if(policy>=2)QueryPerformanceCounter(&begin);
    active=policy;current=&report;
    __try {return original(task,context,a3,a4);}
    __finally {
        active=before;current=previous;
        if(policy>=2) {
            LARGE_INTEGER end{};
            QueryPerformanceCounter(&end);
            RecordSlow(report,begin.QuadPart,end.QuadPart);
            totals.calls.fetch_add(report.calls,std::memory_order_relaxed);
            totals.eligible.fetch_add(report.eligible,std::memory_order_relaxed);
            totals.apart.fetch_add(report.apart,std::memory_order_relaxed);
            totals.checked.fetch_add(report.checked,std::memory_order_relaxed);
            totals.wrong.fetch_add(report.wrong,std::memory_order_relaxed);
            totals.dual.fetch_add(report.dual,std::memory_order_relaxed);
            totals.dualApart.fetch_add(report.dualApart,std::memory_order_relaxed);
            totals.dualChecks.fetch_add(report.dualChecks,std::memory_order_relaxed);
            totals.planes.fetch_add(report.planes,std::memory_order_relaxed);
            totals.seen.fetch_add(report.cache.seen,std::memory_order_relaxed);
            totals.supports.fetch_add(report.supports,std::memory_order_relaxed);
            totals.more.fetch_add(report.more,std::memory_order_relaxed);
            totals.reused.fetch_add(report.cache.reused,std::memory_order_relaxed);
        }
    }
}
void Publish() noexcept {
    if(!installed)return;
    const auto& cfg=Cfg();
    mode.store(!usePool || !cfg.havokCastCull ? 0u : !cfg.debug ? 1u : cfg.perfProbe>=2 ? 3u : 2u,std::memory_order_release);
}
void ReportWindow() noexcept {
    if(!installed)return;
    const unsigned calls=totals.calls.exchange(0),eligible=totals.eligible.exchange(0),apart=totals.apart.exchange(0);
    const unsigned checked=totals.checked.exchange(0),wrong=totals.wrong.exchange(0);
    BodyReport();DrainSlow();
    const auto planes=totals.planes.exchange(0);
    const auto seen=totals.seen.exchange(0),reused=totals.reused.exchange(0);
    const auto supports=totals.supports.exchange(0),more=totals.more.exchange(0);
    if(calls && (Cfg().perfProbe || Cfg().perfCombat || wrong))
        Log("PERF PLANE apart=%u prepared=%u reused=%u support_samples=%u support_extra=%u",planes,seen,reused,supports,more);
    const auto dual=totals.dual.exchange(0),apartDual=totals.dualApart.exchange(0),checksDual=totals.dualChecks.exchange(0);
    if(dual && (Cfg().perfProbe || wrong))
        Log("PERF STARTCOLLECT calls=%u apart=%u checked=%u",dual,apartDual,checksDual);
    if(calls && (Cfg().perfProbe || Cfg().perfCombat || wrong))
        Log("PERF CAST calls=%u eligible=%u apart=%u checked=%u mismatches=%u disabled=%u",calls,eligible,apart,checked,wrong,
            disabled.load(std::memory_order_relaxed) ? 1u : 0u);
}
bool MatchesBody(unsigned start,unsigned end,std::uint64_t expected) noexcept {
    if(!Readable(image+start,end-start))return false;
    std::uint64_t hash=14695981039346656037ull;
    for(unsigned offset=start;offset<end;++offset)hash=(hash^image[offset])*1099511628211ull;
    return hash==expected;
}
void Install() noexcept {
    if(!Cfg().havokCastCull)return;
    auto** slot=reinterpret_cast<void**>(image+kSolveSlot);
    if(*slot!=image+kSolveProcess || !MatchesBody(kSolveProcess,0xE8215C,0x37b271aec82ebf66ull) ||
       !MatchesBody(kCastPair,0x1488037,0x7de07d56e5d13963ull) ||
       !MatchesBody(0xEB2EB0,0xEB390F,0x57f07a4e4b84f216ull)) {
        Log("HAVOKMT cast bounds: signature mismatch, stock path retained");return;
    }
    if(!PatchVtableSlot(slot,image+kSolveProcess,reinterpret_cast<void*>(&Finalize)))return;
    // The verified caller zero-extends the first count (0xEB3441)
    // and holds the cast info in RSI from 0xEB2EEF to 0xEB34F8.
    // Forward its start threshold in the spare high half of RDX.
    // No stack changes, extra parameters or writes to the native query.
    constexpr unsigned char call[]={0xE8,0x75,0x17,0x5D,0x00};
    unsigned char bridge[]={
        0x8B,0x46,0x68,0x48,0xC1,0xE0,0x20,0x48,0x0B,0xD0,
        0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0
    };
    const auto cast=&Cast;
    std::memcpy(bridge+12,&cast,8);
    if(!edf::RedirectToCode(image+kCastCall,call,sizeof(call),bridge,sizeof(bridge))) {
        PatchVtableSlot(slot,reinterpret_cast<void*>(&Finalize),image+kSolveProcess);
        return;
    }
    LARGE_INTEGER hz{};
    QueryPerformanceFrequency(&hz);
    slowLimit=hz.QuadPart/250;  // 4 ms
    installed=true;Publish();
    if(Cfg().perfProbe>=2 || (Cfg().debug && Cfg().perfCombat)) {
        constexpr unsigned char bodyArg[]={0x4C,0x89,0xA5,0xB8,0x00,0x00,0x00};
        bool moved=false;
        constexpr unsigned char motionArg[]={0x49,0x8B,0xB7,0x78,0x01,0x00,0x00,0x41,0x8B,0x9C,0x24,0x80,0x00,0x00,0x00,0x48,0xC1,0xE3,0x07};
        constexpr unsigned char worldArg[]={0x49,0x8B,0xCF};
        constexpr unsigned char velocity[]={0x48,0x83,0xC0,0x60};
        const bool ok=Matches(0xDE2B6A,bodyArg,sizeof(bodyArg)) &&
            Matches(0xDE2993,motionArg,sizeof(motionArg)) && Matches(0xDE2A86,worldArg,sizeof(worldArg)) &&
            Matches(0x11B134A,velocity,sizeof(velocity)) &&
            RedirectCall(image+kMoveCall,image+kMove,reinterpret_cast<void*>(&Move),moved);
        Log("HAVOKMT moving body attribution=%d",ok);
    }
    Log("HAVOKMT cast bounds: SolveFinalize active, original comparison mode=%u",mode.load());
}
} // namespace solvepairs
