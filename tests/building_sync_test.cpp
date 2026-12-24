#include "building_sync_logic.h"
#include "building_structure_runtime.h"
#include "plugin_net.h"
#include "mod_room.h"
#include <cmath>
#include <cstring>
#include <cstdio>

using namespace crew::buildingnet;
namespace {
bool host=true,enabled=true,objectReady=false,roomMatches=true;
std::vector<Bytes> sent;
std::vector<unsigned> removed;
std::vector<Group> poses;
std::vector<Bytes> broadcast;
std::vector<Fx> played;
std::vector<Group> shatters;
std::vector<unsigned> abandonedRecords;
std::vector<unsigned> shatterRemoves;          // what the stub shatter removes
Replay status=Replay::waiting;
unsigned failRecord=0;
// A streamed prop (building id 2^63 | 0x55): laid out here under record 300 while streamHere.
bool streamHere=false;
constexpr std::uint64_t kProp=(std::uint64_t{1}<<63)|0x55;
std::vector<unsigned> removedRecords;                          // a building whose rows fail on a live object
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
std::uint32_t Broadcast(const void* p,std::size_t n) noexcept {
    const auto* data=static_cast<const unsigned char*>(p);
    broadcast.emplace_back(data,data+n);return 1;
}
}
namespace crew::roompack {
const char* TerrainDestructRefusal(bool) noexcept {return roomMatches ? nullptr : "map mismatch";}
}
namespace crew {
bool BuildingModeInEffect() noexcept {return enabled;}
std::size_t BuildingModelParts(std::uint64_t id) noexcept {return id==79 ? 4096 : id==kProp ? 6 : 0;}
std::uint64_t BuildingId(std::uint32_t record) noexcept {return record==300 && streamHere ? kProp : std::uint64_t{record}+1;}
bool BuildingRecord(std::uint64_t id,std::uint32_t& record) noexcept {
    if(id==kProp){record=300;return streamHere;}
    if(!id || id>0x100000000ull)return false;
    record=static_cast<std::uint32_t>(id-1);return true;
}
bool ReplayBuildingBreak(const Break& b) noexcept {
    if(b.record==failRecord)return false;
    if(objectReady)removedRecords.push_back(b.record);
    if(objectReady)removed.push_back(b.part);return objectReady;
}
bool ReplayBuildingGroup(const Group& g) noexcept {
    if(g.record==failRecord)return false;
    if(objectReady)poses.push_back(g);return objectReady;
}
int logs=0;
void Log(const char*,...) noexcept {++logs;}
Replay BuildingReplayStatus(std::uint32_t) noexcept {return status;}
void AbandonBuildingReplay(std::uint32_t record) noexcept {abandonedRecords.push_back(record);}
bool ReplayBuildingShatter(const Group& pose,std::uint32_t,std::vector<std::uint32_t>& out) noexcept {
    out.clear();
    if(!objectReady)return false;
    shatters.push_back(pose);out=shatterRemoves;return !out.empty();
}
void ReplayBuildingCollapseFx(const Fx& fx) noexcept {played.push_back(fx);}
}
namespace {
bool Near(float a,float b){return std::fabs(a-b)<1e-4f;}
bool Same(Vec3 a,Vec3 b){return Near(a.x,b.x)&&Near(a.y,b.y)&&Near(a.z,b.z);}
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
    Change bad;bad.kind=Kind::broken;bad.building=10000;bad.hit.part=1;
    receive(1,Encode(next,1,bad));Tick(next.data,next.serial);CHECK(removed.size()==2);
    bad.building=79;bad.hit.part=kFoundation+1;
    receive(1,Encode(next,2,bad));Tick(next.data,next.serial);CHECK(removed.size()==2);
    bad.hit.part=kFoundation;
    receive(1,Encode(next,3,bad));Tick(next.data,next.serial);CHECK(removed.back()==kFoundation);
    // A join in the middle of a parent cluster splitting sees each of its four surviving parts once.
    Journal split;
    Change original;original.kind=Kind::group;original.building=79;original.motion.parts={1,2,3,4,5};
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
    Change joined;joined.kind=Kind::group;joined.building=2817;
    joined.motion.parts={6,8};joined.motion.centre.y=7;rail.Put(joined);
    Change floor;floor.kind=Kind::broken;floor.building=2817;floor.hit.part=6;rail.Put(floor);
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

