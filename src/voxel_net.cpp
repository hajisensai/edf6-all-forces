// Voxel buildings online: the bytes of the messages and of a building's state, and the ledger (voxel_net.h).
//
// The ledger in one paragraph. The host numbers a building's events and keeps those its own Hashes have not passed yet. A
// guest takes them in order. Whatever goes wrong (a link renewed, a building it never heard of, a grid that differs) ends
// in one of two findings, `known` past what it has or `wrong`, and both have one cure: ask, get the state the host is at,
// then the host's events since. So a state always sets a guest back to the host's word, and the events bring it on again.
#include "voxel_net.h"
#include "voxel_forms.h"
#include "wire.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <set>
#include <utility>

namespace crew::voxel::net {
namespace {

using wire::Reader;
using wire::Writer;

constexpr double kNever=-std::numeric_limits<double>::infinity();
constexpr std::int32_t kMostFar=kUnit*131072;       // 128 km: past any building's origin and its size (voxel_codec.cpp)
constexpr std::int32_t kMostRow=4096;
constexpr double kMostGrace=0.125;                  // s of the states' share that may gather while a frame is late
// The share as a bucket: what it gives in a second and what it may hold add up to kStateBytesSecond, so no second has more.
constexpr double kStateRate=static_cast<double>(kStateBytesSecond)*(1.0-kMostGrace);
constexpr double kStateHeap=static_cast<double>(kStateBytesSecond)*kMostGrace;
static_assert(kStateHeap>=static_cast<double>(kMaxPayload));

// ---- Fields ----
void Put16(Writer& w,std::int32_t v) noexcept { w.U16(static_cast<std::uint16_t>(v)); }
void Put32(Writer& w,std::int32_t v) noexcept { w.U32(static_cast<std::uint32_t>(v)); }
void Put64(Writer& w,std::uint64_t v) noexcept { w.U32(static_cast<std::uint32_t>(v)).U32(static_cast<std::uint32_t>(v>>32)); }
std::int16_t Get16(Reader& r) noexcept { return static_cast<std::int16_t>(r.U16()); }
std::int32_t Get32(Reader& r) noexcept { return static_cast<std::int32_t>(r.U32()); }
std::uint64_t Get64(Reader& r) noexcept { const std::uint64_t low=r.U32();return low|static_cast<std::uint64_t>(r.U32())<<32; }

bool Near(Int3 p) noexcept {
    for(const std::int32_t v:{p.x,p.y,p.z})if(v<-kMostFar || v>kMostFar)return false;
    return true;
}
bool GoodPose(const BodyPose& p) noexcept {
    std::int64_t norm=0;
    for(const std::int16_t v:p.pose.rotation)norm+=static_cast<std::int64_t>(v)*v;
    constexpr std::int64_t one=std::int64_t{32767}*32767;
    if(p.body==kStanding || !Near(p.pose.position) || norm<one/2 || norm>one*2)return false;
    for(int a=0;a<3;++a)if(!std::isfinite(p.motion.linear[a]) || !std::isfinite(p.motion.angular[a]))return false;
    return true;
}
std::int16_t Scaled(float v,float by) noexcept {        // past what 16 bits hold: as much as they do
    return static_cast<std::int16_t>(std::lround(std::clamp(static_cast<double>(v)*by,-32768.0,32767.0)));
}
void PutPose(Writer& w,const BodyPose& p) noexcept {
    w.U16(p.body).U16(p.frame);
    Put32(w,p.pose.position.x);Put32(w,p.pose.position.y);Put32(w,p.pose.position.z);
    for(const std::int16_t v:p.pose.rotation)Put16(w,v);
    for(const float v:p.motion.linear)Put16(w,Scaled(v,100.0f));
    for(const float v:p.motion.angular)Put16(w,Scaled(v,1000.0f));
}
BodyPose GetPose(Reader& r) noexcept {
    BodyPose p;
    p.body=r.U16();p.frame=r.U16();
    p.pose.position.x=Get32(r);p.pose.position.y=Get32(r);p.pose.position.z=Get32(r);
    for(std::int16_t& v:p.pose.rotation)v=Get16(r);
    for(float& v:p.motion.linear)v=static_cast<float>(Get16(r))/100.0f;
    for(float& v:p.motion.angular)v=static_cast<float>(Get16(r))/1000.0f;
    return p;
}

bool GoodLeaves(std::uint64_t leaves) noexcept { return (leaves&(leaves>>1)&0x5555555555555555ull)==0; }   // no 3
bool GoodEvent(const Event& e) noexcept {
    const Carve& c=e.carve;
    if(c.building==0 || c.seq==0 || c.kind<CarveKind::blast || c.kind>CarveKind::undermine || !Near(c.centre) ||
       c.ground<kNoGround || c.ground>=kMostRow || !GoodLeaves(e.leaves))return false;
    if(c.kind==CarveKind::settle)
        return c.body!=kStanding && c.rest<=static_cast<std::uint8_t>(Rest::gone) && e.at.body==c.body && GoodPose(e.at);
    return c.rest==0 && (c.kind!=CarveKind::undermine || c.body==kStanding);
}
bool GoodHit(const Carve& c) noexcept {
    if(!Near(c.centre))return false;
    if(c.kind==CarveKind::undermine)return c.body==kStanding;
    return c.kind==CarveKind::blast || c.kind==CarveKind::round || c.kind==CarveKind::impact;
}
bool Good(const Message& m) noexcept {
    if(m.kind!=Kind::hello && m.key.run==0)return false;
    switch(m.kind) {
    case Kind::carve: return GoodEvent(m.event);
    case Kind::poses:
        return m.building!=0 && m.seq!=0 && !m.poses.empty() && m.poses.size()<=kPosesMost && std::all_of(m.poses.begin(),m.poses.end(),GoodPose);
    case Kind::hashes:
        return m.hashes.size()<=kHashRows && std::all_of(m.hashes.begin(),m.hashes.end(),[](const HashRow& r) noexcept { return r.building!=0 && (r.seq!=0 || r.hash==0); });
    case Kind::ask: case Kind::fate: return m.building!=0;
    case Kind::closed: return !m.closed.empty() && m.closed.size()<=kClosedMost && std::find(m.closed.begin(),m.closed.end(),0)==m.closed.end();
    case Kind::state: {
        const StatePart& p=m.part;
        return p.building!=0 && p.seq!=0 && p.bodies!=0 && p.bodies<=kMostStateBodies && p.body<p.bodies && p.total!=0 &&
               p.total<=kMostStateBytes && p.first<p.total && p.first%kPartBytes==0 &&
               p.bytes.size()==std::min<std::size_t>(kPartBytes,p.total-p.first);
    }
    case Kind::hits: return m.building!=0 && !m.hits.empty() && m.hits.size()<=kHitsMost && std::all_of(m.hits.begin(),m.hits.end(),GoodHit);
    case Kind::hello: return true;
    }
    return false;
}
std::size_t SizeOf(const Message& m) noexcept {
    switch(m.kind) {
    case Kind::carve: return kHead+kCarveBytes+(m.event.carve.kind==CarveKind::settle ? kPoseBytes : 0);
    case Kind::poses: return kPosesHead+m.poses.size()*kPoseBytes;
    case Kind::hashes: return kHead+4+m.hashes.size()*kHashRow;
    case Kind::ask: return kHead+8+4;
    case Kind::state: return kStateHead+m.part.bytes.size();
    case Kind::hello: return kHead+4;
    case Kind::fate: return kHead+8;
    case Kind::closed: return kHead+4+8*m.closed.size();
    case Kind::hits: return kHitsHead+m.hits.size()*kHitBytes;
    }
    return 0;
}

// ---- The hash ----
struct Fnv {
    std::uint64_t h=0xCBF29CE484222325ull;
    void Add(std::uint64_t v,int bytes) noexcept { for(int i=0;i<bytes;++i)h=(h^((v>>(8*i))&0xFFu))*0x100000001B3ull; }
};

bool GoodLost(const std::vector<std::uint32_t>& lost,const Grid& standing) noexcept {
    const std::uint32_t columns=static_cast<std::uint32_t>(standing.size.x)*static_cast<std::uint32_t>(standing.size.z);
    for(std::size_t i=0;i<lost.size();++i)if(lost[i]>=columns || (i!=0 && lost[i-1]>=lost[i]))return false;
    return true;
}
bool GoodFallen(const FallenBody& b,std::uint32_t before,std::uint32_t nextBody) noexcept {
    return b.at.body>before && b.at.body<nextBody && GoodPose(b.at) && b.grid!=nullptr &&
           std::none_of(b.grid->cells.begin(),b.grid->cells.end(),[](Cell c) noexcept { return (c&kAnchored)!=0; });
}
constexpr std::uint32_t kMostNext=65536;                // every number given

}  // namespace

// ---------------------------------------------------------------------------------------------------- a building's state

bool Pack(const BuildingState& state,std::vector<Bytes>* bodies) {
    if(bodies==nullptr || state.standing==nullptr || state.nextBody==0 || state.nextBody>kMostNext ||
       state.fallen.size()>=kMostStateBodies || CellCount(state.standing->size)==0 || !GoodLost(state.lostGround,*state.standing))return false;
    std::vector<Bytes> out;
    std::size_t total=0;
    const auto add=[&](Bytes head,const Grid& grid) {
        const Bytes cells=Encode(grid);
        if(cells.empty())return false;
        head.insert(head.end(),cells.begin(),cells.end());
        total+=head.size();
        out.push_back(std::move(head));
        return total<=kMostStateBytes;
    };
    Bytes head(8+4*state.lostGround.size());
    Writer w(head.data(),head.size());
    w.U32(state.nextBody).U32(static_cast<std::uint32_t>(state.lostGround.size()));
    for(const std::uint32_t column:state.lostGround)w.U32(column);
    if(!add(std::move(head),*state.standing))return false;
    std::uint32_t before=0;
    for(const FallenBody& b:state.fallen) {
        if(!GoodFallen(b,before,state.nextBody))return false;
        before=b.at.body;
        Bytes own(kPoseBytes+1);
        Writer p(own.data(),own.size());
        PutPose(p,b.at);
        p.U8(b.lying ? 1 : 0);
        if(!add(std::move(own),*b.grid))return false;
    }
    *bodies=std::move(out);
    return true;
}

bool Unpack(const std::vector<Bytes>& bodies,BuildingState* out) {
    if(out==nullptr || bodies.empty() || bodies.size()>kMostStateBodies)return false;
    BuildingState state;
    const auto grid=[](const Bytes& bytes,std::size_t at) -> std::shared_ptr<const Grid> {
        auto g=std::make_shared<Grid>();
        if(at>=bytes.size() || !voxel::Decode(bytes.data()+at,bytes.size()-at,g.get()))return nullptr;
        return g;
    };
    {
        const Bytes& bytes=bodies.front();
        Reader r(bytes.data(),bytes.size());
        state.nextBody=r.U32();
        const std::uint32_t count=r.U32();
        if(!r.Ok() || state.nextBody==0 || state.nextBody>kMostNext || count>(bytes.size()-r.Used())/4)return false;
        state.lostGround.resize(count);
        for(std::uint32_t& column:state.lostGround)column=r.U32();
        state.standing=grid(bytes,r.Used());
        if(state.standing==nullptr || !GoodLost(state.lostGround,*state.standing))return false;
    }
    std::uint32_t before=0;
    for(std::size_t i=1;i<bodies.size();++i) {
        const Bytes& bytes=bodies[i];
        Reader r(bytes.data(),bytes.size());
        FallenBody b;
        b.at=GetPose(r);
        const std::uint8_t lying=r.U8();
        if(!r.Ok() || lying>1)return false;
        b.lying=lying!=0;
        b.grid=grid(bytes,r.Used());
        if(!GoodFallen(b,before,state.nextBody))return false;
        before=b.at.body;
        state.fallen.push_back(std::move(b));
    }
    *out=std::move(state);
    return true;
}

bool Attach(BuildingState* state,const std::shared_ptr<const Forms>& forms) noexcept {
    // Unpack made them, and nobody else has them yet.
    const auto give=[&](const std::shared_ptr<const Grid>& g) { return g!=nullptr && voxel::Attach(std::const_pointer_cast<Grid>(g).get(),forms); };
    if(!give(state->standing))return false;
    for(const FallenBody& b:state->fallen)if(!give(b.grid))return false;
    return true;
}

std::uint64_t HashOfBodies(std::uint32_t nextBody,const std::vector<BodyHash>& bodies) noexcept {
    Fnv f;
    f.Add(nextBody,4);
    for(const BodyHash& b:bodies){f.Add(b.body,2);f.Add(b.lying ? 1 : 0,1);f.Add(b.hash,8);}
    return f.h;
}

std::uint64_t HashOfState(const BuildingState& state) {
    std::vector<BodyHash> bodies;
    if(state.standing!=nullptr)bodies.push_back({kStanding,false,HashOf(*state.standing,state.lostGround)});
    for(const FallenBody& b:state.fallen)if(b.grid!=nullptr)bodies.push_back({b.at.body,b.lying,HashOf(*b.grid,{})});
    return HashOfBodies(state.nextBody,bodies);
}

// ---------------------------------------------------------------------------------------------------- messages

Bytes Encode(const Message& m) {
    if(!Good(m))return {};
    Bytes out(SizeOf(m));
    Writer w(out.data(),out.size());
    w.U32(kMagic).U32(kVersion);
    Put64(w,m.key.data);
    w.U32(m.key.run).U32(static_cast<std::uint32_t>(m.kind));
    switch(m.kind) {
    case Kind::carve: {
        const Carve& c=m.event.carve;
        Put64(w,c.building);
        w.U32(c.seq).U16(c.body).U8(static_cast<std::uint8_t>(c.kind)).U8(c.rest);
        Put32(w,c.centre.x);Put32(w,c.centre.y);Put32(w,c.centre.z);
        for(const std::uint16_t v:c.reach)w.U16(v);
        w.U16(c.damage).U32(c.seed);
        Put16(w,c.ground);
        Put64(w,m.event.leaves);
        if(c.kind==CarveKind::settle)PutPose(w,m.event.at);
        break;
    }
    case Kind::poses:
        Put64(w,m.building);
        w.U32(m.seq).U32(static_cast<std::uint32_t>(m.poses.size()));
        for(const BodyPose& p:m.poses)PutPose(w,p);
        break;
    case Kind::hashes:
        w.U32(static_cast<std::uint32_t>(m.hashes.size()));
        for(const HashRow& r:m.hashes){Put64(w,r.building);w.U32(r.seq);Put64(w,r.hash);}
        break;
    case Kind::ask:
        Put64(w,m.building);
        w.U32(m.seq);
        break;
    case Kind::state:
        Put64(w,m.part.building);
        w.U32(m.part.seq).U16(m.part.body).U16(m.part.bodies).U32(m.part.total).U32(m.part.first).Bytes(m.part.bytes.data(),m.part.bytes.size());
        break;
    case Kind::hello: w.U32(m.left);break;
    case Kind::fate: Put64(w,m.building);break;
    case Kind::closed:
        w.U32(static_cast<std::uint32_t>(m.closed.size()));
        for(const BuildingKey k:m.closed)Put64(w,k);
        break;
    case Kind::hits:
        Put64(w,m.building);
        w.U32(static_cast<std::uint32_t>(m.hits.size()));
        for(const Carve& c:m.hits) {
            w.U16(c.body).U8(static_cast<std::uint8_t>(c.kind));
            Put32(w,c.centre.x);Put32(w,c.centre.y);Put32(w,c.centre.z);
            for(const std::uint16_t v:c.reach)w.U16(v);
            w.U16(c.damage).U32(c.seed);
        }
        break;
    }
    if(!w.Ok() || w.Used()!=out.size())return {};
    return out;
}

bool Decode(const void* bytes,std::size_t size,Message* out) {
    if(bytes==nullptr || out==nullptr || size<kHead || size>kMaxPayload)return false;
    Reader r(bytes,size);
    if(r.U32()!=kMagic || r.U32()!=kVersion)return false;
    Message m;
    m.key.data=Get64(r);
    m.key.run=r.U32();
    const std::uint32_t kind=r.U32();
    if(kind<static_cast<std::uint32_t>(Kind::carve) || kind>static_cast<std::uint32_t>(Kind::hits))return false;
    m.kind=static_cast<Kind>(kind);
    switch(m.kind) {
    case Kind::carve: {
        Carve& c=m.event.carve;
        c.building=Get64(r);
        c.seq=r.U32();c.body=r.U16();c.kind=static_cast<CarveKind>(r.U8());c.rest=r.U8();
        c.centre.x=Get32(r);c.centre.y=Get32(r);c.centre.z=Get32(r);
        for(std::uint16_t& v:c.reach)v=r.U16();
        c.damage=r.U16();c.seed=r.U32();
        c.ground=Get16(r);
        m.event.leaves=Get64(r);
        if(c.kind==CarveKind::settle)m.event.at=GetPose(r);
        break;
    }
    case Kind::poses: {
        m.building=Get64(r);m.seq=r.U32();
        const std::uint32_t n=r.U32();
        if(n>kPosesMost || size!=kPosesHead+n*kPoseBytes)return false;
        for(std::uint32_t i=0;i<n;++i)m.poses.push_back(GetPose(r));
        break;
    }
    case Kind::hashes: {
        const std::uint32_t n=r.U32();
        if(n>kHashRows || size!=kHead+4+n*kHashRow)return false;
        for(std::uint32_t i=0;i<n;++i) {
            HashRow row;
            row.building=Get64(r);row.seq=r.U32();row.hash=Get64(r);
            m.hashes.push_back(row);
        }
        break;
    }
    case Kind::ask: m.building=Get64(r);m.seq=r.U32();break;
    case Kind::state:
        if(size<=kStateHead)return false;
        m.part.building=Get64(r);m.part.seq=r.U32();m.part.body=r.U16();m.part.bodies=r.U16();m.part.total=r.U32();m.part.first=r.U32();
        m.part.bytes.resize(size-kStateHead);
        r.Bytes(m.part.bytes.data(),m.part.bytes.size());
        break;
    case Kind::hello: m.left=r.U32();break;
    case Kind::fate: m.building=Get64(r);break;
    case Kind::closed: {
        const std::uint32_t n=r.U32();
        if(n>kClosedMost || size!=kHead+4+n*std::size_t{8})return false;
        for(std::uint32_t i=0;i<n;++i)m.closed.push_back(Get64(r));
        break;
    }
    case Kind::hits: {
        m.building=Get64(r);
        const std::uint32_t n=r.U32();
        if(n>kHitsMost || size!=kHitsHead+n*kHitBytes)return false;
        for(std::uint32_t i=0;i<n;++i) {
            Carve c;
            c.building=m.building;c.body=r.U16();c.kind=static_cast<CarveKind>(r.U8());
            c.centre.x=Get32(r);c.centre.y=Get32(r);c.centre.z=Get32(r);
            for(std::uint16_t& v:c.reach)v=r.U16();
            c.damage=r.U16();c.seed=r.U32();
            m.hits.push_back(c);
        }
        break;
    }
    }
    if(!r.Ok() || r.Used()!=size || !Good(m))return false;
    *out=std::move(m);
    return true;
}

bool StateKind(const void* bytes,std::size_t size) noexcept {
    return size>=kPosesHead && wire::HeadWord(bytes,size,0)==kMagic && wire::HeadWord(bytes,size,5)==static_cast<std::uint32_t>(Kind::poses);
}

// ---------------------------------------------------------------------------------------------------- the ledger
namespace {

// A state on its way to this guest. Only what came is held; what is said to come is bounded first.
struct Assembly {
    struct Body { std::uint32_t total=0,got=0;Bytes bytes;std::vector<bool> have; };
    std::uint32_t seq=0;                        // 0: none
    std::vector<Body> bodies;
    std::size_t total=0,left=0;                 // the bodies' totals so far; bodies not whole yet

