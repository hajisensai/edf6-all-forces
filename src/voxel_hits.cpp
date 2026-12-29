// What hits a voxel building (voxel_hits.h).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "voxel_hits.h"
#include "blast_effects_logic.h"
#include "voxel_yard.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace crew::voxel {
namespace {
constexpr std::size_t kCentre=0x30,kDamage=0x50,kRadius=0x58,kFlags=0x60;
constexpr float kNoRadius=1e-6f,kMostRadius=1000.0f;
constexpr float kHeatReach=0.1f;               // m: as terrain_destruct.cpp kMutedReach
constexpr float kSamePlace=0.05f;              // m: between where a blast went off and what a building is told of it
constexpr std::size_t kMostKnown=1024;

template<class T> T Read(const unsigned char* info,std::size_t at) noexcept { T v;std::memcpy(&v,info+at,sizeof v);return v; }
float Apart(const float a[3],const float b[3]) noexcept {
    float d=0;
    for(int k=0;k<3;++k)d=(std::max)(d,std::fabs(a[k]-b[k]));
    return d;
}
Burst BurstOf(const unsigned char* info,std::uint64_t frame) noexcept {
    Burst b;
    std::memcpy(b.centre,info+kCentre,sizeof b.centre);
    b.radius=Read<float>(info,kRadius);b.flags=Read<std::uint16_t>(info,kFlags);b.info=info;b.frame=frame;
    return b;
}
}  // namespace

bool ReachOf(float radius,float reach[kMaterials]) noexcept {
    // m, what a wall or a floor of it commonly is (index: Material).
    constexpr double kThick[]={0,0.02,0.25,0.20,0.30,0.50,0.25,0.50};
    static_assert(std::size(kThick)==kMaterials);
    constexpr double kLeast=0.25,kWorth=0.1;
    bool any=false;
    reach[0]=0;
    for(std::size_t m=1;m<kMaterials;++m) {
        double in=0,out=radius;
        if(radius>kLeast && blastfx::PartBreaksAt(kLeast,radius,1.0,kThick[m])) {
            in=kLeast;
            if(blastfx::PartBreaksAt(out,radius,1.0,kThick[m]))in=out;
            for(int i=0;i<12 && in<out;++i){const double mid=(in+out)/2;(blastfx::PartBreaksAt(mid,radius,1.0,kThick[m]) ? in : out)=mid;}
        }
        reach[m]=static_cast<float>(in);
        any=any || in>=kWorth;
    }
    return any;
}

std::uint16_t Points(float damage) noexcept { return static_cast<std::uint16_t>((std::min)(std::ceil(damage*8.0f),65535.0f)); }

bool Hearing::Sound(const Burst& b,float amount) {
    if(!(amount>0)){++counts_.harmless;return false;}
    if(!(b.radius>kNoRadius && b.radius<kMostRadius) || !std::isfinite(b.centre[0]+b.centre[1]+b.centre[2])){++counts_.wild;return false;}
    return true;
}

bool Hearing::Queue(Burst b) {
    for(const Heat& h:heats_)if(Apart(h.point,b.centre)<=kHeatReach)b.melt=h.damage;
    known_.push_back(b);
    if(known_.size()>kMostKnown)known_.pop_front();
    // The small ones, which break few buildings or none, leave room for the others.
    if(bursts_.size()>=(Breaks(b.flags,false) ? kMost : kMost/2)){++counts_.full;return false;}
    bursts_.push_back(b);
    ++counts_.queued;
    return true;
}

void Hearing::Area(const unsigned char* info,std::uint64_t frame) {
    const Burst b=BurstOf(info,frame);
    const std::lock_guard<std::mutex> own(lock_);
    ++counts_.area;
    if(ScriptRazes(b.flags)){++counts_.razes;return;}   // each building it reaches is told at its slot 13
    if(!Sound(b,Read<float>(info,kDamage)))return;
    // A bullet's blast takes two ways into 0x542860 in one frame, with the same damage info.
    for(auto o=known_.rbegin();o!=known_.rend() && o->frame==frame;++o)
        if(o->info==b.info && std::equal(b.centre,b.centre+3,o->centre)){++counts_.twice;return;}
    Queue(b);
}

void Hearing::Melt(const float point[3],float damage,std::uint64_t frame) {
    Heat h;h.damage=damage;h.frame=frame;
    std::memcpy(h.point,point,sizeof h.point);
    const std::lock_guard<std::mutex> own(lock_);
    ++counts_.melts;
    if(heats_.size()<kMost)heats_.push_back(h);
    else ++counts_.full;
}

