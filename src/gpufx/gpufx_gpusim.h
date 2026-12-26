// GPU particle effects (src/gpufx): the particle state that lives on the GPU, and the game thread's half of it.
// Pure (no Windows, no Direct3D, no game memory): tests/gpufx_gpusim_test.cpp runs it offline.
//
// Our particles are simulated by a compute shader (gpufx_gpu.cpp kCompute) over a resident structured buffer of
// GpuParticle, one slot each. The game thread never steps them: it owns a SlotPool, which hands out slots (the lowest
// free one, so the dispatch covers only up to the high-water mark), draws each spawn's random values exactly as
// gpufx_sim.h Pool did (the same layers, the same smoke), knows when each slot dies (its birth and life are fixed at
// the spawn) and records what the GPU must write: a new particle, or a kill (a fade-out). The render thread uploads
// those records once a frame and the compute shader integrates every live slot from the last simulated clock to now.
//
// StepParticle / BuildInstance are the CPU reference of that shader (the same formulas in the same order): the offline
// tests compare them with gpufx_sim.h Pool (no air: the same motion) and gpufx_gpu_test with the GPU's (WARP) result.
#pragma once
#include "../wind_grid.h"
#include "gpufx_disturb.h"
#include "gpufx_boundary.h"
#include "../surface_heat.h"
#include "gpufx_sim.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>
#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace crew::gpufx {

// Horizontal travel of the high deck. Its local-origin moves continue
// through CsShift like every other particle, independently of this.
struct Advection {float x=0,z=0;};

// The slots: up to this many particles at once (the dispatch covers the high-water mark, rounded up).
constexpr int kGpuParticles=65536;
constexpr float kNever=3.0e38f;   // a kill time: none

// 80 bytes, the HLSL struct (kCompute keeps the same order). born / kill on the simulation clock (s).
struct GpuParticle {
    float pos[3];float born;
    float vel[3];float life;
    float home[3];float stir;
    float size0,rot,spin,frame0;
    float kill,killFade;         // fades out over killFade s up to kill (kNever: lives its life)
    std::uint32_t desc,serial;   // desc kNoDesc: an empty slot
};
static_assert(sizeof(GpuParticle)==80,"the HLSL struct is 80 bytes");
constexpr std::uint32_t kNoDesc=0xFFFFFFFFu;

// A Desc as the GPU reads it (224 bytes, the HLSL struct): the curves' keys inline.
struct GpuDesc {
    float sizeT[kKeys],sizeV[kKeys];
    float alphaT[kKeys],alphaV[kKeys];
    float mixT[kKeys],mixV[kKeys];
    std::int32_t sizeN,alphaN,mixN;
    float color0[3],color1[3];
    float drag,buoyancy,windFollow,frameRate,emissive,soft;
    float stir,recover,home,fadeIn;
    float opticalMass;
};
static_assert(sizeof(GpuDesc)==224,"the HLSL struct is 224 bytes");

inline void PackCurve(const Curve& c,float* t,float* v,std::int32_t& n) noexcept {
    n=std::clamp(c.n,0,kKeys);
    for(int i=0;i<kKeys;++i){t[i]=i<n ? c.k[i].t : 0.0f;v[i]=i<n ? c.k[i].v : 0.0f;}
}
inline GpuDesc PackDesc(const Desc& d) noexcept {
    GpuDesc g{};
    PackCurve(d.size,g.sizeT,g.sizeV,g.sizeN);
    PackCurve(d.alpha,g.alphaT,g.alphaV,g.alphaN);
    PackCurve(d.colorMix,g.mixT,g.mixV,g.mixN);
    std::memcpy(g.color0,d.color0,sizeof(g.color0));std::memcpy(g.color1,d.color1,sizeof(g.color1));
    g.drag=d.drag;g.buoyancy=d.buoyancy;g.windFollow=d.windFollow;g.frameRate=d.frameRate;g.emissive=d.emissive;g.soft=d.soft;
    g.stir=d.stir;g.recover=d.recover;g.home=d.home;g.fadeIn=d.fadeIn;g.opticalMass=d.opticalMass;
    return g;
}
// Curve::Eval over packed keys (the HLSL's CurveAt).
inline float CurveAt(const float* t,const float* v,int n,float x) noexcept {
    if(n<=0)return 0.0f;
    if(!(x>t[0]))return v[0];
    for(int i=1;i<n;++i) {
        if(x<=t[i]) {
            const float span=t[i]-t[i-1];
            const float f=span>0.0f ? (x-t[i-1])/span : 1.0f;
            return v[i-1]+(v[i]-v[i-1])*f;
        }
    }
    return v[n-1];
}