    // ---- v2: a group's motion, the pushed effect and shatter ----
    static_assert(kVersion>=3 && crew::kAllForcesRoomProtocol>=62,"BULD v3 takes a new room protocol");
    // A room of the protocol before this channel's v2 is another protocol's: it is refused before the join.
    CHECK(crew::OtherAllForcesProtocol(0x41460000+(44<<8)+0x93)==44);
    {
        Change c;c.kind=Kind::group;
        c.building=79;c.motion.parts={3,9,4095};c.motion.origin={1,2,3};c.motion.centre={4,5,6};
        c.motion.angles={0.1f,0.2f,0.3f};c.motion.yaw=0.4f;c.motion.velocity={1,-7,2};c.motion.spin={0.5f,0,-0.25f};
        c.motion.accel={0,-14.7f,0};c.motion.clearance=3.5f;
        const auto bytes=Encode(run,5,c);
        Run r;std::uint64_t seq=0;Change back;
        CHECK(!bytes.empty() && Decode(bytes.data(),bytes.size(),r,seq,back) && seq==5 && back.kind==Kind::group);
        CHECK(back.motion.parts==c.motion.parts && Same(back.motion.velocity,c.motion.velocity) &&
              Same(back.motion.spin,c.motion.spin) && Same(back.motion.accel,c.motion.accel) &&
              Near(back.motion.clearance,3.5f) && Same(back.motion.centre,c.motion.centre));
        CHECK(Encode(run,0,c).empty());                     // a journal row is numbered
        // The same group as a shatter: pushed, unnumbered, with the building's seed.
        c.kind=Kind::shatter;c.seed=0xabcdef;
        CHECK(Encode(run,7,c).empty());
        const auto pushedBytes=Encode(run,0,c);
        CHECK(!pushedBytes.empty() && pushedBytes.size()<=crew::plugin_net::kMaxPayload &&
              Decode(pushedBytes.data(),pushedBytes.size(),r,seq,back) && seq==0 && back.kind==Kind::shatter &&
              back.seed==0xabcdef && back.motion.parts==c.motion.parts && Same(back.motion.velocity,c.motion.velocity));
        // A v1 message (an older build's) does not decode.
        auto old=bytes;old[4]=1;old[5]=old[6]=old[7]=0;
        CHECK(!Decode(old.data(),old.size(),r,seq,back));
        old[4]=2;   // nor a v2 one (a build of room protocol 61: the building as its own record)
        CHECK(!Decode(old.data(),old.size(),r,seq,back));
        // The building's id travels whole (a streamed prop's top bit too), and 0 names none.
        c.kind=Kind::group;c.building=kProp;
        const auto wide=Encode(run,9,c);
        CHECK(!wide.empty() && Decode(wide.data(),wide.size(),r,seq,back) && back.building==kProp && back.motion.record==0);
        c.building=0;CHECK(Encode(run,9,c).empty());
        auto zero=wide;std::memset(zero.data()+kHeader,0,8);
        CHECK(!Decode(zero.data(),zero.size(),r,seq,back));
        c.kind=Kind::shatter;c.building=79;
        // Nothing past the finite.
        auto broken=bytes;const float nan=std::nanf("");std::memcpy(broken.data()+kHeader+56,&nan,4);
        CHECK(!Decode(broken.data(),broken.size(),r,seq,back));
        Change e;e.kind=Kind::effect;
        e.effect={78,2,{10,20,30},3.5f,12.5f,6,8,9.5f,0.7f};e.building=79;
        const auto fx=Encode(run,0,e);
        CHECK(!fx.empty() && Decode(fx.data(),fx.size(),r,seq,back) && back.kind==Kind::effect && back.effect.kind==2 &&
              Same(back.effect.pos,e.effect.pos) && Near(back.effect.ground,3.5f) && Near(back.effect.weight,12.5f) &&
              Near(back.effect.footZ,8) && Near(back.effect.speed,9.5f) && Near(back.effect.yaw,0.7f));
        // The ground the dust spreads on travels with it, finite only.
        auto noGround=fx;const float nanGround=std::nanf("");std::memcpy(noGround.data()+kHeader+24,&nanGround,4);
        CHECK(!Decode(noGround.data(),noGround.size(),r,seq,back));
        e.effect.kind=4;
        const auto wrong=Encode(run,0,e);
        CHECK(!Decode(wrong.data(),wrong.size(),r,seq,back));
        // Neither is ever kept for a joining guest.
        Journal j;j.Put(e);j.Put(c);CHECK(j.Rows().empty());
    }
    // The host pushes effects and shatters to every guest and keeps neither: a request's page has only the journal.
    {
        objectReady=false;host=true;sent.clear();broadcast.clear();
        Clear();Tick(run.data,run.serial);CHECK(Authoritative());
        Break one;one.record=78;one.part=40;Broken(one);
        Fx fx;fx.record=78;fx.kind=1;fx.pos={1,2,3};fx.weight=50;
        crew::buildingnet::Effect(fx);
        Group pose;pose.record=78;pose.parts={41,42};pose.centre={0,9,0};
        Shattered(pose,77);
        CHECK(broadcast.size()==2);
        receive(2,Encode(run,0,Change{}));
        CHECK(sent.size()==1);   // the broken row alone
        Run r;std::uint64_t seq=0;Change back;
        CHECK(!sent.empty() && Decode(sent[0].data(),sent[0].size(),r,seq,back) && back.kind==Kind::broken);
        sent.clear();
        // A guest plays the pushed messages at its next Tick, before the journal's rows.
        const auto pushedNow=broadcast;broadcast.clear();
        Clear();host=false;Tick(run.data,run.serial);sent.clear();
        played.clear();shatters.clear();
        for(const auto& b:pushedNow)receive(99,b);           // only the host pushes
        Tick(run.data,run.serial);CHECK(played.empty() && shatters.empty());
        // A group row sent before the host's shatter still lists the parts it broke: it goes on without them.
        Change stale;stale.kind=Kind::group;stale.building=79;stale.motion.parts={39,41,42};
        receive(1,Encode(run,1,stale));
        Change gone;gone.kind=Kind::group;gone.building=79;gone.motion.parts={41,42};
        receive(1,Encode(run,2,gone));
        objectReady=true;shatterRemoves={41,42};poses.clear();
        for(const auto& b:pushedNow)receive(1,b);
        Tick(run.data,run.serial);
        CHECK(played.size()==1 && played[0].kind==1 && Same(played[0].pos,{1,2,3}));
        CHECK(shatters.size()==1 && (shatters[0].parts==std::vector<unsigned>{41,42}));
        CHECK(poses.size()==1 && (poses[0].parts==std::vector<unsigned>{39}));
        Change late=gone;late.motion.parts={41};
        receive(1,Encode(run,3,late));Tick(run.data,run.serial);CHECK(poses.size()==1);
    }
    // A row that does not fit a building that is there: logged, the native destroys it whole, and its later rows
    // never hold anything (nor the other buildings' rows behind it).
    {
        Clear();host=false;objectReady=true;Tick(run.data,run.serial);sent.clear();
        removed.clear();poses.clear();abandonedRecords.clear();
        failRecord=78;status=Replay::waiting;
        Change a;a.kind=Kind::broken;a.building=79;a.hit.part=5;
        receive(1,Encode(run,1,a));
        Tick(run.data,run.serial);CHECK(abandonedRecords.empty() && removed.empty());   // still streaming: it waits
        status=Replay::live;
        Change b;b.kind=Kind::group;b.building=79;b.motion.parts={6};
        receive(1,Encode(run,2,b));
        Tick(run.data,run.serial);
        CHECK((abandonedRecords==std::vector<unsigned>{78}) && removed.empty() && poses.empty());
        failRecord=0;
        a.hit.part=7;receive(1,Encode(run,3,a));
        Tick(run.data,run.serial);CHECK(abandonedRecords.size()==1 && removed.empty());   // dropped, not replayed
        // A building already destroyed whole drops the row it cannot show, without giving up on anything.
        failRecord=78;status=Replay::finished;
        Clear();Tick(run.data,run.serial);sent.clear();abandonedRecords.clear();
        receive(1,Encode(run,1,b));Tick(run.data,run.serial);
        a.hit.part=9;failRecord=0;receive(1,Encode(run,2,a));Tick(run.data,run.serial);
        CHECK(abandonedRecords.empty() && (removed==std::vector<unsigned>{9}));
    }
    // A streamed prop: the host names it by its prop id, a guest maps the id to the record it is laid out under there,
    // and its rows wait while it is not laid out (never given up on).
    {
        objectReady=true;host=true;streamHere=true;sent.clear();
        Clear();Tick(run.data,run.serial);CHECK(Authoritative());
        Break one;one.record=300;one.part=3;Broken(one);
        receive(2,Encode(run,0,Change{}));
        Run r;std::uint64_t seq=0;Change back;
        CHECK(sent.size()==1 && Decode(sent[0].data(),sent[0].size(),r,seq,back) && back.building==kProp && back.hit.part==3);
        const auto row=sent;sent.clear();
        Clear();host=false;streamHere=false;Tick(run.data,run.serial);sent.clear();
        removed.clear();removedRecords.clear();abandonedRecords.clear();status=Replay::live;
        receive(1,row[0]);
        Tick(run.data,run.serial);Tick(run.data,run.serial);
        CHECK(removed.empty() && abandonedRecords.empty());   // not laid out here: it waits
        streamHere=true;Tick(run.data,run.serial);
        CHECK((removed==std::vector<unsigned>{3}) && (removedRecords==std::vector<unsigned>{300}));
        // A part past the template's storeys is refused at the door.
        Change big;big.kind=Kind::broken;big.building=kProp;big.hit.part=6;
        receive(1,Encode(run,2,big));Tick(run.data,run.serial);CHECK(removed.size()==1);
        streamHere=false;
    }
    // A guest's pose between samples: extrapolated for at most 0.15 s, never below the floor, eased from what it showed.
    {
        Group s;s.centre={0,10,0};s.velocity={2,-20,0};s.accel={0,-14.7f,0};s.spin={0,1,0};s.clearance=1.5f;
        const auto early=Predict(s,0.05f);
        CHECK(Near(early.centre.x,0.1f) && early.centre.y<10 && early.centre.y>=8.5f && Near(early.angles.y,0.05f));
        const auto capped=Predict(s,5.f);
        CHECK(Same(capped.centre,Predict(s,kExtrapolate).centre) && Near(capped.angles.y,kExtrapolate));
        CHECK(Near(capped.centre.y,8.5f));   // 10 - 1.5: the floor stops it
        s.clearance=0;
        CHECK(Near(Predict(s,0.1f).centre.y,10));   // resting on something: no lower at all
        s.sleeping=true;s.clearance=1.5f;
        CHECK(Same(Predict(s,0.1f).centre,s.centre));
        s.sleeping=false;
        Pose shown{{1,11,0},{0,6.2f,0}};
        const auto t=Arrive(s,&shown);
        const auto first=Follow(t,0);
        CHECK(Same(first.centre,shown.centre) && Near(AngleGap(first.angles.y,6.2f),0));
        const auto later=Follow(t,kBlend);
        CHECK(Same(later.centre,Predict(s,kBlend).centre));
        Pose under{{0,2,0},{}};   // shown below the floor (a stale pose): never eased in from under it
        const auto low=Arrive(s,&under);
        CHECK(Follow(low,0.01f).centre.y>=s.centre.y-s.clearance);
        Pose far{{100,10,0},{}};
        CHECK(Same(Follow(Arrive(s,&far),0).centre,s.centre));   // too far apart: it starts at the sample
        s.sleeping=true;
        CHECK(Settled(Arrive(s,&shown),kBlend) && !Settled(Arrive(s,&shown),0));
    }
    return failures!=0;
}