    void Clear() { *this=Assembly{}; }
    enum class Took { more, whole, tooMuch };
    Took Take(const StatePart& p) {
        if(p.seq<seq)return Took::more;         // of an answer before this one
        const bool same=p.seq==seq && p.bodies==bodies.size() && (bodies[p.body].total==0 || bodies[p.body].total==p.total);
        if(!same) {
            Clear();
            seq=p.seq;bodies.resize(p.bodies);left=p.bodies;
        }
        Body& b=bodies[p.body];
        if(b.total==0) {
            if(p.total>kMostStateBytes-total){Clear();return Took::tooMuch;}
            total+=p.total;
            b.total=p.total;b.bytes.resize(p.total);b.have.resize((p.total+kPartBytes-1)/kPartBytes,false);
        }
        const std::size_t part=p.first/kPartBytes;
        if(b.have[part])return Took::more;
        b.have[part]=true;
        std::copy(p.bytes.begin(),p.bytes.end(),b.bytes.begin()+static_cast<std::ptrdiff_t>(p.first));
        b.got+=static_cast<std::uint32_t>(p.bytes.size());
        return b.got==b.total && --left==0 ? Took::whole : Took::more;
    }
};

struct Building {
    std::uint32_t head=0;                       // host: its last event; guest: the last it has with none missing before it
    // Host: the events after logBase, for whoever is being sent a state.
    std::uint32_t logBase=0;
    std::deque<Event> log;
    double poseAt=kNever;                       // the next poses

