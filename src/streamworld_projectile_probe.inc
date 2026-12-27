// Explicit offline check only. The two projectiles are created by EDF.
// Pin the existing primary roster briefly to reproduce a saturated pool.
// No collision hook, hit record, damage or terrain edit is fabricated by
// the fixture; the normal native sweep and the production gap path compete.
namespace projectiletest {
constexpr double kHeight=52.;
constexpr int kCount=2;
sw::BlockKey Key(int i) noexcept {return {12+5*i,-35};}
sw::BlockKey West(int i) noexcept {auto key=Key(i);--key.x;return key;}
double X(int n) noexcept {return probe.req.seam ? sw::BlockOriginX(Key(n))+2. : sw::BlockCentreX(Key(n));}
double WestX(int n) noexcept {return sw::BlockOriginX(Key(n))-sw::kCell;}
double Z(int n) noexcept {return sw::BlockCentreZ(Key(n));}
bool Clear(int i) noexcept {
    for(const auto& actor:bodiesNow)if(std::hypot(actor.x-X(i),actor.z-Z(i))<256.)return false;
    return !PlacedAt(X(i),Z(i)) && sw::InWindow(CurrentWindow(),Key(i));
}
void Fire() noexcept {
    auto& state=roundPair;
    state.fire=false;
    auto* const human=PlayerHuman();
    if(state.stage!=2 || !probe.req.projectiles || probe.run!=Run::kStraight || InSession() || !OnlineHostOnly() ||
       !human || human[kDead] || !edf41c::Ready()){ProbeStop("projectiles: native owner or factory unavailable");return;}
    // The same laser and required [mode=0] custom parameter as DevShoot.
    // Radius >= 3 asks the stock initializer for its building flag.
    alignas(4) static const std::int32_t plain[6]={0,1,12,1,0,0};
    edf41c::Bullet shot;
    shot.factory=L"LaserBullet02";
    shot.speed=8.f;shot.life=90;shot.damage=5000.f;shot.explosion=12.f;shot.size=.1f;
    shot.custom=reinterpret_cast<const edf41c::SgoNode*>(plain);
    const float down[3]={0.f,-1.f,0.f};
    for(int i=0;i<kCount;++i) {
        auto& target=state.test[i];
        const float at[3]={float(X(i)-origin.x),float(target.before+kHeight-origin.y),float(Z(i)-origin.z)};
        alignas(16) float matrix[16];
        edf41c::AimMatrix(at,down,matrix);
        void* made=nullptr;
        if(!edf41c::FireMade(human,matrix,shot,&made) || !made || !Readable(made,kBulletCore+kCorePos+0x30)) {
            ProbeStop("projectiles: stock bullet factory failed");return;
        }
        target.shot=ObjRef::Of(made);
        const auto* core=static_cast<const unsigned char*>(made)+kBulletCore;
        const auto flags=At<std::uint16_t>(core,kCoreDemolition);
        const auto radius=At<float>(core,kCoreBurst);
        Log("SWPAIR fired index=%d live=%d original_body=%u x=%.1f z=%.1f before=%.4f radius=%.3f flags=%u owner=%d",
            i,target.firstBody!=sw::kNoBodyId ? 1 : 0,target.firstBody,X(i),Z(i),target.before,radius,static_cast<unsigned>(flags),target.shot ? 1 : 0);
        if(!target.shot || !(radius>0.f) || !terraindig::DemolitionStrength(flags)) {
            ProbeStop("projectiles: the live bullet has no demolition payload or retained identity");return;
        }
    }
}
unsigned Events(int index,std::uint32_t& seq,bool west=false) noexcept {
    const auto* events=room.Table().EventsIn(west ? West(index) : Key(index));
    unsigned n=0;
    if(events)for(const auto& e:*events)
        if(e.seq>roundPair.head && std::hypot(e.x-X(index),e.z-Z(index))<3.){seq=e.seq;++n;}
    return n;
}
// Change only the representation of the adjacent floor. Its integer
// samples and heightfield origin compensate for each other. This exposes
// a centre-datum bug even on a genuine low-elevation geographic fixture.
constexpr int kEncoding=4096;
bool WestReady(int i,bool& waiting) noexcept {
    if(KeyLive(West(i)) || !reservefloor::Ensure(West(i),kEncoding))return false;
    waiting|=!reservefloor::Supported(West(i));
    return true;
}
bool WestCold(int i) noexcept {
    const auto id=roundPair.test[i].westBody;
    if(LiveAt(WestX(i),Z(i)) || id==sw::kNoBodyId)return false;
    const auto* world=Holder();
    if(!world)return false;
    const auto* body=HkBody(world,id);
    return !body || At<std::uint32_t>(body,kBodyId)!=id;
}
bool Step(std::vector<sw::Focus>& foci,std::set<sw::BlockKey>& pinned) {
    auto& state=roundPair;
    if(InSession() || !OnlineHostOnly())return false;
    if(state.stage==1) {
        foci.push_back({X(0),Z(0),0.,sw::kFooting});
        pinned.insert(Key(0));standing.push_back(Key(0));
        if(!field.complete || !KeyLive(Key(0)))return true;
        for(int s=0;s<GroundSlots();++s) {
            if(!blocks[s].live || !planSlots[s].used)return true;
            if(planSlots[s].key==Key(1))return false;
        }
        if(probe.req.seam) {
            bool pendingBody=false;
            for(int i=0;i<kCount;++i)if(!WestReady(i,pendingBody))return false;
            if(pendingBody)return true;
        }
        for(int n=0;n<kCount;++n) {
            if(!Clear(n))return false;
            auto& target=state.test[n];
            target.before=sw::SurfaceY(*edits,origin.y,X(n),Z(n));
            bool pool=false;
            const auto hit=GroundY(X(n),Z(n),&pool);
            if(!n) {
                if(!pool || !(std::abs(hit-target.before)<.02))return true;
                const int slot=SlotHolding(Key(n));
                if(slot<0)return false;
                target.firstBody=blocks[slot].bodyId;
            } else if(LiveAt(X(n),Z(n)) || pool || (std::isfinite(hit) && hit>=target.before-1.))return false;
            if(probe.req.seam) {
                const auto& tile=reservefloor::residents.at(West(n)).tile;
                const double westX=WestX(n),z=Z(n);
                const double ray=GroundY(westX,z,&pool);
                target.westBefore=sw::SurfaceY(*edits,origin.y,westX,z);
                target.westBody=tile.binding.id;
                const bool primary=sw::fringe::ReachesPool(blocks,landscape.get(),origin.y,X(n),target.before,z,12.f);
                const bool backup=reservefloor::ReachesFloor(X(n),target.before,z,12.);
                const double lift=double(tile.elevation)-sw::kBodyY-edits->BlockLift(West(n));
                Log("SWSEAM before index=%d west_body=%u lift=%.5f primary=%d reserve=%d pool=%d gap=%.5f",
                    n,target.westBody,lift,primary ? 1 : 0,backup ? 1 : 0,pool ? 1 : 0,std::abs(ray-target.westBefore));
                if(!pool || !(std::abs(ray-target.westBefore)<.02) || !backup || primary!=(n==0) ||
                   !(std::abs(std::abs(lift)-double(kEncoding)*sw::kHeightScale)<.001))return false;
            }
        }
        state.stage=2;state.fire=true;state.since=GameMs();state.head=room.Table().Head();
        Log("SWPAIR armed slots=%d live=1 absent=1 empty=2 epoch=%u",GroundSlots(),originEpoch);
    }
    if(state.stage==2) {
        // A short-lived demand for the actual primary slots. A continuing
        // projectile can still hit any current actor, shield or building.
        for(int s=0;s<GroundSlots();++s) {
            if(blocks[s].live)pinned.insert(blocks[s].at);
            if(planSlots[s].used)pinned.insert(planSlots[s].key);
        }
        if(state.fire)return true;
        bool pendingBody=false;
        if(probe.req.seam && (!WestReady(0,pendingBody) || !WestReady(1,pendingBody) || pendingBody))return false;
        bool complete=true;
        for(int i=0;i<kCount;++i) {
            auto& target=state.test[i];
            if(objref::ExistsHeld(target.shot)) {
                ++target.samples;complete=false;
                if(target.samples<=10) {
                    const auto* core=target.shot.Obj()+kBulletCore;
                    Log("SWPAIR path index=%d age=%u live=%d y=%.4f",i,At<std::uint32_t>(core,0xAF8),LiveAt(X(i),Z(i)) ? 1 : 0,
                        double(At<float>(core,kCorePos+4))+origin.y);
                }
            }
            if(Events(i,target.seq)!=1)complete=false;
        }
        if(!complete && GameMs()-state.since<3000)return true;
        for(int i=0;i<kCount;++i) {
            auto& target=state.test[i];
            target.after=sw::SurfaceY(*edits,origin.y,X(i),Z(i));
            const unsigned count=Events(i,target.seq);
            Log("SWPAIR settled index=%d samples=%u captures=%u events=%u seq=%u before=%.4f after=%.4f",
                i,target.samples,target.captures,count,target.seq,target.before,target.after);
            if(target.samples<1 || target.captures!=unsigned(i) || count!=1 || !(target.before-target.after>.1))return false;
            if(probe.req.seam) {
                std::uint32_t other=0;
                const auto rows=Events(i,other,true);
                target.westAfter=sw::SurfaceY(*edits,origin.y,WestX(i),Z(i));
                bool onFloor=false;
                const double actual=GroundY(WestX(i),Z(i),&onFloor);
                Log("SWSEAM settled index=%d events=%u seq=%u pool=%d cut=%.5f gap=%.5f",
                    i,rows,other,onFloor ? 1 : 0,target.westBefore-target.westAfter,std::abs(actual-target.westAfter));
                if(!onFloor || rows!=1 || other!=target.seq || !(target.westBefore-target.westAfter>.1) ||
                   !(std::abs(actual-target.westAfter)<.02))return false;
            }
        }
        if(!complete || state.test[0].seq==state.test[1].seq)return false;
        state.stage=3;
    }
    if(state.stage==3 && !LiveAt(X(0),Z(0)) && !LiveAt(X(1),Z(1)) &&
       (!probe.req.seam || (WestCold(0) && WestCold(1)))) {
        Log("SWPAIR unloaded count=2 epoch=%u",originEpoch);
        state.stage=4;
    }
    return true;
}
void Return(unsigned char* human,std::vector<sw::Focus>& foci,std::set<sw::BlockKey>& pinned) {
    auto& state=roundPair;
    if(InSession() || !OnlineHostOnly() || state.stage!=4 || state.returning<0 || state.returning>=kCount) {
        ProbeStop("projectiles: interruption during return");return;
    }
    const int i=state.returning;
    auto& target=state.test[i];
    const double x=X(i),z=Z(i);
    const double surface=sw::SurfaceY(*edits,origin.y,x,z);
    Arrive(foci,pinned,x,z);
    if(probe.req.seam) {
        foci.push_back({WestX(i),z,0.,sw::kFooting});
        pinned.insert(West(i));standing.push_back(West(i));
    }
    if(state.warp) {
        if(!Clear(i)){ProbeStop("projectiles: occupied return site");return;}
        const float at[3]={float(x-origin.x),float(surface-origin.y+.3),float(z-origin.z)};
        if(!WarpHuman(human,at)){ProbeStop("projectiles: return warp failed");return;}
        std::fill_n(reinterpret_cast<float*>(human+kHumanVel),3,0.f);
        playerMotion=Motion{};
        state.warp=false;state.since=GameMs();
        return;
    }
    const float* p=reinterpret_cast<const float*>(human+kPosition);
    const double away=std::hypot(p[0]+origin.x-x,p[2]+origin.z-z);
    bool pool=false;
    const double ray=GroundY(x,z,&pool);
    std::uint32_t seq=0;
    const unsigned count=Events(i,seq);
    const bool support=human[kHumanSupport]!=0;
    const bool ok=pool && support && away<6. && count==1 && seq==target.seq &&
                  std::abs(ray-target.after)<.02 && std::abs(surface-target.after)<.0001;
    if((!ok || GameMs()-state.since<500) && GameMs()-state.since<7000)return;
    Log("SWPAIR return index=%d epoch=%u pool=%d support=%d away=%.4f events=%u seq=%u ray=%.5f surface=%.5f expected=%.5f",
        i,originEpoch,pool ? 1 : 0,support ? 1 : 0,away,count,seq,ray,surface,target.after);
    if(!ok){ProbeStop("projectiles: crater, body or native landing was lost");return;}
    if(probe.req.seam) {
        std::uint32_t other=0;
        const auto rows=Events(i,other,true);
        const int slot=SlotHolding(West(i));
        bool onFloor=false;
        const double actual=GroundY(WestX(i),z,&onFloor);
        const auto id=slot>=0 ? blocks[slot].bodyId : sw::kNoBodyId;
        Log("SWSEAM return index=%d events=%u seq=%u old=%u new=%u pool=%d gap=%.5f",
            i,rows,other,target.westBody,id,onFloor ? 1 : 0,std::abs(actual-target.westAfter));
        if(!onFloor || rows!=1 || other!=target.seq || slot<0 || id==target.westBody || !(std::abs(actual-target.westAfter)<.02)) {
            ProbeStop("projectiles: seam event or alternate floor re-entry failed");return;
        }
    }
    if(++state.returning<kCount){state.warp=true;return;}
    Log("SWPAIR done shots=2 native=1 recovered=1 reentered=2");
    Log("SWRUN straight done flown=%.0f shifts=%u epoch=%u samples=%d",probe.s,originEpoch-probe.shiftsFrom,originEpoch,probe.samples);
    ProbeStop(nullptr);
}
} // namespace projectiletest
