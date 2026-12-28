// Drive the game's listener path using its real wake, fire, rain,
// pressure, ear-selection and cue computations. Only game-thread state
// and the exchange with the renderer are supplied by this CPU fixture.
#include "map_wind_runtime.h"
#include "wind_runtime.h"
#include "surface_heat.h"
#include "gpufx/gpufx_boundary.h"
#include "gpufx/gpufx_disturb.h"

namespace crew::windflow::runtime {
const Snapshot* current=nullptr;
float shift[3]{};
Sample At(const float* p,wind::Vec,bool windows) noexcept {
    return current->At(p[0]-shift[0],p[1]-shift[1],p[2]-shift[2],windows);
}
bool HasSealedHalls() noexcept {return current->stats.sealedHalls!=0;}
bool BlockedByHall(const float* p,const float* q) noexcept {
    float a[3],b[3];
    for(unsigned i=0;i<3;++i){a[i]=p[i]-shift[i];b[i]=q[i]-shift[i];}
    return current->BlockedByHall(a,b);
}
bool SharesAir(const float* p,const float* q) noexcept {
    float a[3],b[3];
    for(unsigned i=0;i<3;++i){a[i]=p[i]-shift[i];b[i]=q[i]-shift[i];}
    return current->SharesAir(a,b);
}
}
namespace crew::gpufx {
namespace {
void RainSoundAt(const float*,float& rain,float& drips) {rain=.75f;drips=.25f;}
namespace foliage {float Density(const float*) {return .5f;}}
wind::Vec mapAir{};
struct Time {float Now() const {return .125f;}} clockTime;
Time* pool=&clockTime;
std::atomic<bool> optAir{true},optEnabled{true};
struct Station {
    struct Eye {float pos[3]{};boundary::Mask mask;boundary::Environment weather;};
    unsigned count=1;Eye nearField[1];
} station;
Station* localWeather=&station;
AirReading deliveredAir{};
int windLock=0;
void AcquireSRWLockShared(int*) {}
void ReleaseSRWLockShared(int*) {}
int wakeCount=0;
Disturber bodyWakes[1]{};
const void* wakeOwners[1]{};
struct Shock {Disturber d{};bool live=false;} blastAir[1];
}
#include "gpufx/wind_reading.inc"
wind::Field Listen(const windflow::Snapshot& snap,float x,float other,float delta=0.f,bool rotor=false) {
    windflow::runtime::current=&snap;
    auto& shift=windflow::runtime::shift;
    shift[0]=delta;shift[1]=.25f*delta;shift[2]=-.125f*delta;
    const float ear[]{x+shift[0],1.5f+shift[1],shift[2]};
    const float source[]{other+shift[0],1.5f+shift[1],shift[2]};
    const float v[]{12,0,0},down[]{0,-1,0},hub[]{source[0],source[1]+1.f,source[2]};
    bodyWakes[0]=rotor ? MakeRotor(hub,down,5.f,16.f,4.f,v) : MakeCapsule(source,source,2.f,v);
    wakeCount=1;wakeOwners[0]=&station;
    blastAir[0]={MakeBlast(source,4.f,0.f),true};
    heatfield::current={};
    heatfield::current.Add(source,3.f,.9f,1.f,nullptr,0.f,heatfield::Source::flame);
    deliveredAir={};deliveredAir.when=.1f;deliveredAir.count=1;
    std::copy_n(source,3,deliveredAir.rows[0].cell);deliveredAir.rows[0].sample[2]=5.f;
    auto& e=station.nearField[0];std::copy_n(ear,3,e.pos);e.weather={.125f,.25f,true};
    auto field=WindAt(ear,nullptr,nullptr);
    windflow::runtime::current=nullptr;
    return field;
}
} // namespace crew::gpufx
