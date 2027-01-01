#pragma once
#include "campaign_strategy_logic.h"
#include "npc_goal_logic.h"
namespace crew::campaign {
inline constexpr const wchar_t* Keys[]={L"EDF6/AF_PLACE_GOTEMBA",L"EDF6/AF_PLACE_HACHIOJI",L"EDF6/AF_PLACE_ODAIBA",
    L"EDF6/AF_PLACE_SHINJUKU",L"EDF6/AF_PLACE_HONMOKU",L"EDF6/AF_PLACE_FUTAKO",L"EDF6/AF_PLACE_SHINAGAWA",L"EDF6/AF_PLACE_SHINAGAWA"};
struct Snapshot {
    CampaignState state;
    std::uint64_t revision=0;
    bool guest=false,available=false;
};
Snapshot Read() noexcept;
bool Store(Snapshot& edited) noexcept;
int Probe(bool map,float& x,float& y) noexcept;
void ProbeResult() noexcept;
void ProbeStarted() noexcept;
void NewSlot() noexcept;
void LoadSlot(const wchar_t* path) noexcept;
void WrittenSlot(const wchar_t* path) noexcept;
void DeleteSlot(const wchar_t* path) noexcept;
void StartBattle() noexcept;
void EndBattle(bool cleared) noexcept;
struct Orders {
    CampaignState state;
    int groundMin=4000,groundMax=5000,airMin=7000,airMax=8000;
    int dronePercent=100,airCooldownPercent=100;
    std::uint64_t token=0;
    // Keep the five strategic roles distinct. The tactical planner has a smaller vocabulary.
    npcgoal::Kind BaseGoal(int id) const noexcept {
        using K=npcgoal::Kind;
        constexpr K kind[]={K::hold,K::advance,K::support,K::hold,K::hunt};
        if(!token || id<0 || id>=6 || !Contains(state.deployUnits,id))return K::none;
        return kind[state.units[id].defaultGoal];
    }
};
Orders CurrentOrders() noexcept;
bool ReportLoss(std::uint64_t token,int id,Loss loss) noexcept;
}
