#include "campaign_field.h"
#include "edf_layout.h"
#include "objref.h"
#include "layout.h"
#include "scene.h"
#include "npcai.h"
#include "npc_command.h"
#include "online_authority.h"
#include "plugin_log.h"
#include "memory.h"
#include <atomic>
#include <cmath>

namespace crew::campaign {
namespace {
struct Element {
    WeakRef ref;
    std::uint64_t tx=0;
    bool crew=false,left=false;
    std::atomic<bool> lost{false};
};
struct Formation {
    Element elements[6];
    bool rally=false;
    std::atomic<Count> kills{0};
};
Formation roster[6];
Orders orders;
std::atomic<bool> active{false};
ULONGLONG nextAt=0,started=0;
unsigned next=0;
float forward[3]={0,0,1},home[3]{};
SRWLOCK gate=SRWLOCK_INIT;
int Find(const void* object,int* slot=nullptr) noexcept {
    if(!object)return -1;
    for(auto id:orders.state.deployUnits)if(id!=Empty)
        for(int i=0;i<Slots[id];++i)if(roster[id].elements[i].ref.Is(object)){
            if(slot)*slot=i;
            return id;
        }
    return -1;
}
void Bind(int id,int slot,const void* obj) noexcept {
    auto& e=roster[id].elements[slot];
    const auto ref=ObjRef::Of(obj);
    if(!objref::Alive(ref))return;
    const auto mod=EffectsOf(orders.state,id,slot);
    auto* body=static_cast<unsigned char*>(const_cast<void*>(obj));
    if(mod.armor>1 && Readable(body,kHp+4,true)){
        const float hp=At<float>(body,kHp),maxHp=At<float>(body,kHpMax);
        if(std::isfinite(maxHp) && hp>0 && maxHp>=hp){
            Put<float>(body,kHpMax,maxHp*mod.armor);
            Put<float>(body,kHp,hp*mod.armor);
        }
    }
    AcquireSRWLockExclusive(&gate);
    e.ref=ref;
    ReleaseSRWLockExclusive(&gate);
    Log("CAMPAIGN field bound unit=%d slot=%d key=%s object=%p armor=%.2f fire=%.2f",id,slot,FieldRows[id][slot],obj,mod.armor,mod.damage);
}
void Sample() noexcept {
    for(auto id:orders.state.deployUnits)if(id!=Empty){
        auto& group=roster[id];
        bool safe=true,returned=false;
        Loss report{false,false,orders.state.units[id].aliveSlotMask,group.kills.load()};
        for(int i=0;i<Slots[id];++i){
            auto& e=group.elements[i];
            if(!e.ref)continue;
            report.observed=true;
            if(!e.crew && (Vehicle(id,i) || id==5) && objref::Alive(e.ref) &&
               NpcDriver(static_cast<const unsigned char*>(e.ref.Ref().obj))){
                e.crew=true;
                Log("CAMPAIGN crew seated unit=%u slot=%d",unsigned(id),i);
            }
            if(objref::Dead(e.ref))e.lost=true;
            if(e.lost){report.aliveMask&=Byte(~(1u<<i));continue;}
            if(e.left){returned=true;continue;}
            if(!group.rally || !objref::Alive(e.ref)){safe=false;continue;}
            const auto* pos=reinterpret_cast<const float*>(static_cast<const unsigned char*>(e.ref.Ref().obj)+kPosition);
            if(std::hypot(pos[0]-home[0],pos[2]-home[2])<=30.f)returned=true;
            else safe=false;
        }
        if(report.observed){
            report.retreated=safe && returned;
            ReportLoss(orders.token,id,report);
            if(!FieldActive())Log("CAMPAIGN field final unit=%u alive=%u kills=%u",unsigned(id),unsigned(report.aliveMask),report.kills);
        }
    }
}
}
bool FieldActive() noexcept {return active.load(std::memory_order_acquire);}
void FieldHit(const void* victim,const void* shooter,bool enemy) noexcept {
    if(!FieldActive())return;
    AcquireSRWLockShared(&gate);
    int slot=0;
    const int dead=Find(victim,&slot);
    if(dead>=0)roster[dead].elements[slot].lost=true;
    const int killer=enemy?Find(shooter):-1;
    if(killer>=0)++roster[killer].kills;
    ReleaseSRWLockShared(&gate);
}
float Firepower(const void* shooter) noexcept {
    if(!FieldActive() || !shooter)return 1;
    AcquireSRWLockShared(&gate);
    int slot=0;
    const int id=Find(shooter,&slot);
    const float scale=id>=0?EffectsOf(orders.state,id,slot).damage:1.f;
    ReleaseSRWLockShared(&gate);
    return scale;
}
bool DefaultGoal(const void* object,const float* pos,npcgoal::Base& out) noexcept {
    if(!FieldActive())return false;
    const int id=Find(object);
    if(id<0)return false;
    const auto kind=orders.BaseGoal(id);
    if(kind==npcgoal::Kind::advance){
        float route[1][3]={{pos[0]+160.f*forward[0],pos[1],pos[2]+160.f*forward[2]}};
        out=npcgoal::AdvanceBase(route,1);
    }else if(kind==npcgoal::Kind::hunt)out=npcgoal::HuntBase();
    else if(kind==npcgoal::Kind::support)out=npcgoal::HoldBase(pos,350.f);
    else out=npcgoal::HoldBase(pos,orders.state.units[id].defaultGoal==3?120.f:45.f);
    return true;
}
void ShiftField(const float* offset) noexcept {
    if(FieldActive())for(int j=0;j<3;++j)home[j]+=offset[j];
}
void LeftField(const void* body) noexcept {
    if(!FieldActive())return;
    int slot=0;
    const int id=Find(body,&slot);
    if(id==5)roster[id].elements[slot].left=true;
}
bool CanRally(const void* body) noexcept {
    const int id=FieldActive()?Find(body):-1;
    return id>=0 && id<5;
}
bool Rally(const void* body,const void* requester) noexcept {
    const int id=FieldActive()?Find(body):-1;
    if(id<0 || id>=5 || !requester)return false;
    auto& group=roster[id];
    bool accepted=false;
    for(int i=0;i<Slots[id];++i){
        const auto& ref=group.elements[i].ref;
        if(!objref::Alive(ref))continue;
        const mapcmd::Command order{mapcmd::Order::guard,{home[0]+(float(i)-2.5f)*6.f,home[1],home[2]}};
        auto result=Vehicle(id,i)?NpcMapCommandForRequester(ref,order,ObjRef::Of(requester),{}):
            NpcSquadCommandForRequester(ref,order,ObjRef::Of(requester),{});
        if(result.Accepted())accepted=true;
    }
    group.rally=accepted;
    return accepted;
}
void CloseField() noexcept {
    if(!active.exchange(false))return;
    Sample();
    AcquireSRWLockExclusive(&gate);
    for(auto& group:roster){
        for(auto& e:group.elements){e.ref.Reset();e.tx=0;e.lost=false;e.crew=e.left=false;}
        group.kills=0;group.rally=false;
    }
    orders={};
    ReleaseSRWLockExclusive(&gate);
}
void FieldTick() noexcept {
    if(!FieldActive()){
        auto plan=CurrentOrders();
        if(!plan.token || !OnlineHostOnly())return;
        orders=plan;next=0;started=nextAt=GetTickCount64();active=true;
    }
    const auto now=GetTickCount64();
    for(auto id:orders.state.deployUnits)if(id!=Empty)
        for(int i=0;i<Slots[id];++i){
            auto& e=roster[id].elements[i];
            if(e.tx && !e.ref)if(auto* body=Activated(e.tx,id==5)){Bind(id,i,body);e.tx=0;}
        }
    Sample();
    if(next>=18){
        if(next==18 && now-started>=5000){
            ++next;
            using ProbeHit=void(__cdecl*)(unsigned char*,int);
            const auto module=GetModuleHandleW(L"EDF6Autopilot.dll");
            const auto hit=module?reinterpret_cast<ProbeHit>(GetProcAddress(module,"EDF6Autopilot_CampaignDamageV1")):nullptr;
            if(hit)for(int i=0;i<Slots[0];++i){
                const auto& ref=roster[0].elements[i].ref;
                if(objref::Alive(ref) && ref.Ref().obj!=PlayerHuman())hit(static_cast<unsigned char*>(const_cast<void*>(ref.Ref().obj)),i);
            }
        }
        return;
    }
    if(now<nextAt)return;
    const auto* human=PlayerHuman();
    if(!human || !OnlineHostOnly())return;
    const float* origin=reinterpret_cast<const float*>(human+kPosition);
    if(!std::isfinite(origin[0]+origin[1]+origin[2]))return;
    if(!next){
        const auto* matrix=reinterpret_cast<const float*>(human+kMatrix);
        const float length=std::hypot(matrix[8],matrix[10]);
        if(!std::isfinite(length) || length<.01f)return;
        for(int j=0;j<3;++j)home[j]=origin[j];
        forward[0]=matrix[8]/length;forward[2]=matrix[10]/length;
    }
    while(next<18){
        const int column=int(next/6),slot=int(next%6);
        const auto id=orders.state.deployUnits[column];
        if(id==Empty || slot>=Slots[id] || !(orders.state.units[id].aliveSlotMask&(1<<slot))){++next;continue;}
        auto& e=roster[id].elements[slot];
        const float spacing=id==0?5.f:24.f;
        const float lateral=(float(slot)-float(Slots[id]-1)*.5f)*spacing;
        const float ahead=36.f+float(column)*35.f;
        const auto* dir=forward;
        float at[3]={origin[0]+ahead*dir[0]+lateral*dir[2],origin[1],origin[2]+ahead*dir[2]-lateral*dir[0]};
        const auto* key=FieldRows[id][slot];
        const auto result=id==5?Flight(key,at):Ground(key,at,dir);
        if(result.pending && now-started<30000)return;
        e.tx=result.transaction;
        if(result.object)Bind(id,slot,result.object);
        else if(!e.tx)Log("CAMPAIGN field unavailable unit=%u slot=%d key=%s",unsigned(id),slot,key);
        ++next;nextAt=now+120;
        return;
    }
}
}
