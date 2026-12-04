#include "mushroom_spores.h"
#include "mushroom_spore_flight.h"
#include "edf41classes.h"
#include "gpufx/gpufx_shapes.h"
#include "heli.h"
#include "objref.h"
#include "plugin_log.h"
#include "scene.h"

#include <array>
#include <list>
#include <new>

namespace crew::mushroom {
namespace {
namespace sh=gpufx::shapes;
constexpr float kYellow[4]={1.0f,0.78f,0.035f,0.88f};
constexpr float kCore[4]={0.12f,0.075f,0.018f,0.98f};

struct Spore {
    SporeFlight flight;
    sh::Handle shape=0;
};
struct Fan {
    WeakRef owner,target;
    unsigned id=0;
    float damage=0.0f;
    std::array<Spore,kSporesPerFan> spores;
};
std::list<Fan> fans;
unsigned lastFan=0;

bool Finite(const float* p) noexcept {
    return p && std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
}
sh::Handle SporeShape(const float* pos) noexcept {
    sh::DarkCore d;
    std::memcpy(d.center,pos,sizeof(d.center));
    d.radius=0.27f;
    d.lensRadius=0.0f;
    d.diskOuter=0.0f;
    d.intensity=3.0f;
    d.glowRadius=3.6f;
    d.glowIntensity=1.65f;
    d.soft=0.10f;
    std::memcpy(d.rimColor,kYellow,sizeof(d.rimColor));
    std::memcpy(d.glowColor,kYellow,sizeof(d.glowColor));
    d.env={sh::kForever,0.0f,0.0f};
    return sh::Spawn(d);
}
void ParticleSpore(const float* pos) noexcept {
    edf41c::Particle(pos,3,1.35f,kYellow,L"Particle3_k.dds");
    edf41c::Particle(pos,3,0.48f,kCore,L"ParticleAlpha_6.dds");
}
bool Burst(const Fan& fan,const float* pos) noexcept {
    // GrenadeBullet01 inherits the shooter's team and weak pointer. Its own
    // one-frame expiry performs EDF's area hit and difficulty/credit handling.
    const bool damageRound=fan.damage>0.0f && objref::ExistsHeld(fan.owner) &&
                           edf41c::QuietBlast(fan.owner.Obj(),pos,kSporeBlast,fan.damage);
    constexpr float dust[6][3]={{1,0.2f,0},{-1,0.2f,0},{0,0.3f,1},{0,0.3f,-1},{0.5f,1,0.5f},{-0.5f,1,-0.5f}};
    for(const auto& offset:dust) {
        const float mote[3]={pos[0]+offset[0]*1.5f,pos[1]+offset[1]*1.8f,pos[2]+offset[2]*1.5f};
        edf41c::Particle(mote,38,3.2f,kYellow,L"Particle3_k.dds");
    }
    return damageRound;
}
bool FloorAt(const float* p) noexcept {
    // A lateral contact with a wall high above the pavement bursts immediately.
    const float top[3]={p[0],p[1]+0.16f,p[2]},bottom[3]={p[0],p[1]-0.16f,p[2]};
    float hit[3];
    return MapGroundRay(top,bottom,hit)>=0.0f;
}
}

bool ThrowSporeFan(void* owner,const float* origin,const float* target,const float* right,bool left,
                   bool dealsDamage,const void* targetActor) noexcept {
    if(!owner || !Finite(origin) || !Finite(target) || !Finite(right) || !objref::Exists(ObjRef::Of(owner)))return false;
    try { fans.emplace_back(); }
    catch(const std::bad_alloc&) { Log("MUSHROOM could not allocate the four-spore fan");return false; }
    auto& fan=fans.back();
    fan.id=++lastFan;
    fan.owner=ObjRef::Of(owner);
    fan.target=ObjRef::Of(targetActor ? targetActor : edf41c::Target(owner));
    fan.damage=dealsDamage ? 14.0f+3.0f*edf41c::LevelS(owner) : 0.0f;
    for(int i=0;i<kSporesPerFan;++i) {
        auto& spore=fan.spores[i];
        spore.flight=LaunchSpore(origin,target,right,left,i);
        spore.shape=SporeShape(origin);
        if(!spore.shape)ParticleSpore(origin);
    }
    if(fan.id<=32)Log("MUSHROOM SPORE throw frame=%llu owner=%p fan=%u side=%s count=%d xyz=(%.2f %.2f %.2f)",
        GameFrame(),owner,fan.id,left ? "left" : "right",kSporesPerFan,origin[0],origin[1],origin[2]);
    return true;
}

void TickSpores() noexcept {
    for(auto it=fans.begin();it!=fans.end();) {
        Fan& fan=*it;
        float aim[3];
        const bool hasTarget=objref::Alive(fan.target) && edf41c::AimPoint(fan.target.Obj(),aim);
        bool active=false;
        for(auto& spore:fan.spores) {
            auto& flight=spore.flight;
            if(!flight.flying)continue;
            const auto step=AdvanceSpore(flight,hasTarget ? aim : nullptr,&MapFixedRay,&FloorAt);
            const bool burst=step==SporeStep::proximity || step==SporeStep::impact;
            const bool damageRound=burst && Burst(fan,flight.pos);
            if(fan.id<=32 && step!=SporeStep::fly) {
                const char* event=burst ? "burst" : step==SporeStep::bounce ? "bounce" : "fade";
                Log("MUSHROOM SPORE %s frame=%llu fan=%u index=%d age=%d proximity=%d damageRound=%d",
                    event,GameFrame(),fan.id,static_cast<int>(&spore-fan.spores.data()),flight.age,step==SporeStep::proximity,damageRound);
            }
            if(!flight.flying) {
                if(spore.shape)sh::Kill(spore.shape);
                continue;
            }
            active=true;
            if(spore.shape && !sh::Move(spore.shape,flight.pos))spore.shape=0;
            if(!spore.shape && flight.age%2==0)ParticleSpore(flight.pos);
        }
        if(active)++it;
        else it=fans.erase(it);
    }
}

void ResetSpores() noexcept {
    for(const auto& fan:fans)
        for(const auto& spore:fan.spores)
            if(spore.flight.flying && spore.shape)sh::Kill(spore.shape);
    fans.clear();
    lastFan=0;
}
}
