#include "melee_contact.h"
#include "melee_damage.h"
#include "heli.h"
#include "online_authority.h"
#include "gpufx/gpufx.h"
#include "gpufx/gpufx_shapes.h"
#include <cmath>

namespace crew {
// Same layer and owner verification as Barga's fist reach (barga_aim.cpp).
MeleeSurface MeleeRay(const float* from,const float* to) noexcept {
    constexpr unsigned lookup=0x108260;
    constexpr unsigned char head[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0x05};
    constexpr unsigned char call[]={0x8B,0xD1,0x48,0x8D,0x48,0x10,0xE8};
    static const bool ok=Matches(lookup,head,sizeof head) && Matches(lookup+11,call,sizeof call);
    MeleeSurface hit{};
    if(!ok || ObjectRay(from,to,hit.point,&hit.body)<0 ||
       !std::isfinite(hit.point[0]+hit.point[1]+hit.point[2]))return {};
    __try { hit.owner=reinterpret_cast<const void*(*)(std::uint32_t)>(image+lookup)(hit.body); }
    __except(EXCEPTION_EXECUTE_HANDLER){return {};}
    return hit;
}

// Use the shot event on the firing machine and on replicas. No extra round.
void SazabiFlash(SzSfx which,const float* at) noexcept {
    namespace sh=gpufx::shapes;
    sh::GlowSphere flash;
    switch(which) {
        case SzSfx::beamShot:flash.radius=1.1f;break;
        case SzSfx::funnelShot:flash.radius=0.55f;break;
        case SzSfx::saberHit:flash.radius=1.45f;break;
        case SzSfx::cannonShot:flash.radius=2.5f;break;
        case SzSfx::missileLaunch:flash.radius=1.05f;break;
        case SzSfx::shieldBlock:flash.radius=2.5f;break;
        default:return;
    }
    const bool hot=which==SzSfx::missileLaunch || which==SzSfx::shieldBlock;
    std::memcpy(flash.center,at,12);
    flash.color[0]=1;flash.color[1]=hot ? 0.48f : 0.07f;flash.color[2]=hot ? 0.08f : 0.43f;
    flash.hardness=0.14f;flash.intensity=1.15f;
    const float life=which==SzSfx::cannonShot ? 0.19f : 0.095f;
    flash.env={life,0,life};
    sh::Spawn(flash);
}

// Short-lived, depth-tested light at each main bell. The stock booster
// supplies the turbulent tip. Only the core follows the articulated nozzle.
void SazabiExhaust(const float* at,const float* dir,float width,float level) noexcept {
    namespace sh=gpufx::shapes;
    if(!(level>0.08f))return;
    sh::Beam b;
    for(int i=0;i<3;++i) {
        b.from[i]=at[i];
        b.to[i]=at[i]+dir[i]*width*(1.1f+2.8f*level);
    }
    b.radius=width*(0.32f+0.30f*level);b.coreWidth=0.24f;
    b.color[0]=0.035f;b.color[1]=0.39f;b.color[2]=1;
    b.core[0]=0.48f;b.core[1]=0.92f;b.core[2]=1;
    b.farFade=0.91f;b.intensity=level*1.65f;b.flicker=0;
    b.env={0.035f,0,0.035f};sh::Spawn(b);
}
void BladeTrace(const float* from,const float* to,bool heavy) noexcept {
    namespace sh=gpufx::shapes;
    sh::Beam b;
    std::memcpy(b.from,from,12);std::memcpy(b.to,to,12);
    b.color[0]=1;b.color[1]=0.43f;b.color[2]=0.025f;
    b.core[0]=1;b.core[1]=0.72f;b.core[2]=0.17f;
    b.radius=heavy ? 0.33f : 0.21f;b.coreWidth=0.12f;
    b.farFade=0;b.intensity=0.84f;b.flicker=0;
    const float life=heavy ? 0.095f : 0.06f;
    b.env={life,0,life};sh::Spawn(b);
}

void MeleeSparks(const float* point,const float* direction,bool heavy) noexcept {
    if(!gpufx::StrikeLayersEnabled())return;
    const float velocity[3]={direction[0]*90, direction[1]*90, direction[2]*90};
    gpufx::QueueStrike(point,direction,velocity,true,heavy);
}

bool MeleeContact(unsigned char* owner,ObjRef target,const float* point,const float* direction,std::uint32_t body,float damage) noexcept {
    if(!owner || !OnlineShotCounts(owner,online::Shooter::vehicle))return false;
    // Same dispatch and single hit record as commander.cpp. Keep normal team,
    // armour and invulnerability checks. No forced flag, blast or secondary shot.
    constexpr unsigned send=0x1DA480;
    constexpr unsigned char head[]={0x48,0x89,0x5C,0x24,0x18,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0x01,0x48,0x8B,0xF9};
    if(!Matches(send,head,sizeof head))return false;
    return melee::Deal(reinterpret_cast<melee::Dispatch>(image+send),owner,target,point,direction,body,damage);
}
}