// One upload record (96 bytes, the HLSL struct): op 0 writes the whole particle into `slot`, op 1 patches its kill /
// killFade (a fade-out started; the rest of it is the GPU's own by then).
struct SpawnRecord {
    GpuParticle p;
    std::uint32_t slot,op,pad[2];
};
static_assert(sizeof(SpawnRecord)==96,"the HLSL struct is 96 bytes");
enum : std::uint32_t { kRecordWrite=0,kRecordKill=1 };
// Records not on the GPU yet when the local origin moved: the births among them (a kill record holds no place).
inline void MoveRecords(std::vector<SpawnRecord>& records,const float* off) noexcept {
    for(SpawnRecord& r:records)if(r.op==kRecordWrite)for(int k=0;k<3;++k){r.p.pos[k]+=off[k];r.p.home[k]+=off[k];}
}

// ---- the simulation (the CPU reference of CsSimulate / CsCull) ----
constexpr float kStirMost=4.0f;     // a puff stirred this much is 5 x as wide and 1/25 as dense: gone
constexpr float kStirSpeed=10.0f;   // m/s of air through a puff that stirs it at 1 a second (grows with its square)
constexpr float kCouple=4.0f;       // 1/s: how much faster a puff follows strong moving air than its drag alone

inline bool Alive(const GpuParticle& p,float now) noexcept {
    return p.desc!=kNoDesc && !(now-p.born>=p.life) && now<p.kill;
}
// The puff's half width now (its stir widens it).
inline float PuffSize(const GpuParticle& p,const GpuDesc& d,float now) noexcept {
    const float t=(now-p.born)/p.life;
    return p.size0*CurveAt(d.sizeT,d.sizeV,d.sizeN,t)*(1.0f+p.stir);
}
// Integrates one particle from `prev` (the last simulated clock) to `now` (a particle born in between: from its birth).
// No air (n 0) and no spring: exactly gpufx_sim.h Pool::Step.
inline void StepParticle(GpuParticle& p,const GpuDesc& d,const float wind[3],const Disturber* ds,int n,float prev,float now,
                         Advection sky={}) noexcept {
    using namespace disturb;
    if(!Alive(p,now))return;
    const float dt=now-(std::max)(prev,p.born);
    if(!(dt>0.0f))return;
    F3 u{0.0f,0.0f,0.0f};
    F3 at=Make(p.pos);
    if(d.emissive<0.f){at.x+=sky.x;at.z+=sky.z;}
    if(d.stir>0.0f && n>0)u=Induced(ds,n,at,PuffSize(p,d,now),p.born,now)*d.stir;
    const float ul=Len(u);
    const float keep=std::pow((std::max)(0.0f,1.0f-d.drag),dt)*std::exp(-kCouple*Saturate(ul*0.5f)*dt);
    const float follow=d.emissive<0.f ? 0.f : d.windFollow;
    const float target[3]{wind[0]*follow+u.x,wind[1]*follow+u.y,wind[2]*follow+u.z};
    for(int a=0;a<3;++a)p.vel[a]=target[a]+(p.vel[a]-target[a])*keep;
    p.vel[1]+=d.buoyancy*dt;
    if(d.home>0.0f)for(int a=0;a<3;++a)p.vel[a]+=(p.home[a]-p.pos[a])*d.home*dt;
    for(int a=0;a<3;++a)p.pos[a]+=p.vel[a]*dt;
    p.rot+=p.spin*dt;
    const float g=ul/kStirSpeed;
    p.stir=(std::min)(kStirMost,p.stir+g*g*dt)*std::exp(-d.recover*dt);
}
// The drawable state of a live particle at `now` (false: dead). Size and alpha carry its stir (a stirred puff spreads:
// wider by 1 + stir, its alpha over the square: the same smoke over a larger area), its fade-in and its kill fade.
inline bool BuildInstance(const GpuParticle& p,const GpuDesc& d,float now,int frames,Instance& o,Advection sky={}) noexcept {
    if(!Alive(p,now))return false;
    const float age=now-p.born;
    const float t=age/p.life;
    std::memcpy(o.pos,p.pos,sizeof(o.pos));
    if(d.emissive<0.f){o.pos[0]+=sky.x;o.pos[2]+=sky.z;}
    const float spread=1.0f+p.stir;
    const float expansion=CurveAt(d.sizeT,d.sizeV,d.sizeN,t);
    o.size=p.size0*expansion*spread;
    const float m=std::clamp(CurveAt(d.mixT,d.mixV,d.mixN,t),0.0f,1.0f);
    for(int c=0;c<3;++c)o.color[c]=d.color0[c]+(d.color1[c]-d.color0[c])*m;
    float a=PuffOpacity(CurveAt(d.alphaT,d.alphaV,d.alphaN,t),expansion,spread,d.opticalMass);
    if(d.fadeIn>0.0f)a*=std::clamp(age/d.fadeIn,0.0f,1.0f);
    if(p.kill<kNever && p.killFade>0.0f)a*=std::clamp((p.kill-now)/p.killFade,0.0f,1.0f);
    o.color[3]=a;
    o.rot=p.rot;
    float f=0.0f;
    if(frames>1) {
        const float last=static_cast<float>(frames-1);
        f=d.frameRate>0.0f ? std::fmod(p.frame0+age*d.frameRate,last) : t*last;
        f=std::clamp(f,0.0f,last);
    }
    o.frame=f;o.soft=d.soft;o.emissive=d.emissive;
    return true;
}
// The records into a CPU copy of the slots (CsSpawn's reference).
inline void ApplyRecords(std::vector<GpuParticle>& slots,const SpawnRecord* r,std::size_t n) {
    for(std::size_t i=0;i<n;++i) {
        if(r[i].slot>=slots.size())continue;
        GpuParticle& p=slots[r[i].slot];
        if(r[i].op==kRecordWrite)p=r[i].p;
        else {p.kill=r[i].p.kill;p.killFade=r[i].p.killFade;}
    }
}
inline GpuParticle EmptyParticle() noexcept {
    GpuParticle p{};p.desc=kNoDesc;p.kill=kNever;p.life=1.0f;
    return p;
}

