// Isolated native subsystem tests have no campaign, its objects or a room.
#include "../src/campaign_field.h"
#include "../src/support_net.h"
namespace crew {
std::uint64_t SubmitCampaignPlan(const SupportPlan&) noexcept {return 0;}
namespace campaign {
Orders CurrentOrders() noexcept {return {};}
void ShiftField(const float*) noexcept {}
void LeftField(const void*) noexcept {}
bool DefaultGoal(const void*,const float*,npcgoal::Base&) noexcept {return false;}
bool CanRally(const void*) noexcept {return false;}
bool Rally(const void*,const void*) noexcept {return false;}
}
}
