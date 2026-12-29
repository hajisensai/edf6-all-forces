// Deterministic production DSP, no device or game. An optional WAV is the
// same stereo stream the sound watchdog submits, before master volume.
#include "wind_sound.h"
#include "wind_canopy.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <limits>
using namespace crew::wind;
namespace {
int fails=0;
#define CHECK(x) do {if(!(x)){++fails;std::printf("FAIL line %d: %s\n",__LINE__,#x);}}while(0)
struct Power {
    double l=0,r=0,hf=0,lf=0;int peak=0;
    double Total() const {return l+r;}
};
Power Measure(Cue cue) {
    Synth synth;Frame f{};f.listeners=1;f.ears[0]=cue;
    Power m{};
    std::int16_t pcm[960]{};
    double old=0,bass=0;
    for(int i=0;i<200;++i) {
        synth.Render(f,pcm,480);
        if(i<20)continue;
        for(int k=0;k<960;k+=2) {
            double l=pcm[k],r=pcm[k+1];
            m.l+=l*l;m.r+=r*r;
            m.peak=(std::max)(m.peak,(std::max)(std::abs(int(l)),std::abs(int(r))));
            m.hf+=(l-old)*(l-old);old=l;
            bass+=.013*(l-bass);m.lf+=bass*bass;
        }
    }
    return m;
}
bool Preview(const char* file) {
    FILE* wav=nullptr;
    if(fopen_s(&wav,file,"wb")!=0 || !wav)return false;
    constexpr unsigned seconds=32,bytes=kRate*4*seconds;
    auto u32=[&](std::uint32_t v){std::fwrite(&v,4,1,wav);};
    std::fwrite("RIFF",1,4,wav);u32(36+bytes);
    std::fwrite("WAVEfmt ",1,8,wav);u32(16);u32(0x00020001);u32(kRate);u32(4*kRate);u32(0x00100004);
    std::fwrite("data",1,4,wav);u32(bytes);
    Synth stream;
    for(unsigned i=0;i<seconds*100;++i) {
        const float t=float(i)*.01f;
        Listener ear;Field field;
        if(t<8) {
            const float phase=3.14159265f*Unit((t-1.f)/6.f);
            field.air={std::cos(phase)*(2.f+t),0.f,-std::sin(phase)*(2.f+t)};
            field.foliage=1;
        } else if(t<13) {
            field.air={-6.f,0.f,-4.f};field.lee=.8f;field.rain=Unit(t-10);
        } else if(t<19) {
            field.air={7.f,0,-2};ear.velocity={0,0,45};field.rain=.7f;
            ear.openness=Unit(t-15.5f);
        } else if(t<24) {
            field.air={0,0,-2.f};
            field.blast={-55.f*std::exp(-12*std::fabs(t-20)),0,0};
            field.excess=32*Unit(t-20);field.fire=Unit(t-20);field.fireDirection={-1,0,0};
        } else {
            ear.velocity={0,0,100};ear.aircraft=true;
            field.air={10.f,0,-24.f+48*Unit((t-24)/5)};
            field.wake={0,28.f*std::exp(-4.f*std::fabs(t-26.f)),0};
            ear.altitude=14500*Unit((t-28.f)/3.f);
        }
        ear.volume=.85f*Unit(t*2)*Unit((seconds-t)*1.8f);
        Frame f{};f.listeners=1;f.ears[0]=Resolve(ear,field);
        std::int16_t pcm[960]{};
        stream.Render(f,pcm,480);
        if(std::fwrite(pcm,sizeof(pcm),1,wav)!=1){std::fclose(wav);return false;}
    }
    return std::fclose(wav)==0;
}
}
int main(int argc,char** argv) {
    Listener ear;Field f;
    {
        for(unsigned mask=0;mask<16;++mask)for(int saved:{0,0x43}) {
            const auto key=CanopyKey(saved,(mask&1)!=0,(mask&2)!=0,(mask&4)!=0,(mask&8)!=0);
            CHECK(key==(mask==15 ? 0xDB : saved));
        }
        Canopy vent;
        const auto allow=[](){return true;};
        CHECK(!vent.Update(true,allow) && !vent.open);  // a key held when entering is not an edge
        CHECK(!vent.Update(false,allow));
        CHECK(!vent.Update(true,[](){return false;}));   // map owns the input
        CHECK(!vent.Update(true,allow) && !vent.open);
        CHECK(!vent.Update(false,allow));
        Listener pilot;pilot.velocity={0,0,150};pilot.aircraft=true;
        pilot.openness=0;
        const auto closed=Resolve(pilot,f);
        CHECK(vent.Update(true,allow) && vent.open && !vent.Update(true,allow));
        pilot.openness=vent.open ? 1.f : 0.f;
        const auto opened=Resolve(pilot,f);
        CHECK(opened.exposure>closed.exposure && opened.muffle<closed.muffle && opened.q==closed.q);
        vent.held=true;   // pause while open
        CHECK(!vent.Update(true,allow) && vent.open);
        CHECK(!vent.Update(false,allow) && vent.Update(true,allow) && !vent.open);
        pilot.openness=vent.open ? 1.f : 0.f;
        const auto returned=Resolve(pilot,f);
        CHECK(returned.exposure==closed.exposure && returned.muffle==closed.muffle && returned.q==closed.q);
    }
    CHECK(Measure(Resolve(ear,f)).Total()==0);
    f.air={8,0,0};
    const auto left=Resolve(ear,f);const auto l=Measure(left);
    f.air.x=-8;
    const auto right=Resolve(ear,f);const auto r=Measure(right);
    std::printf("8 m/s: %.2f Pa, left %.2f dB, right %.2f dB\n",left.q,10*std::log10(l.l/l.r),10*std::log10(r.r/r.l));
    CHECK(std::fabs(left.q-39.2f)<.01f && left.side<-.99f && right.side>.99f);
    CHECK(l.l>4*l.r && r.r>4*r.l && l.r==r.l && l.l==r.r);
    f.air={0,0,-8};
    const auto front=Measure(Resolve(ear,f));
    f.air.z=8;
    const auto rear=Measure(Resolve(ear,f));
    CHECK(front.hf>rear.hf && front.l==front.r);
    ear.velocity={0,0,100};ear.aircraft=true;
    const auto tail=Resolve(ear,f);
    f.air.z=-8;
    const auto head=Resolve(ear,f);
    CHECK(head.Equivalent()>107.9f && tail.Equivalent()<92.1f && head.q>tail.q);
    ear.altitude=11000;
    const auto thin=Resolve(ear,f);
    CHECK(thin.q<head.q*.35f && thin.speed==head.speed);
    f.excess=40;
    const auto warm=Resolve(ear,f);
    const float base=crew::atmo::Temperature(ear.altitude);
    CHECK(std::fabs(warm.q/thin.q-base/(base+40.f))<1.e-5f);
    const auto sea=crew::atmo::LayerAt(0.f),high=crew::atmo::LayerAt(ear.altitude);
    CHECK(high.rho<sea.rho && high.kelvin<sea.kelvin && high.g<sea.g);
    CHECK(high.DensityAt(40.f)==warm.rho && warm.rho<high.rho && high.Buoyancy(40.f)>sea.Buoyancy(40.f));
    CHECK(sea.Buoyancy(0.f)==0 && high.Buoyancy(0.f)==0);
    f.excess=-20.f;
    const auto cold=Resolve(ear,f);
    CHECK(high.DensityAt(-20.f)==cold.rho && cold.rho>thin.rho && cold.q>thin.q && high.Buoyancy(-20.f)<0.f);
    CHECK(std::fabs(high.Buoyancy(-20.f)-high.g*(1.f-cold.q/thin.q))<1.e-5f);
    const auto vacuum=crew::atmo::LayerAt(crew::atmo::kAirTop);
    CHECK(vacuum.rho==0.f && vacuum.Buoyancy(40.f)==0.f && vacuum.Buoyancy(-20.f)==0.f);
    f.excess=0;
    ear.altitude=100000;
    CHECK(Measure(Resolve(ear,f)).Total()==0);
    ear.altitude=0;
    ear.openness=0;
    const auto enclosed=Measure(Resolve(ear,f));
    CHECK(enclosed.hf<Measure(head).hf*.1 && enclosed.Total()<Measure(head).Total());
    f.excess=50;
    CHECK(Resolve(ear,f).rho<head.rho);
    ear={};f={};f.blast={-50,0,0};
    const auto pressure=Measure(Resolve(ear,f));
    CHECK(pressure.r>pressure.l && pressure.lf>pressure.hf);
    f={};f.wake={18,0,0};CHECK(Resolve(ear,f).wake>.5f);
    ear.velocity={0,0,280};ear.aircraft=true;
    auto wake=Resolve(ear,f);
    CHECK(std::fabs(wake.side)<.1f && wake.wakeSide<-.99f);
    wake.gust=wake.edge=0; // isolate the low wake from the frontal rush
    const auto wakeLeft=Measure(wake);
    wake.wakeSide=1.f;
    const auto wakeRight=Measure(wake);
    CHECK(wakeLeft.l>4*wakeLeft.r && wakeLeft.l==wakeRight.r && wakeLeft.r==wakeRight.l);
    CHECK(Continuous({0,0,580}) && !Continuous({1200,0,0}) &&
          !Continuous({std::numeric_limits<float>::quiet_NaN(),0,0}));
    ear={};
    f={};f.fire=1;f.fireDirection={-1,0,0};
    const auto fire=Measure(Resolve(ear,f));CHECK(fire.l>fire.r && fire.Total()>0);
    f={};f.rain=.8f;CHECK(Measure(Resolve(ear,f)).Total()>0);
    f={};f.air={12,0,-6};f.foliage=1;f.lee=.8f;
    CHECK(Resolve(ear,f).leaves>0 && Resolve(ear,f).whistle>0);
    const float open=Resolve(ear,f).gust;f.roof=1;CHECK(Resolve(ear,f).gust<open*.3f);
    f.air.x=std::numeric_limits<float>::quiet_NaN();CHECK(Resolve(ear,f).q==0);
    f={};f.air={180,45,30};f.blast={90,0,0};f.wake={0,50,0};f.rain=f.fire=f.thunder=f.lee=f.foliage=1;
    ear.volume=2;CHECK(Measure(Resolve(ear,f)).peak<32767);
    Frame split{};split.listeners=2;split.ears[0]=left;split.ears[1]=right;
    Synth synth;std::int16_t pcm[960]{};
    synth.Render(split,pcm,480);split.listeners=0;synth.Render(split,pcm,480);
    for(auto v:pcm)CHECK(v==0);
    // Removing a listener and reactivating it must not resurrect the
    // blast/heat filter tail of the previous pilot in this viewport.
    split.listeners=2;split.ears[0]={};split.ears[1]={};
    synth.Render(split,pcm,480);
    for(auto v:pcm)CHECK(v==0);
    split.ears[0].pressure=1.f;split.ears[1].heat=1.f;
    for(unsigned k=0;k<12;++k)synth.Render(split,pcm,480);
    split.listeners=1;split.history[0]=1;split.ears[0]={};
    synth.Render(split,pcm,480);
    for(auto v:pcm)CHECK(v==0);
    split.listeners=2;split.ears[1]={};
    synth.Render(split,pcm,480);
    for(auto v:pcm)CHECK(v==0);
    // A silent block with unchanged identity should *retain* a pressure
    // release until the envelope has decayed naturally.
    split.ears[0].pressure=1.f;
    synth.Render(split,pcm,480);
    split.ears[0]={};synth.Render(split,pcm,480);
    CHECK(std::any_of(pcm,pcm+960,[](std::int16_t x){return x!=0;}));
    ++split.generation;synth.Render(split,pcm,480);
    for(auto v:pcm)CHECK(v==0);
    if(argc==2)CHECK(Preview(argv[1]));
    std::printf("wind_sound: %d failures\n",fails);
    return fails ? 1 : 0;
}