// ---- the fill budget on the GPU ----
// gpufx_sim.h ThinToBudget finds the cap with a sort; the GPU counts the covers into log-spaced buckets instead (CsCull)
// and one thread fills them up to the budget (CsCap): the cap is exact to a bucket (2^(1/4), 19 %).
constexpr int kCoverBuckets=128,kCoverPerOctave=4;
constexpr float kCoverOctaves=static_cast<float>(kCoverBuckets/kCoverPerOctave);   // covers from 2^-32 to 1 screen
inline int CoverBucket(float c) noexcept {
    if(!(c>0.0f))return -1;
    const float b=(std::log2((std::min)(c,1.0f))+kCoverOctaves)*static_cast<float>(kCoverPerOctave);
    return std::clamp(static_cast<int>(std::floor(b)),0,kCoverBuckets-1);
}
inline float BucketCover(int b) noexcept {
    return std::exp2((static_cast<float>(b)+0.5f)/static_cast<float>(kCoverPerOctave)-kCoverOctaves);
}
// The cap from the counts (kCoverBuckets): infinity when everything fits the budget.
inline float CapFromHistogram(const std::uint32_t* counts,float budget) noexcept {
    float total=0.0f,rest=0.0f;
    for(int j=0;j<kCoverBuckets;++j){total+=static_cast<float>(counts[j])*BucketCover(j);rest+=static_cast<float>(counts[j]);}
    if(!(total>budget) || !(budget>0.0f))return std::numeric_limits<float>::infinity();
    float below=0.0f;
    for(int j=0;j<kCoverBuckets;++j) {
        if(counts[j]==0)continue;
        const float c=BucketCover(j);
        if(below+rest*c>=budget)return (budget-below)/rest;
        below+=static_cast<float>(counts[j])*c;
        rest-=static_cast<float>(counts[j]);
    }
    return std::numeric_limits<float>::infinity();
}
// The sort key of a visible instance: back to front (the larger the distance ahead, the smaller the key), the slot
// breaking ties (the sort is of (key, slot) pairs). kHiddenKey sorts after every visible one.
constexpr std::uint32_t kHiddenKey=0xFFFFFFFFu;
inline std::uint32_t DepthKey(float ahead) noexcept {
    std::uint32_t u;std::memcpy(&u,&ahead,sizeof(u));
    u^=(u>>31) ? 0xFFFFFFFFu : 0x80000000u;   // ascending with the float
    return ~u;                                 // descending: farthest first
}

