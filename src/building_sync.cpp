#include "building_sync_logic.h"
#include "building_structure_runtime.h"
#include "online_authority.h"
#include "plugin_net.h"
#include "plugin_log.h"
#include "room_pack.h"
#include <Windows.h>
#include <atomic>
#include <mutex>
#include <set>

namespace crew::buildingnet {
namespace {
std::mutex lock;
std::atomic<bool> authority{false};
Journal journal;
Run active;
// Receive and Tick are game-thread callbacks. Never retain a pointer to a live map object.
struct Waiting {std::uint64_t sequence=0;Change state;};
std::map<Key,Waiting> pending;
std::map<std::uint64_t,Key> delivery;
std::uint64_t cursor=0,nextPoll=0;
// The host's pushed messages (effects, shatters) in arrival order, played at the next Tick. A shatter that cannot be
// played (its building not there yet) is dropped: the journal's broken rows of its parts still come.
std::vector<Change> pushed;
constexpr std::size_t kPushedLimit=256;
// Parts a shatter removed here ahead of the journal: its older group rows still list them (they were sent before the
// host's broken rows); those rows go on without them.
std::set<std::pair<std::uint32_t,std::uint32_t>> shattered;
// Buildings a row could not be replayed on (Tick): destroyed whole by the native here; their later rows are dropped.
std::set<std::uint32_t> abandoned;

// The parts a shatter took out of a group row (false: nothing of it left).
bool WithoutShattered(Group& g) {
    auto& ids=g.parts;
    ids.erase(std::remove_if(ids.begin(),ids.end(),[&](std::uint32_t id){return shattered.count({g.record,id})!=0;}),ids.end());
    return !ids.empty();
}
void Drop(std::map<std::uint64_t,Key>::iterator& it) {
    pending.erase(it->second);it=delivery.erase(it);
}

bool Receive(std::uint32_t peer,const char*,const void* bytes,std::size_t size,std::uint64_t now) noexcept {
    if(!plugin_net::Ready() || roompack::TerrainDestructRefusal(plugin_net::Host()))return true;
    Change row;
    Run run;
    std::uint64_t seq;
    if(!Decode(bytes,size,run,seq,row) || !(run==active))return true;
    if(plugin_net::Host()) {
        if(row.kind!=Kind::request || !BuildingModeInEffect())return true;
        // No per-connection history. A failed reliable send stops this page; the next
        // request repeats from the last sequence actually received by that client.
        std::vector<Bytes> page;
        {
            const std::lock_guard<std::mutex> guard(lock);
            const auto& rows=journal.Rows();
            for(auto it=rows.upper_bound(seq);it!=rows.end() && page.size()<8;++it)
                page.push_back(Encode(active,it->first,it->second));
        }
        for(const Bytes& b:page)
            if(b.empty() || !plugin_net::Send(peer,b.data(),b.size()))break;
    } else if(peer==plugin_net::HostPeer() && Pushed(row.kind)) {
        const auto record=row.kind==Kind::effect ? row.effect.record : row.motion.record;
        const auto count=BuildingModelParts(record);
        if(!count || (row.kind==Kind::shatter && row.motion.parts.back()>=count) || pushed.size()>=kPushedLimit)return true;
        pushed.push_back(std::move(row));
    } else if(peer==plugin_net::HostPeer() && row.kind!=Kind::request && seq>cursor) {
        const auto record=row.kind==Kind::group ? row.motion.record : row.hit.record;
        const auto count=BuildingModelParts(record);
        if(!count)return true;
        if(row.kind==Kind::group ? row.motion.parts.back()>=count :
           (row.hit.part!=kFoundation && row.hit.part>=count))return true;
        cursor=seq;nextPoll=now+50;
        if(abandoned.count(record) || (row.kind==Kind::group && !WithoutShattered(row.motion)))return true;
        const auto key=Identity(row);
        // The transport delivers this channel reliably in order; maps stream their actual
        // objects later. Keep the latest update for each role until its instance resolves.
        auto& wait=pending[key];
        if(wait.sequence)delivery.erase(wait.sequence);
        wait={seq,std::move(row)};
        delivery.emplace(seq,key);
    }
    return true;
}
}
void Broken(const Break& hit) noexcept {
    if(!authority.load())return;
    Change row;row.kind=Kind::broken;row.hit=hit;
    const std::lock_guard<std::mutex> guard(lock);
    journal.Put(std::move(row));
}
void Moved(const Group& group) noexcept {
    if(group.parts.empty() || !authority.load())return;
    Change row;row.kind=Kind::group;row.motion=group;
    const std::lock_guard<std::mutex> guard(lock);
    journal.Put(std::move(row));
}
void Effect(const Fx& fx) noexcept {
    if(!authority.load())return;
    Change row;row.kind=Kind::effect;row.effect=fx;
    const auto bytes=Encode(active,0,row);
    if(!bytes.empty())plugin_net::Broadcast(bytes.data(),bytes.size());
}
void Shattered(const Group& pose,std::uint32_t seed) noexcept {
    if(pose.parts.empty() || !authority.load())return;
    Change row;row.kind=Kind::shatter;row.motion=pose;row.seed=seed;
    const auto bytes=Encode(active,0,row);
    if(!bytes.empty())plugin_net::Broadcast(bytes.data(),bytes.size());
}
void Clear() noexcept {
    authority=false;
    const std::lock_guard<std::mutex> guard(lock);
    journal={};active={};pending.clear();delivery.clear();cursor=0;nextPoll=0;
    pushed.clear();shattered.clear();abandoned.clear();
}
void Tick(std::uint64_t data,std::uint32_t run) noexcept {
    const Run key{data,run};
    if(!(active==key)){
        if(active.data && active.serial)Clear();
        active=key;
    }
    authority=data && run && plugin_net::Host() && BuildingModeInEffect();
    if(!data || !run || !plugin_net::Ready() || plugin_net::Host() || !BuildingModeInEffect())return;
    const auto now=GetTickCount64();
    if(now>=nextPoll){
        const auto request=Encode(active,cursor,Change{});
        plugin_net::SendHost(request.data(),request.size());
        nextPoll=now+500;
    }
    // The host's pushed messages first: they happened before any row still to come.
    auto incoming=std::move(pushed);pushed.clear();
    for(auto& c:incoming) {
        if(c.kind==Kind::effect){ReplayBuildingCollapseFx(c.effect);continue;}
        const auto record=c.motion.record;
        if(abandoned.count(record))continue;
        std::vector<std::uint32_t> removed;
        if(!ReplayBuildingShatter(c.motion,c.seed,removed))continue;
        for(auto id:removed)shattered.insert({record,id});
        // Rows already waiting for this building lose those parts too.
        for(auto it=delivery.begin();it!=delivery.end();) {
            auto& state=pending.at(it->second).state;
            if(state.kind!=Kind::group || state.motion.record!=record || WithoutShattered(state.motion)){++it;continue;}
            Drop(it);
        }
    }
    // Iterate in delivery order; an already streaming building may be ready before an older one.
    std::set<std::uint32_t> blocked;
    unsigned applied=0;
    for(auto it=delivery.begin();it!=delivery.end() && applied<8;) {
        const auto wait=pending.find(it->second);
        const auto record=std::get<1>(it->second);
        if(blocked.count(record)){++it;continue;}
        if(abandoned.count(record)){Drop(it);continue;}
        const auto& c=wait->second.state;
        if(c.kind==Kind::group ? ReplayBuildingGroup(c.motion) : ReplayBuildingBreak(c.hit)){
            Drop(it);++applied;
            continue;
        }
        const auto status=BuildingReplayStatus(record);
        switch(status) {
        case Replay::waiting:   // its object streams in later: this building's rows wait, in order
            blocked.insert(record);++it;
            break;
        case Replay::finished:  // destroyed whole already: nothing of the row is left to show
            Drop(it);
            break;
        default: {
            // The building is here and the host's row does not fit it: never hold its later rows behind this one. It
            // goes the native way, whole, as it would have without the building physics; the rest of its rows are dropped.
            Log("BUILDING REPLAY record=%u %s part=%u failed (%s): destroyed whole by the native here",record,
                c.kind==Kind::group ? "group" : "break",c.kind==Kind::group ? c.motion.parts.front() : c.hit.part,
                status==Replay::live ? "the row does not fit" : "not split on this machine");
            abandoned.insert(record);
            AbandonBuildingReplay(record);
            const auto at=it->first;
            for(auto rest=delivery.begin();rest!=delivery.end();)
                if(std::get<1>(rest->second)==record)Drop(rest);else ++rest;
            it=delivery.upper_bound(at);
            break;
        }
        }
    }
}
bool Authoritative() noexcept { return authority.load(); }
void Suspend() noexcept { authority=false; }
} // namespace crew::buildingnet

namespace crew {
plugin_net::Channel BuildingNetChannel() noexcept {
    plugin_net::Channel c;
    c.name="building structure";c.magic=buildingnet::kMagic;c.version=buildingnet::kVersion;
    c.minSize=buildingnet::kHeader;c.maxSize=plugin_net::kMaxPayload;c.receive=&buildingnet::Receive;
    return c;
}
}
