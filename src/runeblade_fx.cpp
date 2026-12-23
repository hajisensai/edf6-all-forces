// The Rune Blade's effects at run time (runeblade_fx.h; their looks runeblade_fx_logic.h). Each picture is a gpufx shape
// (gpufx/gpufx_shapes.h, stepped and drawn by gpufx.cpp); this file only spawns them and moves the ones that follow
// something. Every shape has a finite life (a follower whose Tick stops still ends), so none outlives its moment by more
// than its own envelope.
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "runeblade_fx.h"
#include "runeblade_fx_logic.h"
#include "runeblade.h"
#include "edf_layout.h"
#include "memory.h"
#include "objref.h"
#include "plugin_log.h"
#include "scene.h"
#include "origin_shift.h"
#include <cmath>
#include <vector>

namespace crew::runeblade::fx {
namespace {
// The soldier's smoothed look (runeblade_melee.cpp kLook) and velocity.
constexpr std::size_t kLook=0x1240,kVel=0x6B0;
constexpr int kDashFrames=kLanceFrames+4;
constexpr int kFallMost=kSmashMost+30;

enum class Kind : std::uint8_t { charge,meteor,dash,stance,mark,firefly };
struct Follower {
    Kind kind=Kind::charge;
    WeakRef obj{};                // what it follows (none: a firefly)
    sh::Handle h[3]{};
    int left=0;                   // frames to its end
    int level=0;                  // charge: the level its rings turn at
    V3 offset{};                  // mark: the aim point above the object's origin
    V3 at{},dir{};                // firefly: where it is, its step a frame
};
std::vector<Follower> live;
// The room's origin moved: the positions kept here over a frame move with it.
OriginShiftHook originShift([](const float* off) noexcept {
    for(Follower& f:live)if(f.kind==Kind::firefly)f.at=Add(f.at,{off[0],off[1],off[2]});
});
ULONGLONG lastFrame=0;
bool spawnFailedLogged=false,installed=false;

template<class D> sh::Handle Spawn(const D& d) noexcept {
    const sh::Handle h=sh::Spawn(d);
    if(!h && !spawnFailedLogged){spawnFailedLogged=true;Log("RUNEBLADE effects: gpufx refused a shape (GpuFx off?): the Rune Blade's effects are not drawn");}
    return h;
}
void ReleaseAll(Follower& f) noexcept { for(sh::Handle& h:f.h)if(h){sh::Release(h);h=0;} }

V3 PosOf(const void* o) noexcept {
    const float* p=reinterpret_cast<const float*>(static_cast<const unsigned char*>(o)+kPosition);
    return {p[0],p[1],p[2]};
}
V3 LookOf(const void* o) noexcept {
    const auto* s=static_cast<const unsigned char*>(o);
    const float pitch=At<float>(s,kLook),yaw=At<float>(s,kLook+4);
    return std::isfinite(pitch) && std::isfinite(yaw) ? LookDir(pitch,yaw) : V3{0.0f,0.0f,1.0f};
}
bool Present(const WeakRef& r) noexcept { return r && objref::Exists(r); }
Follower* Find(Kind k,const void* o) noexcept {
    for(Follower& f:live)if(f.kind==k && f.obj.Is(o))return &f;
    return nullptr;
}
void End(Kind k,const void* o) noexcept {
    if(Follower* f=Find(k,o)){ReleaseAll(*f);f->left=0;}
}
void SpawnRings(Follower& f,const void* o) noexcept {
    const V3 look=LookOf(o),tip=SpearTip(PosOf(o),look);
    for(int i=0;i<3;++i){if(f.h[i])sh::Kill(f.h[i]);f.h[i]=Spawn(ChargeRing(tip,look,i,f.level));}
}

void Move(sh::Handle h,V3 p) noexcept { if(h){const float a[3]={p.x,p.y,p.z};sh::Move(h,a);} }

void StepFollower(Follower& f) noexcept {
    if(f.kind==Kind::firefly) {
        f.at=Add(f.at,f.dir);Move(f.h[0],f.at);
        if(--f.left<=0){for(int i=0;i<kFireflyDots;++i)Spawn(FireflyDot(f.at,i));ReleaseAll(f);}
        return;
    }
    if(!Present(f.obj)){ReleaseAll(f);f.left=0;return;}
    const void* o=f.obj.ObjPtr();
    const V3 pos=PosOf(o);
    switch(f.kind) {
    case Kind::charge: {
        const V3 look=LookOf(o),tip=SpearTip(pos,look);
        for(int i=0;i<3;++i)Move(f.h[i],Add(tip,Mul(look,0.35f*static_cast<float>(i))));
        break;
    }
    case Kind::meteor: Move(f.h[0],Add(pos,{0.0f,1.0f,0.0f}));Move(f.h[1],Add(pos,{0.0f,1.0f,0.0f}));break;
    case Kind::dash: Move(f.h[0],Add(pos,{0.0f,1.1f,0.0f}));break;
    case Kind::stance: Move(f.h[0],Add(pos,{0.0f,0.1f,0.0f}));break;
    case Kind::mark: Move(f.h[0],Add(pos,f.offset));break;
    default: break;
    }
    if(--f.left<=0)ReleaseAll(f);
}

void StepCue(void* soldier,Cue cue,bool) noexcept {
    if(!soldier || cue==Cue::none)return;
    __try {
        const auto* s=static_cast<const unsigned char*>(soldier);
        const float* v=reinterpret_cast<const float*>(s+kVel);
        V3 facing{v[0],0.0f,v[2]};
        if(!(Len(facing)>1.0f)){const V3 l=LookOf(soldier);facing={l.x,0.0f,l.z};}
        Spawn(StepRune(cue,PosOf(soldier),facing));
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
}  // namespace

void Install() noexcept {
    if(installed)return;
    installed=true;
    SetStepCueSink(&StepCue);
    Log("RUNEBLADE effects in: rune steps, hits, M1-M5, R1, R2 (gpufx shapes)");
}

void Tick() noexcept {
    const ULONGLONG now=GameFrame();
    if(now==lastFrame)return;
    lastFrame=now;
    __try {
        for(Follower& f:live)if(f.left>0)StepFollower(f);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    std::size_t n=0;
    for(std::size_t i=0;i<live.size();++i)if(live[i].left>0){if(n!=i)live[n]=std::move(live[i]);++n;}
    live.resize(n);
}

void Reset() noexcept {
    for(Follower& f:live)ReleaseAll(f);
    live.clear();
}

void OnStrike(const Strike& s,const void* owner,float yaw) noexcept {
    switch(s.effect) {
    case Effect::trail: Spawn(TrailArc(s,yaw));break;
    case Effect::thrust:
        if(owner) {
            End(Kind::charge,owner);
            Follower f;f.kind=Kind::dash;f.obj=ObjRef::Of(owner);f.left=kDashFrames;
            f.h[0]=Spawn(DashRibbon());Move(f.h[0],Add(PosOf(owner),{0.0f,1.1f,0.0f}));
            live.push_back(std::move(f));
        }
        break;
    case Effect::smash:
        if(owner)End(Kind::meteor,owner);
        Spawn(SmashRune(s.from,s.radius));Spawn(SmashCrack(s.from,s.radius));
        break;
    case Effect::iaido: if(owner)End(Kind::stance,owner);break;
    default: break;
    }
}

void OnHit(const Hit& h) noexcept {
    if(HitRuneRadius(h)>0.0f)Spawn(HitRune(h));
    if(h.effect!=Effect::smash && h.effect!=Effect::iaido)Spawn(HitGlow(h));
}

void Slash(const void*,int stage,V3 pos,float yaw) noexcept { if(stage>=1 && stage<=kComboStages)Spawn(SlashArc(pos,yaw,stage)); }

void Charge(const void* owner,int level) noexcept {
    if(!owner)return;
    Follower* f=Find(Kind::charge,owner);
    if(level<=0){if(f){ReleaseAll(*f);f->left=0;}return;}
    if(!f) {
        Follower n;n.kind=Kind::charge;n.obj=ObjRef::Of(owner);
        live.push_back(std::move(n));
        f=&live.back();
    }
    f->left=kLanceFull+120;   // a level is told again at each change; the end at the release (the dash) or 0
    if(f->level!=level){f->level=level;SpawnRings(*f,owner);}
}

void Fall(const void* owner,bool on) noexcept {
    if(!owner)return;
    if(!on){End(Kind::meteor,owner);return;}
    if(Find(Kind::meteor,owner))return;
    Follower f;f.kind=Kind::meteor;f.obj=ObjRef::Of(owner);f.left=kFallMost;
    const V3 at=Add(PosOf(owner),{0.0f,1.0f,0.0f});
    f.h[0]=Spawn(MeteorCore(at));f.h[1]=Spawn(MeteorTrail());Move(f.h[1],at);
    live.push_back(std::move(f));
}

void Stance(const void* owner,bool on) noexcept {
    if(!owner)return;
    if(!on){End(Kind::stance,owner);return;}
    if(Find(Kind::stance,owner))return;
    Follower f;f.kind=Kind::stance;f.obj=ObjRef::Of(owner);f.left=60*60;
    f.h[0]=Spawn(StanceDial(PosOf(owner)));
    live.push_back(std::move(f));
}

void Cleave(V3 eye,V3 look,float yaw,const Strike& cut) noexcept {
    Spawn(CleaveLine(cut.from,cut.dir,cut.length));
    Spawn(CleaveView(eye,look,yaw));
}

void Mark(const void* enemy,V3 at,int order) noexcept {
    if(!enemy)return;
    if(Find(Kind::mark,enemy))return;
    Follower f;f.kind=Kind::mark;f.obj=ObjRef::Of(enemy);f.left=kMarkFrames;
    f.offset=Add(at,Mul(PosOf(enemy),-1.0f));
    f.h[0]=Spawn(MarkDial(at,order));
    live.push_back(std::move(f));
}

void Shot(V3 from,V3 dir,float length) noexcept {
    Spawn(MuzzleRune(from,dir));
    const V3 to=Add(from,Mul(dir,length));
    Spawn(ShotBeam(from,to));
    Spawn(ImpactRune(to,dir));
}

void Firefly(V3 from,V3 dir,float speed,int life,float length) noexcept {
    Follower f;f.kind=Kind::firefly;f.at=from;f.dir=Mul(dir,speed);
    const float frames=speed>0.0f ? length/speed : 0.0f;
    f.left=frames<1.0f ? 1 : frames>static_cast<float>(life) ? life : static_cast<int>(frames);
    f.h[0]=Spawn(FireflyTrail(static_cast<float>(f.left)/60.0f));Move(f.h[0],from);
    live.push_back(std::move(f));
}
}  // namespace crew::runeblade::fx