// ---- the game thread's slots ----
// The Pool interface the layers use (Register / Spawn / Live / DescAt, gpufx_layers.h), the same random draws per
// spawn, plus Kill and the records. On the heap (vectors): kGpuParticles slots of bookkeeping.
template<int Capacity>
class SlotPool {
public:
    static_assert(Capacity>0 && Capacity<=kGpuParticles && Capacity%64==0,"slots");
    // The records never outnumber the slots (one per slot, the later one written over it): reserved here, so a
    // spawn never allocates.
    SlotPool() : slots_(Capacity),used_(Capacity/64,0),due_(Capacity/kGroup,kNever),pending_(Capacity,-1) {
        records_.reserve(Capacity);victims_.reserve(kVictims);order_.resize(Capacity);frac_.resize(Capacity);
    }

    int Register(const Desc& d) noexcept {
        if(descCount_>=kDescs)return -1;
        desc_[descCount_]=d;gpuDesc_[descCount_]=PackDesc(d);++descVersion_;
        return descCount_++;
    }
    const Desc* DescAt(int i) const noexcept { return i>=0 && i<descCount_ ? &desc_[i] : nullptr; }
    const GpuDesc* GpuDescs() const noexcept { return gpuDesc_; }
    void SkipDecoration(Rng& rng) noexcept {rng.SkipBirth();++serial_;}
    int DescCount() const noexcept { return descCount_; }
    unsigned DescVersion() const noexcept { return descVersion_; }
    int Live() const noexcept { return live_; }
    int HighWater() const noexcept { return highWater_; }
    static constexpr int Budget() noexcept { return Capacity; }
    unsigned Dropped() const noexcept { return replaced_; }
    float Now() const noexcept { return now_; }
    void SetWind(float x,float y,float z) noexcept { wind_[0]=x;wind_[1]=y;wind_[2]=z; }
    const float* Wind() const noexcept { return wind_; }

    // Everything gone (a mission's end): the clock back to 0, the GPU told to empty every slot (TakeRecords' clear).
    void Clear() noexcept {
        for(auto& s:slots_)s=Slot{};
        std::fill(used_.begin(),used_.end(),0ull);
        std::fill(due_.begin(),due_.end(),kNever);
        for(const SpawnRecord& r:records_)pending_[r.slot]=-1;
        records_.clear();victims_.clear();
        live_=highWater_=0;replaced_=0;lowWord_=0;now_=0.0f;cleared_=true;
    }

