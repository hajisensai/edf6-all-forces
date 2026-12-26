#pragma once
// Game-thread bending field shared by the grass and foliage renderers.
// Keep the time response in metres of the world, never in screen pixels.
#include "gpufx_disturb.h"
#include "gpufx_boundary.h"
#include "../wind_runtime.h"
#include "../map_wind.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::gpufx::foliage {
constexpr int kSide=16,kCells=kSide*kSide,kWindows=2,kSources=12;
constexpr float kPitch=2.f;
constexpr float kCrownHeight=6.f;
struct Bend {float x=0,z=0,down=0,shelter=0;};
// Each NearWind holds the horizontal air at the blade and crown heights.
// A probe is relative to the location's map flow without windows. It
// already includes the near-field openings, but excludes body wakes.
struct NearWind {float grassX=0,grassZ=0,crownX=0,crownZ=0;};
struct Air {
    AirReading probe{};
    const boundary::Mask* mask[kWindows]{};
    const windflow::Environment* ambient=nullptr;
    windflow::Sample (*sample)(const float*,wind::Vec,bool) noexcept=nullptr;
};
struct Focus {float x=0,y=0,z=0,valid=0;};
struct Frame {
    float windX=0,windZ=0,time=0,active=0;
    float phaseX=0,phaseZ=0,pad[2]{};
    Focus focus[kWindows]{};
    Bend bend[kWindows][kCells]{};
    Bend leaf[kWindows][kCells]{};
    NearWind local[kWindows][kCells]{};
};
static_assert(sizeof(Frame)==(2+kWindows+3*kWindows*kCells)*16,"Foliage constants");
inline Bend AirBend(disturb::F3 air) noexcept {
    const float speed=std::sqrt(air.x*air.x+air.z*air.z);
    if(!std::isfinite(speed+air.y))return {};
    // A shock flattens a blade, whereas a steady breeze bends it a little.
    const float xz=.87f/(17.f+speed);
    const float compression=disturb::Smoothstep(3.f,32.f,speed+(std::max)(0.f,-air.y));
    return {air.x*xz,air.z*xz,.79f*compression,0.f};
}
inline Bend Follow(Bend was,Bend aim,float attack,float recover) noexcept {
    const float factor=aim.down>was.down || aim.x*aim.x+aim.z*aim.z>was.x*was.x+was.z*was.z ? attack : recover;
    return {was.x+(aim.x-was.x)*factor,was.z+(aim.z-was.z)*factor,
            was.down+(aim.down-was.down)*(aim.down>was.down ? attack : recover),
            was.shelter+(aim.shelter-was.shelter)*(aim.shelter>was.shelter ? attack : recover)};
}
inline float Shield(const boundary::Mask* walls,disturb::F3 at,float x,float z) noexcept {
    if(!walls || !walls->count)return 0;
    const float speed2=x*x+z*z;
    if(!(speed2>.01f))return 0;
    const float scale=1.f/std::sqrt(speed2);
    for(int k=1;k<=5;++k) {
        const float p[]{at.x-k*x*scale,at.y+.72f,at.z-k*z*scale};
        if(walls->Contains(p))return .97f-.115f*k;
    }
    return 0;
}
// Two 16-bit rows per Z. Reuse the two physics-domain vent lists,
// including their order and cap. Account for the whole transported jet
// from WindowFlow, not only the throat of the aperture.
struct Apertures {
    unsigned rows[2][kSide]{};
    void Mark(const windflow::Jet& v,float x,float y,float z) noexcept {
        if(!(v.reach>.05f && v.halfWidth>0 && v.halfHeight>0 && std::fabs(v.speed)>=.005f))return;
        const float span=.5f*(v.reach+1.2f),mid=std::copysign(1.f,v.speed)*.5f*(v.reach-1.2f);
        const float nx=v.normal[0],nz=v.normal[2],spread=.12f*v.reach;
        const float cx=v.center[0]+mid*nx-x,cz=v.center[2]+mid*nz-z;
        const float wide=1.2f*(v.halfWidth+spread);
        const float dx=std::fabs(nx)*span+std::fabs(nz)*wide+.01f,dz=std::fabs(nz)*span+std::fabs(nx)*wide+.01f;
        constexpr float edge=(kSide-1)*kPitch;
        if(!std::isfinite(cx+cz+dx+dz+v.center[1]+v.halfHeight) || cx+dx<0 || cz+dz<0 || cx-dx>edge || cz-dz>edge)return;
        const auto low=[](float p){return int(std::ceil(std::clamp(p/kPitch,0.f,float(kSide-1))));};
        const auto high=[](float p){return int(std::clamp(p/kPitch,0.f,float(kSide-1)));};
        const int lo=low(cx-dx),hi=high(cx+dx);
        if(hi<lo)return;
        const unsigned mask=(2u<<hi)-(1u<<lo);
        for(int layer=0;layer<2;++layer) {
            if(std::fabs(v.center[1]-y-layer*kCrownHeight)>1.2f*(v.halfHeight+spread))continue;
            for(int k=low(cz-dz);k<=high(cz+dz);++k)rows[layer][k]|=mask;
        }
    }
    bool Covers(int cell,int layer) const noexcept {return (rows[layer][cell/kSide]&(1u<<(cell%kSide)))!=0;}
};
class Field {
    struct Site {
        windflow::Value outside{},opening{};
        bool valid=false;
        unsigned char phase=0;
    };
    struct Pair {Site layer[2];};
    Pair sites_[kWindows][kCells]{};
    unsigned phase_=0;
    Frame frame_{};
    float tick_=0;
    float shift_[3]{};
    void TickWindow(int j,const float* eye,const Disturber* air,int count,float dt,const Air& samples) noexcept {
        auto& focus=frame_.focus[j];
        if(!eye || !std::isfinite(eye[0]+eye[1]+eye[2])) {focus={};return;}
        const auto floorAt=[&](int axis) {
            return std::floor((eye[axis]-shift_[axis])/kPitch)*kPitch+shift_[axis]-kPitch*(kSide/2);
        };
        const float x=floorAt(0),z=floorAt(2),y=eye[1]+.23f;
        const float stepX=(x-focus.x)/kPitch,stepZ=(z-focus.z)/kPitch;
        auto& cells=frame_.bend[j];
        auto& leaves=frame_.leaf[j];
        auto& sites=sites_[j];
        if(!focus.valid || std::fabs(y-focus.y)>4.f || std::fabs(stepX)>=kSide || std::fabs(stepZ)>=kSide) {
            std::fill_n(cells,kCells,Bend{});std::fill_n(leaves,kCells,Bend{});
            std::fill_n(sites,kCells,Pair{});
        } else if(std::fabs(stepX)>.5f || std::fabs(stepZ)>.5f) {
            const int dx=int(std::round(stepX)),dz=int(std::round(stepZ));
            // Read in the direction of travel to preserve overlapping
            // cells in-place, including their cached opening samples.
            for(int k=0;k<kCells;++k) {
                const int i=dz*kSide+dx>0 ? k : kCells-1-k;
                const int a=i%kSide+dx,b=i/kSide+dz,src=b*kSide+a;
                const bool keep=a>=0 && b>=0 && a<kSide && b<kSide;
                cells[i]=keep ? cells[src] : Bend{};
                leaves[i]=keep ? leaves[src] : Bend{};
                sites[i]=keep ? sites[src] : Pair{};
            }
        }
        focus={x,y,z,samples.sample ? 2.f : 1.f};
        // Select nearby wakes and blast fronts once per window. A distant
        // column or a resting hull must not displace a close, fast one.
        Disturber nearby[kSources]{};
        float score[kSources]{};
        int n=0;
        for(int i=0;air && i<count;++i) {
            const auto& d=air[i];
            if(!Usable(d))continue;
            const auto mid=disturb::Make(d.center)-disturb::Make(eye);
            const float r=d.reach+23.f;
            const float dd=disturb::Dot(mid,mid);
            if(!(dd<=r*r))continue;
            const float strength=d.kind==static_cast<unsigned>(DisturbKind::capsule) ?
                d.strength*disturb::Len(disturb::Make(d.vel)) : d.strength;
            if(!(strength>.3f))continue;
            const float rank=strength/(16.f+dd);
            int pick=n;
            if(n<kSources)++n;
            else {
                pick=int(std::min_element(score,score+kSources)-score);
                if(rank<=score[pick])continue;
            }
            nearby[pick]=d;score[pick]=rank;
        }
        const float attack=1.f-std::exp(-dt*46.f),recover=1.f-std::exp(-dt*3.2f);
        const float age=frame_.time-samples.probe.when;
        const AirReading::Row* probe=nullptr;
        float best=16.f*16.f;
        if(age>=0 && age<.28f)
            for(unsigned k=0;k<(std::min)(2u,samples.probe.count);++k) {
                const auto& r=samples.probe.rows[k];
                const auto delta=disturb::Make(eye)-disturb::Make(r.cell);
                const float d=disturb::Dot(delta,delta);
                if(d<best && std::isfinite(r.sample[0]+r.sample[1]+r.sample[2]+r.sample[3])) {
                    best=d;probe=&r;
                }
            }
        const float fresh=probe ? 1.f-disturb::Smoothstep(.11f,.28f,age) : 0.f;
        Apertures openings{};
        if(samples.ambient) {
            const auto& vents=samples.ambient->windows[j];
            for(unsigned k=0;k<(std::min)(vents.count,windflow::kMaxJets);++k)openings.Mark(vents.jets[k],x,y,z);
        }
        for(int i=0;i<kCells;++i)for(int layer=0;layer<2;++layer) {
            const disturb::F3 at{x+(i%kSide)*kPitch,y+layer*kCrownHeight,z+(i/kSide)*kPitch};
            auto gust=n ? disturb::Induced(nearby,n,at,.55f,-1.f,frame_.time) : disturb::F3{};
            const auto* walls=samples.mask[j];
            gust=gust*(1.f-Shield(walls,at,gust.x,gust.z));
            auto aim=AirBend(gust);
            const float nearAir=probe ? fresh*(1.f-disturb::Smoothstep(1.5f,9.f,disturb::Len(at-disturb::Make(probe->cell)))) : 0.f;
            if(samples.sample) {
                auto& site=sites[i].layer[layer];
                // Refresh one third of the slow field per tick. Wakes,
                // impulse recovery and the probe blend still run at 30 Hz.
                if(!site.valid || phase_==site.phase) {
                    // Phase belongs to the world cell. An observer moving
                    // one cell per tick must not starve its refresh.
                    if(!site.valid)site.phase=static_cast<unsigned char>((i+layer+j)%3);
                    const float p[]{at.x,at.y,at.z};
                    const wind::Vec fallback{frame_.windX,0,frame_.windZ};
                    const auto open=samples.sample(p,fallback,!samples.ambient || openings.Covers(i,layer));
                    site.opening=open.flow;
                    site.outside=open.whistle>0 ? samples.sample(p,fallback,false).flow : open.flow;
                    const auto finite=[](const windflow::Value& v){return std::isfinite(v.x+v.y+v.z+v.heat);};
                    site.valid=finite(site.opening) && finite(site.outside);
                    if(!site.valid)site.opening=site.outside={fallback.x,0,fallback.z,0};
                }
                const auto& open=site.opening;
                const float shelter=Shield(walls,at,open.x,open.z);
                const float useOpen=(1.f-nearAir)*(1.f-shelter);
                float vx=open.x*useOpen,vz=open.z*useOpen,vy=open.y*(1.f-nearAir),heat=open.heat*(1.f-nearAir);
                if(nearAir>0) {
                    vx+=nearAir*(site.outside.x+probe->sample[0]);
                    vy+=nearAir*(site.outside.y+probe->sample[1]);
                    vz+=nearAir*(site.outside.z+probe->sample[2]);
                    heat+=nearAir*(site.outside.heat+probe->sample[3]);
                }
                const float density=293.f/(293.f+std::clamp(heat,-30.f,120.f));
                auto& local=frame_.local[j][i];
                if(layer){local.crownX=vx*density;local.crownZ=vz*density;}
                else {local.grassX=vx*density;local.grassZ=vz*density;}
                aim.down=(std::max)(aim.down,.79f*disturb::Smoothstep(3.f,32.f,-vy*density));
                aim.down*=1.f-.25f*disturb::Saturate(vy*.35f);
            } else {
                aim.shelter=Shield(walls,at,frame_.windX,frame_.windZ);
                if(nearAir>0) {
                    aim.shelter+=nearAir*(1.f-aim.shelter);
                    aim.x+=.035f*nearAir*(frame_.windX+probe->sample[0]);
                    aim.z+=.035f*nearAir*(frame_.windZ+probe->sample[2]);
                    aim.down*=1.f-.25f*nearAir*disturb::Saturate(probe->sample[1]*.35f);
                }
            }
            auto& b=layer ? leaves[i] : cells[i];
            b=Follow(b,aim,attack,recover);
        }
    }
public:
    const Frame& Data() const noexcept {return frame_;}
    void Clear() noexcept {*this=Field{};}
    void MoveOrigin(const float* off) noexcept {
        for(auto& f:frame_.focus)if(f.valid){f.x+=off[0];f.y+=off[1];f.z+=off[2];}
        for(int j=0;j<3;++j)shift_[j]+=off[j];
        frame_.phaseX+=off[0];frame_.phaseZ+=off[2];
    }
    bool Advance(float now,float dt,const float* breeze,const float* first,const float* second,const Disturber* air,int count,
                 const Air& samples={}) noexcept {
        if(!(dt>0) || !breeze || !std::isfinite(now+dt+breeze[0]+breeze[2]))return false;
        tick_+=dt;
        if(tick_<1.f/30.f && frame_.active)return false;
        frame_.time=now;frame_.windX=breeze[0];frame_.windZ=breeze[2];
        frame_.active=1;
        const float elapsed=(std::min)(.15f,tick_);
        tick_=0;
        frame_.phaseX+=frame_.windX*elapsed;frame_.phaseZ+=frame_.windZ*elapsed;
        TickWindow(0,first,air,count,elapsed,samples);TickWindow(1,second,air,count,elapsed,samples);
        phase_=(phase_+1)%3u;
        return true;
    }
};

// Game thread. Density samples live grass roots, excluding suppressed
// cards in craters and roots on other floors. Zero without an index.
float Density(const float* position) noexcept;
void Step(float now,float dt,const float* breeze,const float* first,const float* second,const Disturber* air,int count,
          const Air& samples) noexcept;
void Reset() noexcept;
void MoveOrigin(const float* off) noexcept;
} // namespace crew::gpufx::foliage
