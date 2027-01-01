#include "campaign_strategy_net.h"
namespace crew::campaign {
// All fields are bounded before use. Never transmit a native struct, wallet or save path.
void Pack(const CampaignState& s,Wire& w) noexcept {
    w[0]=1;
    auto push=[&](unsigned n,unsigned x){w[0]=(w[0]<<n)|x;};
    push(3,s.selected);push(3,unsigned(s.clearedMainMask));push(2,unsigned(s.clearedSideMask));
    push(7,s.theaterControl[0]);
    for(auto l:s.levels)push(2,l);
    for(auto x:s.deployUnits)push(3,x&7);
    for(auto x:s.deployBuffs)push(3,x&7);
    for(auto a:s.sos){push(3,a.unitId&7);push(2,a.turnsLeft);push(6,a.members);}
    for(int i=0;i<6;++i){
        const Unit& u=s.units[i];
        const unsigned v=u.integrity|(unsigned(u.aliveSlotMask)<<7)|(unsigned(u.defaultGoal)<<13)
            |(unsigned(u.veteran)<<16)|(unsigned(u.restTurnsLeft)<<18)|(unsigned(u.status)<<20);
        if(i%2)w[1+i/2]|=std::uint64_t(v)<<32;
        else w[1+i/2]=v;
    }
}
bool Unpack(const std::uint64_t* w,CampaignState& out) noexcept {
    if(!w)return false;
    CampaignState s;
    auto bits=w[0];
    auto pop=[&](unsigned n){Byte x=Byte(bits&((1u<<n)-1));bits>>=n;return x;};
    auto id=[&](){Byte x=pop(3);return x==7?Empty:x;};
    for(int i=1;i>=0;--i){
        auto& a=s.sos[i];a.members=pop(6);a.turnsLeft=pop(2);a.unitId=id();a.active=Byte(a.unitId!=Empty);
    }
    for(int i=1;i>=0;--i)s.deployBuffs[i]=id();
    for(int i=2;i>=0;--i)s.deployUnits[i]=id();
    for(int i=4;i>=0;--i)s.levels[i]=pop(2);
    s.theaterControl[0]=pop(7);s.clearedSideMask=pop(2);s.clearedMainMask=pop(3);s.selected=pop(3);
    for(int i=0;i<6;++i){
        auto& u=s.units[i];
        const unsigned v=unsigned(w[1+i/2]>>((i%2)*32));
        if(v>>22)return false;
        u.integrity=Byte(v&127);u.aliveSlotMask=Byte((v>>7)&63);u.defaultGoal=Byte((v>>13)&7);
        u.veteran=Byte((v>>16)&3);u.restTurnsLeft=Byte((v>>18)&3);u.status=Byte(v>>20);
    }
    if(bits!=1 || !Valid(s))return false;
    out=s;return true;
}
}
