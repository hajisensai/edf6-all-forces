#include "building_sync_logic.h"
#include "building_structure_runtime.h"
#include "plugin_net.h"
#include <cstdio>

using namespace crew::buildingnet;
namespace {
bool host=true,enabled=true,objectReady=false,roomMatches=true;
std::vector<Bytes> sent;
std::vector<unsigned> removed;
std::vector<Group> poses;
int failures=0;
void Check(bool ok,int line){if(!ok){++failures;std::fprintf(stderr,"failed line %d\n",line);}}
#define CHECK(x) Check((x),__LINE__)
}
namespace crew::plugin_net {
bool Ready() noexcept {return true;}
bool Host() noexcept {return host;}
std::uint32_t HostPeer() noexcept {return 1;}
bool Send(std::uint32_t peer,const void* p,std::size_t n) noexcept {
    if(peer!=2)return false;
    const auto* data=static_cast<const unsigned char*>(p);
    sent.emplace_back(data,data+n);return true;
}
bool SendHost(const void* p,std::size_t n) noexcept {return Send(2,p,n);}
}
namespace crew::roompack {
const char* TerrainDestructRefusal(bool) noexcept {return roomMatches ? nullptr : "map mismatch";}
}
namespace crew {
bool BuildingModeInEffect() noexcept {return enabled;}
std::size_t BuildingModelParts(std::uint32_t record) noexcept {return record==78 ? 4096 : 0;}
bool ReplayBuildingBreak(const Break& b) noexcept {if(objectReady)removed.push_back(b.part);return objectReady;}
bool ReplayBuildingGroup(const Group& g) noexcept {if(objectReady)poses.push_back(g);return objectReady;}
}
int main(){
    const Run run{0x1687334,334},next{run.data,335};
    const auto channel=crew::BuildingNetChannel();
    auto receive=[&](unsigned peer,const Bytes& data){
        channel.receive(peer,"",data.data(),data.size(),0);
    };
    Clear();Tick(run.data,run.serial);CHECK(Authoritative());
    Break hit;hit.record=78;hit.part=17;hit.seed=963;hit.radius=4;hit.centre={2,3,4};
    Broken(hit);Broken(hit);
    Group g;g.record=78;g.parts={2,4095,27};g.centre={2,65,3};g.origin={2,96,3};g.yaw=0.35f;
    Moved(g);
    g.centre.y=20;g.angles.z=1.3f;g.sleeping=true;
    Moved(g);
    hit.part=2;Broken(hit); // former group's first ordinal disappeared
    Moved(g); // late state from its physics callback still listing the detached part
    receive(2,Encode(next,0,Change{}));CHECK(sent.empty());
    roomMatches=false;receive(2,Encode(run,0,Change{}));CHECK(sent.empty());roomMatches=true;
    receive(2,Encode(run,0,Change{}));CHECK(sent.size()==3);
    const auto snapshot=sent;sent.clear();
    for(const auto& b:snapshot)CHECK(b.size()<=1024);
    Clear();host=false;Tick(run.data,run.serial);CHECK(!Authoritative()&&sent.size()==1);sent.clear();
    for(const auto& row:snapshot)receive(99,row); // another guest cannot author any rows
    Tick(run.data,run.serial);CHECK(removed.empty()&&poses.empty());
    for(const auto& row:snapshot)receive(1,row);
    Tick(run.data,run.serial);CHECK(removed.empty()&&poses.empty()); // model still streaming
    objectReady=true;Tick(run.data,run.serial);
    CHECK((removed==std::vector<unsigned>{17,2}));
    CHECK(poses.size()==1 && (poses.front().parts==std::vector<unsigned>{27,4095}));
    CHECK(poses.size()==1 && poses[0].sleeping && poses[0].centre.y==20 && poses[0].angles.z==1.3f);
    for(const auto& row:snapshot)receive(1,row);
    Tick(run.data,run.serial);CHECK(removed.size()==2&&poses.size()==1);
    Clear();Tick(next.data,next.serial);
    for(const auto& row:snapshot)receive(1,row);
    Tick(next.data,next.serial);CHECK(removed.size()==2&&poses.size()==1); // same map, new run
    Change bad;bad.kind=Kind::broken;bad.hit.record=9999;bad.hit.part=1;
    receive(1,Encode(next,1,bad));Tick(next.data,next.serial);CHECK(removed.size()==2);
    bad.hit.record=78;bad.hit.part=kFoundation+1;
    receive(1,Encode(next,2,bad));Tick(next.data,next.serial);CHECK(removed.size()==2);
    bad.hit.part=kFoundation;
    receive(1,Encode(next,3,bad));Tick(next.data,next.serial);CHECK(removed.back()==kFoundation);
    // A join in the middle of a parent cluster splitting sees each of its four surviving parts once.
    Journal split;
    Change original;original.kind=Kind::group;original.motion.record=78;original.motion.parts={1,2,3,4,5};
    split.Put(original);
    bad.hit.part=3;split.Put(bad);
    original.motion.parts={4,5};original.motion.centre.y=7;split.Put(original);
    CHECK(split.Rows().size()==3);
    std::vector<unsigned> parts;
    for(const auto& row:split.Rows())if(row.second.kind==Kind::group) {
        const auto& group=row.second.motion;
        parts.insert(parts.end(),group.parts.begin(),group.parts.end());
        CHECK(group.centre.y==(group.parts.front()==4 ? 7 : 0));
    }
    std::sort(parts.begin(),parts.end());CHECK((parts==std::vector<unsigned>{1,2,4,5}));
    // Fixture #8 shares floor #6's transform. A second hit releases it as a
    // render-only fall; a joining guest must not also receive the former parent.
    Journal rail;
    Change joined;joined.kind=Kind::group;joined.motion.record=2816;
    joined.motion.parts={6,8};joined.motion.centre.y=7;rail.Put(joined);
    Change floor;floor.kind=Kind::broken;floor.hit.record=2816;floor.hit.part=6;rail.Put(floor);
    joined.motion.parts={8};joined.motion.centre.y=1;joined.motion.sleeping=true;rail.Put(joined);
    CHECK(rail.Rows().size()==2);
    unsigned visualRows=0;
    for(const auto& row:rail.Rows()) {
        const auto encoded=Encode(run,row.first,row.second);
        Run copyRun;std::uint64_t seq=0;Change restored;
        CHECK(Decode(encoded.data(),encoded.size(),copyRun,seq,restored));
        if(restored.kind==Kind::group) {
            ++visualRows;
            CHECK(restored.motion.parts==std::vector<unsigned>{8} && restored.motion.sleeping && restored.motion.centre.y==1);
        }
    }
    CHECK(visualRows==1);
    return failures!=0;
}