    // Guest: what Env has not taken (the building is not here), a state first.
    std::uint32_t baseSeq=0;                    // 0: no state
    std::vector<Bytes> base;
    std::deque<Event> kept;
    std::map<std::uint32_t,Event> waiting;      // ahead of their turn
    double gapSince=0;
    std::uint32_t known=0;                      // the host is known to have so many: its hashes told, or an event let go
    bool wrong=false;                           // a hash differed
    // What Env has of it (baseSeq, base and kept too) is of another run: this one's events wait (head is 0) till the host has said what it is.
    bool over=false;
    HashRow check{};                            // the host's last hash, until this machine's is at its seq (seq 0: none)
    std::deque<std::pair<std::uint32_t,std::uint64_t>> own;    // this machine's own, as its worker went
    double askAt=kNever;                        // not asked for (again) before this
    bool asked=false;
    Assembly coming;
    std::uint32_t earlySeq=0;                   // poses of a seq not reached yet
    std::vector<BodyPose> early;
};
constexpr std::size_t kMostOwn=64;

struct Transfer {                               // host -> one guest
    BuildingKey building=0;
    std::uint32_t seq=0;
    std::vector<Bytes> bodies;
    std::size_t body=0,first=0;
    std::uint32_t next=0;                       // after the parts: the event to send
};
struct Peer {
    double helloAt=-std::numeric_limits<double>::infinity();
    std::set<BuildingKey> wants;
    std::unique_ptr<Transfer> out;
};

}  // namespace

struct Ledger::State {
    Env& env;
    bool host=false;                            // what this machine is in all of this, till Begin or Turned
    std::uint32_t mine=0;                       // the run it begins, whenever it is the host
    Counts counts{};
    RunKey key{};                               // run 0: none (a guest has not heard its host's yet)
    bool begun=false;
    double now=0;
    std::map<BuildingKey,Building> buildings;
    std::set<BuildingKey> closed;               // the stock's for the rest of the run
    std::map<BuildingKey,double> fates;         // guest: asked of the host (again) at that time, till it says
    // Guest: the runs it left, and how many it took since its mission started.
    std::deque<std::uint32_t> left;
    unsigned taken=0;
    // Host.
    std::uint32_t lastRun=0;
    double hashAt=0;
    std::map<std::uint32_t,Peer> peers;
    std::uint32_t turn=0;                       // the peer served last
    double share=0,shareAt=0;

