// Pure laser stream recognition. One visible envelope per emitter, irrespective of
// faction or the code path that produced the game objects. No game pointers are followed.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace crew::continuous {

using Step=std::uint64_t;
constexpr unsigned kGap=4;       // at 60 steps/s, at least 15 pulses/s
constexpr unsigned kStreams=256;
constexpr unsigned kTags=8192;
// A successful card / smoke draw does not prove that the shape batch made it.
// Keep proof scoped to the render context, camera and split-screen rectangle.
// A Begin consumes the last proof: a missing End cannot carry success forward.
struct ViewKey {
    const void* context=nullptr;
    const void* camera=nullptr;
    float x=0.f,y=0.f,w=0.f,h=0.f;
    bool SameView(const ViewKey& other) const noexcept {
        return context==other.context && camera==other.camera && x==other.x && y==other.y && w==other.w && h==other.h;
    }
};
struct ViewProof {
    struct Receipt { ViewKey key{}; bool ready=false; };
    Receipt views[16]{};
    unsigned next=0;
    Receipt* active=nullptr;
    bool prior=false;
    bool Begin(const ViewKey& key) noexcept {
        active=nullptr;
        prior=false;
        if(!key.context || !key.camera || !(key.w>0.f && key.h>0.f))return false;
        for(auto& proof:views)if(proof.key.SameView(key)){active=&proof;break;}
        if(!active) {
            active=&views[next++%16];
            *active=Receipt{key,false};
        }
        prior=active->ready;
        active->ready=false;
        return prior;
    }
    void End(bool fullBatch,bool idle) noexcept {
        // An idle frame needs no new beam. Keep hiding already-replaced trails;
        // an aborted frame or a missing shape batch must actively revoke proof.
        if(active)active->ready=fullBatch || (idle && prior);
        active=nullptr;
        prior=false;
    }
};
inline bool Submitted(bool drew,std::size_t before,std::size_t after,int reported) noexcept {
    return drew && after>before && reported>0 && static_cast<std::size_t>(reported)==after;
}
struct Source {
    std::uintptr_t owner=0,control=0,weapon=0,weaponControl=0,port=0;
    unsigned family=0,muzzle=0;
};
struct Pulse {
    Source source{};
    std::uintptr_t object=0,control=0;
    Step at=0;
    float pos[3]{},axis[3]{},rgb[3]{},size=0,speed=0;
    int life=0;
};
struct Stream {
    Pulse last{};
    bool active=false;
    unsigned interval=0;
    unsigned seed=0;
};
struct Tag {
    std::uintptr_t object=0,control=0;
    Step until=0,revision=0;
};
struct Clip {
    float end[3]{};
    bool contact=false;
};
inline bool Valid(const Pulse& p) noexcept {
    if(!p.at || !p.object || !p.control || !p.source.family || p.life<1 || p.life>3600 ||
       !std::isfinite(p.speed) || p.speed<=0 || !std::isfinite(p.size) || p.size<=0)return false;
    float norm=0,bright=0;
    for(int i=0;i<3;++i) {
        if(!std::isfinite(p.pos[i]) || !std::isfinite(p.axis[i]) || !std::isfinite(p.rgb[i]))return false;
        norm+=p.axis[i]*p.axis[i];
        bright=(std::max)(bright,p.rgb[i]);
    }
    return norm>0.98f && norm<1.02f && bright>0;
}
inline bool Same(const Source& a,const Source& b) noexcept {
    return a.owner==b.owner && a.control==b.control && a.family==b.family && a.weapon==b.weapon &&
           a.weaponControl==b.weaponControl && a.muzzle==b.muzzle && a.port==b.port;
}
inline bool Current(const Stream& s,Step now) noexcept {
    return s.active && s.last.at<=now && now-s.last.at<=s.interval;
}
inline float Match(const Pulse& a,const Pulse& b) noexcept {
    if(!Same(a.source,b.source) || b.at<=a.at || b.at-a.at>kGap)return -1.f;
    float distance=0.f,cosine=0.f;
    for(int j=0;j<3;++j) {
        const float d=a.pos[j]-b.pos[j];
        distance+=d*d;
        cosine+=a.axis[j]*b.axis[j];
    }
    // Same-step sibling shots must not fuse. Without a gun identity, pair the nearest
    // plausible emitter of the same owner only; a stationary anonymous effect is tighter.
    const float gap=static_cast<float>(b.at-a.at);
    const float limit=(b.source.weapon || b.source.owner || b.source.port ? 12.f : 1.f)*gap;
    return distance<=limit*limit && cosine>0.65f ? distance+(1.f-cosine)*25.f : -1.f;
}
inline Clip Extent(const Pulse& p) noexcept {
    Clip clip{};
    const float length=(std::min)(20000.f,p.speed*static_cast<float>(p.life));
    for(int j=0;j<3;++j)clip.end[j]=p.pos[j]+length*p.axis[j];
    return clip;
}
struct Tracks {
    Stream streams[kStreams]{};
    Tag tags[kTags]{};
    unsigned sequence=0;
    Step revision=0;
    static unsigned Hash(std::uintptr_t object) noexcept {
        return static_cast<unsigned>(((object>>4)*2654435761u)>>(sizeof(std::uintptr_t)==8 ? 20 : 16))&(kTags-1);
    }
    bool Hidden(std::uintptr_t object,std::uintptr_t control,Step now,Step published=~Step{0}) const noexcept {
        const unsigned bucket=Hash(object);
        for(unsigned j=0;j<8;++j) {
            const Tag& t=tags[(bucket+j)&(kTags-1)];
            if(t.object==object)return t.control==control && t.until>=now && t.revision<=published;
        }
        return false;
    }
    void Remember(const Pulse& p,bool hide) noexcept {
        const unsigned bucket=Hash(p.object);
        Tag* oldest=&tags[bucket];
        for(unsigned j=0;j<8;++j) {
            Tag& t=tags[(bucket+j)&(kTags-1)];
            if(t.object==p.object){oldest=&t;break;}
            if(t.until<oldest->until)oldest=&t;
        }
        if(hide)*oldest={p.object,p.control,p.at+static_cast<Step>(p.life)+16,++revision};
        else if(oldest->object==p.object)*oldest=Tag{};
    }
    void Add(const Pulse& p) noexcept {
        Remember(p,false);  // a recycled slot never inherits its predecessor's suppression
        if(!Valid(p))return;
        Stream* best=nullptr;
        Stream* freeSlot=nullptr;
        float lowest=0.f;
        for(auto& s:streams) {
            if(!s.last.at || (p.at>s.last.at && p.at-s.last.at>kGap)) {
                if(!freeSlot)freeSlot=&s;
                continue;
            }
            const float score=Match(s.last,p);
            if(score>=0.f && (!best || score<lowest)){best=&s;lowest=score;}
        }
        if(best) {
            if(!best->active && best->last.object!=p.object)Remember(best->last,true);
            best->active=true;
            best->interval=static_cast<unsigned>(p.at-best->last.at);
            best->last=p;
            Remember(p,true);
        } else if(freeSlot)*freeSlot=Stream{p,false,0,++sequence};
        // If all streams are busy, the overflow stays native.
    }
};
}  // namespace crew::continuous
