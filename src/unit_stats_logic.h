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
// Check the live registry on a cache miss, before stock can remove the target.
inline bool ListedEnemy(const void* o,const unsigned char* head,const std::int32_t* relation,std::uint64_t nodes) noexcept {
    bool found=false;
    enemypoints::Walk(head,relation,nullptr,[&](const void* object,const float*) noexcept {
        found=object==o;
    },nodes,&found);
    return found;
}
struct Origin { dmgstat::Side side; int team; };
inline bool ValidTeam(int team,int teams) noexcept {return team>=0 && team<teams;}
// Only ask the live owner when neither the validated round nor the GDI has a team.
template<class Live,class Classify>
Origin ResolveOrigin(const Origin* tag,int team,int teams,Live live,Classify classify) noexcept {
    if(tag && ValidTeam(tag->team,teams))return *tag;
    if(!ValidTeam(team,teams))team=live();
    return ValidTeam(team,teams) ? Origin{classify(team),team} : Origin{dmgstat::Side::world,-1};
}
struct Attack {
    dmgstat::Side side=dmgstat::Side::world;
    const void* attacker=nullptr; // identity only
    bool friendlyFire=false;
};
inline Attack AttackOf(Origin origin,const void* attacker,int target,const int* row,int teams) noexcept {
    return {origin.side,attacker,dmgstat::GameFriendlyFire(origin.team,target,row,teams)};
}
struct Track {
    const void* object; const void* ctrl; Kind kind; int team;
    std::uint32_t born,firstHit,seen,movedAt;
    float hp,from[3];
    std::uint8_t below,stuck;
    bool dead,belowCounted,stuckCounted,firstHitSet;
};
struct Totals { unsigned spawned,hits,rounds,below,stuck; double damage; };
inline void AddDamage(Totals& friendly,Totals& enemy,dmgstat::Side side,float damage) noexcept {
    if(side!=dmgstat::Side::enemy && !dmgstat::Friendly(side))return;
    auto& totals=side==dmgstat::Side::enemy ? enemy : friendly;
    ++totals.hits;totals.damage+=damage;
}
struct Deaths {
    unsigned friendly,enemy,teamkill,other;
    void Record(const Track& r,Attack attack) noexcept {
        const bool byFriend=dmgstat::Friendly(attack.side),byEnemy=attack.side==dmgstat::Side::enemy;
        if(attack.attacker==r.object || r.kind==Kind::other || (!byFriend && !byEnemy))++other;
        else if(attack.friendlyFire)++teamkill;
        else if(byFriend && r.kind==Kind::enemy)++friendly;
        else if(byEnemy && r.kind!=Kind::enemy)++enemy;
        else ++other; // e.g. two mutually hostile teams that are both enemies of this player
    }
};

constexpr unsigned kCapacity=4096,kExpiry=120,kWarm=300,kReport=600;
inline unsigned Home(const void* object) noexcept {
    const auto key=reinterpret_cast<std::uintptr_t>(object)>>4;
    return static_cast<unsigned>((key*0x9E3779B97F4A7C15ull)>>52);
}
struct Table {
    Track rows[kCapacity];
    unsigned lost;
    Track* Get(const void* object,const void* ctrl,std::uint32_t now,bool create) noexcept {
        if(!object || !ctrl)return nullptr;
        const auto start=Home(object);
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
    Track* Register(const void* object,const void* ctrl,Target target,std::uint32_t now,const float* p,
                    float hp,bool hit) noexcept {
        if(target.kind==Kind::count)return nullptr;
        auto* r=Get(object,ctrl,now,true);
        if(!r)return nullptr;
        if(r->kind!=target.kind || r->team!=target.team || (r->dead && !hit)) {
            *r={object,ctrl,target.kind,target.team,now,0,now,now,hp};
            std::memcpy(r->from,p,sizeof r->from);
        }
        r->seen=now;
        // Even a lethal first hit arrives with the post-damage HP and death byte.
        if(hit && !r->firstHitSet){r->firstHitSet=true;r->firstHit=now;}
        return r;
    }
};
template<class Unit,class Listed>
Kind TargetKind(int team,const int* relation,int teams,bool known,Unit unit,Listed listed) noexcept {
    if(!relation)return Kind::count;
    if(team==5 || dmgstat::NeutralTeam(team,relation,teams))
        return known || unit()!=Kind::count ? Kind::other : Kind::count;
    if(relation[team]==dmgstat::kFriendRelation)return unit();
    return relation[team]==enemypoints::kEnemyRelation && listed() ? Kind::enemy : Kind::count;
}
// Include negative walks. A blocked hit must neither register a unit nor start its kill timer.
struct HitCache {
    struct Entry { const void* object; const void* ctrl; unsigned step; Target target; };
    Entry entries[kCapacity];
    template<class Classify>
    Kind Lookup(Table& table,const void* o,const void* ctrl,int team,unsigned now,Classify classify) noexcept {
        const auto* r=table.Get(o,ctrl,now,false);
        if(r && r->team==team)return r->kind;
        const auto start=Home(o);
        for(unsigned i=0;i<kCapacity;++i) {
            auto& item=entries[(start+i)&(kCapacity-1)];
            if(item.object && item.step==now) {
                if(item.object!=o || item.ctrl!=ctrl)continue;
                if(item.target.team==team)return item.target.kind;
            }
            item={o,ctrl,now,{classify(r!=nullptr),team}};
            return item.target.kind;
        }
        return classify(r!=nullptr);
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
                          Attack attack={}) noexcept {
    if(r.dead)return false;
    const bool timed=Health(r,now,hp,dead,steps);
    if(dead)deaths.Record(r,attack);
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