    explicit State(Env& e) : env(e) {}

    Message Make(Kind kind) const { Message m;m.kind=kind;m.key=key;return m; }

    // ---- Runs ----
    void Retire(std::uint32_t run) {
        if(run==0 || std::find(left.begin(),left.end(),run)!=left.end())return;
        left.push_back(run);
        if(left.size()>64)left.pop_front();
    }
    // The mission this machine was in is over. One run heard in it: that was it. More than one: its host may be a mission
    // ahead already, and the last of them is the one to come.
    void Leave() {
        if(taken==1)Retire(key.run);
        taken=0;
        key.run=0;
        begun=false;
        buildings.clear();closed.clear();fates.clear();
        peers.clear();
    }
    // A guest hears its host's run. False: one it left.
    bool Adopt(std::uint32_t run) {
        if(run==key.run)return true;
        if(std::find(left.begin(),left.end(),run)!=left.end())return false;
        Retire(key.run);
        key.run=run;
        ++taken;
        if(buildings.empty() && closed.empty() && fates.empty())return true;
        for(auto& [id,b]:buildings) {
            Building n;
            n.over=true;n.baseSeq=b.baseSeq;n.base=std::move(b.base);n.kept=std::move(b.kept);
            b=std::move(n);
        }
        closed.clear();fates.clear();
        env.Over();
        return true;
    }