Hearing::On Hearing::Structure(const unsigned char* info,bool frail,std::uint64_t frame) {
    const Burst b=BurstOf(info,frame);
    const float amount=Read<float>(info,kDamage);
    const std::lock_guard<std::mutex> own(lock_);
    ++counts_.slot;
    if(b.radius>kNoRadius) {
        for(auto o=known_.rbegin();o!=known_.rend();++o)
            if(std::fabs(o->radius-b.radius)<=1e-3f*b.radius && Apart(o->centre,b.centre)<=kSamePlace){++counts_.later;return On::blast;}
        if(!Sound(b,amount))return On::nothing;
        if(!Breaks(b.flags,frail)){++counts_.weak;return On::nothing;}
        ++counts_.strays;
        Queue(b);
        return On::blast;
    }
    if(!(amount>0)){++counts_.harmless;return On::nothing;}
    if(!Breaks(b.flags,frail)){++counts_.weak;return On::nothing;}
    if(!std::isfinite(amount)){++counts_.wild;return On::nothing;}
    ++counts_.rounds;
    return On::round;
}

bool Hearing::Any() const { const std::lock_guard<std::mutex> own(lock_);return !bursts_.empty(); }

void Hearing::Age(std::uint64_t frame) {
    const std::lock_guard<std::mutex> own(lock_);
    heats_.erase(std::remove_if(heats_.begin(),heats_.end(),[&](const Heat& h) { return h.frame+kHeatFrames<frame; }),heats_.end());
    while(!known_.empty() && known_.front().frame+kTravels<frame)known_.pop_front();
}

std::vector<Burst> Hearing::Take() {
    std::vector<Burst> all;
    const std::lock_guard<std::mutex> own(lock_);
    all.swap(bursts_);
    return all;
}

void KeptHit::Shift(const float offset[3]) noexcept {
    const auto by=[&](unsigned char* at) noexcept {
        float p[3];
        std::memcpy(p,at,sizeof p);
        for(int k=0;k<3;++k)p[k]+=offset[k];
        std::memcpy(at,p,sizeof p);
    };
    by(damage.data()+0x30);
    for(Contact& c:contacts)by(c.bytes.data());
}

void Hearing::Shift(const float offset[3]) {
    const std::lock_guard<std::mutex> own(lock_);
    const auto by=[&](float* p) noexcept { for(int k=0;k<3;++k)p[k]+=offset[k]; };
    for(Burst& b:bursts_)by(b.centre);
    for(Burst& b:known_)by(b.centre);
    for(Heat& h:heats_)by(h.point);
}

void Hearing::Clear() {
    const std::lock_guard<std::mutex> own(lock_);
    bursts_.clear();known_.clear();heats_.clear();counts_={};
}

HitCounts Hearing::Counts() const { const std::lock_guard<std::mutex> own(lock_);return counts_; }
void Hearing::Delivered(std::uint32_t reachless,std::uint32_t nobody,std::uint32_t hits) {
    const std::lock_guard<std::mutex> own(lock_);
    counts_.reachless+=reachless;counts_.nobody+=nobody;counts_.hits+=hits;
}

void Deliver(Hearing& hearing,Yard& yard,float(*air)(const float[3],float) noexcept) {
    std::uint32_t reachless=0,nobody=0,hits=0;
    for(const Burst& b:hearing.Take()) {        // a guest's yard tells its host of them
        std::uint32_t n=0;
        if(b.melt>0)n=yard.Melt(b.centre,Points(b.melt));
        else {
            float reach[kMaterials];
            if(!ReachOf((std::min)(air(b.centre,b.radius),b.radius*4),reach)){++reachless;continue;}
            std::uint32_t seed=static_cast<std::uint32_t>(b.frame)*2654435761u;
            for(int a=0;a<3;++a)seed=(seed^static_cast<std::uint32_t>(std::lround(b.centre[a]*16)))*16777619u;
            n=yard.Blast(b.centre,reach,seed,Breaks(b.flags,false));
        }
        hits+=n;nobody+=n==0;
    }
    hearing.Delivered(reachless,nobody,hits);
}

std::string HeardLine(const HitCounts& c,const Yard* yard) {
    const Course none;
    const Course& w=yard ? yard->Went() : none;
    char line[640];
    std::snprintf(line,sizeof line,"area=%u slot=%u melts=%u queued=%u rounds=%u weak=%u harmless=%u wild=%u twice=%u full=%u later=%u strays=%u razes=%u reachless=%u nobody=%u "
        "hits=%u asked=%u stood=%u again=%u refused=%u why=%s",c.area,c.slot,c.melts,c.queued,c.rounds,c.weak,c.harmless,c.wild,c.twice,c.full,c.later,c.strays,c.razes,c.reachless,
        c.nobody,c.hits,w.asked,w.stood,w.again,w.refused,w.why.empty() ? "none" : w.why.c_str());
    return line;
}

}  // namespace crew::voxel
