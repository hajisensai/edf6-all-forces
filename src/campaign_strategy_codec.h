#pragma once
#include "campaign_strategy_logic.h"
#include <charconv>
#include <string>
#include <string_view>

namespace crew::campaign {
// Canonical schema. Fixed field order and exact arity; no struct padding or native byte order on disk.
template<class IO> void Fields(IO& io,CampaignState& s){
    io("{\"schemaVersion\":",s.schemaVersion);io(",\"supplies\":",s.supplies);io(",\"samples\":",s.samples);
    io(",\"clearedMainMask\":",s.clearedMainMask);io(",\"clearedSideMask\":",s.clearedSideMask);
    auto array=[&](const char* key,auto& a){
        bool first=true;
        for(auto& v:a){io(first?key:",",v);first=false;}
    };
    array(",\"theaterControl\":[",s.theaterControl);
    array("],\"levels\":[",s.levels);
    array("],\"deployUnits\":[",s.deployUnits);
    array("],\"deployBuffs\":[",s.deployBuffs);
    for(auto& u:s.units){
        io(&u==s.units?"],\"units\":[[":"],[",u.id);io(",",u.integrity);io(",",u.veteran);
        io(",",u.status);io(",",u.restTurnsLeft);io(",",u.defaultGoal);io(",",u.sorties);io(",",u.kills);io(",",u.aliveSlotMask);
    }
    for(auto& a:s.sos){
        io(&a==s.sos?"]],\"sos\":[[":"],[",a.active);io(",",a.unitId);io(",",a.placeIndex);io(",",a.turnsLeft);io(",",a.members);
    }
    io("]],\"selected\":",s.selected);
}
inline std::string Encode(CampaignState s){
    std::string out;
    auto put=[&](const char* key,auto v){out+=key;out+=std::to_string(v);};
    Fields(put,s);
    return out+"}";
}
inline bool Decode(std::string_view in,CampaignState& target) noexcept {
    CampaignState s;
    bool ok=true;
    auto get=[&](std::string_view key,auto& v){
        if(!ok || in.substr(0,key.size())!=key){ok=false;return;}
        in.remove_prefix(key.size());
        const auto r=std::from_chars(in.data(),in.data()+in.size(),v);
        if(r.ec!=std::errc{} || (r.ptr-in.data()>1 && in.front()=='0')){ok=false;return;}
        in.remove_prefix(static_cast<std::size_t>(r.ptr-in.data()));
    };
    Fields(get,s);
    if(!ok || in!="}" || !Valid(s))return false;
    target=s;return true;
}
}
