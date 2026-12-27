// Dynamic point light pool for EDF6's clustered DeferredRenderSystem (0x112C860 / 0x112E020, cap 2048).
// Pure logic (no game memory) so tests/gpufx_lights_test.cpp runs it offline.
// Stored on the heap (std::vector) so it adds zero bytes to EDF6VehicleCrew.dll's .data section.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace crew::gpufx::lights {

enum class Curve : std::uint8_t {
    flash = 0,     // sharp exponential decay (muzzle flashes, sparks)
    linear = 1,    // steady linear decay (thermobaric fireballs)
    flicker = 2,   // warm flickering glow (incendiary burn zones)
    instant = 3,   // constant intensity while refreshed each frame (lasers, afterburners, rising thermals)
};

struct Entry {
    float pos[3]{};
    float radius=0.0f;
    float color[3]{};
    float age=0.0f;
    float ttl=0.0f;
    float wrap=0.25f;
    float falloff=2.0f;
    std::uint64_t tag=0;
    Curve curve=Curve::flash;
};

struct Packed {
    float pos[3]{};
    float radius=0.0f;
    float color[3]{};
    float wrap=0.25f;
    float falloff=2.0f;
};

constexpr float kMinRadius=0.05f;
constexpr float kMaxRadius=220.0f;
constexpr float kMaxChannel=8.0f;       // HDR cap per channel to avoid whiteout stacking
constexpr std::size_t kPoolCap=512;
constexpr std::size_t kDefaultMaxOut=256;

inline bool Finite3(const float* v) noexcept {
    return v && std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

inline float ClampChannel(float c) noexcept {
    if(!std::isfinite(c) || c<=0.0f)return 0.0f;
    return c>kMaxChannel ? kMaxChannel : c;
}

inline float Envelope(const Entry& e) noexcept {
    if(!(e.ttl>0.0f) || e.age<0.0f || e.age>=e.ttl)return 0.0f;
    const float u=e.age/e.ttl;
    switch(e.curve) {
        case Curve::flash: {
            const float inv=1.0f-u;
            return inv*inv*inv;
        }
        case Curve::linear:
            return 1.0f-u;
        case Curve::flicker: {
            // Deterministic gentle flicker keyed by tag + age (no global RNG).
            const float phase=static_cast<float>((e.tag*2654435761ull)&0xFFFFu)*0.001f + e.age*23.0f;
            const float wave=0.84f+0.16f*std::sin(phase)*std::cos(phase*1.73f);
            const float fade=u<0.75f ? 1.0f : (1.0f-u)*4.0f;
            return wave*fade;
        }
        case Curve::instant:
            return u<0.5f ? 1.0f : (1.0f-u)*2.0f;
    }
    return 0.0f;
}

class Pool {
public:
    void Clear() noexcept { entries_.clear(); }
    std::size_t Size() const noexcept { return entries_.size(); }
    // The local origin moved.
    void MoveOrigin(const float* off) noexcept { for(Entry& e:entries_)for(int k=0;k<3;++k)e.pos[k]+=off[k]; }

    void Push(const float pos[3],float radius,const float color[3],float ttl,Curve curve,
              std::uint64_t tag=0,float wrap=0.25f,float falloff=2.0f) noexcept {
        if(!Finite3(pos) || !Finite3(color) || !std::isfinite(radius) || !std::isfinite(ttl))return;
        if(!(radius>kMinRadius) || !(ttl>0.0f))return;
        Entry e{};
        e.pos[0]=pos[0];e.pos[1]=pos[1];e.pos[2]=pos[2];
        e.radius=radius>kMaxRadius ? kMaxRadius : radius;
        e.color[0]=ClampChannel(color[0]);
        e.color[1]=ClampChannel(color[1]);
        e.color[2]=ClampChannel(color[2]);
        if(e.color[0]+e.color[1]+e.color[2]<=1e-4f)return;
        e.age=0.0f;
        e.ttl=ttl>10.0f ? 10.0f : ttl;
        e.wrap=std::isfinite(wrap) ? std::clamp(wrap,0.0f,1.0f) : 0.25f;
        e.falloff=std::isfinite(falloff) ? std::clamp(falloff,0.5f,6.0f) : 2.0f;
        e.tag=tag;
        e.curve=curve;

        if(tag!=0) {
            for(Entry& cur:entries_) {
                if(cur.tag==tag) {
                    cur=e;
                    return;
                }
            }
        }
        if(entries_.size()<kPoolCap) {
            try { entries_.push_back(e); } catch(...) {}
            return;
        }
        // Evict the entry with the smallest remaining envelope.
        std::size_t worst=0;
        float worstScore=Envelope(entries_[0])*entries_[0].radius;
        for(std::size_t i=1;i<entries_.size();++i) {
            const float s=Envelope(entries_[i])*entries_[i].radius;
            if(s<worstScore){worstScore=s;worst=i;}
        }
        entries_[worst]=e;
    }

    void Step(float dt) noexcept {
        if(!(dt>0.0f) || !std::isfinite(dt))return;
        if(dt>0.25f)dt=0.25f;
        std::size_t keep=0;
        for(std::size_t i=0;i<entries_.size();++i) {
            Entry& e=entries_[i];
            e.age+=dt;
            if(e.age<e.ttl) {
                if(keep!=i)entries_[keep]=e;
                ++keep;
            }
        }
        entries_.resize(keep);
    }

    void BuildSnapshot(const float* camPos,float maxDist,std::size_t maxOut,std::vector<Packed>& out) const {
        out.clear();
        if(entries_.empty() || maxOut==0)return;
        struct Ranked { Packed p; float score; };
        std::vector<Ranked> ranked;
        const bool rank=entries_.size()>maxOut;
        if(rank)ranked.reserve(entries_.size());
        else out.reserve(entries_.size());
        const bool hasCam=Finite3(camPos) && std::isfinite(maxDist) && maxDist>0.0f;
        for(const Entry& e:entries_) {
            const float env=Envelope(e);
            if(!(env>0.01f))continue;
            const float r=e.radius*(0.35f+0.65f*env);
            if(!(r>kMinRadius))continue;
            float dist=10.0f;
            if(hasCam) {
                const float dx=e.pos[0]-camPos[0],dy=e.pos[1]-camPos[1],dz=e.pos[2]-camPos[2];
                dist=std::sqrt(dx*dx+dy*dy+dz*dz);
                if(dist-r>maxDist)continue;
            }
            const float c0=e.color[0]*env,c1=e.color[1]*env,c2=e.color[2]*env;
            const float peak=(std::max)({c0,c1,c2});
            if(!(peak>0.01f))continue;
            Packed p{};
            p.pos[0]=e.pos[0];p.pos[1]=e.pos[1];p.pos[2]=e.pos[2];
            p.radius=r;
            p.color[0]=c0;p.color[1]=c1;p.color[2]=c2;
            p.wrap=e.wrap;p.falloff=e.falloff;
            if(!rank){out.push_back(p);continue;}
            const float score=(r*peak)/(dist>2.0f ? dist : 2.0f);
            ranked.push_back({p,score});
        }
        if(!rank)return;
        if(ranked.size()>maxOut) {
            std::nth_element(ranked.begin(),ranked.begin()+static_cast<std::ptrdiff_t>(maxOut),ranked.end(),
                             [](const Ranked& a,const Ranked& b){ return a.score>b.score; });
            ranked.resize(maxOut);
        }
        out.reserve(ranked.size());
        for(const Ranked& rk:ranked)out.push_back(rk.p);
    }

private:
    std::vector<Entry> entries_;
};

}  // namespace crew::gpufx::lights
