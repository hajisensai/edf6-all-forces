#include "building_sync_logic.h"
#include "building_structure_runtime.h"
#include "online_authority.h"
#include "plugin_net.h"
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
    } else if(peer==plugin_net::HostPeer() && row.kind!=Kind::request && seq>cursor) {
        const auto key=Identity(row);
        const auto count=BuildingModelParts(std::get<1>(key));
        if(!count)return true;
        if(row.kind==Kind::group ? row.motion.parts.back()>=count :
           (row.hit.part!=kFoundation && row.hit.part>=count))return true;
        // The transport delivers this channel reliably in order; maps stream their actual
        // objects later. Keep the latest update for each role until its instance resolves.
        auto& wait=pending[key];
        if(wait.sequence)delivery.erase(wait.sequence);
        wait={seq,std::move(row)};
        delivery.emplace(seq,key);
        cursor=seq;nextPoll=now+50;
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
void Clear() noexcept {
    authority=false;
    const std::lock_guard<std::mutex> guard(lock);
    journal={};active={};pending.clear();delivery.clear();cursor=0;nextPoll=0;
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
    // Iterate in delivery order; an already streaming building may be ready before an older one.
    std::set<std::uint32_t> blocked;
    unsigned applied=0;
    for(auto it=delivery.begin();it!=delivery.end() && applied<8;) {
        const auto wait=pending.find(it->second);
        const auto record=std::get<1>(it->second);
        if(blocked.count(record)){++it;continue;}
        const auto& c=wait->second.state;
        if(c.kind==Kind::group ? ReplayBuildingGroup(c.motion) : ReplayBuildingBreak(c.hit)){
            pending.erase(wait);it=delivery.erase(it);++applied;
        } else {
            blocked.insert(record);++it;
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