    void Run(std::uint32_t run) {               // host: another than any before
        while(run==0 || run==lastRun || run==key.run || std::find(left.begin(),left.end(),run)!=left.end())++run;
        key.run=lastRun=mine=run;
        hashAt=shareAt=now;                     // at the next Tick: the guests learn the run
    }

    // ---- Closed ----
    bool Shut(BuildingKey id) const { return closed.count(id)!=0; }
    std::vector<Bytes> Closed() const {
        std::vector<Bytes> out;
        for(auto it=closed.begin();it!=closed.end();) {
            Message m=Make(Kind::closed);
            for(;it!=closed.end() && m.closed.size()<kClosedMost;++it)m.closed.push_back(*it);
            out.push_back(Encode(m));
        }
        return out;
    }
    bool Close(BuildingKey id) {                // false: it was
        if(id==0 || !closed.insert(id).second)return false;
        buildings.erase(id);fates.erase(id);
        for(auto& [n,peer]:peers) {
            peer.wants.erase(id);
            if(peer.out!=nullptr && peer.out->building==id)peer.out.reset();
        }
        if(host) {
            Message m=Make(Kind::closed);
            m.closed.push_back(id);
            env.Broadcast(Encode(m));
        }
        return true;
    }

    // ---- Guest: events ----
    void Flush(Building& b,BuildingKey id) {
        if(b.baseSeq!=0) {
            if(!env.Replace(id,b.baseSeq,b.base))return;
            b.baseSeq=0;b.base.clear();
        }
        while(!b.kept.empty()) {
            if(!env.Apply(b.kept.front()))return;
            ++counts.applied;
            b.kept.pop_front();
        }
        if(b.earlySeq!=0 && b.earlySeq<=b.head) {
            if(b.earlySeq==b.head)env.Poses(id,b.early);
            b.earlySeq=0;b.early.clear();
        }
    }
    void Drain(Building& b,BuildingKey id) {
        bool moved=false;
        for(auto it=b.waiting.begin();it!=b.waiting.end() && it->first<=b.head+1;it=b.waiting.erase(it))
            if(it->first==b.head+1){b.kept.push_back(it->second);++b.head;moved=true;}
        if(moved)b.gapSince=now;
        Flush(b,id);
    }
    void Take(const Event& e) {
        if(Shut(e.carve.building))return;
        Building& b=buildings[e.carve.building];
        const std::uint32_t seq=e.carve.seq;
        if(seq<=b.head || b.waiting.count(seq)!=0){++counts.repeated;return;}
        if(b.over || seq!=b.head+1) {
            if(b.waiting.empty())b.gapSince=now;
            b.waiting.emplace(seq,e);
            if(b.waiting.size()>kMostWaiting) {     // the farthest is let go, not forgotten: it comes again after the state
                const auto last=std::prev(b.waiting.end());
                b.known=std::max(b.known,last->first);
                b.waiting.erase(last);
            }
            return;
        }
        b.kept.push_back(e);
        b.head=seq;
        // Events come in, so the ones the hashes told of may be right behind (those after a state are). Not if the grid itself is wrong.
        if(!b.wrong)b.askAt=std::max(b.askAt,now+kGapSeconds);
        Drain(b,e.carve.building);
    }

    // ---- Guest: states ----
    bool Missing(const Building& b) const noexcept {
        return b.over || b.wrong || b.head<b.known || (!b.waiting.empty() && now-b.gapSince>=kGapSeconds);
    }
    void Ask() {
        if(env.HostPeer()==0)return;            // its link is down: asked as soon as it is back, not into nothing
        for(auto& [id,at]:fates)if(now>=at) {
            Message m=Make(Kind::fate);
            m.building=id;
            env.SendHost(Encode(m));
            at=now+kAskAgainSeconds;
        }
        for(auto& [id,b]:buildings) {
            if(!Missing(b)){b.asked=false;b.coming.Clear();continue;}
            if(now<b.askAt)continue;
            Message m=Make(Kind::ask);
            m.building=id;m.seq=b.head;
            env.SendHost(Encode(m));
            ++counts.asks;
            b.asked=true;
            b.askAt=now+kAskAgainSeconds;
        }
    }
    void Part(const StatePart& p) {
        const auto it=buildings.find(p.building);
        if(it==buildings.end() || !it->second.asked)return;
        // The host is at work on what was asked for, one building after the other: the ones not begun wait their turn. One
        // begun is sent in one go, so its own parts alone tell that it still comes.
        for(auto& [id,b]:buildings)if(b.asked && (id==p.building || b.coming.seq==0))b.askAt=now+kAskAgainSeconds;
        Building& b=it->second;
        if(!Missing(b))return;
        const Assembly::Took took=b.coming.Take(p);
        counts.refused+=took==Assembly::Took::tooMuch;
        if(took!=Assembly::Took::whole)return;
        std::vector<Bytes> bodies;
        for(Assembly::Body& body:b.coming.bodies)bodies.push_back(std::move(body.bytes));
        b.coming.Clear();
        BuildingState state;
        if(!Unpack(bodies,&state)){++counts.refused;return;}
        ++counts.states;
        // The host's word at p.seq, whatever was here; the host sends its events since.
        b.base=std::move(bodies);b.baseSeq=p.seq;b.head=p.seq;
        b.kept.clear();b.own.clear();
        b.over=b.wrong=false;b.asked=false;
        if(b.check.seq<p.seq)b.check={};
        if(b.earlySeq<p.seq){b.earlySeq=0;b.early.clear();}
        Drain(b,p.building);
    }

