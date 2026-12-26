// Included in streamworld.cpp under the simulation lock, after ShellTick.
// No game pointer or local position survives this invocation. The only
// persistent selection state is an ordinal in the eligible rounds.
namespace volley {
constexpr unsigned kBins=256;
constexpr unsigned kBudget=static_cast<unsigned>(kMostShells);
constexpr double kNear=.8;        // seconds of guaranteed corridor look-ahead at normal flight speeds
constexpr unsigned kSweepMax=12;  // bound speculative work for extreme velocities
static_assert(kBudget>0 && (kBins&(kBins-1))==0 && kBins>=2*sw::kPoolSlots);
struct Counters {
    unsigned map=0,cursor=0;
    unsigned ticks=0,rounds=0,bursts=0,locked=0,urgent=0,forecasts=0,requests=0,excess=0;
    unsigned truncated=0;
    double totalUs=0,peakUs=0;
    ULONGLONG start=0;
};
Counters totals;

// Deduplicate by the actual set of tiles, including every edge of the
// blast footprint. A tight volley in one field then costs Plan one focus.
// The first pass is always given to near flight and impact tiles.
struct Requests {
    struct Bin { sw::BlockKey block;bool used=false; };
    Bin bins[kBins]{};
    unsigned used=0;
    std::vector<sw::Focus>& foci;
    double lo[2]{},hi[2]{};
    explicit Requests(std::vector<sw::Focus>& list,const sw::Window& w) noexcept:foci(list) {
        sw::WindowRect(w,lo,hi);
    }
    bool NewTile(const sw::BlockKey& key) noexcept {
        unsigned i=(static_cast<unsigned>(key.x)*0x9E3779B9u+static_cast<unsigned>(key.z)*0x85EBCA77u)&(kBins-1);
        while(bins[i].used) {
            if(bins[i].block==key)return false;
            i=(i+1)&(kBins-1);
        }
        if(used>=sw::kPoolSlots){++totals.excess;return false;}
        bins[i]={key,true};++used;return true;
    }
    bool Contact(double x,double z,double radius) {
        // World-space arguments. Clip before converting to signed tile
        // indices, even if a malformed velocity produces a huge extrapolation.
        if(!(x>=lo[0]+origin.x-radius && x<=hi[0]+origin.x+radius &&
             z>=lo[1]+origin.z-radius && z<=hi[1]+origin.z+radius))return false;
        // Use the destruction system's coverage test. Five sample
        // points alone can miss an inlet along a concave native rim.
        if(sw::fringe::WhollyNative(landscape.get(),x,z,radius))return false;
        const auto a=sw::BlockOf(x-radius,z-radius),b=sw::BlockOf(x+radius,z+radius);
        const sw::Focus f{x,z,radius,sw::kShell};
        bool needed=false;
        for(int i=a.x;i<=b.x;++i)for(int j=a.z;j<=b.z;++j) {
            const sw::BlockKey key{i,j};
            if((a==b || sw::detail::NearestDistance(f,key)<=radius) && NewTile(key))needed=true;
        }
        if(needed){foci.push_back(f);++totals.requests;}
        return true;
    }
    void Target(double x,double z,double radius) {
        // A point inside a native district can still reach the outer
        // side of the seam. Submit a footprint even when another shot
        // in the same kilometre tile already requested the terrain.
        if(Contact(x,z,radius))StreamWorldPropsImpact(x,z,radius);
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
        const auto extent=[&](unsigned axis){return std::fabs(v[axis])+kNear*std::fabs(a[axis]);};
        const double span=kNear*(extent(0)+extent(2));
        // Each sub-arc fits in the circle about its midpoint by the
        // integral of the componentwise speed bound. This includes diagonal
        // grazes and a reversal within a single update.
        const double n=std::ceil(span/(.5*sw::kBlock));
        const unsigned count=static_cast<unsigned>(std::clamp(n,1.,double(kSweepMax)));
        const double dt=kNear/(std::max)(1.,n);
        const double reach=radius+.5*dt*(extent(0)+extent(2));
        for(unsigned i=0;i<count;++i) {
            const double t=(i+.5)*dt;
            Contact(p[0]+t*(v[0]+.5*t*a[0]),p[2]+t*(v[2]+.5*t*a[2]),reach);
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
                demand.Target(x,z,r.radius+speed*(t-from));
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

void Report(double begin) noexcept {
    const double elapsed=(NowMs()-begin)*1000.;
    totals.totalUs+=elapsed;
    totals.peakUs=(std::max)(totals.peakUs,elapsed);
    const auto now=GameMs();
    if(!totals.start || now<totals.start)totals.start=now;
    if(now-totals.start<5000)return;
    Log("SWORDNANCE ticks=%u rounds=%u bursts=%u locked=%u edge=%u forecasts=%u requests=%u saturated=%u capped=%u mean_us=%.2f peak_us=%.2f",
        totals.ticks,totals.rounds,totals.bursts,totals.locked,totals.urgent,totals.forecasts,totals.requests,totals.excess,
        totals.truncated,totals.totalUs/(std::max)(totals.ticks,1u),totals.peakUs);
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
    if(!sys || !Readable(sys+kSystemSentinel,8))return;
    const auto sentinel=At<const unsigned char*>(sys,kSystemSentinel);
    if(!sentinel || !Readable(sentinel,16))return;
    volley::Requests demand(foci,window);
    volley::Rotation rotation;
    ++counts.ticks;
    int walked=0;
    const unsigned char* n=At<const unsigned char*>(sentinel,0);
    for(;n && n!=sentinel && walked<kMostWalked;n=At<const unsigned char*>(n,0),++walked) {
        if(!Readable(n,kNodeCore+8))break;
        const unsigned char* const core=At<const unsigned char*>(n,kNodeCore);
        // First and last byte enclose the body, fuse, lock and motion.
        // These fields cover at most two adjacent pages. Check them
        // together once; no foreign page or adjacent object is sampled.
        static_assert(kCoreDamage<kCoreBurst && kCoreBurst<kCoreDemolition && kCoreDemolition<kCoreBlast &&
                      kCoreBlast<kCoreFlags && kCoreFlags<kCorePos && kBulletCore+kCorePos+0x30<=4096);
        if(reinterpret_cast<std::uintptr_t>(core)<kBulletCore)continue;
        auto* const bullet=const_cast<unsigned char*>(core)-kBulletCore;
        if(!Readable(bullet,kBulletCore+kCorePos+0x30))continue;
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
        const double maxSpeed=2.*window.half/(std::max)(tick,.001);
        if(std::fabs(v[0])>maxSpeed || std::fabs(v[1])>maxSpeed || std::fabs(v[2])>maxSpeed)continue;
        const float radius=At<float>(core,kCoreBurst);
        const double reach=std::isfinite(radius) ? std::clamp(double(radius),kShellRadius,.25*sw::kBlock) : kShellRadius;
        const volley::Path path{{p[0]+origin.x,p[1]+origin.y,p[2]+origin.z},{v[0],v[1],v[2]},{a[0],a[1],a[2]},reach};
        const double pl[3]={p[0],p[1],p[2]};
        if(missile && volley::LockTile(bullet,reach,demand))++counts.locked;
        demand.Path(path.p,path.v,path.a,reach);
        // A delayed-arming missile already needs its lane and target.
        // Never take it as an explosive while the stock fuze is inert.
        if(!bursts)continue;
        ++counts.bursts;
        if(!demand.AtEdge(pl,path.v,path.a,tick)) {
            rotation.Offer(path);continue;
        }
        ++counts.urgent;
        const sw::Impact im=volley::DueImpact(window,pl,path.p,path.v,path.a,tick);
        if(!im.hit || PlacedAt(im.x,im.z))continue;
        const sw::FarCall call=sw::FarShellCall(window,pl,path.v,im,tick,&next,1);
        if(call==sw::FarCall::kLeave) {demand.Target(im.x,im.z,reach);continue;}
        if(call!=sw::FarCall::kTake)continue;
        const float damage=At<float>(core,kCoreDamage);
        TakeShell(bullet,im,std::isfinite(radius) ? radius : 0.0f,std::isfinite(damage) ? damage : 0.0f,At<std::uint16_t>(core,kCoreDemolition));
    }
    rotation.Finish(demand);
    counts.rounds+=static_cast<unsigned>(lastRounds);
    if(walked==kMostWalked && n && n!=sentinel)++counts.truncated;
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
