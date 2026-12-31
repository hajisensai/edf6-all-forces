#pragma once
#include "unit_stats.h"
#include "damage_stats.h"
#include "edf/enemy_points.h"
#include <cstdint>
#include <cstring>

namespace crew::unitstats {
struct Clock {
    std::uint32_t native,elapsed;
    bool Advance(std::uint32_t now) noexcept {
        if(elapsed && native==now)return false;
        native=now;
        ++elapsed;
        return true;
    }
};
// The live registry can change before the next cached enemy walk, even within a step.
inline bool ListedEnemy(const void* o,const unsigned char* head,const std::int32_t* relation,std::uint64_t nodes) noexcept {
    bool found=false;
    enemypoints::Walk(head,relation,nullptr,[&](const void* object,const float*) noexcept {
        found=object==o;
    },nodes,&found);
    return found;
}
struct Track {
    const void* object; const void* ctrl; Kind kind;
    std::uint32_t born,firstHit,seen,movedAt;
    float hp,from[3];
    std::uint8_t below,stuck;
    bool dead,belowCounted,stuckCounted,firstHitSet;
};
struct Totals { unsigned spawned,hits,rounds,below,stuck; double damage; };
struct Deaths {
    unsigned friendly,enemy,teamkill,other;
    void Record(const Track& r,dmgstat::Side side,const void* attacker) noexcept {
        if(!attacker || attacker==r.object || (!dmgstat::Friendly(side) && side!=dmgstat::Side::enemy))++other;
        else if((r.kind==Kind::enemy)==(side==dmgstat::Side::enemy))++teamkill;
        else if(r.kind==Kind::enemy)++friendly;
        else ++enemy;
    }
};

constexpr unsigned kCapacity=4096,kExpiry=120,kWarm=300,kReport=600;
struct Table {
    Track rows[kCapacity];
    unsigned lost;
    Track* Get(const void* object,const void* ctrl,std::uint32_t now,bool create) noexcept {
        if(!object || !ctrl)return nullptr;
        const auto key=reinterpret_cast<std::uintptr_t>(object)>>4;
        const auto start=static_cast<unsigned>((key*0x9E3779B97F4A7C15ull)>>52);
        Track* freeRow=nullptr;
        for(unsigned i=0;i<kCapacity;++i) {
            Track& r=rows[(start+i)&(kCapacity-1)];
            if(!r.object){if(!freeRow)freeRow=&r;break;}
            if(r.object==object) {
                if(r.ctrl==ctrl && now-r.seen<kExpiry)return &r;
                freeRow=&r;
                break;
            }
            // Expired slots cannot terminate a probe chain.
            if(!freeRow && now-r.seen>=kExpiry)freeRow=&r;
        }
        if(!create)return nullptr;
        if(!freeRow){++lost;return nullptr;}
        *freeRow={};
        freeRow->kind=Kind::count;
        freeRow->object=object;freeRow->ctrl=ctrl;
        freeRow->born=freeRow->seen=freeRow->movedAt=now;
        return freeRow;
    }
    Track* Register(const void* object,const void* ctrl,Kind kind,std::uint32_t now,const float* p,
                    float hp,bool hit) noexcept {
        if(kind==Kind::count)return nullptr;
        auto* r=Get(object,ctrl,now,true);
        if(!r)return nullptr;
        if(r->kind!=kind || (r->dead && !hit)) {
            *r={object,ctrl,kind,now,0,now,now,hp};
            std::memcpy(r->from,p,sizeof r->from);
        }
        r->seen=now;
        // Even a lethal first hit arrives with the post-damage HP and death byte.
        if(hit && !r->firstHitSet){r->firstHitSet=true;r->firstHit=now;}
        return r;
    }
};
inline bool Health(Track& r,std::uint32_t now,float hp,bool dead,unsigned& steps) noexcept {
    if(r.dead)return false;
    if(!dead && hp<r.hp && !r.firstHitSet){r.firstHitSet=true;r.firstHit=now;}
    r.hp=hp;r.dead=dead;
    if(!dead || !r.firstHitSet)return false;
    steps=now-r.firstHit;
    return true;
}
inline bool ObserveHealth(Track& r,std::uint32_t now,float hp,bool dead,Deaths& deaths,unsigned& steps,
                          dmgstat::Side side=dmgstat::Side::world,const void* attacker=nullptr) noexcept {
    if(r.dead)return false;
    const bool timed=Health(r,now,hp,dead,steps);
    if(dead)deaths.Record(r,side,attacker);
    return timed;
}
inline bool Below(Track& r,float height,bool roof) noexcept {
    if(!(height>=1.5f) || roof){r.below=0;r.belowCounted=false;return false;}
    if(r.below<255)++r.below;
    if(r.below<2 || r.belowCounted)return false;
    r.belowCounted=true;
    return true;
}
inline void Anchor(Track& r,std::uint32_t now,const float* p) noexcept {
    r.movedAt=now;
    std::memcpy(r.from,p,sizeof r.from);
}
inline bool Stuck(Track& r,std::uint32_t now,const float* p,bool moving) noexcept {
    const float x=p[0]-r.from[0],z=p[2]-r.from[2];
    if(!moving || x*x+z*z>=1.0f) {
        Anchor(r,now,p);
        r.stuck=0;r.stuckCounted=false;
        return false;
    }
    if(r.stuck<255)++r.stuck;
    if(now-r.movedAt<300 || r.stuckCounted)return false;
    r.stuckCounted=true;
    return true;
}
} // namespace crew::unitstats
