// Pure wind acoustics. The simulation supplies one sample per local listener.
// Only the audio side advances the filters. No game pointers, allocation,
// wall clock, external samples or graphics work in the synthesizer.
#pragma once
#include "atmosphere.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::wind {
constexpr unsigned kRate=48000;
constexpr unsigned kEars=2;
struct Vec {
    float x=0,y=0,z=0;
    Vec operator-(Vec b) const noexcept {return {x-b.x,y-b.y,z-b.z};}
    Vec operator+(Vec b) const noexcept {return {x+b.x,y+b.y,z+b.z};}
    Vec operator*(float k) const noexcept {return {k*x,k*y,k*z};}
    float Dot(Vec b) const noexcept {return x*b.x+y*b.y+z*b.z;}
    float Speed() const noexcept {return std::sqrt(Dot(*this));}
};
inline Vec Vector(const float* xyz) noexcept {return {xyz[0],xyz[1],xyz[2]};}
inline float Unit(float v) noexcept {return !(v>0.f) ? 0.f : v<1.f ? v : 1.f;}
inline float Pan(float v) noexcept {return !std::isfinite(v) ? 0.f : std::clamp(v,-1.f,1.f);}
struct Field {
    Vec air{},wake{},blast{},fireDirection{};
    float excess=0,roof=0,lee=0,rain=0,fire=0,foliage=0,drips=0,thunder=0;
    bool sampled=false;
};
struct Listener {
    Vec velocity{},right{1,0,0},front{0,0,1};
    float altitude=0,openness=1,volume=1;
    bool aircraft=false;
};
// The fastest controlled pilot is limited to 580 m/s. Reject a camera
// cut or network placement before smoothing: otherwise a one-frame hop
// of 20 m becomes several frames of apparent supersonic flight.
inline bool Continuous(Vec v) noexcept {return v.Dot(v)<=650.f*650.f;}
// A positive side is the right ear. For a stationary listener and wind
// blowing to +X, the air *arrives* from the left.
struct Cue {
    float speed=0,q=0,rho=0,side=0,front=0,pressure=0,blastSide=0,wakeSide=0,
          gust=0,leaves=0,edge=0,whistle=0,wake=0,heat=0,fireSide=0,
          rain=0,drip=0,rumble=0,muffle=0,exposure=0;
    float Equivalent() const noexcept {return std::sqrt((2.f/atmo::kRho0)*q);}
};
inline float AirDensity(float altitude,float excess) noexcept {
    if(!std::isfinite(altitude+excess))return 0.f;
    const float rho=atmo::Density(altitude);
    if(!excess || !rho)return rho;
    // Treat the local plume as an isobaric perturbation of the same ISA
    // column the aircraft uses. The starting temperature falls with height
    // in the troposphere, so use local Kelvin rather than a fixed ground value.
    const float base=atmo::Temperature(altitude);
    return rho*base/(base+std::clamp(excess,-30.f,120.f));
}
inline Cue Resolve(const Listener& ear,const Field& f) noexcept {
    const Vec air=f.air+f.wake+f.blast;
    const Vec relative=ear.velocity-air;
    const float v=relative.Speed(),ambient=f.air.Speed();
    if(!std::isfinite(v+ambient+ear.altitude+f.excess) || v>2200.f)return {};
    const float density=AirDensity(ear.altitude,f.excess);
    if(!(density>0))return {};
    const float open=Unit(ear.openness),roof=Unit(f.roof);
    Cue out{};
    out.rho=density;out.speed=v;out.q=.5f*density*v*v;
    const float equivalent=out.Equivalent();
    const Vec arrival=relative*(1.f/(std::max)(.15f,v));
    out.side=Pan(ear.right.Dot(arrival));
    out.front=Pan(ear.front.Dot(arrival));
    const float shelter=(1.f-.76f*roof)*(1.f-.35f*Unit(f.lee));
    const float travel=Unit(ear.velocity.Speed()/14.f);
    out.exposure=(.28f+.72f*open)*(shelter+(1.f-shelter)*travel*.6f);
    const float gain=Unit(ear.volume*.5f)*2.f;
    const float flow=equivalent/(equivalent+9.f);
    out.gust=gain*out.exposure*flow;
    out.edge=gain*out.exposure*Unit((equivalent-2.f)/(equivalent+20.f));
    // The aircraft already has two dedicated high speed loops. Use
    // their pressure curve and leave the procedural bed as turbulence.
    if(ear.aircraft){out.gust*=.52f;out.edge*=.35f;}
    out.muffle=Unit(.84f*(1.f-open)+.28f*roof+.12f*(1.f-out.front));
    const float local=Unit(ambient/8.f)*std::sqrt(density/atmo::kRho0);
    out.leaves=gain*open*Unit(f.foliage)*local*(1.f-roof);
    out.whistle=gain*out.exposure*Unit(f.lee*1.8f)*Unit((ambient-1.f)/5.f);
    const float wake=f.wake.Speed();
    out.wake=gain*Unit(wake/22.f)*(.65f+.35f*open)*std::sqrt(density/atmo::kRho0);
    out.wakeSide=Pan(-ear.right.Dot(f.wake)/(std::max)(.1f,wake));
    const float blast=f.blast.Speed();
    out.pressure=gain*Unit(blast/28.f)*(.72f+.28f*open);
    out.blastSide=Pan(-ear.right.Dot(f.blast)/(std::max)(.1f,blast));
    out.heat=gain*Unit(f.fire+Unit(f.excess/55.f)*.42f)*(.44f+.56f*open);
    out.fireSide=Pan(ear.right.Dot(f.fireDirection)/(std::max)(.001f,f.fireDirection.Speed()));
    out.rain=gain*Unit(f.rain)*(1.f-roof)*(.52f+.48f*open);
    out.drip=gain*Unit(f.drips)*(.35f+.65f*open);
    out.rumble=gain*Unit(f.thunder)*(.56f+.44f*open);
    return out;
}
struct Frame {
    Cue ears[kEars]{};
    unsigned listeners=0;
    std::uint32_t generation=0,history[kEars]{};
};
// Last sensor data for jet_air.h. Only the game thread reads or writes it.
struct Flight {
    const void* craft=nullptr;
    Cue cue{};
    const void* control=nullptr;
    bool Matches(const void* object,const void* ctrl) const noexcept {
        return object && craft==object && control==ctrl;
    }
};
inline Flight flight[kEars];

