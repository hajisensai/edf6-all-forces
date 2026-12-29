#pragma once
#include "havok_cast_contact.h"
#include "havok_primer_approach.h"
#include <atomic>
#include <cmath>
#include <cstdint>

// Diagnostic values only. A body address is never kept across steps.
namespace crew::perfprobe {
namespace primerwatch {
constexpr unsigned kBodies=8,kLastStep=1200;
// 0xEC2B55 leaves the loop before the counter increment on a complete
// sweep. Only an unfinished sweep increments it (0xEC4C4F). Reaching the
// configured limit is distinct from completing on the last allowed pass.
struct Pass {
    unsigned iterations=0,limit=0;
    float fraction=-1.f;
    bool exhausted=false;
    castcontact::Contacts contacts{};
};
inline Pass DecodePass(unsigned counter,unsigned limit,float elapsed,float requested) noexcept {
    if(!limit || limit>65535u || counter>limit || !(elapsed>=0.f) || !(requested>0.f) ||
       !std::isfinite(requested) || !std::isfinite(elapsed))return {};
    const bool exhausted=counter==limit;
    if(exhausted!=(elapsed<requested))return {};
    return {exhausted ? counter : counter+1,limit,elapsed/requested,exhausted};
}

// Each slot belongs to one watched body. A worker publishes only
// when the loop exhausted its budget. No game pointers cross threads.
struct LimitSlot {
    std::atomic<std::uint64_t> value{0};
    std::atomic<std::uint64_t> peers{0},keys{0};
    std::atomic<unsigned> hit[3]{},normal[3]{};
    std::atomic<unsigned> counts{0};
    void Set(unsigned id) noexcept {value.store(std::uint64_t{id}<<32,std::memory_order_relaxed);}
    bool Note(unsigned id,const Pass& pass,bool primary=true) noexcept {
        auto v=value.load(std::memory_order_relaxed);
        if(!v)return !primary;
        if(v>>32==id && pass.exhausted) {
            const auto bits=(pass.limit<<16)|static_cast<unsigned>(pass.fraction*65535.f+.5f);
            const auto& c=pass.contacts;
            peers.store((std::uint64_t{c.other}<<32)|c.peer,std::memory_order_relaxed);
            keys.store((std::uint64_t{c.selfKey}<<32)|c.peerKey,std::memory_order_relaxed);
            if(c.matched)for(unsigned i=0;i<3;++i) {
                unsigned p,n;
                std::memcpy(&p,&c.hit[i],sizeof p);std::memcpy(&n,&c.normal[i],sizeof n);
                hit[i].store(p,std::memory_order_relaxed);normal[i].store(n,std::memory_order_relaxed);
            }
            static_assert(castcontact::kMaxCommands<=0x7FFFu);
            counts.store(c.matched|(c.scanned<<16)|(c.partial ? 0x80000000u : 0),std::memory_order_relaxed);
            value.compare_exchange_strong(v,(std::uint64_t{id}<<32)|bits,std::memory_order_release);
            return false;
        }
        return true;
    }
    Pass Take(unsigned id) noexcept {
        const auto v=value.load(std::memory_order_acquire);
        if(v>>32!=id || !(v&0xFFFFFFFFu))return {};
        const auto limit=static_cast<unsigned>(v>>16)&0xffffu;
        const auto pair=peers.load(std::memory_order_relaxed),leaf=keys.load(std::memory_order_relaxed);
        const auto n=counts.load(std::memory_order_relaxed);
        Pass result{limit,limit,static_cast<float>(v&0xffffu)/65535.f,true,
                    {unsigned(pair),unsigned(pair>>32),unsigned(leaf),unsigned(leaf>>32),n&0xFFFFu,(n>>16)&0x7FFFu,(n>>31)!=0}};
        if(result.contacts.matched)for(unsigned i=0;i<3;++i) {
            const auto p=hit[i].load(std::memory_order_relaxed),d=normal[i].load(std::memory_order_relaxed);
            std::memcpy(&result.contacts.hit[i],&p,sizeof p);std::memcpy(&result.contacts.normal[i],&d,sizeof d);
        }
        Set(id);
        return result;
    }
};
struct Cutoffs {
    Pass root{};
    castcontact::Contacts helper{};
    unsigned mask=0;
    float least=-1.f;
    unsigned part=0,leastPeer=0;
};
struct PartSlots {
    LimitSlot parts[kBodies]{};
    void Set(const unsigned (&ids)[kBodies]) noexcept {
        for(unsigned i=0;i<kBodies;++i)parts[i].Set(ids[i]);
    }
    void Clear() noexcept {parts[0].Set(0);}
    bool Note(unsigned id,const Pass& pass) noexcept {
        for(unsigned i=0;i<kBodies;++i)if(!parts[i].Note(id,pass,i==0))return false;
        return true;
    }
    Cutoffs Take(const unsigned (&ids)[kBodies]) noexcept {
        Cutoffs out{};
        for(unsigned i=0;i<kBodies;++i) {
            const auto hit=parts[i].Take(ids[i]);
            if(!hit.exhausted)continue;
            if(!i)out.root=hit;
            if(!out.mask || hit.fraction<out.least){
                out.least=hit.fraction;out.part=i;out.leastPeer=hit.contacts.peer;out.helper=hit.contacts;
            }
            out.mask|=1u<<i;
        }
        return out;
    }
};
// Retain the short lead-in to an unusually stretched hinge or to
// successive unfinished sweeps. No logging on a normal intervening step.
struct History {
    unsigned age=0,mask=0,part=0,peer=0,leastPeer=0;
    float fraction=-1.f,least=-1.f,hub=-1.f,tail=-1.f,speed2=0.f,spin2=0.f;
    double com[3]{};
    bool valid=false;
};
// The local pivot of each V506 child is its origin. The six hinges
// allow rotation but no translation. Measure blades in the hub frame
// and allow the rear wheel to travel along its slanted suspension.
inline float HingeGap(const float* local,float x,float y,float z) noexcept {
    const float dx=local[0]-x,dy=local[1]-y,dz=local[2]-z;
    return std::sqrt(dx*dx+dy*dy+dz*dz);
}
inline float WheelGap(const float* local,float& travel) noexcept {
    const float dx=local[0]+.000543804f,dy=local[1]+1.34695625f,dz=local[2]+7.24678326f;
    travel=dy*.94874078f+dz*.31605533f;
    const float side=dy*.31605533f-dz*.94874078f;
    return std::sqrt(dx*dx+side*side);
}
struct Track {
    unsigned owner=0,ids[kBodies]{},age=0,reported=0,limits=0;
    unsigned consecutive=0,extra=0;
    static constexpr unsigned kHistory=6;
    History previous[kHistory]{};
    Trail trail{};
    float mark=0;
    // Always retain initial handoff, both native death-effect stages,
    // airborne descent and settling. Record the first fast translation
    // and rotation even if they occur between those checkpoints.
    bool Observe(float speed2,float angular2,unsigned& events,bool limit=false,bool gap=false,
                 bool childLimit=false,bool stretched=false) noexcept {
        consecutive=limit ? consecutive+1 : 0;
        const unsigned current=(speed2>80.f*80.f ? 1u : 0u)|(angular2>40.f*40.f ? 2u : 0u)|
                               (limit ? 4u : 0u)|(gap ? 8u : 0u)|(childLimit ? 16u : 0u)|
                               (stretched ? 32u : 0u)|(consecutive>=3 ? 64u : 0u);
        limits+=limit ? 1u : 0u;
        events=current&~reported;
        reported|=current;
        if(events&(32u|64u))extra=3;
        else if(extra){--extra;return true;}
        if(events)return true;
        switch(age) {
        case 0: case 1: case 6: case 12: case 24: case 30: case 36: case 40:
        case 60: case 90: case 120: case 150: case 180: case 240: case 360:
        case 600: case 900: case kLastStep:
            return true;
        default:return false;
        }
    }
};
} // namespace primerwatch
void ObserveKeyframedRoot(const unsigned char* container,bool vehicle) noexcept;
void FollowPrimerDeath(unsigned owner,float mark,const unsigned (&ids)[primerwatch::kBodies]) noexcept;
} // namespace crew::perfprobe
