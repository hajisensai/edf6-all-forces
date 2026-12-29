// Offline check of the GPU particle simulation's pure half: the game thread's slots (src/gpufx/gpufx_gpusim.h
// SlotPool) against gpufx_sim.h Pool (the same layers make the same smoke: the CPU reference of the compute shader
// moves them exactly as the pool did), the slots' bookkeeping (lowest free slot, kills, records, clear), the fill
// budget's histogram cap against ThinToBudget's, the depth sort key, and the moving-air kernels (gpufx_disturb.h): a
// soldier leaves a smoke bank as it was, a tank pushes it aside, a jet tears a channel through it, a blast clears a
// ball, a rotor blows the ground dust outwards, a fast wing's vortices push down between its tips.
#include "gpufx/gpufx_air.h"
#include "gpufx/gpufx_disturb.h"
#include "gpufx/gpufx_gpusim.h"
#include "gpufx/gpufx_layers.h"
#include "gpufx/gpufx_sim.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <memory>
#include <vector>

using namespace crew::gpufx;

static int failures=0;
#define CHECK(c) do { if(!(c)) { std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)

namespace {

constexpr float kDt=1.0f/64.0f;   // exact in binary: the pool's summed ages and the slots' clock agree to the bit

// The slots' GPU side on the CPU: the records applied, every live slot stepped and built (CsSpawn, CsSimulate, CsCull).
struct RefGpu {
    std::vector<GpuParticle> slots=std::vector<GpuParticle>(static_cast<std::size_t>(kGpuParticles),EmptyParticle());
    std::vector<SpawnRecord> records;
    float simulated=0.0f;
    template<class S> void Upload(S& pool) {
        records.clear();
        bool cleared=false;
        pool.TakeRecords(records,cleared);
        if(cleared)for(auto& p:slots)p=EmptyParticle();
        ApplyRecords(slots,records.data(),records.size());
    }
    template<class S> void Simulate(const S& pool,const Disturber* d,int n) {
        const float now=pool.Now();
        for(int i=0;i<pool.HighWater();++i) {
            GpuParticle& p=slots[static_cast<std::size_t>(i)];
            if(p.desc==kNoDesc)continue;
            StepParticle(p,pool.GpuDescs()[p.desc],pool.Wind(),d,n,simulated,now);
        }
        simulated=now;
    }
    template<class S> std::map<std::uint32_t,Instance> Build(const S& pool) const {
        std::map<std::uint32_t,Instance> out;
        for(int i=0;i<pool.HighWater();++i) {
            const GpuParticle& p=slots[static_cast<std::size_t>(i)];
            Instance o{};
            if(p.desc!=kNoDesc && BuildInstance(p,pool.GpuDescs()[p.desc],pool.Now(),kFlipFrames,o))out[p.serial]=o;
        }
        return out;
    }
};

bool Close(float a,float b,float rel=2e-4f) { return std::fabs(a-b)<=rel*(1.0f+std::fabs(a)+std::fabs(b)); }

// The layers through both: blasts, shots, collapses for 6 s with the pool overflowing (replacement) part of the time.
void PoolParity() {
    constexpr int kCap=2048;
    auto pool=std::make_unique<Pool<kCap>>();
    auto slots=std::make_unique<SlotPool<kCap>>();
    auto gpu=std::make_unique<RefGpu>();
    const LayerDescs la=RegisterLayers(*pool),lb=RegisterLayers(*slots);
    CHECK(la.Ready() && lb.Ready());
    pool->SetWind(1.5f,0.0f,0.5f);slots->SetWind(1.5f,0.0f,0.5f);
    Rng ra{0x1234u},rb{0x1234u};
    int compared=0,frames=0;
    bool overflowed=false;
    for(int f=0;f<384;++f) {
        BlastEvent e{};e.pos[0]=static_cast<float>(f%7)*9.0f;e.pos[1]=0.0f;e.pos[2]=static_cast<float>(f%5)*-6.0f;
        e.radius=f%3==0 ? 18.0f : 6.0f;
        ShotEvent s{};s.pos[0]=-20.0f;s.pos[1]=2.0f;s.pos[2]=static_cast<float>(f%11);s.dir[0]=1.0f;s.blast=4.0f;s.vehicle=true;
        const bool blast=f<200 ? f%2==0 : f%9==0;
        if(blast){SpawnBlast(*pool,la,ra,e,1.0f);SpawnBlast(*slots,lb,rb,e,1.0f);}
        if(f%3==1){SpawnShot(*pool,la,ra,s,1.0f);SpawnShot(*slots,lb,rb,s,1.0f);}
        CHECK(pool->Live()==slots->Live());
        overflowed=overflowed || pool->Dropped()>0;
        pool->Step(kDt);
        gpu->Upload(*slots);
        slots->Advance(kDt);
        gpu->Simulate(*slots,nullptr,0);
        if(f%16!=15)continue;
        ++frames;
        std::vector<Instance> built(static_cast<std::size_t>(kCap));
        std::vector<std::uint32_t> ids(static_cast<std::size_t>(kCap));
        const int n=pool->Build(built.data(),kCap,kFlipFrames,ids.data());
        const auto ref=gpu->Build(*slots);
        CHECK(static_cast<int>(ref.size())==n);
        CHECK(n==slots->Live());
        for(int i=0;i<n;++i) {
            const auto it=ref.find(ids[static_cast<std::size_t>(i)]);
            if(it==ref.end()){CHECK(!"a pool particle missing from the slots");continue;}
            const Instance& a=built[static_cast<std::size_t>(i)];const Instance& b=it->second;
            bool same=Close(a.size,b.size) && Close(a.color[3],b.color[3]) && Close(a.rot,b.rot,1e-3f) && Close(a.frame,b.frame,1e-3f);
            for(int k=0;k<3;++k)same=same && Close(a.pos[k],b.pos[k],1e-3f) && Close(a.color[k],b.color[k]);
            if(!same && failures<8)std::printf("  serial %u: pool pos %.4f %.4f %.4f size %.4f a %.4f, slots %.4f %.4f %.4f size %.4f a %.4f\n",
                ids[static_cast<std::size_t>(i)],a.pos[0],a.pos[1],a.pos[2],a.size,a.color[3],b.pos[0],b.pos[1],b.pos[2],b.size,b.color[3]);
            CHECK(same);
            ++compared;
        }
    }
    CHECK(overflowed);   // the replacement compared too
    CHECK(pool->Dropped()==slots->Dropped());
    CHECK(compared>5000 && frames==24);
    std::printf("  parity: %d particles over %d frames compared, %u replaced\n",compared,frames,slots->Dropped());
}

// Check the grouped expiry bounds against the original exact per-slot comparison, including
// staggered deaths, kills in an already published slot, full-pool replacement and a jumped clock.
void GroupExpiry() {
    constexpr int n=256;
    SlotPool<n> pool;
    Desc d{};d.lifeMin=0.05f;d.lifeMax=1.25f;
    const int key=pool.Register(d);
    Rng rng{123u};
    const float origin[3]{};
    std::vector<SpawnRecord> records;
    records.reserve(n);
    GpuParticle ref[n]{};
    for(int frame=0;frame<1200;++frame) {
        if(frame%391==0)pool.Clear();
        const int additions=frame%101==0 ? n+7 : frame%11;
        for(int j=0;j<additions;++j) {
            int freeSlot=0;
            while(freeSlot<n && pool.SerialAt(freeSlot))++freeSlot;
            const int slot=pool.Spawn(key,origin,origin,rng);
            CHECK(slot>=0 && (freeSlot==n || slot==freeSlot));
        }
        for(int k=0;k<4;++k) {
            const int slot=(frame*29+k*61)%n;
            if(const auto serial=pool.SerialAt(slot))CHECK(pool.Kill(slot,serial,0.01f*(frame%9)));
        }
        records.clear();
        bool clear=false;
        pool.TakeRecords(records,clear);
        if(clear)for(auto& p:ref)p=GpuParticle{};
        for(const auto& record:records) {
            if(record.op==kRecordWrite)ref[record.slot]=record.p;
            else ref[record.slot].kill=record.p.kill;
        }
        pool.Advance(frame%239==0 ? 50000.0f : frame%2 ? 1.0f/60 : 0.007f);
        int high=0,live=0;
        for(int i=0;i<n;++i) {
            auto& p=ref[i];
            if(pool.Now()-p.born>=p.life || pool.Now()>=p.kill)p.serial=0;
            CHECK(pool.SerialAt(i)==p.serial);
            if(p.serial){++live;high=i+1;}
        }
        CHECK(pool.Live()==live && pool.HighWater()==high);
    }
}

void BacklogHandoff() {
    RecordBacklog game,draw;
    SpawnRecord write{};
    write.slot=12;write.op=kRecordWrite;write.p.serial=91;write.p.kill=kNever;
    SpawnRecord kill=write;kill.op=kRecordKill;kill.p.kill=7.0f;kill.p.killFade=0.3f;
    draw.Add(nullptr,0,true);
    game.Add(&write,1,false);
    const auto* batch=game.Records().data();
    draw.Take(game);
    CHECK(game.Empty() && draw.Clear() && draw.Records().data()==batch && draw.Records().size()==1);
    game.Add(&kill,1,false);   // refused draw: the following kill patches the pending write
    draw.Take(game);
    CHECK(game.Empty() && draw.Clear() && draw.Records().size()==1 && draw.Records()[0].op==kRecordWrite);
    CHECK(draw.Records()[0].p.kill==7.0f && draw.Records()[0].p.killFade==0.3f);
    write.slot=19;
    game.Add(&write,1,true);   // a mission reset supersedes the rejected draw
    draw.Take(game);
    CHECK(game.Empty() && draw.Clear() && draw.Records().size()==1 && draw.Records()[0].slot==19);
    draw.Drop();
    game.Add(&kill,1,false);
    draw.Take(game);
    CHECK(game.Empty() && !draw.Clear() && draw.Records().size()==1 && draw.Records()[0].op==kRecordKill);
}

void SlotBookkeeping() {
    auto slots=std::make_unique<SlotPool<256>>();
    Desc d{};d.lifeMin=d.lifeMax=1.0f;
    const int k=slots->Register(d);
    Desc longer=d;longer.lifeMin=longer.lifeMax=10.0f;
    const int lk=slots->Register(longer);
    Rng rng{7u};
    const float at[3]{},still[3]{};
    std::vector<SpawnRecord> rec;bool cleared=false;
    slots->TakeRecords(rec,cleared);
    CHECK(cleared && rec.empty());   // a new pool: the GPU empties its slots first
    for(int i=0;i<10;++i)CHECK(slots->Spawn(i<5 ? k : lk,at,still,rng)==i);
    CHECK(slots->HighWater()==10 && slots->Live()==10);
    // A spawn and its kill in one frame: one record, the kill in it.
    const int s10=slots->Spawn(lk,at,still,rng);
    CHECK(slots->Kill(s10,slots->SerialAt(s10),0.5f));
    rec.clear();slots->TakeRecords(rec,cleared);
    CHECK(!cleared && rec.size()==11);
    CHECK(rec.back().op==kRecordWrite && rec.back().p.kill==0.5f && rec.back().p.killFade==0.5f);
    // A kill of an older one: a patch record; a wrong serial: refused.
    CHECK(slots->Kill(6,slots->SerialAt(6),2.0f));
    CHECK(!slots->Kill(7,slots->SerialAt(7)+1u,2.0f));
    rec.clear();slots->TakeRecords(rec,cleared);
    CHECK(rec.size()==1 && rec[0].op==kRecordKill && rec[0].slot==6u && rec[0].p.kill==2.0f);
    // The short ones die at 1 s, the killed ones at their kill: the lowest free slot is taken again.
    for(int i=0;i<64;++i)slots->Advance(kDt);   // 1.0 s
    CHECK(slots->Live()==5);   // 0..4 died at 1 s, 10 (killed) at 0.5 s; 5..9 live (6 until its kill at 2 s)
    CHECK(slots->HighWater()==10);
    CHECK(slots->Spawn(k,at,still,rng)==0);
    for(int i=0;i<64;++i)slots->Advance(kDt);   // 2.0 s
    CHECK(slots->Live()==4 && slots->SerialAt(6)==0u);
    slots->Clear();
    CHECK(slots->Live()==0 && slots->HighWater()==0 && slots->Now()==0.0f);
    rec.clear();slots->TakeRecords(rec,cleared);
    CHECK(cleared && rec.empty());
    // A kill fades the instance out up to its end.
    GpuParticle p=EmptyParticle();
    p.desc=0;p.born=0.0f;p.life=10.0f;p.size0=1.0f;p.kill=5.0f;p.killFade=2.0f;
    const GpuDesc g=PackDesc(Desc{});
    Instance o{};
    CHECK(BuildInstance(p,g,3.0f,1,o) && std::fabs(o.color[3]-1.0f)<1e-6f);
    CHECK(BuildInstance(p,g,4.0f,1,o) && std::fabs(o.color[3]-0.5f)<1e-6f);
    CHECK(!BuildInstance(p,g,5.0f,1,o));
}

void FillCap() {
    Rng rng{99u};
    std::vector<float> covers;
    std::uint32_t counts[kCoverBuckets]{};
    for(int i=0;i<20000;++i) {
        const float c=i<300 ? rng.Range(0.3f,1.0f) : std::pow(10.0f,rng.Range(-7.0f,-1.0f));
        covers.push_back(c);
        ++counts[CoverBucket(c)];
    }
    float total=0.0f;for(float c:covers)total+=c;
    for(float budget:{5.0f,20.0f,60.0f}) {
        const float cap=CapFromHistogram(counts,budget);
        CHECK(std::isfinite(cap));
        float kept=0.0f;for(float c:covers)kept+=(std::min)(c,cap);
        CHECK(kept>budget*0.8f && kept<budget*1.25f);
    }
    CHECK(!std::isfinite(CapFromHistogram(counts,total*1.01f)));
    CHECK(CoverBucket(0.0f)<0 && CoverBucket(1.0f)==kCoverBuckets-1 && CoverBucket(1e-30f)==0);
    // Farther sorts first; any visible key below the hidden one.
    CHECK(DepthKey(100.0f)<DepthKey(10.0f) && DepthKey(10.0f)<DepthKey(0.5f) && DepthKey(0.5f)<DepthKey(-2.0f));
    CHECK(DepthKey(-1e30f)<kHiddenKey && DepthKey(0.0f)<kHiddenKey);
}

// ---- the moving air ----
Desc SmokeDesc() {
    Desc d{};d.lifeMin=d.lifeMax=1000.0f;d.sizeMin=d.sizeMax=3.0f;d.drag=0.6f;d.buoyancy=0.0f;d.windFollow=0.0f;d.spin=0.0f;
    return d;
}
struct Puff {
    GpuParticle p;
    explicit Puff(float x,float y,float z,float born=-10.0f) : p(EmptyParticle()) {
        p.pos[0]=p.home[0]=x;p.pos[1]=p.home[1]=y;p.pos[2]=p.home[2]=z;p.born=born;p.life=1000.0f;p.size0=3.0f;p.desc=0;
    }
    float Moved() const { const float x=p.pos[0]-p.home[0],y=p.pos[1]-p.home[1],z=p.pos[2]-p.home[2];return std::sqrt(x*x+y*y+z*z); }
    float Density() const { return 1.0f/((1.0f+p.stir)*(1.0f+p.stir)); }
};
// `make(t)` the disturbers at clock t, stepped from 0 to `seconds`.
template<class Make> void Run(std::vector<Puff>& puffs,const GpuDesc& g,float seconds,Make make) {
    const float wind[3]{};
    std::vector<Disturber> ds;
    for(float t=0.0f;t<seconds;t+=kDt) {
        ds.clear();make(t+kDt,ds);
        for(Puff& q:puffs)StepParticle(q.p,g,wind,ds.data(),static_cast<int>(ds.size()),t,t+kDt);
    }
}

void Soldier() {
    const GpuDesc g=PackDesc(SmokeDesc());
    std::vector<Puff> puffs{Puff(0.0f,1.0f,0.0f),Puff(0.0f,1.0f,1.6f)};
    Run(puffs,g,4.0f,[](float t,std::vector<Disturber>& ds) {
        const float x=-10.0f+5.0f*t;   // running at 5 m/s, 1.5 m from the first puff's centre
        const float a[3]{x,0.2f,1.5f},b[3]{x,1.6f,1.5f},v[3]{5.0f,0.0f,0.0f};
        ds.push_back(MakeCapsule(a,b,0.4f,v));
    });
    for(const Puff& q:puffs){CHECK(q.Moved()<0.3f);CHECK(q.p.stir<0.05f);}
    std::printf("  soldier: moved %.3f %.3f m, stir %.4f %.4f\n",puffs[0].Moved(),puffs[1].Moved(),puffs[0].p.stir,puffs[1].p.stir);
}

void Tank() {
    const GpuDesc g=PackDesc(SmokeDesc());
    std::vector<Puff> puffs{Puff(0.0f,1.5f,0.0f),Puff(0.0f,1.5f,60.0f)};
    Run(puffs,g,4.0f,[](float t,std::vector<Disturber>& ds) {
        const float x=-20.0f+10.0f*t;   // 10 m/s, its side 3.5 m from the puff
        const float a[3]{x-3.0f,1.5f,4.5f},b[3]{x+3.0f,1.5f,4.5f},v[3]{10.0f,0.0f,0.0f};
        ds.push_back(MakeCapsule(a,b,2.0f,v));
    });
    CHECK(puffs[0].Moved()>1.0f);
    CHECK(puffs[0].p.pos[2]<-0.5f);   // pushed away from the hull
    CHECK(puffs[0].p.stir<1.5f);      // pushed aside, not dissolved
    CHECK(puffs[1].Moved()<1e-3f);
    std::printf("  tank: moved %.2f m (z %.2f), stir %.3f\n",puffs[0].Moved(),puffs[0].p.pos[2],puffs[0].p.stir);
}

void Jet() {
    const GpuDesc g=PackDesc(SmokeDesc());
    std::vector<Puff> puffs;
    for(int i=-5;i<=5;++i)puffs.emplace_back(static_cast<float>(i)*10.0f,0.0f,0.0f);
    for(int i=-5;i<=5;++i)puffs.emplace_back(static_cast<float>(i)*10.0f,0.0f,45.0f);
    Run(puffs,g,2.0f,[](float t,std::vector<Disturber>& ds) {
        const float x=-150.0f+150.0f*t;
        const float v[3]{150.0f,0.0f,0.0f};
        const float n[3]{x+8.0f,0.0f,0.0f},tail[3]{x-8.0f,0.0f,0.0f};
        ds.push_back(MakeCapsule(n,tail,1.5f,v));
        const float l[3]{x,0.0f,-6.0f},r[3]{x,0.0f,6.0f};
        ds.push_back(MakeCapsule(l,r,0.6f,v));
    });
    float worst=0.0f;
    for(int i=0;i<11;++i) {
        const Puff& q=puffs[static_cast<std::size_t>(i)];
        const bool gone=q.Density()<0.15f || q.Moved()>3.0f;
        CHECK(gone);
        worst=(std::max)(worst,q.Density());
    }
    for(int i=11;i<22;++i){CHECK(puffs[static_cast<std::size_t>(i)].Moved()<0.1f);CHECK(puffs[static_cast<std::size_t>(i)].p.stir<0.01f);}
    std::printf("  jet: the path's puffs at most %.3f of their density; 45 m off moved %.4f m\n",worst,puffs[11].Moved());
}

void BlastBall() {
    const GpuDesc g=PackDesc(SmokeDesc());
    std::vector<Puff> puffs{Puff(3.0f,0.0f,0.0f),Puff(0.0f,8.0f,0.0f),Puff(0.0f,0.0f,-14.0f),Puff(60.0f,0.0f,0.0f),
                            Puff(8.0f,0.0f,0.0f,1.5f)};   // the last one born after the blast: its own smoke
    const float at[3]{};
    const Disturber blast=MakeBlast(at,20.0f,1.0f);
    Run(puffs,g,2.5f,[&](float t,std::vector<Disturber>& ds){ if(t>=1.0f && t<=1.0f+blast.param)ds.push_back(blast); });
    for(int i=0;i<3;++i) {
        const Puff& q=puffs[static_cast<std::size_t>(i)];
        const float r=std::sqrt(q.p.pos[0]*q.p.pos[0]+q.p.pos[1]*q.p.pos[1]+q.p.pos[2]*q.p.pos[2]);
        CHECK(q.Density()<0.15f || r>20.0f);
        std::printf("  blast: puff %d at %.1f m, density %.3f\n",i,r,q.Density());
    }
    CHECK(puffs[3].Moved()<1e-3f && puffs[3].p.stir==0.0f);
    CHECK(puffs[4].Moved()<1e-3f && puffs[4].p.stir==0.0f);
}

void RotorWash() {
    const GpuDesc g=PackDesc(SmokeDesc());
    std::vector<Puff> puffs{Puff(12.0f,1.0f,0.0f),Puff(60.0f,1.0f,0.0f),Puff(0.0f,40.0f,0.0f)};
    const float hub[3]{0.0f,15.0f,0.0f},down[3]{0.0f,-1.0f,0.0f},still[3]{};
    const Disturber rotor=MakeRotor(hub,down,7.0f,14.0f,15.0f,still);
    Run(puffs,g,2.0f,[&](float,std::vector<Disturber>& ds){ ds.push_back(rotor); });
    CHECK(puffs[0].p.pos[0]>14.0f);   // blown outwards along the ground
    CHECK(puffs[1].Moved()<1e-3f);
    CHECK(puffs[2].Moved()<1e-3f);    // above the rotor: nothing (no inflow modelled)
    std::printf("  rotor: the ground puff 12 m out moved to %.2f m\n",puffs[0].p.pos[0]);
}

void WingVortices() {
    const float a[3]{0.0f,0.0f,-6.0f},b[3]{0.0f,0.0f,6.0f},v[3]{150.0f,0.0f,0.0f};
    const Disturber wing=MakeCapsule(a,b,0.6f,v);
    using namespace disturb;
    const F3 inboard=Induced(&wing,1,F3{-30.0f,0.0f,0.0f},3.0f,-1.0f,0.0f);
    const F3 outboard=Induced(&wing,1,F3{-30.0f,0.0f,9.0f},3.0f,-1.0f,0.0f);
    const F3 outboardA=Induced(&wing,1,F3{-30.0f,0.0f,-9.0f},3.0f,-1.0f,0.0f);
    CHECK(inboard.y<-1.0f);
    CHECK(outboard.y>0.5f && outboardA.y>0.5f);
    // A slow wing (or a fuselage along its flight): no vortices.
    const float slow[3]{20.0f,0.0f,0.0f};
    const Disturber w2=MakeCapsule(a,b,0.6f,slow);
    CHECK(std::fabs(Induced(&w2,1,F3{-30.0f,0.0f,0.0f},3.0f,-1.0f,0.0f).y)<0.05f);
    // The bound holds what the kernel reaches: the bow, the flanks and the wake.
    const float n[3]{8.0f,0.0f,0.0f},t[3]{-8.0f,0.0f,0.0f};
    const Disturber body=MakeCapsule(n,t,1.5f,v);
    for(const F3 p:{F3{8.0f+5.0f*1.5f,0.0f,0.0f},F3{0.0f,6.0f*1.5f,0.0f},F3{-8.0f-25.0f*1.5f,0.0f,0.0f}}) {
        const F3 c=p-Make(body.center);
        CHECK(Dot(c,c)<=body.reach*body.reach);
    }
    std::printf("  wing: behind the middle %.2f m/s up, outboard %.2f / %.2f\n",inboard.y,outboard.y,outboardA.y);
}

// A source not finite (a body's matrix or velocity read as NaN): refused where it is made, and a raw one that reached
// the kernel anyway (a bound or a field NaN / infinite) moves no particle to NaN; a NaN puff covers nothing.
void NanAir() {
    const float nan=std::numeric_limits<float>::quiet_NaN(),inf=std::numeric_limits<float>::infinity();
    const float a[3]{0.0f,1.0f,0.0f},b[3]{0.0f,2.5f,0.0f},v[3]{12.0f,0.0f,0.0f},down[3]{0.0f,-1.0f,0.0f};
    const float badA[3]{nan,1.0f,0.0f},badV[3]{inf,0.0f,0.0f},badDown[3]{0.0f,nan,0.0f};
    CHECK(Usable(MakeCapsule(a,b,0.4f,v)) && Usable(MakeBlast(a,10.0f,0.0f)) && Usable(MakeRotor(a,down,7.0f,10.0f,20.0f,v)));
    CHECK(!Usable(MakeCapsule(badA,b,0.4f,v)) && !Usable(MakeCapsule(a,b,nan,v)) && !Usable(MakeCapsule(a,b,0.4f,badV)));
    CHECK(!Usable(MakeBlast(badA,10.0f,0.0f)) && !Usable(MakeBlast(a,inf,0.0f)) && !Usable(MakeRotor(a,badDown,7.0f,10.0f,20.0f,v)));
    const Disturber refused=MakeCapsule(badA,b,0.4f,v);
    CHECK(DisturberFinite(refused) && refused.reach==0.0f);
    // A body: a NaN wing axis drops the wing (the fuselage stays); a NaN up drops a soldier.
    Disturber out[air::kMostPerBody];
    air::BodyPose jet;jet.body=air::Body::jet;jet.vel[0]=200.0f;jet.right[0]=nan;
    CHECK(air::ShapeOf(jet,out)==1 && Usable(out[0]) && out[0].radius==1.2f);
    air::BodyPose man;man.up[1]=nan;
    CHECK(air::ShapeOf(man,out)==0);
    // Raw sources past the gatherers: a NaN centre, a NaN reach, a NaN end inside a finite bound, an infinite blast.
    Disturber raw[6]{MakeCapsule(a,b,2.0f,v),MakeCapsule(a,b,2.0f,v),MakeCapsule(a,b,2.0f,v),MakeBlast(a,10.0f,0.0f),
                     MakeCapsule(a,b,2.0f,v),MakeCapsule(a,b,2.0f,v)};
    raw[0].center[0]=nan;raw[1].reach=nan;raw[2].a[1]=nan;raw[3].strength=inf;raw[4].vel[0]=nan;raw[5].vel[0]=inf;
    using namespace disturb;
    for(int i=0;i<6;++i) {
        const F3 u=Induced(raw+i,1,F3{1.0f,1.5f,0.5f},3.0f,-1.0f,0.1f);
        CHECK(std::isfinite(u.x) && std::isfinite(u.y) && std::isfinite(u.z));
    }
    Desc dd=SmokeDesc();dd.stir=1.0f;
    const GpuDesc g=PackDesc(dd);
    std::vector<Puff> puffs{Puff(1.0f,1.5f,0.5f),Puff(3.0f,1.0f,-1.0f),Puff(-2.0f,2.0f,0.0f)};
    const float wind[3]{};
    for(float t=0.0f;t<0.5f;t+=kDt)for(Puff& q:puffs)StepParticle(q.p,g,wind,raw,6,t,t+kDt);
    for(const Puff& q:puffs)
        for(int k=0;k<3;++k)CHECK(std::isfinite(q.p.pos[k]) && std::isfinite(q.p.vel[k]) && std::isfinite(q.p.stir));
    // A NaN puff covers nothing (NaN would end as min(1, NaN) = 1: a whole screen of the fill budget).
    float view[16]{},proj[16]{};
    view[0]=view[5]=view[10]=view[15]=1.0f;proj[0]=proj[5]=1.0f;proj[11]=-1.0f;
    Instance in{};in.pos[0]=nan;in.pos[2]=-10.0f;in.size=2.0f;
    CHECK(Coverage(in,view,proj,true)==0.0f);
    in.pos[0]=0.0f;in.size=inf;
    CHECK(Coverage(in,view,proj,true)==0.0f);
    in.size=2.0f;
    CHECK(Coverage(in,view,proj,true)>0.0f);
}

}  // namespace

int main() {
    PoolParity();SlotBookkeeping();GroupExpiry();BacklogHandoff();FillCap();Soldier();Tank();Jet();BlastBall();RotorWash();WingVortices();NanAir();
    if(failures){std::printf("gpufx_gpusim: %d failure(s)\n",failures);return 1;}
    std::printf("gpufx_gpusim: ok\n");
    return 0;
}
