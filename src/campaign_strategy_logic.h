#pragma once
#include <cstdint>
#include <type_traits>

namespace crew::campaign {
using Byte=std::uint8_t;
using Count=std::uint32_t;
constexpr Byte Empty=255;
enum FacilityId { Intel, Air, Armor, Med, Lab };
enum Mission { HQ, M01, M02, M03, SideA, SideB, Rescue, Rescue2 };
enum UnitStatus : Byte { Ready, Damaged, Resting, SosLost };
struct Cost { Count supplies,samples; };
constexpr Cost Prices[5][2]={
    {{180,1},{320,2}},{{200,1},{360,2}},{{220,1},{380,2}},{{160,0},{280,1}},{{260,2},{440,3}}
};
constexpr Cost Rewards[]={{0,0},{220,1},{320,2},{500,3},{180,2},{300,0},{120,0},{120,0}};
// One grant per main objective closes the gap between starting funds + loot and all ten upgrades.
constexpr Cost Grants[]={{0,0},{300,2},{480,2},{800,4}};
constexpr Count RepairBase[]={150,300,400,240,260,360};
constexpr Byte Slots[]={6,4,5,4,4,5};
constexpr Byte Full(int id) noexcept {return Byte((1u<<Slots[id])-1u);}
struct Unit {
    Byte id=0,integrity=100,veteran=0,status=Ready,restTurnsLeft=0,defaultGoal=0;
    std::uint16_t sorties=0;
    Count kills=0;
    Byte aliveSlotMask=0;
};
struct Sos { Byte active=0,unitId=Empty,placeIndex=3,turnsLeft=0,members=0; };
struct CampaignState {
    Count schemaVersion=1,supplies=180,samples=1;
    Byte theaterControl[8]{};
    std::uint64_t clearedMainMask=0,clearedSideMask=0;
    Byte levels[5]{1,1,1,1,1};
    Unit units[6]{};
    Sos sos[2]{};
    Byte deployUnits[3]{Empty,Empty,Empty},deployBuffs[2]{Empty,Empty};
    Byte selected=M01;
    CampaignState() noexcept {
        constexpr Byte goals[]={0,1,0,3,2,4};
        for(Byte i=0;i<6;++i){units[i].id=i;units[i].aliveSlotMask=Full(i);units[i].defaultGoal=goals[i];}
    }
};
static_assert(std::is_trivially_copyable_v<CampaignState>);
inline bool Cleared(const CampaignState& s,int m) noexcept {
    if(m>=M01 && m<=M03)return (s.clearedMainMask&(1ull<<(m-M01)))!=0;
    return (m==SideA || m==SideB) && (s.clearedSideMask&(1ull<<(m-SideA)))!=0;
}
inline bool Available(const CampaignState& s,int m) noexcept {
    return m>=HQ && m<=Rescue2 && (m<Rescue || s.sos[m-Rescue].active)
        && ((m!=M02 && m!=M03) || Cleared(s,m-1));
}
inline bool Neutralized(const CampaignState& s,int m) noexcept {return m==M02 && Cleared(s,SideA);}
inline bool CanPay(const CampaignState& s,Cost c) noexcept {return s.supplies>=c.supplies && s.samples>=c.samples;}
inline bool Upgrade(CampaignState& s,int id) noexcept {
    if(id<0 || id>=5 || s.levels[id]>=3)return false;
    const auto c=Prices[id][s.levels[id]-1];
    if(!CanPay(s,c))return false;
    s.supplies-=c.supplies;s.samples-=c.samples;++s.levels[id];return true;
}
template<int N> inline bool Contains(const Byte (&a)[N],int id) noexcept {
    for(auto x:a)if(x==id)return true;
    return false;
}
template<int N> inline bool Toggle(Byte (&a)[N],int id) noexcept {
    for(auto& x:a)if(x==id){x=Empty;return true;}
    for(auto& x:a)if(x==Empty){x=Byte(id);return true;}
    return false;
}
inline bool Deploy(CampaignState& s,int id) noexcept {
    return id>=0 && id<6 && s.units[id].status<=Damaged && Toggle(s.deployUnits,id);
}
inline bool Buff(CampaignState& s,int id) noexcept {
    return id>=0 && id<5 && s.levels[id]>=2 && Toggle(s.deployBuffs,id);
}
inline Count RepairCost(const Unit& u) noexcept {return ((100u-u.integrity)*RepairBase[u.id]+99)/100;}
inline void Restore(Unit& u,int health) noexcept {
    u.integrity=Byte(health>=100?100:health);
    u.status=u.integrity==100?Ready:Damaged;
    u.restTurnsLeft=0;
    const int wanted=(Slots[u.id]*u.integrity+99)/100;
    int have=0;
    for(unsigned mask=u.aliveSlotMask;mask;mask>>=1)have+=int(mask&1);
    for(int i=0;have<wanted && i<Slots[u.id];++i)
        if(!(u.aliveSlotMask&(1<<i))){u.aliveSlotMask|=Byte(1<<i);++have;}
}
inline bool Repair(CampaignState& s,int id) noexcept {
    if(id<0 || id>=6)return false;
    Unit& u=s.units[id];
    if(u.status!=Damaged || RepairCost(u)>s.supplies)return false;
    s.supplies-=RepairCost(u);Restore(u,100);return true;
}
struct Loss {
    bool observed=false,retreated=false;
    Byte aliveMask=0;
    Count kills=0;
};
struct MissionReport { int mission;bool won;Loss losses[6]{}; };
inline void Credit(Count& n,Count amount) noexcept {n=UINT32_MAX-n<amount?UINT32_MAX:n+amount;}
inline void Award(CampaignState& s,Cost c) noexcept {Credit(s.supplies,c.supplies);Credit(s.samples,c.samples);}
inline void Demote(Unit& u) noexcept {u.status=Resting;u.veteran=u.veteran>1?Byte(u.veteran-1):Byte(1);}
inline bool SettleMission(CampaignState& s,const MissionReport& r) noexcept {
    const int m=r.mission;
    if(m<=HQ || !Available(s,m))return false;
    for(const auto& u:s.units){
        const auto& l=r.losses[u.id];
        if(l.observed && (!Contains(s.deployUnits,u.id) || (l.aliveMask&~u.aliveSlotMask)))return false;
    }
    if(r.won){
        Award(s,Rewards[m]);
        if(m<=M03){
            if(!Cleared(s,m))Award(s,Grants[m]);
            s.clearedMainMask|=1ull<<(m-M01);
            s.theaterControl[0]=Byte(s.clearedMainMask==7?100:s.clearedMainMask==3?66:33);
        }else if(m<Rescue)s.clearedSideMask|=1ull<<(m-SideA);
    }
    for(auto& u:s.units){
        if(Contains(s.deployUnits,u.id))continue;
        if(u.status==Damaged)Restore(u,u.integrity+(s.levels[Med]>=2?60:35));
        else if(u.status==Resting && !--u.restTurnsLeft)Restore(u,100);
    }
    for(int i=0;i<2;++i){
        Sos& a=s.sos[i];
        if(!a.active)continue;
        const bool rescued=r.won && m==Rescue+i;
        --a.turnsLeft;
        for(auto& u:s.units)if(a.members&(1u<<u.id)){
            --u.restTurnsLeft;
            if(rescued)Restore(u,60);
            else if(!a.turnsLeft)Demote(u);
        }
        if(rescued || !a.turnsLeft)a={};
    }
    for(auto& id:s.deployUnits){
        if(id==Empty)continue;
        Unit& u=s.units[id];
        if(u.sorties<UINT16_MAX)++u.sorties;
        const Loss& l=r.losses[id];
        if(!l.observed)continue; // the battle adapter has not reported this formation
        Credit(u.kills,l.kills);
        u.aliveSlotMask=l.aliveMask;
        if(!l.aliveMask){
            u.integrity=0;u.status=SosLost;u.restTurnsLeft=3;
            // One incident per battle. Two expiry windows can overlap, even when all three units are lost.
            for(auto& a:s.sos)if(!a.active || a.turnsLeft==2){
                if(!a.active)a={1,id,3,2,0};
                a.members|=Byte(1u<<id);
                break;
            }
            id=Empty;
        }else{
            int n=0;
            for(int mask=l.aliveMask;mask;mask>>=1)n+=mask&1;
            int health=n*100/Slots[id];
            if(health>u.integrity)health=u.integrity;
            if(l.retreated && s.levels[Med]>=3)health=(u.integrity+health+1)/2;
            Restore(u,health);
            if(l.kills>=50 && u.veteran<3)++u.veteran;
        }
    }
    if(!Available(s,s.selected))s.selected=M01;
    return true;
}
template<int N> inline bool Unique(const Byte (&a)[N],int limit) noexcept {
    for(int i=0;i<N;++i)if(a[i]!=Empty){
        if(a[i]>=limit)return false;
        for(int j=0;j<i;++j)if(a[i]==a[j])return false;
    }
    return true;
}
inline bool Valid(const CampaignState& s) noexcept {
    if(s.schemaVersion!=1 || !Available(s,s.selected) || !Unique(s.deployUnits,6) || !Unique(s.deployBuffs,5)
        || s.clearedSideMask>3 || (s.clearedMainMask!=0 && s.clearedMainMask!=1 && s.clearedMainMask!=3 && s.clearedMainMask!=7))return false;
    for(auto t:s.theaterControl)if(t>100)return false;
    for(auto l:s.levels)if(l<1 || l>3)return false;
    for(auto b:s.deployBuffs)if(b!=Empty && s.levels[b]<2)return false;
    unsigned lost=0;
    for(const auto& a:s.sos){
        if(a.placeIndex!=3 || a.active>1)return false;
        if(!a.active){if(a.unitId!=Empty || a.turnsLeft || a.members)return false;continue;}
        if(a.unitId>=6 || !a.turnsLeft || a.turnsLeft>2 || (lost&a.members) || a.members>63 ||
            !(a.members&(1<<a.unitId)))return false;
        for(int i=0;i<6;++i)if((a.members&(1<<i)) && s.units[i].restTurnsLeft!=a.turnsLeft+1)return false;
        lost|=a.members;
    }
    for(int i=0;i<6;++i){
        const Unit& u=s.units[i];
        if(u.id!=i || u.integrity>100 || u.veteran>3 || u.status>SosLost || u.defaultGoal>4 || u.restTurnsLeft>3
            || (u.aliveSlotMask&~Full(i)) || (u.status==SosLost)!=bool(lost&(1<<i))
            || (u.status==Ready)!=(u.integrity==100) || (u.status==Ready && u.aliveSlotMask!=Full(i))
            || (u.status>=Resting)!=(u.integrity==0) || bool(u.integrity)!=bool(u.aliveSlotMask)
            || (u.status>=Resting)!=bool(u.restTurnsLeft) || (u.status>=Resting && Contains(s.deployUnits,i)))return false;
    }
    return true;
}
} // namespace crew::campaign
