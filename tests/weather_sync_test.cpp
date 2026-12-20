#include "../src/auto_snapshot.h"
#include "../src/gpufx/weather_sync.h"
using Weather=crew::gpufx::WeatherSync;
using Sync=crew::plugin_net::AutoSnapshot<Weather>;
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
    Weather::Apply({90,1});c.reset();return Weather::remoteRain!=0 || Weather::remoteShower!=0;

}