struct Noise {
    std::uint32_t bits=1;
    float Next() noexcept {
        bits^=bits<<13;bits^=bits>>17;bits^=bits<<5;
        return float(bits>>8)*(1.f/8388608.f)-1.f;
    }
};
struct Smooth {
    float value=0;
    float To(float target,float amount) noexcept {value+=(target-value)*amount;return value;}
};
// Constant-skirt bandpass with a moving resonant centre. Coefficients
// change only between blocks; stable state carries across updates.
struct Resonator {
    float a=0,b=0,level=0,y1=0,y2=0,x1=0,x2=0;
    void Tune(float hz,float width) noexcept {
        const float w=6.283185307f*hz/kRate;
        const float alpha=std::sin(w)*width,inv=1.f/(1.f+alpha);
        a=2.f*std::cos(w)*inv;b=(1.f-alpha)*inv;level=alpha*inv;
    }
    float Sample(float x) noexcept {
        const float y=level*(x-x2)+a*y1-b*y2;
        x2=x1;x1=x;y2=y1;y1=y;
        return y;
    }
};
class Stream {
    Noise noise_,detail_,drops_;
    Resonator body_,edge_,whistle_,brush_,wake_,pressure_,fire_,thunder_,roof_;
    Smooth slow_,flicker_,gust_,hiss_,leaf_,flute_,shake_,pulse_,flame_,rain_,drip_,distant_,side_,front_,occlusion_;
    Smooth filter_[2],low_[2];
    float delay_[64]{},rainEnv_=0.f,firePan_=0,blastPan_=0,wakePan_=0;
    unsigned cursor_=0;
public:
    void Reset(unsigned seed) noexcept {
        *this=Stream{};
        noise_.bits=seed|1u;detail_.bits=(seed^0xA47FEA91u)|1u;drops_.bits=(seed^0x54100DC3u)|1u;
        brush_.Tune(2850,.49f);wake_.Tune(57,.58f);pressure_.Tune(43,.4f);
        fire_.Tune(124,.6f);thunder_.Tune(36,.66f);roof_.Tune(1450,.4f);
    }
    void Tune(const Cue& c) noexcept {
        const float intensity=Unit(c.Equivalent()/64.f);
        body_.Tune(154+310*intensity,.65f);
        edge_.Tune(1000+2800*intensity,.68f);
        whistle_.Tune(285+133*Unit(c.speed/9.f)+70*slow_.value,.034f);
    }
    void Add(const Cue& c,float& left,float& right) noexcept {
        const float x=noise_.Next(),y=detail_.Next(),d=drops_.Next();
        const float mod=std::clamp(1.f+slow_.To(x,.00024f)*27.f,.45f,1.5f);
        const float crackle=std::clamp(1.f+flicker_.To(y,.0035f)*15.f,0.f,2.f);
        const float side=side_.To(c.side,.00088f);
        const float front=front_.To(c.front,.00078f);
        const float occlusion=occlusion_.To(c.muffle,.0007f);
        const float gust=gust_.To(c.gust,.00065f);
        const float edge=hiss_.To(c.edge,.0008f);
        const float leaf=leaf_.To(c.leaves,.00054f);
        const float flute=flute_.To(c.whistle,.00049f);
        const float shake=shake_.To(c.wake,.00095f);
        const float pulse=pulse_.To(c.pressure,c.pressure>pulse_.value ? .011f : .00019f);
        const float flame=flame_.To(c.heat,.00047f);
        const float rain=rain_.To(c.rain,.0004f);
        const float drip=drip_.To(c.drip,.0004f);
        const float distant=distant_.To(c.rumble,.00009f);
        if(c.pressure>.02f)blastPan_+=.003f*(c.blastSide-blastPan_);
        if(c.heat>.02f)firePan_+=.001f*(c.fireSide-firePan_);
        if(c.wake>.02f)wakePan_+=.001f*(c.wakeSide-wakePan_);
        // The wake is a nearby source. Its left/right cue survives even
        // when the pilot's own forward speed dominates the total flow.
        const float wake=wake_.Sample(y)*(1.28f*shake*crackle)*mod;
        const float low=body_.Sample(x)*(.53f*gust);
        const float high=edge_.Sample(y)*(.155f*edge)+brush_.Sample(x)*(.18f*leaf*crackle)+
                         whistle_.Sample(x)*(.38f*flute);
        delay_[cursor_]=(low+high)*mod;
        const float pressure=pressure_.Sample(x)*pulse*2.1f;
        const float fire=fire_.Sample(d)*flame*.94f*mod;
        const float thunder=thunder_.Sample(y)*distant*1.6f;
        rainEnv_=(std::max)(rainEnv_*.987f,d>.996f ? (d-.996f)*250.f : 0.f);
        const float rainSound=roof_.Sample(y)*((.06f+.45f*rainEnv_)*rain+drip*.85f*rainEnv_*rainEnv_);
        // Interaural delay (up to 0.62 ms), level and a softer far ear.
        // Behind the head, roll off the high band. No hard left/right cuts.
        for(int ear=0;ear<2;++ear) {
            const float sign=ear ? 1.f : -1.f;
            const float farEar=Unit(-sign*side);
            const float lag=farEar*29.5f;
            const unsigned whole=unsigned(lag);
            const float first=delay_[(cursor_-whole)&63u];
            const float delayed=first+(delay_[(cursor_-whole-1)&63u]-first)*(lag-float(whole));
            const float shaded=low_[ear].To(delayed,.79f-.38f*farEar-.18f*(1.f-front));
            const float v=shaded*std::sqrt(1.f+.74f*sign*side)+pressure*(1+.29f*sign*blastPan_)+
                fire*(1+.46f*sign*firePan_)+wake*(1+.4f*sign*wakePan_)+rainSound+thunder;
            const float cabin=filter_[ear].To(v,.86f-.81f*occlusion);
            (ear ? right : left)+=cabin;
        }
        cursor_=(cursor_+1)&63u;
    }
};
class Synth {
    std::uint32_t generation_=~0u;
    unsigned active_=0;
    std::uint32_t history_[kEars]{};
    Stream streams_[kEars];
public:
    void Render(const Frame& block,std::int16_t* stereo,unsigned frames) noexcept {
        const unsigned count=(std::min)(kEars,block.listeners);
        for(unsigned i=0;i<count;++i) {
            if(generation_!=block.generation || i>=active_ || history_[i]!=block.history[i])
                streams_[i].Reset(i==0 ? 0x9E3779B9 : 0xD4550F39);
            history_[i]=block.history[i];
            streams_[i].Tune(block.ears[i]);
        }
        active_=count;
        generation_=block.generation;
        const float mix=count==2 ? .65f : .85f;
        for(unsigned j=0;j<frames;++j) {
            float l=0,r=0;
            for(unsigned i=0;i<count;++i)streams_[i].Add(block.ears[i],l,r);
            auto pcm=[mix](float v) {
                v*=mix;
                return static_cast<std::int16_t>(std::isfinite(v) ? 32760.f*v/std::sqrt(1.f+v*v) : 0.f);
            };
            stereo[2*j]=pcm(l);stereo[2*j+1]=pcm(r);
        }
    }
};
} // namespace crew::wind
