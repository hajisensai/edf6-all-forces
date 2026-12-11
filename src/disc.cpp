// An equipped disc offers a stream. Only an authenticated player in range can
// subscribe, and both ends recheck distance against their own world on every frame.
#include "disc.h"
#include "disc_capture.h"
#include "lazy_rows.h"
#include "disc_output.h"
#include "command_identity.h"
#include "plugin_net.h"
#include <cmath>
#include <cstring>

namespace crew::disc {
namespace {
constexpr std::uint32_t kMagic=0x44434641u,kVersion=1; // AFCD
constexpr unsigned kOffer=1,kAccept=2,kSound=3;
constexpr std::size_t kHeader=44,kPacket=kHeader+320;
constexpr std::uint64_t kInterval=500,kLease=1500;
struct Link {
    WeakRef actor;
    int slot=-1;
    std::uint64_t sourceUntil=0,listenerUntil=0,offerCheck=0,acceptCheck=0;
    char puid[plugin_net::kPuidChars+1]{};
};
LazyRows<Link,plugin_net::kMaxPeers+1> links;
std::uint64_t nextOffer=0,lastSent=0;
unsigned short sequence=0;
bool capturing=false,connected=false,playing=false;

float Gain(const unsigned char* local,const Link& other) noexcept {
    if(!local || !objref::ExistsHeld(other.actor.Ref()) || other.actor.Obj()[kDead])return 0;
    const auto* a=reinterpret_cast<const float*>(local+kPosition);
    const auto* b=reinterpret_cast<const float*>(other.actor.Obj()+kPosition);
    const float x=a[0]-b[0],y=a[1]-b[1],z=a[2]-b[2],d2=x*x+y*y+z*z;
    if(!(d2<40.f*40.f))return 0;
    return 0.55f*(d2<=64.f ? 1.f : (40.f-std::sqrt(d2))/32.f);
}

// Each sample is independent. A dropped or reordered packet cannot spoil subsequent frames.
unsigned char Pack(short sample) noexcept {
    const int value=sample;
    const float magnitude=static_cast<float>(value<0 ? -value : value);
    return static_cast<unsigned char>((value<0 ? 128 : 0) | static_cast<int>(std::sqrt(magnitude/32768.f)*127.f+0.5f));
}
short Unpack(unsigned char sample) noexcept {
    const int q=sample&127;
    return static_cast<short>((sample&128 ? -1 : 1)*q*q*32767/(127*127));
}
std::uint32_t Key(unsigned kind) noexcept {
    return plugin_net::StateKey(plugin_net::StateStream::disc,kind);
}
bool Header(wire::Writer& w,unsigned kind,const unsigned char* local) noexcept {
    unsigned char id[32]{};
    if(!PlayerRequesterOf(local,id))return false;
    return w.U32(kMagic).U32(kVersion).U16(static_cast<unsigned short>(kind)).U16(sequence).Ref(id,false,true).Ok();
}
bool TakesState(const void*,std::size_t n) noexcept { return n==kHeader || n==kPacket; }

bool Receive(std::uint32_t peer,const char* puid,const void* data,std::size_t n,std::uint64_t now) noexcept {
    if(!connected || !peer || peer>plugin_net::PeerCount() || !plugin_net::ValidPuid(puid))return true;
    wire::Reader r(data,n);
    r.Skip(8);
    const unsigned kind=r.U16();
    const auto seq=r.U16();
    unsigned char id[32]{};
    r.Ref(id,false,true);
    int slot=-1;
    if(!r.Ok() || !netref::IsPlayer(id,&slot) || kind<kOffer || kind>kSound ||
       n!=(kind==kSound ? kPacket : kHeader))return true;
    if(kind==kAccept ? Equipped()!=Item::CD : !Listening())return true;
    if(!links.Allocated() && (kind==kSound || !links.Allocate("Fushi CD")))return true;
    Link& link=links[peer];
    if(kind==kSound) {
        // The PUID and live object were authenticated by the offer. Never do a
        // world walk per audio packet, and never accept unsolicited audio.
        if(now>=link.sourceUntil || link.slot!=slot || std::strcmp(link.puid,puid))return true;
        const float gain=Gain(PlayerHuman(),link);
        if(gain<=0)return true;
        short pcm[320];
        for(auto& sample:pcm)sample=Unpack(r.U8());
        disc_output::Submit(slot,seq,pcm,gain);
        playing=true;
        return true;
    }
    // Limit repeated requests before the native identity lookup, per peer and direction.
    auto& check=kind==kOffer ? link.offerCheck : link.acceptCheck;
    if(now<check)return true;
    check=now+kInterval/2;
    MarkIdentities who{};
    if(!SenderIsPlayer(id,puid,&who))return true;
    if(link.slot!=slot || std::strcmp(link.puid,puid) || !link.actor.Is(who.player.obj)) {
        link=Link{};
        check=now+kInterval/2;
        link.actor=who.player;link.slot=slot;
        std::memcpy(link.puid,puid,std::strlen(puid)+1);
    }
    const auto* local=PlayerHuman();
    if(Gain(local,link)<=0)return true;
    if(kind==kAccept)link.listenerUntil=now+kLease;
    else {
        unsigned char reply[kHeader];
        wire::Writer w(reply,sizeof(reply));
        if(Header(w,kAccept,local) && plugin_net::SendState(peer,Key(kAccept),reply,sizeof(reply)))
            link.sourceUntil=now+kLease;
    }
    return true;
}

void Capture(bool enable) noexcept {
    if(!enable && !capturing)return;
    capturing=enable;
    disc_capture::Enable(enable);
    if(!enable){onAir.store(false);lastSent=0;}
}
void Update(const CommandNetworkContext& context,std::uint64_t now) noexcept {
    if(!context.ready || !context.sendState || !plugin_net::Ready()) {
        if(connected)Stop();
        return;
    }
    connected=true;
    if(playing && !Listening()){disc_output::Reset();playing=false;}
    if(Equipped()!=Item::CD){Capture(false);return;}
    const auto* local=PlayerHuman();
    if(!local){Capture(false);return;}
    if(now>=nextOffer) {
        nextOffer=now+kInterval;
        unsigned char offer[kHeader];
        wire::Writer w(offer,sizeof(offer));
        if(Header(w,kOffer,local))plugin_net::BroadcastState(Key(kOffer),offer,sizeof(offer));
    }
    std::uint32_t recipients[plugin_net::kMaxPeers];
    unsigned count=0;
    if(links.Allocated())for(std::uint32_t p=1;p<=context.peerCount;++p)
        if(now<links[p].listenerUntil && Gain(local,links[p])>0)recipients[count++]=p;
    Capture(count!=0);
    if(!capturing)return;
    if(now-lastSent>250)onAir.store(false);
    for(int i=0;i<3;++i) {
        short pcm[320];
        if(!disc_capture::Pop(pcm))break;
        unsigned char packet[kPacket];
        wire::Writer w(packet,sizeof(packet));
        if(!Header(w,kSound,local))break;
        for(short sample:pcm)w.U8(Pack(sample));
        if(!w.Ok() || Equipped()!=Item::CD)break;
        for(unsigned j=0;j<count;++j) {
            if(plugin_net::SendState(recipients[j],Key(kSound+sequence%4),packet,sizeof(packet))) {
                lastSent=now;onAir.store(true);
            }
        }
        ++sequence;
    }
}
} // namespace

void Stop() noexcept {
    Capture(false);
    if(playing)disc_output::Reset();
    playing=connected=false;
    nextOffer=0;sequence=0;
    for(auto& link:links)link=Link{};
}
plugin_net::Channel Channel() noexcept {
    plugin_net::Channel c;
    c.name="Fushi CD";c.magic=kMagic;c.version=kVersion;c.minSize=kHeader;c.maxSize=kPacket;
    c.receive=&Receive;c.update=&Update;c.reset=&Stop;c.takesState=&TakesState;
    return c;
}
} // namespace crew::disc
