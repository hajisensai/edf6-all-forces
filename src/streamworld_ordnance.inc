// Included in streamworld.cpp under the simulation lock, after ShellTick.
// Keep no list nodes or local positions. A projectile entering a gap has
// one weak identity and one previous world-space position until resolved.
namespace volley {
constexpr unsigned kSide=512;  // Includes every tile after a runtime battle expansion.
constexpr unsigned kBudget=static_cast<unsigned>(kMostShells);
constexpr double kNear=.8;        // seconds of guaranteed corridor look-ahead at normal flight speeds
constexpr unsigned kSweepMax=12;  // bound speculative work for extreme velocities
static_assert(kBudget>0 && kSide*sw::kBlock==524288.);
struct Counters {
    unsigned map=0,cursor=0;
    unsigned ticks=0,rounds=0,bursts=0,locked=0,urgent=0,forecasts=0,requests=0,excess=0;
    unsigned truncated=0,peakTiles=0,reused=0,mergedProps=0;
    unsigned watched=0,swept=0,recovered=0,traceFailures=0;
    double totalUs=0,peakUs=0;
    ULONGLONG start=0;
};
Counters totals;
sw::impact::Flights<WeakRef> flights;

// The set of addressable tiles is independent of the number of resident
// physics slots. Every reachable block has one exact bit. The planner can
// see the entire demand and still awards its slots by its normal rules.
struct Requests {
    std::uint64_t bits[kSide][kSide/64]{},gaps[kSide][kSide/64]{};
    bool exposed=false;
    std::vector<sw::BlockKey> outside; // future wider windows, allocated only on demand
    struct Prop { int col,row;double radius; };
    Prop props[64]{};
    unsigned used=0,reused=0,merged=0;
    int x0=0,x1=0,z0=0,z1=0;
    std::vector<sw::Focus>& foci;
    double lo[2]{},hi[2]{};
    const sw::fringe::Landscape* native=nullptr;
    explicit Requests(std::vector<sw::Focus>& list,const sw::Window& w) noexcept:foci(list) {
        sw::WindowRect(w,lo,hi);
        x0=sw::BlockIndex(lo[0]+origin.x);x1=sw::BlockIndex(hi[0]+origin.x);
        z0=sw::BlockIndex(lo[1]+origin.z);z1=sw::BlockIndex(hi[1]+origin.z);
        if(landscape && !landscape->Data().streamedCore)native=landscape.get();
    }
    bool Seen(sw::BlockKey key) noexcept {
        if(key.x<x0 || key.x>=x1 || key.z<z0 || key.z>=z1)return true;
        const auto x=static_cast<unsigned>(key.x-x0),z=static_cast<unsigned>(key.z-z0);
        if(x<kSide && z<kSide) {
            const auto mask=std::uint64_t(1)<<(x&63u);
            if(!(bits[z][x>>6]&mask))return false;
            exposed|=bool(gaps[z][x>>6]&mask);
        } else {
            if(std::find(outside.begin(),outside.end(),key)==outside.end())return false;
            exposed|=!ContactLive(key);
        }
        ++reused;
        return true;
    }
    void Add(sw::BlockKey key,double x,double z) {
        const auto column=static_cast<unsigned>(key.x-x0),row=static_cast<unsigned>(key.z-z0);
        const bool gap=!ContactLive(key);
        exposed|=gap;
        if(column<kSide && row<kSide) {
            const auto mask=std::uint64_t(1)<<(column&63u);
            bits[row][column>>6]|=mask;
            if(gap)gaps[row][column>>6]|=mask;
        } else {outside.push_back(key);++totals.excess;}
        ++used;
        // Each footprint has already been expanded to the exact set of
        // touched blocks. Keep its nearest point inside this block so Plan
        // cannot expand duplicate requests around a second time.
        const auto sx=sw::BlockOriginX(key),sz=sw::BlockOriginZ(key);
        foci.push_back({std::clamp(x,sx+.01,sx+sw::kBlock-.01),
                        std::clamp(z,sz+.01,sz+sw::kBlock-.01),0.,sw::kShell});
    }
    void Props(double x,double z,double radius) noexcept {
        // Same 64 m bucket and padded footprint as swprops::ImpactAreas.
        // Suppress only an existing *larger* request this step. A hash
        // collision just costs another queue insertion. Each lock has
        // already been independently validated against the active object.
        const int a=static_cast<int>(std::floor(x/64.)),b=static_cast<int>(std::floor(z/64.));
        auto& prev=props[(static_cast<unsigned>(a)*17u+static_cast<unsigned>(b))&63u];
        if(prev.col==a && prev.row==b && prev.radius>=radius){++merged;return;}
        prev={a,b,radius};StreamWorldPropsImpact(x,z,radius);
    }
    void Target(double x,double z,double radius) {
        if(!(x>=lo[0]+origin.x-radius && x<=hi[0]+origin.x+radius &&
             z>=lo[1]+origin.z-radius && z<=hi[1]+origin.z+radius))return;
        if(native && sw::fringe::WhollyNative(native,x,z,radius))return;
        const auto a=sw::BlockOf(x-radius,z-radius),b=sw::BlockOf(x+radius,z+radius);
        const sw::Focus f{x,z,radius,sw::kShell};
        for(int i=a.x;i<=b.x;++i)for(int j=a.z;j<=b.z;++j) {
            const sw::BlockKey key{i,j};
            if(!Seen(key) && (a==b || sw::detail::NearestDistance(f,key)<=radius))Add(key,x,z);
        }
        Props(x,z,radius);
    }
    // A sphere swept along an arc is enclosed by a capsule about its
    // chord, thickened by the quadratic sag |a| * dt^2 / 8. Test the
    // expanded axes and line normal instead of a circle as wide as the
    // whole swept segment. A corner graze is always kept.
    void Capsule(double ax,double az,double bx,double bz,double radius) {
        const double x=(ax+bx)*.5,z=(az+bz)*.5;
        const double dx=bx-ax,dz=bz-az,hx=.5*std::fabs(dx),hz=.5*std::fabs(dz);
        const double rx=hx+radius,rz=hz+radius;
        if(!(x>=lo[0]+origin.x-rx && x<=hi[0]+origin.x+rx &&
             z>=lo[1]+origin.z-rz && z<=hi[1]+origin.z+rz))return;
        const auto a=sw::BlockOf(x-rx,z-rz),b=sw::BlockOf(x+rx,z+rz);
        if(a==b) {
            if(!Seen(a) && (!native || !sw::fringe::WhollyNative(native,x,z,(std::max)(rx,rz))))Add(a,x,z);
            return;
        }
        if(native && sw::fringe::WhollyNative(native,x,z,(std::max)(rx,rz)))return;
        const double half=.5*sw::kBlock;
        const double band=sw::kBlock*(hx+hz);
        const double normal2=radius*radius*(dx*dx+dz*dz);
        for(int i=a.x;i<=b.x;++i)for(int j=a.z;j<=b.z;++j) {
            const sw::BlockKey key{i,j};
            if(Seen(key))continue;
            const double cx=sw::BlockCentreX(key)-x,cz=sw::BlockCentreZ(key)-z;
            const double u=(std::max)(0.,std::fabs(cx)-half-hx);
            const double w=(std::max)(0.,std::fabs(cz)-half-hz);
            if(u*u+w*w>radius*radius)continue;
            const double gap=std::fabs(dx*cz-dz*cx)-band;
            if(gap>0. && gap*gap>normal2)continue;
            Add(key,x,z);
        }
    }
    // Conservative bound over the full step. An interior round cannot be
    // taken by FarShellCall, even if its distant prediction changes. At
    // either edge we still use the original exact landing test every step.
    bool AtEdge(const double* p,const double* v,const double* a,double tick) const noexcept {
        for(unsigned i=0;i<2;++i) {
            const unsigned axis=i*2;
            const double span=tick*(std::fabs(v[axis])+.5*tick*std::fabs(a[axis]));
            if(p[axis]-span<=lo[i] || p[axis]+span>=hi[i])return true;
        }
        return false;
    }
    void Path(const double* p,const double* v,const double* a,double radius) {
        exposed=false;
        const auto extent=[&](unsigned axis){return std::fabs(v[axis])+kNear*std::fabs(a[axis]);};
        const double span=kNear*(extent(0)+extent(2));
        // No divisions for the common single segment.
        const double n=span<=.5*sw::kBlock ? 1. : std::ceil(span/(.5*sw::kBlock));
        const unsigned count=static_cast<unsigned>((std::min)(n,double(kSweepMax)));
        const double dt=n==1. ? kNear : kNear/n;
        const double reach=radius+.125*dt*dt*(std::fabs(a[0])+std::fabs(a[2]));
        double ax=p[0],az=p[2];
        for(unsigned i=0;i<count;++i) {
            const double t=(i+1)*dt;
            const double bx=p[0]+t*(v[0]+.5*t*a[0]),bz=p[2]+t*(v[2]+.5*t*a[2]);
            Capsule(ax,az,bx,bz,reach);
            ax=bx;az=bz;
        }
    }
};

// A projectile that cannot leave the physics square this step can
// only be taken if the impact falls in this step. Include one extra
// bracket (the marcher's largest stride is .25 s) to keep every tested
// crossing identical, even at the window's edge.
sw::Impact DueImpact(const sw::Window& window,const double* local,const double* pos,
                     const double* v,const double* a,double tick) {
    const bool exits=std::fabs(local[0]+v[0]*tick)>=window.half || std::fabs(local[2]+v[2]*tick)>=window.half;
    return sw::PredictImpact(*edits,pos,v,a,exits ? kShellTime : tick+.26,.25);
}

// Layout verified by missile.cpp TrackRound and tvguide.cpp. A live
// MissileBullet01 can turn away from its tangent or be coasting before
// ignition. The lock adds a demand only. Guidance, countermeasures and hit
// adjudication continue to own the real round.
constexpr std::size_t missileTable=0x17A1C10;
bool LockTile(const unsigned char* bullet,double radius,Requests& demand) {
    constexpr std::size_t lockAt=0xB10,valid=0x29,point=0x10;
    // The core range checked by AddShells contains both weak-ref fields.
    static_assert(lockAt>=kBulletCore+kCoreBurst && lockAt+16<=kBulletCore+kCorePos);
    const auto* entry=At<const unsigned char*>(bullet,lockAt);
    const auto* ctrl=At<const unsigned char*>(bullet,lockAt+8);
    if(!entry || !ctrl || !Readable(ctrl,16) || At<std::int32_t>(ctrl,8)<=0 ||
       !Readable(entry,valid+1) || !entry[valid])return false;
    const auto* target=reinterpret_cast<const float*>(entry+point);
    if(!std::isfinite(target[0]+target[1]+target[2]))return false;
    demand.Target(origin.x+target[0],origin.z+target[2],radius);
    return true;
}

struct Path {
    double p[3],v[3],a[3],radius;
};

// Long-range *prefetch* is the only work allowed to rotate. Neither
// the live physics step nor a shell crossing a window edge uses this
// approximation. Bound the number of terrain samples on a huge map.
void Forecast(const Path& r,Requests& demand) {
    const double speed=std::fabs(r.v[0])+std::fabs(r.v[2])+
                       kShellTime*(std::fabs(r.a[0])+std::fabs(r.a[2]));
    if(speed*kShellTime<kShellRadius) {
        // A vertical bomb has no lateral flight from which to infer a
        // crossing. Its column can still contain a roof or a forest.
        demand.Target(r.p[0],r.p[2],r.radius+speed*kShellTime);return;
    }
    const double dt=(std::min)(1.,(.25*sw::kBlock)/speed);
    double from=0;
    bool lowPass=false;
    for(unsigned step=1;step<=48 && from<kShellTime;++step) {
        const double t=(std::min)(step*dt,kShellTime);
        const auto at=[&](unsigned axis){return r.p[axis]+t*(r.v[axis]+.5*t*r.a[axis]);};
        const double x=at(0),z=at(2);
        if(x-origin.x<demand.lo[0] || x-origin.x>demand.hi[0] ||
           z-origin.z<demand.lo[1] || z-origin.z>demand.hi[1])return;
        if(!PlacedAt(x,z)) {
            const double above=at(1)-edits->Sample(x,z);
            // Include a possible collision on the approach. Only the
            // first low segment and the impact are sent to the building
            // planner, so a terrain-hugging round cannot claim its entire
            // path for every forecast. Include both sides of a tile seam.
            if(above<=0. || (!lowPass && above<=150.)) {
                // The previous forecast used a disc around the last
                // sample as long as the whole interval. A capsule bounds
                // all of that motion without claiming nearby parallel
                // streets. The building disc is centred on the chord.
                const double ax=r.p[0]+from*(r.v[0]+.5*from*r.a[0]);
                const double az=r.p[2]+from*(r.v[2]+.5*from*r.a[2]);
                const double sag=.125*(t-from)*(t-from)*(std::fabs(r.a[0])+std::fabs(r.a[2]));
                demand.Capsule(ax,az,x,z,r.radius+sag);
                demand.Props((ax+x)*.5,(az+z)*.5,r.radius+.5*speed*(t-from));
                if(above<=0.)return;
                lowPass=true;
            }
        }
        from=t;
    }
}

// Only values, never a saved native-list iterator. An expiring round can
// leave the list between passes and a newly launched one can reuse it.
struct Rotation {
    unsigned count=0;
    Path begin[kBudget]{},selected[kBudget]{};
    void Offer(const Path& r) noexcept {
        if(count<kBudget)begin[count]=r;
        if(count>=totals.cursor && count-totals.cursor<kBudget)selected[count-totals.cursor]=r;
        ++count;
    }
    void Finish(Requests& demand) {
        const unsigned start=totals.cursor<count ? totals.cursor : 0;
        const unsigned take=(std::min)(kBudget,count);
        for(unsigned j=0;j<take;++j) {
            const unsigned i=(start+j)%count;
            Forecast(i<kBudget ? begin[i] : selected[j],demand);
        }
        totals.cursor=count>take ? (start+take)%count : 0;
        totals.forecasts+=take;
    }
};

// Bursts() includes cosmetic fireballs and temporarily disarmed
// missiles for prefetch. Only the ordinary native impact branch can
// be replaced by a terrain hit. A pending timer, another dispatch
// type or an already recorded contact still owns its native round.
constexpr std::uint32_t kExpiryBurst=0x20u,kTimedLife=0x200u;
constexpr std::size_t kFlightAge=0xAF8,kFlightLife=0xA08;
constexpr std::size_t kFlightKind=0xAF0,kLastCast=0xBB0,kContactStep=0xBC4,kIgnoreFlight=0xC00;
bool ImpactReady(const unsigned char* core,std::uint32_t flags,float radius,float damage) noexcept {
    // 0x2325F3..0x232620: modes 2/3 need 0x40. 0x10 is the
    // actual impact fuse. 0x20 takes 0x2326E2 instead and expires
    // through 0x2368CB. A missile retains +788 while unarmed.
    if((flags&(fuze::kAreaOnHit|kExpiryBurst|1u))!=fuze::kAreaOnHit ||
       !(radius>0.f && radius<=sw::kMaxEditRadius && damage>0.f && std::isfinite(damage)))return false;
    const auto mode=At<std::uint32_t>(core,0xB04);
    if((mode==2u || mode==3u) && !(flags&0x40u))return false;
    // The +B00 path uses a different filter and a radius-free GDI
    // (0x23269C). +6D8 is the native hit queue. +7B8 is the
    // per-target GDI contact list. Neither must be settled twice.
    return !At<std::uint32_t>(core,0xB00) && !At<std::uint64_t>(core,0x6D8) &&
           !At<std::uint64_t>(core,0x730+0x88);
}
bool BeforeExpiry(const unsigned char* core,std::uint32_t flags,double seconds) noexcept {
    if(!(seconds>=0. && std::isfinite(seconds)))return false;
    if(!(flags&kTimedLife))return true;
    // The stock age increments after contact dispatch on each 60 Hz
    // step (0x236864..0x2368A9). Leave a shorter life to EDF, even
    // if the extrapolated trajectory has a valid later landing.
    const auto age=At<std::int32_t>(core,kFlightAge),life=At<std::int32_t>(core,kFlightLife);
    return age>=0 && life>age && seconds<=double(life-age)/60.;
}

// Stage only data belonging to this simulation step. Nodes are read
// through the usual permission checks, then the disjoint body pages
// are requested together. The batch never grants access: each real
// dereference still requires its own current Readable answer.
struct Rounds {
    static constexpr unsigned kBatch=24;
    static constexpr std::size_t bytes=kBulletCore+kCorePos+0x30;
    const unsigned char* stop=nullptr;
    const unsigned char* node=nullptr;
    sw::RoundWalk walk;
    unsigned count=0,read=0;
    bool batchPages=true;
    const void* pending[kBatch];
    Rounds(const unsigned char* sentinelNode,std::uint64_t length) noexcept
        :stop(sentinelNode),node(At<const unsigned char*>(sentinelNode,0)),walk(length) {
#if defined(PF_TEMPORAL_LEVEL_1)
        // The page cache also expires on GetTickCount64. An optional
        // warm batch in that same OS tick is rarely useful; skip the
        // speculation then, never the per-body validation.
        static thread_local ULONGLONG previous=~ULONGLONG(0);
        const auto now=GetTickCount64();
        batchPages=now!=previous;previous=now;
#endif
    }
    bool Full() const noexcept {return walk.Truncated();}
    bool Fill() noexcept {
        count=read=0;
        while(node && node!=stop && count<kBatch && walk.Next(node)) {
            if(!Readable(node,kNodeCore+8)){node=nullptr;break;}
            const auto* core=At<const unsigned char*>(node,kNodeCore);
            node=At<const unsigned char*>(node,0);
            if(reinterpret_cast<std::uintptr_t>(core)>=kBulletCore)pending[count++]=core-kBulletCore;
        }
        if(!count)return false;
        if(batchPages && count>=8)edf::PrefetchReadable(pending,bytes,static_cast<int>(count));
        for(unsigned i=0;i<count;++i) {
            const auto* body=static_cast<const unsigned char*>(pending[i]);
            if(!Readable(body,bytes)){pending[i]=nullptr;continue;}
#if defined(PF_TEMPORAL_LEVEL_1)
            // These five cache lines are on a serial pointer walk in
            // the engine's list. Stage them together, without stores.
            PreFetchCacheLine(PF_TEMPORAL_LEVEL_1,body);
            PreFetchCacheLine(PF_TEMPORAL_LEVEL_1,body+kBulletCore+kCoreFlags);
            PreFetchCacheLine(PF_TEMPORAL_LEVEL_1,body+kBulletCore+kCoreBurst);
            PreFetchCacheLine(PF_TEMPORAL_LEVEL_1,body+kBulletCore+kCoreBlast);
            PreFetchCacheLine(PF_TEMPORAL_LEVEL_1,body+kBulletCore+kCorePos);
#endif
        }
        return true;
    }
    unsigned char* Next() noexcept {
        while(read<count || Fill()) {
            const void* body=pending[read++];
            if(body)return static_cast<unsigned char*>(const_cast<void*>(body));
        }
        return nullptr;
    }
};

void Report(double begin) noexcept {
    const double elapsed=(NowMs()-begin)*1000.;
    totals.totalUs+=elapsed;
    totals.peakUs=(std::max)(totals.peakUs,elapsed);
    const auto now=GameMs();
    if(!totals.start || now<totals.start)totals.start=now;
    if(now-totals.start<5000)return;
    Log("SWORDNANCE ticks=%u rounds=%u bursts=%u locked=%u edge=%u forecasts=%u requests=%u saturated=%u capped=%u mean_us=%.2f peak_us=%.2f peak_tiles=%u duplicate=%u merged_props=%u",
        totals.ticks,totals.rounds,totals.bursts,totals.locked,totals.urgent,totals.forecasts,totals.requests,totals.excess,
        totals.truncated,totals.totalUs/(std::max)(totals.ticks,1u),totals.peakUs,totals.peakTiles,totals.reused,totals.mergedProps);
    if(totals.watched || totals.recovered || totals.traceFailures)
        Log("SWGAP watched=%u sweeps=%u recovered=%u failed=%u held=%zu",
            totals.watched,totals.swept,totals.recovered,totals.traceFailures,flights.Size());
    const auto cursor=totals.cursor;
    totals={};totals.map=mapLoads;totals.cursor=cursor;totals.start=now;
}
} // namespace volley