    // ---- Guest: hashes ----
    void Compare(Building& b) {
        if(b.check.seq==0 || b.wrong || b.own.empty())return;
        for(const auto& [seq,hash]:b.own)if(seq==b.check.seq) {
            if(hash!=b.check.hash){b.wrong=true;b.askAt=kNever;++counts.mismatches;}
            b.check={};
            return;
        }
        if(b.own.back().first>b.check.seq)b.check={};      // went past it in one step: the next round
    }
    void Heard(const std::vector<HashRow>& rows) {
        for(const HashRow& row:rows) {
            if(Shut(row.building))continue;
            if(row.seq==0) {                    // nothing is broken of it there
                const auto it=buildings.find(row.building);
                if(it==buildings.end() || !(it->second.over || it->second.wrong))continue;
                Building n;
                n.waiting=std::move(it->second.waiting);n.gapSince=now;n.known=it->second.known;
                for(const Event& e:it->second.kept)n.waiting.emplace(e.carve.seq,e);     // since it asked for the whole of it
                it->second=std::move(n);
                env.Whole(row.building);
                Drain(it->second,row.building);
                continue;
            }
            Building& b=buildings[row.building];
            b.known=std::max(b.known,row.seq);
            b.check=row;
            Compare(b);
        }
        Ask();
    }
    void Look() {                               // this machine's own hashes, each frame: its worker goes at its own pace
        std::vector<HashRow> rows;
        env.Hashes(&rows);
        for(const HashRow& row:rows) {
            const auto it=buildings.find(row.building);
            if(it==buildings.end() || it->second.over || it->second.baseSeq!=0)continue;
            Building& b=it->second;
            if(b.own.empty() || b.own.back().first!=row.seq) {
                b.own.emplace_back(row.seq,row.hash);
                if(b.own.size()>kMostOwn)b.own.pop_front();
            } else b.own.back().second=row.hash;
            Compare(b);
        }
    }

    void HearPoses(const Message& m) {
        const auto it=buildings.find(m.building);
        if(it==buildings.end())return;
        Building& b=it->second;
        if(m.seq<b.head)return;                 // a body in it may have settled since
        if(m.seq>b.head) {
            if(m.seq!=b.earlySeq){b.earlySeq=m.seq;b.early.clear();}
            for(const BodyPose& p:m.poses) {    // a part of them; the newest of each body
                const auto had=std::find_if(b.early.begin(),b.early.end(),[&](const BodyPose& o) { return o.body==p.body; });
                if(had!=b.early.end())*had=p;
                else if(b.early.size()<kMostStateBodies)b.early.push_back(p);
            }
            return;
        }
        if(b.baseSeq==0 && b.kept.empty())env.Poses(m.building,m.poses);
    }

    // ---- Host ----
    std::vector<Bytes> Round() {                // at least one message: a round of no row tells the run
        std::vector<HashRow> rows;
        env.Hashes(&rows);
        std::vector<Bytes> out;
        std::size_t at=0;
        do {
            const std::size_t n=std::min(kHashRows,rows.size()-at);
            Message m=Make(Kind::hashes);
            m.hashes.assign(rows.begin()+static_cast<std::ptrdiff_t>(at),rows.begin()+static_cast<std::ptrdiff_t>(at+n));
            Bytes bytes=Encode(m);
            if(!bytes.empty())out.push_back(std::move(bytes));
            at+=n;
        } while(at<rows.size());
        for(const HashRow& row:rows) {          // a state is never of a seq before this: the events up to it are done with
            const auto it=buildings.find(row.building);
            if(it==buildings.end())continue;
            Building& b=it->second;
            std::uint32_t done=std::min(row.seq,b.head);
            for(const auto& [id,peer]:peers)if(peer.out!=nullptr && peer.out->building==row.building)done=std::min(done,peer.out->next-1);
            while(b.logBase<done){b.log.pop_front();++b.logBase;}
        }
        for(Bytes& bytes:Closed())out.push_back(std::move(bytes));
        return out;
    }
    void Welcome(std::uint32_t peer) {
        peers[peer]=Peer{};
        for(const Bytes& bytes:Round())env.Send(peer,bytes);
    }
    // The next thing for this peer. False: nothing, or its link takes none now.
    bool Serve(std::uint32_t id,Peer& peer,std::size_t* sent) {
        while(peer.out==nullptr) {
            if(peer.wants.empty())return false;
            auto best=peer.wants.begin();
            float nearest=std::numeric_limits<float>::infinity();
            for(auto it=peer.wants.begin();it!=peer.wants.end();++it) {
                const float d=env.Distance(id,*it);
                if(d<nearest){nearest=d;best=it;}
            }
            auto t=std::make_unique<Transfer>();
            t->building=*best;
            peer.wants.erase(best);
            const Building& b=buildings[t->building];
            std::size_t total=0;
            if(!env.StateOf(t->building,&t->seq,&t->bodies))continue;      // the guest asks again
            for(const Bytes& body:t->bodies)total+=body.empty() ? kMostStateBytes+std::size_t{1} : body.size();
            if(t->bodies.empty() || t->bodies.size()>kMostStateBodies || total>kMostStateBytes) {
                ++counts.refused;               // nor will it ever be: who came later could not have it
                const BuildingKey shut=t->building;
                Close(shut);env.Close(shut);
                continue;
            }
            if(t->seq==0 || t->seq<b.logBase || t->seq>b.head) {
                ++counts.refused;
                continue;
            }
            t->next=t->seq+1;
            peer.out=std::move(t);
        }
        Transfer& t=*peer.out;
        const Building& b=buildings[t.building];
        Message m;
        const bool parts=t.body<t.bodies.size();
        if(parts) {
            m=Make(Kind::state);
            const Bytes& body=t.bodies[t.body];
            m.part.building=t.building;m.part.seq=t.seq;
            m.part.body=static_cast<BodyId>(t.body);m.part.bodies=static_cast<std::uint16_t>(t.bodies.size());
            m.part.total=static_cast<std::uint32_t>(body.size());m.part.first=static_cast<std::uint32_t>(t.first);
            const std::size_t n=std::min(kPartBytes,body.size()-t.first);
            m.part.bytes.assign(body.begin()+static_cast<std::ptrdiff_t>(t.first),body.begin()+static_cast<std::ptrdiff_t>(t.first+n));
        } else {
            m=Make(Kind::carve);
            m.event=b.log[t.next-b.logBase-1];
        }
        const Bytes bytes=Encode(m);
        if(!env.Send(id,bytes))return false;
        *sent=bytes.size();
        if(!parts)++t.next;
        else {
            t.first+=m.part.bytes.size();
            if(t.first==t.bodies[t.body].size()){Bytes{}.swap(t.bodies[t.body]);++t.body;t.first=0;}
        }
        if(t.body==t.bodies.size() && t.next>b.head){++counts.states;peer.out.reset();}
        return true;
    }
    void Share() {
        share=std::min(kStateHeap,share+std::clamp(now-shareAt,0.0,1.0)*kStateRate);
        shareAt=now;
        if(peers.empty())return;                // offline, every tick: nothing is asked of the heap, which other threads hold
        std::set<std::uint32_t> idle;
        while(share>=static_cast<double>(kMaxPayload) && idle.size()<peers.size()) {
            auto it=peers.upper_bound(turn);
            if(it==peers.end())it=peers.begin();
            turn=it->first;
            std::size_t sent=0;
            if(idle.count(turn)!=0 || !Serve(it->first,it->second,&sent)){idle.insert(turn);continue;}
            share-=static_cast<double>(sent);
        }
    }

