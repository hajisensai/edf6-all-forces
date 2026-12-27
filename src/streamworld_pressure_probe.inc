// An explicit offline fixture. A private plan pins the actual full
// primary roster, then submits synthetic contact requirements to the same
// LayStanding / Ensure path. It never creates or manipulates combatants.
namespace pressuretest {
constexpr int kCount=160;
sw::BlockKey Key(int n) noexcept {return {12+n%16,-35+n/16};}
bool Gone(std::uint32_t id) noexcept {
    const auto* world=Holder();
    if(!world)return false;
    const auto* b=HkBody(world,id);
    return !b || At<std::uint32_t>(b,kBodyId)!=id;
}
bool ReadAll(float& gap) noexcept {
    gap=0.f;
    for(int n=0;n<kCount;++n) {
        const auto i=reservefloor::residents.find(Key(n));
        if(i==reservefloor::residents.end())return false;
        float e=0;
        if(!reservefloor::Ray(i->second.tile,e))return false;
        gap=(std::max)(gap,e);
    }
    return true;
}
void Requests() {
    if(probe.run!=Run::kStraight || !probe.req.pressure)return;
    auto& check=probe.pressure;
    if(check.stage==1 && check.asked<kCount)++check.asked;
    if(check.stage>=1 && check.stage<=3) {
        for(int i=check.stage==3 ? 1 : 0;i<check.asked;++i)standing.push_back(Key(i));
    } else if(check.stage==5)standing.push_back(Key(1));
}
bool Step(std::vector<sw::Focus>& foci,std::set<sw::BlockKey>& pinned) {
    if(InSession() || !OnlineHostOnly())return false;
    auto& check=probe.pressure;
    const auto now=GameMs();
    const auto advance=[&](unsigned stage) {check.stage=stage;check.since=now;};
    const auto expired=[&]() {return now-check.since>6000;};
    if(check.stage==0) {
        if(originEpoch!=probe.shiftsFrom)return false;
        std::set<sw::BlockKey> held;
        std::vector<sw::Slot> primary;
        for(int s=0;s<GroundSlots();++s) {
            if(!blocks[s].live)return true;
            held.insert(blocks[s].at);
            primary.push_back({true,blocks[s].at});
        }
        if(held.size()!=primary.size())return true;
        const auto w=CurrentWindow();
        std::vector<sw::Focus> demand;
        for(int n=0;n<kCount;++n) {
            const auto key=Key(n);
            if(!sw::InWindow(w,key) || KeyLive(key))return false;
            demand.push_back({sw::BlockCentreX(key),sw::BlockCentreZ(key),0.,sw::kFooting});
        }
        const auto result=sw::Plan(demand,primary,held,{kCount,512.},&w);
        if(!result.ops.empty() || result.unmet.size()!=kCount)return false;
        Log("SWPRESSURE start synthetic=%d primary=%zu held=%zu unmet=%zu epoch=%u",
            kCount,primary.size(),held.size(),result.unmet.size(),originEpoch);
        advance(1);
    } else if(check.stage==1) {
        if(check.asked<kCount)return true;
        float gap;
        if(!ReadAll(gap))return !expired();
        for(int n=0;n<2;++n) {
            const auto key=Key(n);
            const auto& floor=reservefloor::residents.at(key).tile;
            check.id[n]=floor.binding.id;check.centre[n]=floor.centre;
            if(!DigAt(sw::BlockCentreX(key),sw::BlockCentreZ(key),16.,3.))return false;
        }
        Log("SWPRESSURE ready verified=%d gap=%.6f first=%u second=%u",kCount,gap,check.id[0],check.id[1]);
        advance(2);
    } else if(check.stage==2) {
        if(originEpoch==probe.shiftsFrom)return true;
        float gap;
        if(!ReadAll(gap))return false;
        for(int n=0;n<2;++n) {
            const auto& floor=reservefloor::residents.at(Key(n)).tile;
            if(floor.binding.id!=check.id[n] || floor.centre+32>check.centre[n])return false;
            check.centre[n]=floor.centre;
        }
        Log("SWPRESSURE shifted epoch=%u verified=%d gap=%.6f edited=2",originEpoch,kCount,gap);
        advance(3);
    } else if(check.stage==3) {
        const auto key=Key(0);
        const double x=sw::BlockCentreX(key),z=sw::BlockCentreZ(key);
        // Ask the normal planner for one visible tile. The spare must
        // hand its edit and its prop identity back without a second floor.
        foci.push_back({x,z,0.,sw::kFooting});pinned.insert(key);standing.push_back(key);
        if(!KeyLive(key) || !Gone(check.id[0]))return !expired();
        const int s=SlotHolding(key);
        bool pool=false;
        const double ray=GroundY(x,z,&pool),surface=sw::SurfaceY(*edits,origin.y,x,z);
        if(s<0 || reservefloor::residents.count(key) || !pool || !(std::abs(ray-surface)<.02))return !expired();
        Log("SWPRESSURE promoted old=%u new=%u gap=%.6f",check.id[0],blocks[s].bodyId,std::abs(ray-surface));
        advance(4);
    } else if(check.stage==4) {
        if(!reservefloor::residents.empty() || !Gone(check.id[1]))return !expired();
        Log("SWPRESSURE drained retired=%d remaining=0",kCount);
        advance(5);
    } else if(check.stage==5) {
        const auto i=reservefloor::residents.find(Key(1));
        float gap=0;
        if(i==reservefloor::residents.end() || !reservefloor::Ray(i->second.tile,gap))return !expired();
        const auto& floor=i->second.tile;
        check.again=floor.binding.id;
        if(check.again==check.id[1] || !Gone(check.id[1]) || floor.centre!=check.centre[1])return false;
        Log("SWPRESSURE returned old=%u new=%u gap=%.6f edit_retained=1",check.id[1],check.again,gap);
        advance(6);
    } else if(check.stage==6) {
        if(!reservefloor::residents.empty() || !Gone(check.again))return !expired();
        Log("SWPRESSURE done retired=%d remaining=0",kCount+1);
        advance(7);
    }
    return true;
}
} // namespace pressuretest