void AddShells(std::vector<sw::Focus>& foci) noexcept {
    const bool timed=Cfg().debug;
    const double begin=timed ? NowMs() : 0.;
    const double tick=ShellTick();
    const sw::Window window=CurrentWindow();
    sw::Window next=window;
    next.origin.x=shiftDue ? shiftTo.x : room.Where().x;next.origin.z=shiftDue ? shiftTo.z : room.Where().z;
    auto& counts=volley::totals;
    if(counts.map!=mapLoads){counts={};counts.map=mapLoads;}
    lastRounds=0;
    const auto sys=At<const unsigned char*>(image,kBulletSystem);
    if(!sys || !Readable(sys+kSystemSentinel,sw::kRoundListSize+8-kSystemSentinel)){volley::flights.Clear();return;}
    const auto sentinel=At<const unsigned char*>(sys,kSystemSentinel);
    if(!sentinel || !Readable(sentinel,16)){volley::flights.Clear();return;}
    volley::flights.Begin(mapLoads);
    volley::Requests demand(foci,window);
    volley::Rotation rotation;
    ++counts.ticks;
    static_assert(kCoreDamage<kCoreBurst && kCoreBurst<kCoreDemolition && kCoreDemolition<kCoreBlast &&
                  kCoreBlast<kCoreFlags && kCoreFlags<kCorePos && volley::Rounds::bytes<=4096);
    const double maxSpeed=2.*window.half/(std::max)(tick,.001);
    volley::Rounds rounds(sentinel,At<std::uint64_t>(sys,sw::kRoundListSize));
    while(auto* const bullet=rounds.Next()) {
        const unsigned char* const core=bullet+kBulletCore;
        ++lastRounds;
        const bool missile=At<const void*>(bullet,0)==image+volley::missileTable;
        const bool bursts=Bursts(core);
        if((!bursts && !missile) || (At<std::uint32_t>(bullet,kObjectFlags)&kObjectDeleted))continue;
        const float* p=reinterpret_cast<const float*>(core+kCorePos);
        const float* v=reinterpret_cast<const float*>(core+kCoreVel);
        const float* a=reinterpret_cast<const float*>(core+kCoreAcc);
        if(!std::isfinite(p[0]+p[1]+p[2]+v[0]+v[1]+v[2]+a[0]+a[1]+a[2]))continue;
        // Do not march corrupt data forever. A velocity requiring more
        // than one complete physics window in one tick cannot be streamed.
        if(std::fabs(v[0])>maxSpeed || std::fabs(v[1])>maxSpeed || std::fabs(v[2])>maxSpeed)continue;
        const float radius=At<float>(core,kCoreBurst);
        const double reach=std::isfinite(radius) ? std::clamp(double(radius),kShellRadius,.25*sw::kBlock) : kShellRadius;
        const volley::Path path{{p[0]+origin.x,p[1]+origin.y,p[2]+origin.z},{v[0],v[1],v[2]},{a[0],a[1],a[2]},reach};
        const double pl[3]={p[0],p[1],p[2]};
        if(missile && volley::LockTile(bullet,reach,demand))++counts.locked;
        demand.Path(path.p,path.v,path.a,reach);
        // A delayed-arming missile or a lingering laser still needs
        // its visible lane. Never reclaim an inert round, or one whose
        // native core already terminated (+0xAF4 bit 0) while the outer
        // scene object remains for its trailing effect.
        const auto flags=At<std::uint32_t>(core,kCoreFlags);
        if(!bursts || (flags&1u))continue;
        ++counts.bursts;
        // Let the native projectile finish its sweep first. Reconcile a
        // missing interior floor only for a surviving armed round, never
        // a prediction, an expired control block or a projectile with a
        // stock hit already recorded in its GameDamageInfo.
        const bool edge=demand.AtEdge(pl,path.v,path.a,tick);
        const bool wanted=demand.exposed || edge;
        bool deferred=false,eligible=false;
        if(wanted || volley::flights.Size()) {
            const float damage=At<float>(core,kCoreDamage);
            const bool ordinary=At<std::uint32_t>(core,volley::kFlightKind)==0u;
            eligible=!(flags&0x8000u) && volley::ImpactReady(core,flags,radius,damage) &&
                     volley::BeforeExpiry(core,flags,0.) &&
                     (!ordinary || (Readable(core+volley::kLastCast,volley::kIgnoreFlight+1-volley::kLastCast) &&
                                    !core[volley::kIgnoreFlight] && core[volley::kContactStep]<=1));
            if(eligible) {
                const auto* tail=ordinary ? reinterpret_cast<const float*>(core+volley::kLastCast) : nullptr;
                deferred=ordinary && !core[volley::kContactStep];
                const auto age=At<std::uint32_t>(core,volley::kFlightAge);
                // A final legal contact can finish an existing track.
                // It cannot seed another one after the native expiry.
                const bool watch=wanted && (!(flags&volley::kTimedLife) ||
                    age+1u<At<std::uint32_t>(core,volley::kFlightLife));
                counts.watched+=watch;
                try {
                    const auto identity=[](const void* b){return WeakRef{ObjRef::Of(b)};};
                    if(volley::flights.Observe(bullet,age,path.p,watch,origin,tail,deferred,identity,
                        [&](const double* before,const double* now,bool delayed) {
                            ++counts.swept;
                            auto hit=sw::impact::Crossed(*edits,window,before,now,ContactLive,delayed);
                            if(!hit.hit || PlacedAt(hit.x,hit.z))return false;
                            hit.t=0.; // completed this step, terrain tick follows immediately
                            if(!TakeShell(bullet,hit,radius,damage,At<std::uint16_t>(core,kCoreDemolition)))return false;
                            ++counts.recovered;
                            return true;
                        }))continue;
                } catch(...) {eligible=false;++counts.traceFailures;}
            }
        }
        if(!edge) {
            rotation.Offer(path);continue;
        }
        ++counts.urgent;
        const sw::Impact im=volley::DueImpact(window,pl,path.p,path.v,path.a,tick);
        if(!im.hit || PlacedAt(im.x,im.z))continue;
        const sw::FarCall call=sw::FarShellCall(window,pl,path.v,im,tick,&next,1);
        if(call==sw::FarCall::kLeave) {demand.Target(im.x,im.z,reach);continue;}
        if(call!=sw::FarCall::kTake)continue;
        const float damage=At<float>(core,kCoreDamage);
        if(eligible && !deferred && volley::BeforeExpiry(core,flags,im.t))
            TakeShell(bullet,im,radius,damage,At<std::uint16_t>(core,kCoreDemolition));
    }
    volley::flights.End();
    rotation.Finish(demand);
    counts.requests+=demand.used;counts.reused+=demand.reused;counts.mergedProps+=demand.merged;
    counts.peakTiles=(std::max)(counts.peakTiles,demand.used);
    counts.rounds+=static_cast<unsigned>(lastRounds);
    if(rounds.Full())++counts.truncated;
    if(timed)volley::Report(begin);
    // the probe's shot, stepped as a round
    if(farProbe.stage==1) {
        for(int i=0;i<3;++i){farProbe.p[i]+=farProbe.v[i]*tick+0.5*farProbe.a[i]*tick*tick;farProbe.v[i]+=farProbe.a[i]*tick;}
        const sw::Impact im=sw::PredictImpact(*edits,farProbe.p,farProbe.v,farProbe.a,kShellTime,0.25);
        const double pl[3]={farProbe.p[0]-origin.x,farProbe.p[1]-origin.y,farProbe.p[2]-origin.z};
        const sw::FarCall call=sw::FarShellCall(window,pl,farProbe.v,im,tick,&next,1);
        if(call==sw::FarCall::kTake)TakeShell(nullptr,im,static_cast<float>(kFarRadius),static_cast<float>(kFarDamage),terraindig::kBreakBuilding);
        else if(call==sw::FarCall::kLeave) {
            Log("SWFAR fail: the shot %s (at x=%.1f z=%.1f)",im.hit ? "lands on the window's ground" : "lands nowhere within 30 s",farProbe.p[0],farProbe.p[2]);
            farProbe.stage=0;farProbe.result=-1;
        }
    }
}
