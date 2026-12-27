// Exact unrendered floor for a genuinely occupied, unallocated contact
// tile. This is a secondary owner only while the ordinary planner has no
// slot. Primary geometry, actor and camera priorities are unchanged.
namespace reservefloor {
struct Resident {
    Tile tile;
    bool active=false,dirty=false;
    ULONGLONG seen=0,created=0,waiting=0;
};
std::map<sw::BlockKey,Resident> residents;
bool Supported(sw::BlockKey key) noexcept {
    if(residents.empty())return false;
    const auto it=residents.find(key);
    return it!=residents.end() && it->second.active;
}
// After a burst of arrivals, the last free visual slot must serve an
// actual player before one of the distant tiles already supported here.
void Prioritize(std::vector<sw::Focus>& foci,const std::set<sw::BlockKey>& players,const std::set<sw::BlockKey>& direct) noexcept {
    for(auto& f:foci)if(f.priority==sw::kFooting) {
        const auto key=sw::BlockOf(f.x,f.z);
        if(players.count(key) || direct.count(key))f.priority=sw::kFooting-1;
        else if(Supported(key))f.priority=sw::kLive;
    }
}
// A verified distant floor is already doing the physics. Leave it in
// place while the worker prepares the graphics. Never defer a missing
// physical surface, a nearby observer, or a failed/stalled worker.
bool WaitForMesh(sw::BlockKey key,const std::vector<sw::Focus>& views) noexcept {
    if(residents.empty())return false;
    const auto it=residents.find(key);
    if(it==residents.end() || !it->second.active || !Valid(it->second.tile))return false;
    bool seen=false;
    for(const auto& view:views)if(view.priority==sw::kPlayer || view.priority==sw::kCamera) {
        const double safe=8.*sw::kBlock+(std::max)(0.,view.radius);
        if(sw::detail::NearestSquared(view,key)<=safe*safe)return false;
        seen=true;
    }
    if(!seen)return false;
    const auto now=GameMs();
    if(!it->second.waiting)it->second.waiting=now;
    return now-it->second.waiting<250;
}
bool Owns(std::uint32_t id) noexcept {
    for(const auto& pair:residents)if(pair.second.active && pair.second.tile.binding.id==id)return true;
    return false;
}
bool Owns(sw::BlockKey key,std::uint32_t id) noexcept {
    const auto it=residents.find(key);
    return it!=residents.end() && it->second.active && it->second.tile.binding.id==id;
}
bool Position(const Tile& t) noexcept {
    if(!Valid(t))return false;
    const auto* raw=HkBody(Holder(),t.binding.id);
    if(!raw)return false;
    const float at[3]={float(sw::BlockOriginX(t.key)-origin.x),t.elevation,float(sw::BlockOriginZ(t.key)-origin.z)};
    const float* p=reinterpret_cast<const float*>(raw+kBodyPos);
    if(p[0]!=at[0] || p[1]!=at[1] || p[2]!=at[2]) {
        MoveBody(static_cast<unsigned char*>(t.body.ptr),Holder(),t.binding.id,at);
        raw=HkBody(Holder(),t.binding.id);
        if(!raw || !Valid(t))return false;
        p=reinterpret_cast<const float*>(raw+kBodyPos);
    }
    return p[0]==at[0] && p[1]==at[1] && p[2]==at[2];
}
void Mark(const sw::Event* event) noexcept {
    for(auto& pair:residents)if(!event || sw::update::Affected(pair.first,*event))pair.second.dirty=true;
}
bool Refit(Resident& spot) {
    auto& t=spot.tile;
    if(!Valid(t))return false;
    const auto faults=sw::site::Earth::Failures();
    std::vector<std::uint16_t> q;
    hf::Grid(*edits,t.key,origin.y,q);
    if(sw::site::Earth::Failures()!=faults || !hf::Recode(q,t.encoding))return false;
    auto* data=static_cast<std::uint16_t*>(const_cast<void*>(t.binding.samples));
    if(!Readable(data,q.size()*sizeof(*data),true))return false;
    const auto box=sw::update::Changed(data,q.data(),true);
    if(box.Any()) {
        Flush();
        if(!Valid(t))return false;
        box.Write(data,q.data());
        reinterpret_cast<UpdateRegionFn>(image+kUpdateRegion)(const_cast<void*>(t.binding.shape),box.x0,box.z0,box.x1,box.z1);
        reinterpret_cast<RebuildFn>(image+kRebuildBody)(Holder()+kWriteIface,t.binding.id,0);
        t.centre=q[128*sw::kSamples+128];
    }
    spot.dirty=false;
    return true;
}
bool Ensure(sw::BlockKey key,unsigned encoding=0) noexcept {
    if(!sw::InWindow(CurrentWindow(),key))return false;
    const auto now=GameMs();
    auto it=residents.find(key);
    try {
        if(it==residents.end()) {
            it=residents.try_emplace(key).first;
            auto& entry=it->second;
            if(!Create(entry.tile,key,encoding)) {
                if(Release(entry.tile))residents.erase(it);
                return false;
            }
            entry.created=now;
            StreamWorldPropsBlockIn(key.x,key.z,origin.x,origin.y,origin.z);
            Log("SWRESIDENT attach x=%d z=%d count=%zu",key.x,key.z,residents.size());
        }
        auto& entry=it->second;
        entry.seen=now;entry.waiting=0;
        entry.active=entry.active ? Valid(entry.tile) : Position(entry.tile);
        if(!entry.active)return now-entry.created<500 && Valid(entry.tile,false);
        return !entry.dirty || Refit(entry);
    } catch(...) {
        if(it!=residents.end() && !it->second.tile.body.ctrl)residents.erase(it);
        return false;
    }
}
void Promote(sw::BlockKey key) noexcept {
    if(residents.empty())return;
    auto it=residents.find(key);
    if(it==residents.end())return;
    const auto waited=it->second.waiting ? GameMs()-it->second.waiting : 0;
    if(Release(it->second.tile)) {
        residents.erase(it);
        Log("SWRESIDENT promote x=%d z=%d count=%zu waited_ms=%llu",key.x,key.z,residents.size(),
            static_cast<unsigned long long>(waited));
    } else Log("SWRESIDENT promotion conflict x=%d z=%d",key.x,key.z);
}
void Sweep(bool all,bool retire) noexcept {
    if(residents.empty())return;
    const auto now=GameMs();
    for(auto it=residents.begin();it!=residents.end();) {
        auto& entry=it->second;
        if(!all && (!retire || now-entry.seen<2000 ||
                     std::find(standing.begin(),standing.end(),it->first)!=standing.end())) {
            entry.active=entry.active ? Valid(entry.tile) : Position(entry.tile);
            if(entry.active && entry.dirty) {
                try {Refit(entry);} catch(...) {}
            }
            ++it;continue;
        }
        if(!Release(entry.tile)){++it;continue;}
        const auto key=it->first;
        StreamWorldPropsBlockOut(key.x,key.z);
        it=residents.erase(it);
        Log("SWRESIDENT retire x=%d z=%d count=%zu",key.x,key.z,residents.size());
    }
}
bool Rebase() noexcept {
    const auto w=CurrentWindow();
    for(auto it=residents.begin();it!=residents.end();) {
        auto& entry=it->second;
        auto& t=entry.tile;
        if(!sw::InWindow(w,t.key)) {
            if(!Release(t))return false;
            StreamWorldPropsBlockOut(t.key.x,t.key.z);
            it=residents.erase(it);continue;
        }
        if(!Valid(t,false))return false;
        entry.active=Position(t);
        StreamWorldPropsBlockOut(t.key.x,t.key.z);
        StreamWorldPropsBlockIn(t.key.x,t.key.z,origin.x,origin.y,origin.z);
        ++it;
    }
    return true;
}
bool Reached(const sw::FarShell& shot) noexcept {
    for(const auto& item:residents)if(item.second.active) {
        const auto t=sw::Focus{shot.x,shot.z,shot.radius,sw::kShell};
        if(sw::detail::NearestSquared(t,item.first)<=shot.radius*shot.radius)return true;
    }
    return false;
}
bool ReachesFloor(double x,double y,double z,double radius) noexcept {
    struct Cell {sw::BlockKey at;bool live;const std::uint16_t* storage;float bodyY;};
    for(const auto& pair:residents)if(pair.second.active && Valid(pair.second.tile)) {
        const auto& t=pair.second.tile;
        const Cell tile[]={{t.key,true,static_cast<const std::uint16_t*>(t.binding.samples),t.elevation}};
        if(sw::fringe::ReachesPool(tile,landscape.get(),origin.y,x,y,z,radius))return true;
    }
    return false;
}
} // namespace reservefloor
