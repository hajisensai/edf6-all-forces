#include "command_protocol.h"
#include "net_object_ref.h"
#include <cmath>
#include <cstring>
namespace crew::command_net {
namespace {
bool Empty(const unsigned char* id) noexcept {for(unsigned i=0;i<32;++i)if(id[i])return false;return true;}
bool Puid(const char* text) noexcept {
    if(!text || !text[0])return false;
    for(unsigned i=1;i<65;++i)if(!text[i])return true;
    return false;
}
bool Same(const Request& a,const Request& b) noexcept {
    return a.count==b.count && a.command.order==b.command.order && !std::memcmp(a.command.at,b.command.at,12) &&
        a.command.param==b.command.param && a.flags==b.flags &&
        !std::memcmp(a.requester,b.requester,32) && !std::memcmp(a.focus,b.focus,32) && !std::memcmp(a.units,b.units,sizeof(a.units)) &&
        a.formationTotal==b.formationTotal && !std::memcmp(a.formationSlots,b.formationSlots,sizeof(a.formationSlots));
}
bool Valid(const Message& m) noexcept {
    if(!m.epoch || m.kind<Kind::hello || m.kind>Kind::goal || m.rpc>=Rpc::count)return false;
    if(m.kind==Kind::goal) {   // one unit's goal: its kind and point and its squad number, nothing else (a clearing: all zero)
        const Request& r=m.request;
        const std::uint32_t kind=r.command.param&~kGoalDrives;
        if(m.rpc!=Rpc::none || !m.sequence || r.count!=1 || !CanonicalId(r.units[0]) || r.flags || r.command.order!=mapcmd::Order::none ||
           kind>kGoalKinds || (!kind && r.command.param) || !Empty(r.requester) || !Empty(r.focus) || r.formationTotal>kSquadNumberMost)return false;
        for(float f:r.command.at)if(kind ? (!std::isfinite(f) || std::fabs(f)>1.0e6f) : f!=0.0f)return false;
        for(unsigned i=0;i<kCommandNetUnits;++i)
            if((i && !Empty(r.units[i])) || r.formationSlots[i] || m.results[i].reason || m.results[i].affected)return false;
        return true;
    }
    if(m.kind==Kind::ping) {   // a player's point and the ping's kind, nothing else
        const Request& r=m.request;
        if(m.rpc!=Rpc::none || !m.sequence || r.count || r.flags || r.command.order!=mapcmd::Order::none || r.command.param>=kPingKinds ||
           !netref::IsPlayer(r.requester) || !Empty(r.focus) || r.formationTotal)return false;
        for(float f:r.command.at)if(!std::isfinite(f) || std::fabs(f)>1.0e6f)return false;
        for(unsigned i=0;i<kCommandNetUnits;++i)if(!Empty(r.units[i]) || r.formationSlots[i] || m.results[i].reason || m.results[i].affected)return false;
        return true;
    }
    if(m.kind==Kind::ways) {   // one unit's queue, its points finite and bounded
        if(m.rpc!=Rpc::none || !m.sequence || m.request.count!=1 || !CanonicalId(m.request.units[0]) ||
           m.request.flags || m.request.command.param || m.ways.n>kWaysMost)return false;
        // A queue: its current order a point order at a finite point; a clearing: neither.
        if(m.ways.n ? !mapcmd::PointOrder(static_cast<mapcmd::Order>(m.ways.order)) || m.ways.order>static_cast<std::uint32_t>(mapcmd::kLastOrder) :
                      m.ways.order!=0)return false;
        for(float f:m.ways.current)if(m.ways.n ? (!std::isfinite(f) || std::fabs(f)>1.0e6f) : f!=0.0f)return false;
        for(unsigned i=1;i<kCommandNetUnits;++i)if(!Empty(m.request.units[i]))return false;
        for(unsigned i=0;i<kWaysMost;++i)for(float f:m.ways.at[i])
            if(i<m.ways.n ? (!std::isfinite(f) || std::fabs(f)>1.0e6f) : f!=0.0f)return false;
        return true;
    }
    // A hello / capability: nothing but its kind and epoch (a capability's rpc).
    if(m.kind==Kind::hello || m.kind==Kind::capability)return m.sequence==0 && m.request.count==0 && !m.request.flags &&
        !m.request.command.param && !m.request.formationTotal &&
        (m.rpc==Rpc::none || (m.kind==Kind::capability && m.rpc==Rpc::unsupported));
    if(!m.sequence || !m.request.count || m.request.count>kCommandNetUnits)return false;
    if(m.kind==Kind::request)return m.rpc==Rpc::none && ValidRequest(m.request);
    if(m.request.flags || m.request.command.param)return false;   // a result echoes no order's flag or parameter
    for(std::uint32_t i=0;i<m.request.count;++i) {
        const auto& r=m.results[i];
        if(r.reason>=static_cast<std::uint32_t>(NpcCommandReason::count) || r.affected>256)return false;
        if(m.rpc==Rpc::none && ((r.reason==0)!=(r.affected>0)))return false;
    }
    return true;
}
void U32(unsigned char*& p,std::uint32_t value) noexcept {for(unsigned i=0;i<4;++i)*p++=static_cast<unsigned char>(value>>(i*8));}
std::uint32_t U32(const unsigned char*& p) noexcept {std::uint32_t v=0;for(unsigned i=0;i<4;++i)v|=std::uint32_t(*p++)<<(i*8);return v;}
}
bool CanonicalId(const unsigned char* id,bool allowEmpty) noexcept {
    if(!id)return false;for(unsigned i=20;i<24;++i)if(id[i])return false;return allowEmpty || !Empty(id);
}
bool ValidRequest(const Request& r) noexcept {
    // The requester: a player's reference (net_object_ref.h); the units: NPCs by their NetId; the focus: any object's (a
    // player's too: an enemy player in PvP).
    if(!r.count || r.count>kCommandNetUnits || r.command.order>mapcmd::kLastOrder || mapcmd::Retired(r.command.order) ||
       !netref::IsPlayer(r.requester))return false;
    if(r.flags&~kQueued)return false;
    if((r.flags&kQueued) && !mapcmd::PointOrder(r.command.order))return false;   // only a point goes after the others
    if(!mapcmd::OrderParamValid(r.command.order,r.command.param))return false;   // the formation's, DISMOUNT ALL's, a line's, a switch's
    for(float f:r.command.at)if(!std::isfinite(f) || std::fabs(f)>1.0e6f)return false;
    // BOARD's focus (v12): the vehicle picked to board, or none (the nearest with room, as before).
    if(r.command.order==mapcmd::Order::focus) {if(!netref::Valid(r.focus,false) || !std::memcmp(r.focus,r.requester,32))return false;}
    else if(r.command.order==mapcmd::Order::board) {if(!Empty(r.focus) && (!netref::ValidNative(r.focus,false) || !std::memcmp(r.focus,r.requester,32)))return false;}
    else if(!Empty(r.focus))return false;
    for(std::uint32_t i=0;i<r.count;++i) {
        if(!netref::ValidNative(r.units[i],false) || !std::memcmp(r.units[i],r.requester,32) ||
           (!Empty(r.focus) && !std::memcmp(r.units[i],r.focus,32)))return false;
        for(std::uint32_t j=0;j<i;++j)if(!std::memcmp(r.units[i],r.units[j],32))return false;
    }
    for(std::uint32_t i=r.count;i<kCommandNetUnits;++i)if(!Empty(r.units[i]))return false;
    if(r.formationTotal) {
        if(!mapcmd::PointOrder(r.command.order) || r.formationTotal<r.count || r.formationTotal>mapcmd::kMaxFormationUnits)return false;
        for(std::uint32_t i=0;i<r.count;++i) {
            if(r.formationSlots[i]>=r.formationTotal)return false;
            for(std::uint32_t j=0;j<i;++j)if(r.formationSlots[i]==r.formationSlots[j])return false;
        }
    }
    for(std::uint32_t i=r.formationTotal ? r.count : 0;i<kCommandNetUnits;++i)if(r.formationSlots[i])return false;
    return true;
}
bool Encode(const Message& m,void* bytes,std::size_t size) noexcept {
    if(!bytes || size!=kWireSize || !Valid(m))return false;
    // Version 6's two reserved words: the flags (after `kind`) and the order's parameter (after the point), zero there.
    auto p=static_cast<unsigned char*>(bytes);U32(p,kMagic);U32(p,kVersion);U32(p,static_cast<std::uint32_t>(m.kind));U32(p,m.request.flags);
    U32(p,static_cast<std::uint32_t>(m.epoch));U32(p,static_cast<std::uint32_t>(m.epoch>>32));
    U32(p,m.sequence);U32(p,m.request.count);U32(p,static_cast<std::uint32_t>(m.request.command.order));U32(p,static_cast<std::uint32_t>(m.rpc));
    for(float f:m.request.command.at){std::uint32_t bits;std::memcpy(&bits,&f,4);U32(p,bits);}U32(p,m.request.command.param);
    std::memcpy(p,m.request.requester,32);p+=32;std::memcpy(p,m.request.focus,32);p+=32;
    std::memcpy(p,m.request.units,sizeof(m.request.units));p+=sizeof(m.request.units);
    U32(p,m.kind==Kind::ways ? m.ways.n : m.request.formationTotal);for(auto slot:m.request.formationSlots)U32(p,slot);
    if(m.kind==Kind::ways) {   // where a result's words are (28 of its 32): the current order and point, the points; the rest zero
        unsigned words=0;
        const auto F=[&](float f){std::uint32_t bits;std::memcpy(&bits,&f,4);U32(p,bits);++words;};
        U32(p,m.ways.order);++words;
        for(float f:m.ways.current)F(f);
        for(const auto& at:m.ways.at)for(float f:at)F(f);
        for(;words<2*kCommandNetUnits;++words)U32(p,0);
        return true;
    }
    for(const auto& r:m.results){U32(p,r.reason);U32(p,r.affected);}return true;
}
bool Decode(const void* bytes,std::size_t size,Message& out) noexcept {
    if(!bytes || size!=kWireSize)return false;
    auto p=static_cast<const unsigned char*>(bytes);if(U32(p)!=kMagic)return false;
    if(U32(p)!=kVersion)return false;   // another build's (the room protocol keeps it out)
    Message m;
    m.kind=static_cast<Kind>(U32(p));m.request.flags=U32(p);
    m.epoch=U32(p);m.epoch|=static_cast<std::uint64_t>(U32(p))<<32;m.sequence=U32(p);m.request.count=U32(p);
    const auto order=U32(p);if(order>static_cast<std::uint32_t>(mapcmd::kLastOrder))return false;
    m.request.command.order=static_cast<mapcmd::Order>(order);m.rpc=static_cast<Rpc>(U32(p));
    for(float& f:m.request.command.at){const auto bits=U32(p);std::memcpy(&f,&bits,4);}m.request.command.param=U32(p);
    std::memcpy(m.request.requester,p,32);p+=32;std::memcpy(m.request.focus,p,32);p+=32;
    std::memcpy(m.request.units,p,sizeof(m.request.units));p+=sizeof(m.request.units);
    m.request.formationTotal=U32(p);for(auto& slot:m.request.formationSlots)slot=U32(p);
    if(m.kind==Kind::ways) {
        m.ways.n=m.request.formationTotal;m.request.formationTotal=0;
        unsigned words=0;
        const auto F=[&](float& f){const auto bits=U32(p);std::memcpy(&f,&bits,4);++words;};
        m.ways.order=U32(p);++words;
        for(float& f:m.ways.current)F(f);
        for(auto& at:m.ways.at)for(float& f:at)F(f);
        for(;words<2*kCommandNetUnits;++words)if(U32(p))return false;
        if(!Valid(m))return false;out=m;return true;
    }
    for(auto& r:m.results){r.reason=U32(p);r.affected=U32(p);}if(!Valid(m))return false;out=m;return true;
}
bool Owned(const void* bytes,std::size_t size) noexcept {
    if(!bytes || size<4)return false;auto p=static_cast<const unsigned char*>(bytes);return U32(p)==kMagic;
}
void Session::Reset() noexcept {
    ready_=false;hostCapable_=false;epoch_=0;nextSequence_=0;lastHello_=0;result_={};for(auto& p:peer_)p=Peer{};
    ways_.fill(WaysEntry{});waysRevision_=0;
    goals_.fill(GoalEntry{});goalsRevision_=0;
    pings_.fill(Ping{});pingHead_=pingCount_=0;pingSequence_=0;lastPing_=0;
}
void Session::MoveOrigin(const float* off) noexcept {
    const auto move=[off](float* p) noexcept { for(int i=0;i<3;++i)p[i]+=off[i]; };
    const auto moveRequest=[&move](Message& m) noexcept { if(mapcmd::PointOrder(m.request.command.order))move(m.request.command.at); };
    for(auto& e:goals_)if(e.used && e.goal.kind)move(e.goal.at);
    for(auto& e:ways_) {
        if(!e.used || !e.ways.n)continue;
        move(e.ways.current);
        for(std::uint32_t i=0;i<e.ways.n && i<kWaysMost;++i)move(e.ways.at[i]);
    }
    for(unsigned i=0;i<pingCount_;++i)move(pings_[(pingHead_+i)%kPingsKept].at);
    moveRequest(pending_);
    for(auto& p:peer_)if(p.have)moveRequest(p.request);
}
void Session::Heard(const Ping& p) noexcept {
    if(pingCount_==kPingsKept){pingHead_=(pingHead_+1)%kPingsKept;--pingCount_;}   // the oldest gives way
    pings_[(pingHead_+pingCount_)%kPingsKept]=p;++pingCount_;
}
bool Session::TakePing(Ping* out) noexcept {
    if(!out || !pingCount_)return false;
    *out=pings_[pingHead_];pingHead_=(pingHead_+1)%kPingsKept;--pingCount_;
    return true;
}
void Session::SendPingTo(std::uint32_t peer,const Ping& p) noexcept {
    if(pingSequence_==UINT32_MAX)return;
    Message m;m.kind=Kind::ping;m.epoch=epoch_;m.sequence=++pingSequence_;
    std::memcpy(m.request.requester,p.requester,32);std::memcpy(m.request.command.at,p.at,12);m.request.command.param=p.kind;
    Send(peer,m);
}
bool Session::SendPing(const Ping& p,std::uint64_t now) noexcept {
    if(!ready_ || !epoch_ || p.kind>=kPingKinds || !netref::IsPlayer(p.requester) || (lastPing_ && now-lastPing_<kPingGapMs))return false;
    for(float f:p.at)if(!std::isfinite(f) || std::fabs(f)>1.0e6f)return false;
    lastPing_=now;
    if(host_)for(std::uint32_t peer=1;peer<=peers_;++peer){if(peer_[peer].capable)SendPingTo(peer,p);}
    else if(hostCapable_)SendPingTo(hostPeer_,p);
    else return false;
    return true;
}
Session::WaysEntry* Session::WaysSlot(const unsigned char* unit,bool make) noexcept {
    WaysEntry* free=nullptr;
    for(auto& e:ways_) {
        if(e.used && !std::memcmp(e.unit,unit,32))return &e;
        if(!e.used && !free)free=&e;
    }
    if(!make || !free)return nullptr;
    *free=WaysEntry{};free->used=true;std::memcpy(free->unit,unit,32);
    return free;
}
void Session::SendWays(std::uint32_t peer,const WaysEntry& e) noexcept {
    if(!peer || peer>peers_ || !peer_[peer].capable)return;
    Message m;m.kind=Kind::ways;m.epoch=epoch_;m.sequence=e.revision;
    m.request.count=1;std::memcpy(m.request.units[0],e.unit,32);m.ways=e.ways;
    Send(peer,m);
}
void Session::PublishWays(const unsigned char* unit,const mapcmd::Command& current,const float (*at)[3],unsigned n) noexcept {
    if(!ready_ || !host_ || !unit || !CanonicalId(unit) || n>kWaysMost || waysRevision_==UINT32_MAX)return;
    if(n && !mapcmd::PointOrder(current.order))return;
    Ways next{};next.n=n;
    if(n) {
        next.order=static_cast<std::uint32_t>(current.order);
        for(unsigned c=0;c<3;++c) {
            if(!std::isfinite(current.at[c]) || std::fabs(current.at[c])>1.0e6f)return;
            next.current[c]=current.at[c];
        }
    }
    for(unsigned i=0;i<n;++i)for(unsigned c=0;c<3;++c) {
        if(!std::isfinite(at[i][c]) || std::fabs(at[i][c])>1.0e6f)return;
        next.at[i][c]=at[i][c];
    }
    WaysEntry* e=WaysSlot(unit,n>0);
    if(!e)return;   // none out for it and none now: nothing to say
    if(e->ways.n==next.n && e->ways.order==next.order && !std::memcmp(e->ways.current,next.current,sizeof(next.current)) &&
       !std::memcmp(e->ways.at,next.at,sizeof(next.at)))return;
    e->ways=next;e->revision=++waysRevision_;
    for(std::uint32_t peer=1;peer<=peers_;++peer)SendWays(peer,*e);
    if(!n)e->used=false;   // its clearing sent: forgotten
}
unsigned Session::PublishedWays(unsigned char (*out)[32],unsigned most) const noexcept {
    unsigned n=0;
    for(const auto& e:ways_)if(e.used && n<most)std::memcpy(out[n++],e.unit,32);
    return n;
}
bool Session::WaysOf(const unsigned char* unit,Ways* out) const noexcept {
    if(!unit || !out || host_)return false;
    for(const auto& e:ways_)if(e.used && !std::memcmp(e.unit,unit,32) && e.ways.n){*out=e.ways;return true;}
    return false;
}
Session::GoalEntry* Session::GoalSlot(const unsigned char* unit,bool make) noexcept {
    GoalEntry* free=nullptr;
    for(auto& e:goals_) {
        if(e.used && !std::memcmp(e.unit,unit,32))return &e;
        if(!e.used && !free)free=&e;
    }
    if(!make || !free)return nullptr;
    *free=GoalEntry{};free->used=true;std::memcpy(free->unit,unit,32);
    return free;
}
void Session::SendGoal(std::uint32_t peer,const GoalEntry& e) noexcept {
    if(!peer || peer>peers_ || !peer_[peer].capable)return;
    Message m;m.kind=Kind::goal;m.epoch=epoch_;m.sequence=e.revision;
    m.request.count=1;std::memcpy(m.request.units[0],e.unit,32);
    m.request.command.param=e.goal.kind ? e.goal.kind|(e.goal.drives ? kGoalDrives : 0u) : 0u;
    std::memcpy(m.request.command.at,e.goal.at,12);m.request.formationTotal=e.goal.number;
    Send(peer,m);
}
bool Session::PublishGoal(const unsigned char* unit,const Goal& goal) noexcept {
    if(!ready_ || !host_ || !unit || !CanonicalId(unit) || goal.kind>kGoalKinds || goal.number>kSquadNumberMost || goalsRevision_==UINT32_MAX)return false;
    Goal next{};next.number=goal.number;
    if(goal.kind) {
        next.kind=goal.kind;next.drives=goal.drives;
        for(unsigned c=0;c<3;++c) {
            if(!std::isfinite(goal.at[c]) || std::fabs(goal.at[c])>1.0e6f)return false;
            next.at[c]=goal.at[c];
        }
    }
    GoalEntry* e=GoalSlot(unit,next.kind || next.number);
    if(!e)return !next.kind && !next.number;   // a clearing of none out: done; a goal with the table full: not taken
    if(e->goal.kind==next.kind && e->goal.drives==next.drives && e->goal.number==next.number && !std::memcmp(e->goal.at,next.at,sizeof(next.at)))return true;
    e->goal=next;e->revision=++goalsRevision_;
    for(std::uint32_t peer=1;peer<=peers_;++peer)SendGoal(peer,*e);
    if(!next.kind && !next.number)e->used=false;   // its clearing sent: forgotten
    return true;
}
unsigned Session::PublishedGoals(unsigned char (*out)[32],unsigned most) const noexcept {
    unsigned n=0;
    for(const auto& e:goals_)if(e.used && n<most)std::memcpy(out[n++],e.unit,32);
    return n;
}
bool Session::GoalOf(const unsigned char* unit,Goal* out) const noexcept {
    if(!unit || !out || host_)return false;
    for(const auto& e:goals_)if(e.used && !std::memcmp(e.unit,unit,32) && e.goal.kind){*out=e.goal;return true;}
    return false;
}
std::uint32_t Session::NumberOf(const unsigned char* unit) const noexcept {
    if(!unit || host_)return 0;
    for(const auto& e:goals_)if(e.used && !std::memcmp(e.unit,unit,32))return e.goal.number;
    return 0;
}
bool Session::Ready() const noexcept {return ready_ && epoch_ && (host_ ? backend_.execute!=nullptr : hostCapable_);}
bool Session::Send(std::uint32_t to,const Message& message) noexcept {return backend_.send && backend_.send(backend_.context,to,message);}
void Session::ResultOf(const Message& m) noexcept {
    result_={};result_.request=m.sequence;result_.count=m.request.count;
    switch(m.rpc) {
    case Rpc::none:result_.state=CommandNetworkState::completed;break;
    case Rpc::timeout:result_.state=CommandNetworkState::timedOut;break;
    case Rpc::interrupted:result_.state=CommandNetworkState::interrupted;break;
    case Rpc::invalid:result_.state=CommandNetworkState::invalid;break;
    case Rpc::stale:result_.state=CommandNetworkState::stale;break;
    case Rpc::rateLimited:result_.state=CommandNetworkState::rateLimited;break;
    default:result_.state=CommandNetworkState::unavailable;break;
    }
    for(std::uint32_t i=0;i<m.request.count;++i)result_.units[i]={static_cast<NpcCommandReason>(m.results[i].reason),m.results[i].affected};
}
void Session::Update(bool ready,bool host,std::uint64_t epoch,std::uint32_t hostPeer,std::uint32_t peers,std::uint64_t now) noexcept {
    if(!ready || !epoch || peers>kMaxPeers || (!host && (!hostPeer || hostPeer>peers)) || !peer_.Allocate("COMMAND NET peers")) {
        ready_=false;hostCapable_=false;
        if(result_.state==CommandNetworkState::pending){auto reply=pending_;reply.rpc=Rpc::interrupted;ResultOf(reply);}return;
    }
    if(epoch_!=epoch) {Reset();epoch_=epoch;lastHello_=now>1000 ? now-1000 : 0;}
    ready_=true;host_=host;hostPeer_=hostPeer;peers_=peers;
    if(!host_ && !hostCapable_ && now-lastHello_>=1000) {
        Message hello;hello.epoch=epoch_;
        Send(hostPeer_,hello);lastHello_=now;
    }
    if(result_.state==CommandNetworkState::pending) {
        if(now-pendingAt_>=10000){auto reply=pending_;reply.rpc=Rpc::timeout;ResultOf(reply);}
        else if(!host_ && now-lastSend_>=1000){Send(hostPeer_,pending_);lastSend_=now;}
    }
}
void Session::Execute(std::uint32_t peer,const char* puid,const Message& request,std::uint64_t now) noexcept {
    auto& cache=peer_[peer];
    if(cache.have && request.sequence<=cache.request.sequence) {
        if(request.sequence==cache.request.sequence && Same(request.request,cache.request.request)) {
            if(peer)Send(peer,cache.reply);else ResultOf(cache.reply);
        } else {
            Message denied;denied.kind=Kind::result;denied.epoch=request.epoch;denied.sequence=request.sequence;
            denied.request.count=request.request.count;denied.rpc=Rpc::stale;
            if(peer)Send(peer,denied);else ResultOf(denied);
        }
        return;
    }
    Message reply;reply.kind=Kind::result;reply.epoch=epoch_;reply.sequence=request.sequence;
    reply.request.count=request.request.count;
    if(!backend_.execute || !cache.capable)reply.rpc=Rpc::unsupported;
    else if(cache.lastAt && now-cache.lastAt<200)reply.rpc=Rpc::rateLimited;
    else {backend_.execute(backend_.context,puid,request.request,reply.results);cache.lastAt=now;}
    cache.have=true;cache.request=request;cache.reply=reply;
    if(peer)Send(peer,reply);else ResultOf(reply);
}
void Session::Receive(std::uint32_t peer,const char* puid,const Message& message,std::uint64_t now) noexcept {
    if(!ready_ || !peer || peer>peers_ || !Puid(puid) || !Valid(message) || message.epoch!=epoch_)return;
    auto& identity=peer_[peer];
    if(identity.puid[0] && std::strcmp(identity.puid,puid))return;
    if(!identity.puid[0])std::memcpy(identity.puid,puid,std::strlen(puid)+1);
    if(host_) {
        if(message.kind==Kind::hello) {
            peer_[peer].capable=true;
            Message reply;reply.kind=Kind::capability;reply.epoch=epoch_;
            reply.rpc=backend_.execute ? Rpc::none : Rpc::unsupported;Send(peer,reply);
            // A new member (or one back): every queue out now, so its map draws them from the start.
            for(const auto& e:ways_)if(e.used)SendWays(peer,e);
            for(const auto& e:goals_)if(e.used)SendGoal(peer,e);
        } else if(message.kind==Kind::request)Execute(peer,puid,message,now);
        else if(message.kind==Kind::ping && identity.capable && (!identity.lastPingAt || now-identity.lastPingAt>=kPingGapMs) &&
                backend_.speaks && backend_.speaks(backend_.context,puid,message.request.requester)) {
            identity.lastPingAt=now;
            Ping p;std::memcpy(p.requester,message.request.requester,32);std::memcpy(p.at,message.request.command.at,12);
            p.kind=message.request.command.param;
            Heard(p);
            for(std::uint32_t other=1;other<=peers_;++other)if(other!=peer && peer_[other].capable)SendPingTo(other,p);
        }
    } else if(peer==hostPeer_) {
        if(message.kind==Kind::capability) {
            // The host answers a hello with this, then every queue it has out (above): what was kept here is of before
            // and may hold one the host cleared while this machine was away in the same epoch (a short drop: Update
            // keeps the epoch's state, the clearing was never heard). Forgotten, so only what follows is drawn.
            ways_.fill(WaysEntry{});goals_.fill(GoalEntry{});
            hostCapable_=message.rpc==Rpc::none;
        }
        else if(message.kind==Kind::ping) {
            Ping p;std::memcpy(p.requester,message.request.requester,32);std::memcpy(p.at,message.request.command.at,12);
            p.kind=message.request.command.param;
            Heard(p);
        }
        else if(message.kind==Kind::ways) {
            WaysEntry* e=WaysSlot(message.request.units[0],message.ways.n>0);
            if(e && message.sequence>e->revision) {   // newest wins (a reordered older one ignored)
                e->revision=message.sequence;e->ways=message.ways;
                if(!message.ways.n)e->used=false;
            }
        }
        else if(message.kind==Kind::goal) {
            const std::uint32_t kind=message.request.command.param&~kGoalDrives;
            GoalEntry* e=GoalSlot(message.request.units[0],kind || message.request.formationTotal);
            if(e && message.sequence>e->revision) {   // newest wins
                e->revision=message.sequence;
                e->goal=Goal{kind,(message.request.command.param&kGoalDrives)!=0,
                             {message.request.command.at[0],message.request.command.at[1],message.request.command.at[2]},
                             message.request.formationTotal};
                if(!kind && !e->goal.number)e->used=false;
            }
        }
        else if(message.kind==Kind::result && result_.state==CommandNetworkState::pending &&
                message.sequence==pending_.sequence && message.request.count==pending_.request.count)ResultOf(message);
    }
}
std::uint32_t Session::Submit(const Request& request,const char* puid,std::uint64_t now) noexcept {
    if(!Ready() || !puid || !puid[0] || !ValidRequest(request) || nextSequence_==UINT32_MAX ||
       result_.state==CommandNetworkState::pending)return 0;
    pending_={};pending_.kind=Kind::request;pending_.epoch=epoch_;pending_.sequence=++nextSequence_;
    pending_.request=request;
    result_={};result_.request=pending_.sequence;result_.count=request.count;result_.state=CommandNetworkState::pending;
    pendingAt_=lastSend_=now;
    if(host_) {peer_[0].capable=true;Execute(0,puid,pending_,now);}
    else if(!Send(hostPeer_,pending_)){auto reply=pending_;reply.rpc=Rpc::interrupted;ResultOf(reply);}
    return pending_.sequence;
}
}