    // Pool::Spawn: the slot or -1 (an unknown desc). A full pool takes the slot nearest its end (largest age / life;
    // one fading out first).
    int Spawn(int desc,const float pos[3],const float vel[3],Rng& rng,float scale=1.0f,float lifeScale=1.0f) noexcept {
        const Desc* d=DescAt(desc);
        if(!d)return -1;
        int slot=FindFree();
        if(slot>=0) {
            used_[static_cast<std::size_t>(slot)>>6]|=1ull<<(slot&63);
            ++live_;
            if(slot>=highWater_)highWater_=slot+1;
        } else {
            slot=Victim();
            if(slot<0)return -1;
            ++replaced_;
        }
        GpuParticle p{};
        std::memcpy(p.pos,pos,sizeof(p.pos));std::memcpy(p.vel,vel,sizeof(p.vel));std::memcpy(p.home,pos,sizeof(p.home));
        p.born=now_;
        p.life=(std::max)(0.05f,rng.Range(d->lifeMin,d->lifeMax)*lifeScale);
        p.size0=rng.Range(d->sizeMin,d->sizeMax)*scale;
        p.rot=rng.Range(0.0f,6.2831853f);
        p.spin=rng.Range(-d->spin,d->spin);
        p.frame0=rng.Range(0.0f,8.0f);
        p.stir=0.0f;p.kill=kNever;p.killFade=0.0f;
        p.desc=static_cast<std::uint32_t>(desc);p.serial=++serial_;
        Slot& s=slots_[static_cast<std::size_t>(slot)];
        s.born=p.born;s.life=p.life;s.kill=kNever;s.serial=p.serial;s.live=true;
        float& due=due_[static_cast<std::size_t>(slot)/kGroup];
        due=(std::min)(due,s.born+s.life);
        SpawnRecord r{};r.p=p;r.slot=static_cast<std::uint32_t>(slot);r.op=kRecordWrite;
        Put(r);
        return slot;
    }
    std::uint32_t SerialAt(int slot) const noexcept {
        return slot>=0 && slot<Capacity && slots_[static_cast<std::size_t>(slot)].live ? slots_[static_cast<std::size_t>(slot)].serial : 0u;
    }
    // Fades the particle of `slot` spawned as `serial` out over `fade` s (false: that one is gone already).
    bool Kill(int slot,std::uint32_t serial,float over) noexcept {
        if(slot<0 || slot>=Capacity)return false;
        Slot& s=slots_[static_cast<std::size_t>(slot)];
        if(!s.live || s.serial!=serial)return false;
        over=(std::max)(over,0.0f);
        const float end=now_+over;
        if(!(end<s.kill))return true;
        s.kill=end;
        float& due=due_[static_cast<std::size_t>(slot)/kGroup];
        due=(std::min)(due,end);
        const std::int32_t at=pending_[static_cast<std::size_t>(slot)];
        if(at>=0){records_[static_cast<std::size_t>(at)].p.kill=end;records_[static_cast<std::size_t>(at)].p.killFade=over;return true;}
        SpawnRecord r{};r.p=EmptyParticle();r.p.kill=end;r.p.killFade=over;r.slot=static_cast<std::uint32_t>(slot);r.op=kRecordKill;
        Put(r);
        return true;
    }
    // Pool::Step's clock: dt on, the slots whose particle died freed (dt 0: nothing).
    void Advance(float dt) noexcept {
        if(!(dt>0.0f))return;
        now_+=dt;
        // Skip a group until its first death. Allow one ULP: if rounded (now-born)
        // reaches life, the exact difference is at most one ULP of now below life
        // (0 <= born <= now), so rounded (born+life) is at most the next float after now.
        // The original subtraction still decides every death, including exact ties.
        const float next=std::nextafter(now_,std::numeric_limits<float>::infinity());
        for(std::size_t g=0;g<static_cast<std::size_t>(highWater_+kGroup-1)/kGroup;++g) {
            if(due_[g]>next)continue;
            const std::size_t w=g*kGroup/64;
            float due=kNever;
            auto kept=used_[w];
            const auto mask=((1ull<<kGroup)-1)<<(g*kGroup%64);
            for(auto bits=kept&mask;bits;bits&=bits-1) {
                Slot& s=slots_[w*64+FirstBit(bits)];
                if(now_-s.born>=s.life || now_>=s.kill) {
                    s.live=false;--live_;
                    kept&=~(bits & (0ull-bits));
                    lowWord_=(std::min)(lowWord_,static_cast<int>(w));
                } else {
                    due=(std::min)(due,(std::min)(s.born+s.life,s.kill));
                }
            }
            used_[w]=kept;
            due_[g]=due;
        }
        while(highWater_ && !slots_[static_cast<std::size_t>(highWater_-1)].live) {
            const int w=(highWater_-1)>>6;
            highWater_=used_[static_cast<std::size_t>(w)] ? highWater_-1 : w*64;
        }
    }
    // The records since the last take, appended to `out`; `cleared`: Clear ran since (the GPU empties every slot
    // before it writes them).
    void TakeRecords(std::vector<SpawnRecord>& out,bool& cleared) {
        for(const SpawnRecord& r:records_)pending_[r.slot]=-1;
        if(out.empty() && out.capacity()>=Capacity)out.swap(records_);
        else out.insert(out.end(),records_.begin(),records_.end());
        records_.clear();
        cleared=cleared_;cleared_=false;
    }
    // The local origin moved: the records waiting here. The slots' places are on the GPU (SimFrame::moved).
    void MoveOrigin(const float* off) noexcept { MoveRecords(records_,off); }

private:
    struct Slot { float born=0.0f,life=1.0f,kill=kNever;std::uint32_t serial=0;bool live=false; };
    void Put(const SpawnRecord& r) noexcept {
        std::int32_t& at=pending_[r.slot];
        if(at>=0){records_[static_cast<std::size_t>(at)]=r;return;}
        at=static_cast<std::int32_t>(records_.size());
        records_.push_back(r);
    }
    static unsigned FirstBit(std::uint64_t bits) noexcept {   // nonzero
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
        unsigned long index;
        _BitScanForward64(&index,bits);
        return index;
#elif defined(_MSC_VER)
        unsigned long index;
        const auto low=static_cast<unsigned long>(bits);
        _BitScanForward(&index,low ? low : static_cast<unsigned long>(bits>>32));
        return low ? index : index+32;
#else
        return static_cast<unsigned>(__builtin_ctzll(bits));
#endif
    }
    int FindFree() noexcept {
        if(live_>=Capacity)return -1;
        for(int w=lowWord_;w<Capacity/64;++w) {
            const std::uint64_t bits=used_[static_cast<std::size_t>(w)];
            if(bits==~0ull)continue;
            lowWord_=w;
            return w*64+static_cast<int>(FirstBit(~bits));
        }
        return -1;
    }
    // The fullest slots (age / life, a fading one first; ties: the lowest slot), found together once per clock and
    // taken in order: what Pool's scan per spawn picked, without the scan.
    int Victim() noexcept {
        if(victimClock_!=now_){victims_.clear();victimNext_=0;}
        for(int pass=0;pass<2;++pass) {
            while(victimNext_<victims_.size()) {
                const Victim_ v=victims_[victimNext_++];
                const Slot& s=slots_[static_cast<std::size_t>(v.slot)];
                if(s.live && s.serial==v.serial)return v.slot;
            }
            RebuildVictims();   // every entry of a fresh list is live: the second pass takes its first
        }
        return -1;
    }
    void RebuildVictims() noexcept {
        int n=0;
        for(int i=0;i<Capacity;++i) {
            const Slot& s=slots_[static_cast<std::size_t>(i)];
            if(!s.live)continue;
            frac_[static_cast<std::size_t>(i)]=s.kill<kNever ? std::numeric_limits<float>::infinity() : (now_-s.born)/s.life;
            order_[static_cast<std::size_t>(n++)]=i;
        }
        const std::size_t take=(std::min)(static_cast<std::size_t>(kVictims),static_cast<std::size_t>(n));
        const float* f=frac_.data();
        std::partial_sort(order_.begin(),order_.begin()+static_cast<std::ptrdiff_t>(take),order_.begin()+n,
                          [f](int a,int b){return f[a]>f[b] || (f[a]==f[b] && a<b);});
        victims_.clear();victimNext_=0;
        for(std::size_t i=0;i<take;++i) {
            const int s=order_[i];
            victims_.push_back(Victim_{s,slots_[static_cast<std::size_t>(s)].serial});
        }
        victimClock_=now_;
    }

