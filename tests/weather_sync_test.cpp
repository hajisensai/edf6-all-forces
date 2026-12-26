#include "../src/auto_snapshot.h"
#include "../src/gpufx/weather_sync.h"
using Weather=crew::gpufx::WeatherSync;
using Sync=crew::plugin_net::AutoSnapshot<Weather>;
using Sky=crew::gpufx::SkyClockSync;
using ClockChannel=crew::plugin_net::AutoSnapshot<Sky>;
static_assert(sizeof(Sync::Packet)==16 && sizeof(ClockChannel::Packet)==12);
namespace crew::plugin_net {
bool server=true;
int calls[3]{};
bool Ready() noexcept {return true;}
bool Host() noexcept {return server;}
std::uint32_t HostPeer() noexcept {return server ? 0u : 1u;}
std::uint32_t PeerCount() noexcept {return 2;}
bool Send(std::uint32_t peer,const void*,std::size_t) noexcept {return ++calls[peer]>1 || peer==1;}
}
int main(){
    using namespace crew::plugin_net;
    auto c=Sync::Describe();
    c.joined(1);c.joined(2);
    for(int i=0;i<5;++i)c.update({},0);
    if(calls[1]!=1 || calls[2]!=2)return 1;
    c.left(2);Weather::rain=80;c.update({},0);
    if(calls[1]!=2 || calls[2]!=2)return 2;
    c.joined(2);c.update({},0);
    if(calls[1]!=2 || calls[2]!=3)return 3;
    auto p=Sync::last;
    if(c.receive(1,"",&p,sizeof(p),0))return 4;
    server=false;
    if(c.receive(2,"",&p,sizeof(p),0) || !c.receive(1,"",&p,sizeof(p),0) || Weather::remoteRain!=80)return 5;
    p.state.rain=101;
    if(c.receive(1,"",&p,sizeof(p),0) || Weather::remoteRain!=80)return 6;
    c.left(2);if(Weather::remoteRain!=80)return 7;
    c.left(1);if(Weather::remoteRain!=0)return 8;
    Weather::Apply({90,1});c.reset();if(Weather::remoteRain!=0 || Weather::remoteShower!=0)return 9;
    // New cloud phase has no effect on the existing weather packet.
    server=true;
    auto clock=ClockChannel::Describe();
    Registry registry;
    if(!registry.Register(c) || !registry.Register(clock))return 10;
    Sky::Reset();Sky::Tick(29000);Sky::Tick(95000);
    calls[1]=calls[2]=0;
    clock.joined(1);clock.update({},0);
    const auto joined=ClockChannel::last;
    if(calls[1]!=1 || joined.state.elapsedMs!=66000)return 11;
    for(int i=1;i<60;++i){Sky::Tick(95000+16*i);clock.update({},0);}
    if(calls[1]!=1)return 12;
    Sky::Tick(96000);clock.update({},0);
    if(calls[1]!=2 || ClockChannel::last.state.elapsedMs!=67000)return 13;
    if(clock.receive(1,"",&joined,sizeof(joined),0))return 14;
    // Newly connected client has played locally for two seconds.
    server=false;Sky::Reset();Sky::Tick(5000);Sky::Tick(7000);
    if(clock.receive(2,"",&joined,sizeof(joined),0) || Sky::Synced())return 15;
    if(!clock.receive(1,"",&joined,sizeof(joined),0) || Sky::Seconds()!=66.)return 16;
    Sky::Tick(7000);if(Sky::Seconds()!=66.)return 17; // pause
    Sky::Tick(7990);
    auto newer=ClockChannel::last;
    if(!clock.receive(1,"",&newer,sizeof(newer),0))return 18;
    // Delayed duplicate cannot rewind. Small drift corrects as time runs.
    if(!clock.receive(1,"",&joined,sizeof(joined),0))return 19;
    Sky::Tick(8000);if(!(Sky::Seconds()>67. && Sky::Seconds()<67.01))return 20;
    Sky::Tick(8100);if(!(Sky::Seconds()>67.109 && Sky::Seconds()<67.111))return 21;
    newer.state.elapsedMs=Sky::kLimit+1;
    if(clock.receive(1,"",&newer,sizeof(newer),0))return 22;
    clock.left(2);if(!Sky::Synced())return 23;
    clock.left(1);if(Sky::Synced())return 24;
    const auto prior=Sky::Seconds();
    Sky::Tick(9100);if(Sky::Seconds()<prior+.999)return 25;
    // A different room can have a much younger clock.
    Sky::Apply({3000});if(Sky::Seconds()!=3.)return 26;
    Sky::Tick(18100);if(Sky::Synced() || Sky::Seconds()!=12.)return 27;
    Sky::Apply({8000});clock.reset();if(Sky::Synced())return 28;
    Sky::Reset();if(Sky::Read().elapsedMs || Sky::Seconds()!=0)return 29;
    // A drier host is authoritative, even when the local script last
    // observed rain. A peer's own weather is used again after departure.
    Weather::rain=89;Weather::shower=1;
    if(Weather::Rain()!=89 || Weather::Shower(2.f)!=2.f)return 30;
    p.state={0,0};
    if(!c.receive(1,"",&p,sizeof(p),0) || Weather::Rain()!=0 || Weather::Shower(2.f)!=0.f)return 31;
    if(Weather::Read().rain!=89 || Weather::Read().shower!=1)return 32;
    p.state={19,1};
    if(!c.receive(1,"",&p,sizeof(p),0) || Weather::Rain()!=19 || Weather::Shower(0.f)!=1.f)return 33;
    p.state.shower=2;
    if(c.receive(1,"",&p,sizeof(p),0) || Weather::Rain()!=19 || Weather::Shower(0.f)!=1.f)return 34;
    c.left(1);
    if(Weather::Rain()!=89 || Weather::Shower(.5f)!=.5f)return 35;
    // Reset on the receiving machine without a disconnect. An unchanged
    // host refreshes a 16-byte weather packet, not every other schema.
    server=true;c.reset();clock.reset();c.joined(1);clock.joined(1);
    calls[1]=0;c.update({},100);clock.update({},100);
    if(calls[1]!=2)return 36;
    Weather::Clear();c.update({},99+Weather::RefreshMs);
    if(calls[1]!=2)return 37;
    c.update({},100+Weather::RefreshMs);clock.update({},100+Weather::RefreshMs);
    if(calls[1]!=3 || Sync::last.state.rain!=89)return 38;
    server=false;Weather::rain=0;
    const auto recovered=Sync::last;
    if(!c.receive(1,"",&recovered,sizeof(recovered),0) || Weather::Rain()!=89)return 39;
    c.reset();if(Weather::Rain()!=0)return 40;
    return 0;
}