    void HostReceive(std::uint32_t peer,const Message& m) {
        if(m.kind!=Kind::hello && m.kind!=Kind::ask && m.kind!=Kind::fate && m.kind!=Kind::hits){++counts.refused;return;}
        if(key.run==0 || m.key.data!=key.data){++counts.elsewhere;return;}
        if(m.kind==Kind::hello) {
            // It left the run this machine is still in: it started first. This machine's next mission start tells it the run.
            if(m.left==key.run){++counts.elsewhere;return;}
            const auto it=peers.find(peer);     // one mission start in so long; the next round of hashes tells whoever is past that
            if(it!=peers.end() && now-it->second.helloAt<kHelloSeconds){++counts.refused;return;}
            Welcome(peer);
            peers[peer].helloAt=now;
            return;
        }
        if(m.key.run!=key.run){++counts.elsewhere;return;}
        // It has not heard; or it is none that stands here (never on this map, or gone for the room): so answered, and nothing kept of it.
        const bool any=buildings.count(m.building)!=0;
        if(closed.count(m.building)!=0 || (!any && !env.Known(m.building))) {
            Message again=Make(Kind::closed);
            again.closed.push_back(m.building);
            env.Send(peer,Encode(again));
            return;
        }
        if(m.kind==Kind::fate) {
            if(!env.Spare(m.building))env.Raze(m.building);          // broken here, on this machine's own word
            else if(!any){Close(m.building);env.Close(m.building);}
            return;
        }
        if(m.kind==Kind::hits) {
            if(!env.Heard(peer,m.building,m.hits)){Close(m.building);env.Close(m.building);}
            return;
        }
        ++counts.asks;
        if(!any) {
            Message whole=Make(Kind::hashes);
            whole.hashes.push_back({m.building,0,0});
            env.Send(peer,Encode(whole));
            return;
        }
        Peer& p=peers[peer];
        if(p.out==nullptr || p.out->building!=m.building)p.wants.insert(m.building);
    }
    void GuestReceive(std::uint32_t peer,const Message& m) {
        if(peer!=env.HostPeer() || m.kind==Kind::hello || m.kind==Kind::ask || m.kind==Kind::fate || m.kind==Kind::hits){++counts.refused;return;}
        if(m.key.data!=key.data){++counts.elsewhere;return;}
        // Poses come any time and in any order: they tell nothing about which run is the newer.
        if(m.kind==Kind::poses ? m.key.run!=key.run : !Adopt(m.key.run)){++counts.elsewhere;return;}
        switch(m.kind) {
        case Kind::carve: Take(m.event);break;
        case Kind::poses: HearPoses(m);break;
        case Kind::hashes: Heard(m.hashes);break;
        case Kind::state: Part(m.part);break;
        case Kind::closed:
            for(const BuildingKey id:m.closed)if(Close(id))env.Close(id);
            break;
        case Kind::ask: case Kind::hello: case Kind::fate: case Kind::hits: break;
        }
    }
    void ForgetAnswers() noexcept {             // a guest: what its host was sending is lost
        for(auto& [id,b]:buildings){b.coming.Clear();b.asked=false;b.askAt=kNever;}
        for(auto& row:fates)row.second=kNever;
    }
};

Ledger::Ledger(Env& env) : state_(std::make_unique<State>(env)) {}
Ledger::~Ledger()=default;
const Counts& Ledger::Counted() const noexcept { return state_->counts; }

void Ledger::Begin(RunKey key,double now) {
    State& s=*state_;
    s.Leave();
    s.now=now;
    s.key.data=key.data;
    s.mine=key.run;
    s.begun=true;
    s.host=s.env.Host();
    if(s.host){s.Run(key.run);return;}
    Message m=s.Make(Kind::hello);
    m.left=s.left.empty() ? 0 : s.left.back();
    s.env.SendHost(Encode(m));
}

// From a guest to a host, what this machine has of every building is the room's from now on, whatever its last host had: what no event of
// the old one's will ever fill (a gap, a state half here, a hash that differed) is let go. It is another run, so that a guest who had more, or
// other, takes this one's. From a host to a guest nothing of its own is worth anything: it says no more, and the first word of its host's run
// makes every building whole and asks for the host's (Adopt).
void Ledger::Turned(double now) {
    State& s=*state_;
    if(s.env.Host()==s.host)return;
    s.host=!s.host;
    s.now=std::max(s.now,now);
    if(!s.begun)return;
    s.peers.clear();s.fates.clear();
    s.taken=0;s.share=0;s.turn=0;
    if(!s.host) {
        s.key.run=0;
        for(auto& [id,b]:s.buildings){const std::uint32_t head=b.head;b=Building{};b.head=head;}
        return;
    }
    s.Run(s.mine);
    for(auto it=s.buildings.begin();it!=s.buildings.end();) {
        Building b=std::move(it->second);
        const std::uint32_t at=s.env.Own(it->first,b.baseSeq,b.base,{b.kept.begin(),b.kept.end()});
        it->second=Building{};
        it->second.head=it->second.logBase=at;
        it=at==0 ? s.buildings.erase(it) : std::next(it);
    }
}

bool Ledger::Commit(Event* event) {
    State& s=*state_;
    if(event==nullptr || !s.host || !s.begun || s.key.run==0 || event->carve.building==0 ||
       s.closed.count(event->carve.building)!=0)return false;
    const auto it=s.buildings.find(event->carve.building);
    const std::uint32_t was=event->carve.seq,head=it==s.buildings.end() ? 0 : it->second.head;
    event->carve.seq=head+1;
    Message m=s.Make(Kind::carve);
    m.event=*event;
    const Bytes bytes=Encode(m);
    if(bytes.empty() || !s.env.Apply(*event)){event->carve.seq=was;return false;}
    Building& b=s.buildings[event->carve.building];
    if(b.log.empty())b.logBase=head;
    b.head=head+1;
    b.log.push_back(*event);
    s.env.Broadcast(bytes);
    return true;
}

void Ledger::Poses(BuildingKey building,const std::vector<BodyPose>& poses,double now) {
    State& s=*state_;
    const auto it=s.buildings.find(building);
    if(poses.empty() || !s.host || s.key.run==0 || it==s.buildings.end() || now<it->second.poseAt)return;
    double& next=it->second.poseAt;
    next=(now-next>kPoseSeconds ? now : next)+kPoseSeconds;
    for(std::size_t at=0;at<poses.size();at+=kPosesMost) {
        Message m=s.Make(Kind::poses);
        m.building=building;m.seq=it->second.head;
        m.poses.assign(poses.begin()+static_cast<std::ptrdiff_t>(at),poses.begin()+static_cast<std::ptrdiff_t>(std::min(poses.size(),at+kPosesMost)));
        const Bytes bytes=Encode(m);
        if(bytes.empty())++s.counts.refused;
        else s.env.BroadcastState(building,static_cast<std::uint32_t>(at/kPosesMost),bytes);
    }
}

void Ledger::Close(BuildingKey building) { if(state_->host && state_->begun)state_->Close(building); }

void Ledger::Refetch(BuildingKey building) {
    State& s=*state_;
    if(s.host || !s.begun || s.Shut(building))return;
    Building& b=s.buildings[building];
    b.wrong=true;b.askAt=kNever;
    b.own.clear();b.coming.Clear();b.baseSeq=0;b.base.clear();b.kept.clear();
}

void Ledger::Fate(BuildingKey building) {
    State& s=*state_;
    if(s.host || !s.begun || s.Shut(building))return;
    s.fates.emplace(building,kNever);
}

void Ledger::Fated(BuildingKey building) noexcept { state_->fates.erase(building); }

bool Ledger::Hits(BuildingKey building,const std::vector<Carve>& hits) {
    State& s=*state_;
    if(s.host || !s.begun || s.key.run==0 || s.env.HostPeer()==0)return false;
    if(s.Shut(building))return true;            // the stock's: nobody asks any more
    Message m=s.Make(Kind::hits);
    m.building=building;m.hits=hits;
    const Bytes bytes=Encode(m);
    if(bytes.empty())++s.counts.refused;
    else s.env.SendHost(bytes);
    return true;
}

void Ledger::Receive(std::uint32_t peer,const void* bytes,std::size_t size,double now) {
    State& s=*state_;
    Message m;
    if(peer==0 || !Decode(bytes,size,&m)){++s.counts.refused;return;}
    if(!s.begun)return;
    s.now=std::max(s.now,now);
    if(s.host)s.HostReceive(peer,m);
    else s.GuestReceive(peer,m);
}

void Ledger::Joined(std::uint32_t peer) {
    State& s=*state_;
    if(s.host && s.begun && s.key.run!=0)s.Welcome(peer);
}

void Ledger::Left(std::uint32_t peer) noexcept {
    State& s=*state_;
    s.peers.erase(peer);
    // The host's link: by now it may have no peer any more. (Another guest's, while the host has none: nothing to forget.)
    if(!s.host && (s.env.HostPeer()==0 || peer==s.env.HostPeer()))s.ForgetAnswers();
}

void Ledger::Here(BuildingKey building) {
    State& s=*state_;
    const auto it=s.buildings.find(building);
    if(it!=s.buildings.end() && !s.host)s.Flush(it->second,building);
}

void Ledger::Tick(double now) {
    State& s=*state_;
    s.now=std::max(s.now,now);
    if(!s.begun || s.key.run==0)return;
    if(!s.host) {
        s.Look();
        s.Ask();
        return;
    }
    if(s.now>=s.hashAt) {
        s.hashAt=s.now+kHashSeconds;
        for(const Bytes& bytes:s.Round())s.env.Broadcast(bytes);
    }
    s.Share();
}

void Ledger::RoomChanged() noexcept {
    state_->peers.clear();
    state_->ForgetAnswers();
}

void Ledger::Reset() noexcept { state_->Leave(); }

std::uint32_t PoseKeys::Of(BuildingKey building,std::uint32_t part) {
    const std::pair<BuildingKey,std::uint32_t> at{building,part};
    auto it=all_.find(at);
    if(it==all_.end()) {
        std::uint32_t key=static_cast<std::uint32_t>(all_.size())+1;
        if(key>kMost) {
            const auto old=std::min_element(all_.begin(),all_.end(),[](const auto& a,const auto& b) { return a.second.used<b.second.used; });
            key=old->second.key;
            all_.erase(old);
        }
        it=all_.emplace(at,One{key,0}).first;
    }
    it->second.used=++used_;
    return it->second.key;
}

}  // namespace crew::voxel::net
