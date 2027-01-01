#pragma once
#include "campaign_strategy_save.h"
namespace crew::campaign {
// One strategic slot is one independently tracked field element. The key is
// the audited range catalog row, or a crewed airborne support call.
inline constexpr const char* FieldRows[6][6]={
    {"ranger_rifle","ranger_rifle","fencer_cannon","ranger_rifle","wing_lance","air_raider"},
    {"V505_TANK_MISSION","V505_TANK_MISSION","EDF6TR_BMPT_MISSION","EDF6TR_BMPT_MISSION"},
    {"VEHICLE404_BIGTANK","VEHICLE404_BIGTANK","V504_BEGARUTA_MISSION","V504_BEGARUTA_MISSION","ranger_rifle"},
    {"EDF6TR_TUNGUSKA_MISSION","EDF6TR_TUNGUSKA_MISSION","EDF6TR_GDF005_MISSION","EDF6TR_PATRIOT_MISSION"},
    {"EDF6TR_PZH2000_MISSION","EDF6TR_PZH2000_MISSION","EDF6TR_TOS1_MISSION","EDF6TR_KATYUSHA_MISSION"},
    {"FIGHTER","FIGHTER","MULTIROLE","MULTIROLE","HELI"}
};
constexpr bool Vehicle(int id,int slot) noexcept {return id!=0 && id!=5 && !(id==2 && slot==4);}
constexpr int ReducedWave(int n) noexcept {return n>0?n/2+n%2:0;}
inline std::uint64_t AirCooldown(std::uint64_t ms) noexcept {
    const auto plan=CurrentOrders();
    if(!plan.token)return ms;
    if(plan.airCooldownPercent==50)ms/=2;
    if(Contains(plan.state.deployBuffs,Air))ms=ms*3/4;
    return ms;
}
struct Modifier { float damage=1,armor=1; };
inline Modifier EffectsOf(const CampaignState& s,int id,int slot) noexcept {
    const bool armor=Vehicle(id,slot);
    Modifier m;
    m.damage+=.05f*float(s.units[id].veteran);
    if(Contains(s.deployBuffs,Intel))m.damage+=s.levels[Intel]==3?.1f:.05f;
    if(Contains(s.deployBuffs,Lab))m.damage+=s.levels[Lab]==3?.25f:.15f;
    if(armor && Contains(s.deployBuffs,Armor))m.armor+=s.levels[Armor]==3?.35f:.2f;
    if(id==5 && Contains(s.deployBuffs,Air))m.damage+=s.levels[Air]==3?.3f:.2f;
    if(Contains(s.deployBuffs,Med))m.armor+=s.levels[Med]==3?.2f:.1f;
    return m;
}
struct Launch {
    const void* object=nullptr;
    std::uint64_t transaction=0;
    bool pending=false;
};
Launch Ground(const char* row,const float* at,const float* heading) noexcept;
Launch Flight(const char* key,const float* at) noexcept;
const void* Activated(std::uint64_t tx,bool air) noexcept;
const void* AirActivated(std::uint64_t tx) noexcept;
void FieldTick() noexcept;
void CloseField() noexcept;
void ShiftField(const float* offset) noexcept;
bool CanRally(const void* body) noexcept;
bool Rally(const void* body,const void* requester) noexcept;
void LeftField(const void* body) noexcept;
void FieldHit(const void* victim,const void* shooter,bool enemy) noexcept;
float Firepower(const void* shooter) noexcept;
bool FieldActive() noexcept;
bool DefaultGoal(const void* object,const float* pos,npcgoal::Base& out) noexcept;
}
