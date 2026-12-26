#pragma once
// Game-thread bending field shared by the grass and foliage renderers.
// Keep the time response in metres of the world, never in screen pixels.
#include "gpufx_disturb.h"
#include "gpufx_boundary.h"
#include "../wind_runtime.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::gpufx::foliage {
constexpr int kSide=16,kCells=kSide*kSide,kWindows=2,kSources=12;
constexpr float kPitch=2.f;
struct Bend {float x=0,z=0,down=0,shelter=0;};
// Borrowed only for Advance. No lock is held during sampling. Probe
// velocity is residual to the background wind and excludes body wakes.
struct Air {
    AirReading probe{};
    const boundary::Mask* mask[kWindows]{};
};
struct Focus {float x=0,y=0,z=0,valid=0;};
struct Frame {
    float windX=0,windZ=0,time=0,active=0;
    float phaseX=0,phaseZ=0,pad[2]{};
    Focus focus[kWindows]{};
    Bend bend[kWindows][kCells]{};
};
static_assert(sizeof(Frame)==(2+kWindows+kWindows*kCells)*16,"Foliage constants");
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
class Field {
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
        if(!focus.valid || std::fabs(y-focus.y)>4.f || std::fabs(stepX)>=kSide || std::fabs(stepZ)>=kSide)
            std::fill_n(cells,kCells,Bend{});
        else if(std::fabs(stepX)>.5f || std::fabs(stepZ)>.5f) {
            const int dx=int(std::round(stepX)),dz=int(std::round(stepZ));
            Bend prev[kCells];
            std::copy_n(cells,kCells,prev);
            for(int i=0;i<kCells;++i) {
                const int a=i%kSide+dx,b=i/kSide+dz;
                cells[i]=a>=0 && b>=0 && a<kSide && b<kSide ? prev[b*kSide+a] : Bend{};
            }
        }
        focus={x,y,z,1.f};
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
        for(int i=0;i<kCells;++i) {
            const disturb::F3 at{x+(i%kSide)*kPitch,y,z+(i/kSide)*kPitch};
            auto gust=n ? disturb::Induced(nearby,n,at,.55f,-1.f,frame_.time) : disturb::F3{};
            const auto* walls=samples.mask[j];
            gust=gust*(1.f-Shield(walls,at,gust.x,gust.z));
            auto aim=AirBend(gust);
            aim.shelter=Shield(walls,at,frame_.windX,frame_.windZ);
            if(probe) {
                const auto d=at-disturb::Make(probe->cell);
                const float nearAir=fresh*(1.f-disturb::Smoothstep(1.5f,10.f,disturb::Len(d)));
                // Replace the affected fraction of the map breeze rather
                // than adding its velocity twice in the near field.
                aim.shelter+=nearAir*(1.f-aim.shelter);
                aim.x+=.035f*nearAir*(frame_.windX+probe->sample[0]);
                aim.z+=.035f*nearAir*(frame_.windZ+probe->sample[2]);
                aim.down*=1.f-.25f*nearAir*disturb::Saturate(probe->sample[1]*.35f);
            }
            cells[i]=Follow(cells[i],aim,attack,recover);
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
