// Exercise AFJL's production receiver, native seat classification, engine
// readout and exhaust. Only the game registry, transport and FX are stubs.
#include "../src/jet_lever_net.cpp"
#include <cstdio>
#include <cstdlib>

namespace crew {
unsigned char* image=nullptr;
namespace {
unsigned char craft[0x2100]{},seat0[kSeatStride]{},pilot[0x400]{},vehicleCtrl[16]{},pilotCtrl[16]{};
constexpr unsigned char aircraftId[32]={0x35,0x61,0x82};
constexpr int pilotSlot=3;
constexpr std::uint32_t guest=2;
std::uint32_t hostPeer=1;
char user[]="guest-pilot";
bool local=false,hasSlot=true;
ULONGLONG now=100;
int flares=0,checks=0;
PluginBody body=PluginBody::playerJet;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
}
void Log(const char*,...) noexcept {}
ULONGLONG GameMs() noexcept {return now;}
bool InSession() noexcept {return true;}
bool OnlineRunsHere(const void*) noexcept {return local;}
PluginBody BodyOf(const void* v) noexcept {return v==craft ? body : PluginBody::none;}
bool EncodeNetRef(const void* v,unsigned char out[32]) noexcept {
    if(v==craft)return netref::MakeNative(aircraftId,out);
    return v==pilot && hasSlot && netref::MakePlayer(pilotSlot,out);
}
bool ResolveNetRef(const unsigned char* ref,NetLife life,NetResolved* out) noexcept {
    *out={};
    if(netref::IsPlayer(ref) && life==NetLife::present) {
        out->obj=ObjRef::Of(pilot);out->slot=pilotSlot;out->puid=user;
    } else if(!std::memcmp(ref,aircraftId,sizeof aircraftId) && life==NetLife::live) {
        out->obj=ObjRef::Of(craft);
    } else return false;
    out->found=true;return true;
}
bool SenderOwnsSlot(int,const char*) noexcept {return false;}
bool SupportCommandRequesterMatches(void* puid,const char* authenticated) noexcept {
    return puid==user && authenticated && !std::strcmp(user,authenticated);
}
namespace plugin_net {
std::uint32_t HostPeer() noexcept {return hostPeer;}
std::uint32_t BroadcastState(std::uint32_t,const void*,std::size_t) noexcept {return 0;}
}
bool jetsound::LocalLever(const unsigned char*,Lever*) noexcept {return false;}
void JetFlames(const unsigned char* v,float power,bool burner,ULONGLONG ms) noexcept {
    Check(v==craft && burner && power==1.f && ms==now,"exhaust uses the remote pilot's current full throttle");
    ++flares;
}
}

int main() {
    using namespace crew;
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x1800000,MEM_RESERVE,PAGE_NOACCESS));
    Check(image!=nullptr,"private native address range");
    Put<void*>(craft,kSelfCtrl,vehicleCtrl);Put<std::uint16_t>(craft,0x128,1);
    Put<void*>(craft,kSeats,seat0);Put<std::uint64_t>(craft,kSeatCount,1);
    Put<void*>(seat0,kSeatRider,pilot);Put<void*>(seat0,kSeatRiderCtrl,pilotCtrl);
    Put<void*>(pilot,kSelfCtrl,pilotCtrl);Put<int>(pilotCtrl,edf::kCtrlUses,1);
    pilot[kHumanPlayer]=1;pilot[edf::kRiderNet+edf::kNetFlags]=1;
    Check(SeatRider(seat0)==Rider::other && AnyPlayerIn(seat0),"remote guest is a player without a local pad");
    auto channel=JetLeverNetChannel();
    CommandNetworkContext context{};
    context.ready=true;
    context.sendState=[](std::uint32_t,std::uint32_t,const void*,std::size_t) noexcept {return true;};
    channel.update(context,now);
    auto send=[&](std::uint32_t peer,const char* sender,std::uint8_t flags=0) {
        jetlever::Msg msg{};msg.lever=255;msg.flags=flags;
        unsigned char bytes[jetlever::kWire]{};
        Check(EncodeNetRef(craft,msg.jet) && jetlever::Encode(msg,bytes,sizeof bytes),"encode AFJL state");
        Check(channel.receive(peer,sender,bytes,sizeof bytes,now),"production AFJL dispatch owns the message");
    };
    jetsound::Lever heard{};
    send(hostPeer,"host");send(4,"another");
    Check(!jetsound::HeardLever(craft,&heard),"neither host nor another guest can drive the seated guest's engine");
    hasSlot=false;send(guest,user);send(hostPeer,"host");hasSlot=true;
    Check(!jetsound::HeardLever(craft,&heard),"a player with unresolved identity never falls back to the host");
    local=true;send(guest,user);local=false;
    Check(!jetsound::HeardLever(craft,&heard),"local authority does not consume remote states");
    send(guest,user);
    Check(jetsound::HeardLever(craft,&heard) && !heard.rotor && !heard.parked && heard.lever==1.f,
          "a third client hears the non-host pilot's full lever");
    JetLeverFrame(craft);Check(flares==1,"authorized lever reaches the wing's burner");
    send(hostPeer,"host",jetlever::kOff);
    Check(jetsound::HeardLever(craft,&heard),"a different sender cannot stop the engine");
    send(guest,user,jetlever::kOff);
    Check(!jetsound::HeardLever(craft,&heard),"driver stops the engine");
    hostPeer=0;send(guest,user);
    Check(jetsound::HeardLever(craft,&heard),"the host hears the same guest pilot");
    now+=jetlever::kSilentMs;
    Check(!jetsound::HeardLever(craft,&heard),"lost reports expire");
    hostPeer=1;Put<void*>(seat0,kSeatRiderCtrl,nullptr);
    send(guest,user);Check(!jetsound::HeardLever(craft,&heard),"former pilot no longer speaks for the empty aircraft");
    send(hostPeer,"host",jetlever::kParked);
    Check(jetsound::HeardLever(craft,&heard) && heard.parked,"host controls an empty registered aircraft");
    pilot[kHumanPlayer]=0;Put<void*>(seat0,kSeatRiderCtrl,pilotCtrl);body=PluginBody::jet;
    send(guest,user);Check(jetsound::HeardLever(craft,&heard) && heard.parked,"guest cannot replace NPC throttle");
    send(hostPeer,"host",jetlever::kRotor);
    Check(jetsound::HeardLever(craft,&heard) && heard.rotor && !heard.parked,"host retains NPC rotor control");
    channel.reset();
    Check(!jetsound::HeardLever(craft,&heard),"leaving the room clears received state");
    VirtualFree(image,0,MEM_RELEASE);
    std::printf("jet_lever_dispatch_test: %d checks passed\n",checks);
}
