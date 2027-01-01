#include "campaign_strategy_codec.h"
#include "campaign_field.h"
#include "campaign_strategy_net.h"
#include <cstdio>
#include <cstdlib>
using namespace crew::campaign;
#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"failed line %d: %s\n",__LINE__,#x);std::exit(1);}}while(false)
int main(){
    CHECK(ReducedWave(0)==0 && ReducedWave(1)==1 && ReducedWave(9)==5 && ReducedWave(16)==8);
    CampaignState field;
    for(int u=0;u<6;++u)for(int j=0;j<6;++j){
        CHECK((FieldRows[u][j]!=nullptr)==(j<Slots[u]));
        if(j<Slots[u])CHECK(EffectsOf(field,u,j).damage==1 && EffectsOf(field,u,j).armor==1);
    }
    for(auto& l:field.levels)l=3;
    CHECK(Buff(field,Armor) && Buff(field,Air));
    CHECK(EffectsOf(field,2,0).armor>1 && EffectsOf(field,2,4).armor==1);
    CHECK(EffectsOf(field,5,0).damage>1 && EffectsOf(field,0,0).damage==1);
    CHECK(Buff(field,Armor) && Buff(field,Air) && Buff(field,Med) && Buff(field,Lab));
    CHECK(EffectsOf(field,0,0).damage>1 && EffectsOf(field,0,0).armor>1);
    CampaignState s;
    CHECK(Valid(s) && !Upgrade(s,Lab));
    auto poor=s;
    --poor.supplies;
    CHECK(!Upgrade(poor,Intel) && poor.samples==1);
    CHECK(Upgrade(poor,Med) && poor.supplies==19);
    CHECK(Upgrade(s,Intel) && !s.supplies && !s.samples);
    for(int m=M01;m<=M03;++m)CHECK(SettleMission(s,{m,true}));
    for(int i=0;i<5;++i){
        while(s.levels[i]<3)CHECK(Upgrade(s,i));
        CHECK(!Upgrade(s,i));
    }
    CHECK(!s.supplies && !s.samples && s.theaterControl[0]==100);
    CHECK(SettleMission(s,{M01,true}) && s.supplies==220 && s.samples==1);
    CHECK(!Neutralized(s,M02) && SettleMission(s,{SideA,true}) && Neutralized(s,M02));
    CHECK(Deploy(s,1) && Deploy(s,0) && Deploy(s,2) && !Deploy(s,3));
    CHECK(Buff(s,0) && Buff(s,1) && !Buff(s,3));
    MissionReport r{M02,false};
    r.losses[1]={true,true,3,55};r.losses[0]={true,false,7,0};
    CHECK(SettleMission(s,r) && s.units[1].integrity==75 && s.units[0].integrity==50);
    CHECK(s.units[1].veteran==1 && RepairCost(s.units[1])==75 && Repair(s,1));
    CHECK(Deploy(s,0) && SettleMission(s,{M01,false}) && s.units[0].integrity==100);
    s.units[1].veteran=3;r.losses[0]={};r.losses[1].aliveMask=0;
    CHECK(SettleMission(s,r) && Valid(s) && s.sos[0].turnsLeft==2 && !Repair(s,1) && !Deploy(s,1));
    CampaignState saved=s;
    CHECK(SettleMission(s,{Rescue,true}) && !s.sos[0].active && s.units[1].integrity==60 && s.units[1].veteran==3);
    s=saved;
    for(int i=0;i<3;++i)CHECK(SettleMission(s,{M01,true}) && Valid(s));
    CHECK(s.units[1].veteran==2 && s.units[1].integrity==100);
    s=saved;s.units[1].veteran=0;
    for(int i=0;i<2;++i)CHECK(SettleMission(s,{M01,false}));
    CHECK(s.units[1].veteran==1 && s.units[1].status==Resting && !Deploy(s,1));
    CampaignState back;
    const auto json=Encode(saved);
    CHECK(Decode(json,back) && json==Encode(back));
    CHECK(!Decode(json+"x",back) && !Decode(json.substr(1),back) && !Decode("{}",back));
    saved.levels[2]=4;CHECK(!Decode(Encode(saved),back) && json==Encode(back));
    Wire w{};Pack(back,w);
    CHECK(Unpack(w,s) && s.sos[0].unitId==1 && s.levels[0]==3 && Contains(s.deployBuffs,0));
    w[1]|=1ull<<63;CHECK(!Unpack(w,s));
    CampaignState a;
    CHECK(Deploy(a,0));r={M01,false};r.losses[0]={true,false,1,0};
    CHECK(SettleMission(a,r) && Deploy(a,0) && SettleMission(a,{M01,false}) && a.units[0].integrity==51);
    CHECK(Valid(a));
    CampaignState mass;
    for(int group=0;group<2;++group){
        MissionReport wiped{M01,false};
        for(int i=group*3;i<group*3+3;++i){CHECK(Deploy(mass,i));wiped.losses[i].observed=true;}
        CHECK(SettleMission(mass,wiped) && Valid(mass));
    }
    Pack(mass,w);CHECK(Unpack(w,s) && s.sos[0].members==7 && s.sos[1].members==56);
    CHECK(SettleMission(s,{Rescue,true}) && SettleMission(s,{Rescue2,true}) && Valid(s));
    for(auto& u:s.units)CHECK(u.integrity>=60 && u.veteran==0);
}
