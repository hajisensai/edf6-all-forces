// A registered jet's engine lever online: AFJL (jet_lever_protocol.h: the wire, its pacing and why; jet_lever_net.h).
// Sender: the machine that runs the jet (online_authority.h OnlineRunsHere of a registered one) sends what it flies it at
// (jetsound::LocalLever), or that nothing does (off), under one state key a jet (its slot here). Receiver: a jet it does
// not run, from the machine that does (a player in its seat 0: that player's; else the host's: online_authority.h), is
// heard at that lever for jetsound.cpp's engine and its exhaust (booster.cpp JetFlames) burns with it here.
#include "jet_lever_net.h"
#include "jet_lever_protocol.h"
#include "jetsound_state.h"
#include "objref.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "scene.h"
#include "plugin_body.h"
#include "booster.h"
#include "jet.h"
#include "netprobe.h"
#include "npcai.h"
#include "march_pace.h"
#include "support_call.h"
#include "transport.h"
#include "online_authority.h"
#include "net_object_resolve.h"
#include "command_identity.h"
#include "plugin_net.h"
#include "object_net.h"
#include <cstring>

namespace crew {
namespace {
constexpr int kJets=64;                  // registered plugin jets of a mission at once (the jets' own table is smaller)
static_assert(kJets<=static_cast<int>(plugin_net::kStateObjects),"a state key a slot");
jetlever::Book<ObjRef,const void*,kJets> book;   // jet_lever_protocol.h: the slots, their pacing, the room's readiness
unsigned logs=0;

bool Registered(const unsigned char* v) noexcept { return object_net::Replicated(InSession(),At<std::uint16_t>(v,0x128)); }

float Within(float x,float lo,float hi) noexcept { return x<lo ? lo : x>hi ? hi : x; }

void Send(const unsigned char* v,ULONGLONG ms) noexcept {
    jetsound::Lever l{};
    const bool flown=jetsound::LocalLever(v,&l);
    const std::uint8_t q=flown ? jetlever::Quantize(l.lever) : 0;
    const std::uint8_t flags=static_cast<std::uint8_t>(!flown ? jetlever::kOff :
        (l.rotor ? jetlever::kRotor : 0)|(l.parked ? jetlever::kParked : 0));
    std::uint32_t slot=0;
    if(!book.Due(v,ms,q,flags,&slot))return;
    jetlever::Msg m{};
    m.lever=q;m.flags=flags;
    if(!EncodeNetRef(v,m.jet) || !netref::IsNative(m.jet))return;   // no NetId (not yet): again next frame
    unsigned char bytes[jetlever::kWire];
    if(!jetlever::Encode(m,bytes,sizeof(bytes)))return;
    plugin_net::BroadcastState(plugin_net::StateKey(plugin_net::StateStream::jetLever,slot),bytes,sizeof(bytes));
    book.Sent(slot,q,flags,ms);
}

// The machine that runs `v` (online_authority.h): its seat-0 player's, else the host's.
bool FromItsRunner(const unsigned char* v,std::uint32_t peer,const char* puid) noexcept {
    const unsigned char* const seat=SeatCount(v)>0 ? SeatAt(const_cast<unsigned char*>(v),0) : nullptr;   // read only
    // A remote pilot has Rider::other on this copy. Check the actual player
    // in seat zero before falling back to the host for unpiloted aircraft.
    if(seat && AnyPlayerIn(seat)) {
        unsigned char id[32];
        NetResolved who{};
        return EncodeNetRef(At<const void*>(seat,kSeatRider),id) && netref::IsPlayer(id) &&
               ResolveNetRef(id,NetLife::present,&who) && SenderOwns(who,puid);
    }
    return peer==plugin_net::HostPeer() && peer!=0;
}

bool Receive(std::uint32_t peer,const char* puid,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    jetlever::Msg m{};
    if(!jetlever::Decode(bytes,size,m)) {
        if(logs++<16)Log("JETLEVER peer %u: a message that does not read (%zu bytes): dropped",peer,size);
        return true;
    }
    if(!book.Ready())return true;
    __try {
        NetResolved r{};
        if(!ResolveNetRef(m.jet,NetLife::live,&r) || !r.found)return true;   // not here (yet, or any more)
        const auto* v=static_cast<const unsigned char*>(r.obj.obj);
        const PluginBody body=BodyOf(v);
        if((body!=PluginBody::jet && body!=PluginBody::playerJet) || !Registered(v) || OnlineRunsHere(v))return true;
        if(!FromItsRunner(v,peer,puid)) {
            if(logs++<16)Log("JETLEVER peer %u: a lever for jet %p it does not run: dropped",peer,v);
            return true;
        }
        book.Heard(v,m,GameMs());
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    return true;
}

void Update(const CommandNetworkContext& context,std::uint64_t) noexcept { book.Room(context.ready && context.sendState); }
void Reset() noexcept { book.Reset(); }
void Joined(std::uint32_t) noexcept { book.Joined(); }
}  // namespace

bool jetsound::HeardLever(const unsigned char* v,Lever* out) noexcept {
    std::uint8_t lever=0,flags=0;
    if(!v || !out || !book.Lever(v,GameMs(),&lever,&flags))return false;
    *out=Lever{jetlever::Lever(lever),(flags&jetlever::kRotor)!=0,(flags&jetlever::kParked)!=0};
    return true;
}

void JetLeverFrame(unsigned char* v) noexcept {
    if(!book.Ready() || !v || v[kDead])return;
    const PluginBody body=BodyOf(v);
    if((body!=PluginBody::jet && body!=PluginBody::playerJet) || !Registered(v))return;   // a copy: its own lever here
    const ULONGLONG ms=GameMs();
    if(OnlineRunsHere(v)){Send(v,ms);return;}
    jetsound::Lever l{};
    if(!jetsound::HeardLever(v,&l) || l.parked)return;
    // As its machine burns it: a rotor's with its power (jet_flight.cpp Hover), a wing's and a player's with the lever,
    // the afterburner past its last notch.
    if(l.rotor)JetFlames(v,Within(0.5f+0.5f*l.lever,0.5f,1.0f),false,ms);
    else JetFlames(v,Within(l.lever,0.4f,1.0f),jetlever::Burner(l.lever),ms);
}

plugin_net::Channel JetLeverNetChannel() noexcept {
    plugin_net::Channel c;
    c.name="jet lever";c.magic=jetlever::kMagic;c.version=jetlever::kVersion;
    c.minSize=c.maxSize=jetlever::kWire;c.takesState=&jetlever::TakesState;
    c.receive=&Receive;c.update=&Update;c.reset=&Reset;c.joined=&Joined;
    return c;
}
}  // namespace crew
