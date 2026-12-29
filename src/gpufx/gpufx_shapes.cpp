// GPU shape effects: the game glue (gpufx_shapes.h). The set lives here under a lock; gpufx.cpp steps it on the game
// thread once a frame (TickNative, paused frames skipped: shapes freeze with the game) and publishes its primitives,
// which the render thread copies at each world view's end (gpufx.cpp WorldEnd, one Kind::shape batch).
#include "gpufx_shapes.h"
#include "../origin_shift.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <atomic>

namespace crew::gpufx::shapes {
namespace {

SRWLOCK setLock=SRWLOCK_INIT;      // the set (callers on any thread)
ShapeSet* set=nullptr;             // made on the first Spawn (the plugin image stays small: no static vectors' storage)
SRWLOCK publishLock=SRWLOCK_INIT;  // the published frame
std::vector<ShapePrim> published,staging;
std::atomic<bool> enabled{false};
SRWLOCK sootLock=SRWLOCK_INIT;
SootSeen soot;
std::atomic<bool> sootShown{true};

struct Exclusive {
    SRWLOCK* l;
    explicit Exclusive(SRWLOCK* value) noexcept : l(value) { AcquireSRWLockExclusive(l); }
    ~Exclusive() noexcept { ReleaseSRWLockExclusive(l); }
    Exclusive(const Exclusive&)=delete;
    Exclusive& operator=(const Exclusive&)=delete;
};

// The streaming world moved the local origin (`published` is built anew each step).
OriginShiftHook originShift([](const float* off) noexcept {
    Exclusive g(&setLock);
    if(set)set->MoveOrigin(off);
});

template<class D> Handle SpawnAny(const D& d) noexcept {
    if(!enabled.load(std::memory_order_relaxed))return 0;
    Exclusive g(&setLock);
    try {
        if(!set)set=new ShapeSet;
        return set->Add(d);
    } catch(...) { return 0; }
}

}  // namespace

Handle Spawn(const RuneDisc& d) noexcept { return SpawnAny(d); }
Handle Spawn(const Beam& d) noexcept { return SpawnAny(d); }
Handle Spawn(const GlowSphere& d) noexcept { return SpawnAny(d); }
Handle Spawn(const ShieldShell& d) noexcept { return SpawnAny(d); }
Handle Spawn(const DarkCore& d) noexcept { return SpawnAny(d); }
Handle Spawn(const Arc& d) noexcept { return SpawnAny(d); }
Handle Spawn(const Polyline& d) noexcept { return SpawnAny(d); }
Handle Spawn(const Ribbon& d) noexcept { return SpawnAny(d); }
Handle Spawn(const GroundCrack& d) noexcept { return SpawnAny(d); }
Handle Spawn(const Soot& d) noexcept { return SpawnAny(d); }

bool Move(Handle h,const float pos[3]) noexcept {
    Exclusive g(&setLock);
    try { return set && set->Move(h,pos); } catch(...) { return false; }
}
bool SetBeam(Handle h,const float from[3],const float to[3]) noexcept {
    Exclusive g(&setLock);
    return set && set->SetBeam(h,from,to);
}
bool SetNormal(Handle h,const float normal[3]) noexcept {
    Exclusive g(&setLock);
    return set && set->SetNormal(h,normal);
}
bool Release(Handle h) noexcept {
    Exclusive g(&setLock);
    return set && set->Release(h);
}
bool Kill(Handle h) noexcept {
    Exclusive g(&setLock);
    return set && set->Kill(h);
}

void Step(float dt) noexcept {
    try {
        staging.clear();
        {
            Exclusive g(&setLock);
            if(set){set->Step(dt);set->Build(staging);}
        }
        if(!sootShown.load(std::memory_order_relaxed))
            staging.erase(std::remove_if(staging.begin(),staging.end(),[](const ShapePrim& p) { return p.type==static_cast<std::uint32_t>(ShapeType::soot); }),staging.end());
        Exclusive g(&publishLock);
        published.swap(staging);
    } catch(...) {}
}

void SootDrawn(float ms,bool ids) noexcept {
    Exclusive g(&sootLock);
    soot.ms=(std::max)(soot.ms,ms);++soot.views;soot.blind+=ids ? 0u : 1u;
}
SootSeen TakeSoot() noexcept {
    Exclusive g(&sootLock);
    const SootSeen seen=soot;
    soot=SootSeen{};
    return seen;
}
void ShowSoot(bool on) noexcept { sootShown.store(on,std::memory_order_relaxed); }
void Take(std::vector<ShapePrim>& out) noexcept {
    AcquireSRWLockShared(&publishLock);
    try { out.assign(published.begin(),published.end()); } catch(...) { out.clear(); }
    ReleaseSRWLockShared(&publishLock);
}

void Clear() noexcept {
    ShowSoot(true);
    {
        Exclusive g(&setLock);
        if(set)set->Clear();
    }
    Exclusive g(&publishLock);
    published.clear();
}

void SetEnabled(bool on) noexcept { enabled.store(on,std::memory_order_relaxed); }

int LiveCount() noexcept {
    Exclusive g(&setLock);
    return set ? set->Count() : 0;
}

void SpawnGallery(const float at[3],const float right[3]) noexcept {
    const float up[3]{0.0f,1.0f,0.0f};
    const float flat[3]{right[0],0.0f,right[2]};
    const float x[3]{1.0f,0.0f,0.0f};
    float r[3];Normalize(flat,r,x);
    float fwd[3];Cross(r,up,fwd);   // right x up: away from a camera looking along -fwd... either way a second axis
    auto place=[&](float side,float ahead,float height,float out[3]) noexcept {
        for(int i=0;i<3;++i)out[i]=at[i]+r[i]*side+fwd[i]*ahead;
        out[1]+=height;
    };
    const Envelope forever{kForever,0.5f,0.5f};
    {
        RuneDisc d{};place(-24.0f,0.0f,0.3f,d.center);d.radius=7.0f;d.env=forever;d.seed=11u;
        Spawn(d);
        RuneDisc w{};place(-24.0f,0.0f,9.0f,w.center);w.radius=3.5f;w.normal[0]=r[0];w.normal[1]=0.0f;w.normal[2]=r[2];
        w.color[0]=1.0f;w.color[1]=0.75f;w.color[2]=0.3f;w.env=forever;w.seed=5u;w.spin=-0.8f;
        Spawn(w);
    }
    {
        Beam b{};place(-12.0f,0.0f,0.0f,b.from);place(-12.0f,0.0f,120.0f,b.to);b.radius=1.5f;b.env=forever;
        Spawn(b);
    }
    {
        GlowSphere g{};place(-4.0f,0.0f,4.0f,g.center);g.radius=3.0f;g.env=forever;
        Spawn(g);
    }
    {
        DarkCore c{};place(8.0f,0.0f,9.0f,c.center);c.radius=2.5f;c.env=forever;
        Spawn(c);
    }
    {
        Arc a{};place(20.0f,0.0f,4.0f,a.center);a.normal[0]=fwd[0];a.normal[1]=fwd[1];a.normal[2]=fwd[2];
        std::memcpy(a.startDir,r,sizeof(a.startDir));a.radius=3.5f;a.start=-0.4f;a.sweep=2.6f;a.env=forever;
        Spawn(a);
    }
    {
        Polyline p{};
        for(int i=0;i<7;++i) {
            float q[3];place(26.0f+static_cast<float>(i),0.0f,1.0f+static_cast<float>(i)*1.2f+(i%2 ? 0.8f : -0.8f),q);
            p.points.insert(p.points.end(),q,q+3);
        }
        p.env=forever;
        Spawn(p);
    }
    {
        GroundCrack k{};place(36.0f,0.0f,0.0f,k.center);k.env=forever;k.seed=3u;
        Spawn(k);
    }
}

}  // namespace crew::gpufx::shapes