    static constexpr int kVictims=256;
    struct Victim_ { int slot;std::uint32_t serial; };
    std::vector<Slot> slots_;
    std::vector<std::uint64_t> used_;
    static constexpr int kGroup=8;    // independently expiring groups within a 64-slot occupancy word
    std::vector<float> due_;   // replacing a victim may leave an earlier bound
    std::vector<std::int32_t> pending_;
    std::vector<SpawnRecord> records_;
    std::vector<Victim_> victims_;
    std::size_t victimNext_=0;
    float victimClock_=-1.0f;
    std::vector<int> order_;
    std::vector<float> frac_;
    Desc desc_[kDescs]{};
    GpuDesc gpuDesc_[kDescs]{};
    int descCount_=0,live_=0,highWater_=0,lowWord_=0;
    unsigned descVersion_=0,replaced_=0;
    std::uint32_t serial_=0;
    float now_=0.0f;
    float wind_[3]{};
    bool cleared_=true;
};

// ---- records on their way to the GPU ----
// The records not yet applied (the game thread publishes a frame's, the render thread applies them in its next Draw
// that runs the simulation; a refused Draw leaves them here): one per slot, merged in their order (CsSpawn writes all
// of one dispatch at once, so a slot may appear once). A write replaces whatever came before for its slot; a kill on
// a pending write patches its kill; `clear` (the pool cleared) drops everything before it.
class RecordBacklog {
public:
    RecordBacklog() : at_(kGpuParticles,-1) { records_.reserve(kGpuParticles); }   // one a slot at most: no allocation after
    bool Clear() const noexcept { return clear_; }
    const std::vector<SpawnRecord>& Records() const noexcept { return records_; }
    bool Empty() const noexcept { return !clear_ && records_.empty(); }
    void Add(const SpawnRecord* r,std::size_t n,bool cleared) {
        if(cleared){Drop();clear_=true;}
        for(std::size_t i=0;i<n;++i)Put(r[i]);
    }
    // Everything of `other` after ours (its clear first); `other` left empty.
    void Take(RecordBacklog& other) {
        if(other.Empty())return;
        if(other.clear_)Drop();
        if(records_.empty()) {
            // The usual handoff after a successful draw. Keep the slot index with its records;
            // an earlier, not yet submitted clear must survive even if the new batch has none.
            records_.swap(other.records_);
            at_.swap(other.at_);
            clear_=clear_ || other.clear_;
            other.clear_=false;
            return;
        }
        Add(other.records_.data(),other.records_.size(),false);
        other.Drop();
    }
    // Applied: empty again.
    void Drop() noexcept {
        for(const SpawnRecord& r:records_)at_[r.slot]=-1;
        records_.clear();clear_=false;
    }
    void MoveOrigin(const float* off) noexcept { MoveRecords(records_,off); }

private:
    void Put(const SpawnRecord& r) {
        if(r.slot>=static_cast<std::uint32_t>(kGpuParticles))return;
        std::int32_t& at=at_[r.slot];
        if(at<0){at=static_cast<std::int32_t>(records_.size());records_.push_back(r);return;}
        SpawnRecord& was=records_[static_cast<std::size_t>(at)];
        if(r.op==kRecordKill && was.op==kRecordWrite){was.p.kill=r.p.kill;was.p.killFade=r.p.killFade;}
        else was=r;
    }
    std::vector<SpawnRecord> records_;
    std::vector<std::int32_t> at_;
    bool clear_=false;
};

// One frame's input to the GPU simulation (gpufx_compute.h ComputeSim::Simulate): gpufx.cpp publishes it from the game
// thread, the render thread hands it to its Draws (gpufx_gpu.h ViewParams::sim).
struct SimFrame {
    windflow::Environment ambient{}; // immutable global grid and per-domain aperture jets
    Advection sky{}; // absolute displacement of clouds; unmodified by an origin shift
    heatfield::Sources sources{};
    boundary::Mask walls[boundary::kViews]{};
    unsigned fields=0; // 0: source-only test field centred at eye

    float eye[3]{};
    const GpuDesc* descs=nullptr;int descCount=0;unsigned descVersion=0;
    const SpawnRecord* records=nullptr;int recordCount=0;
    bool clear=false;   // empty every slot before the records (SlotPool::Clear ran)
    const Disturber* disturbers=nullptr;int disturberCount=0;
    float now=0.0f;     // the simulation clock (SlotPool::Now)
    float wind[3]{};
    int highWater=0;    // SlotPool::HighWater
    float moved[3]{};   // every move of the local origin so far, summed: the slots follow by what is new in it
};

}  // namespace crew::gpufx
