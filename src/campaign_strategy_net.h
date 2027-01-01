#pragma once
#include "campaign_strategy_logic.h"
namespace crew::campaign {
using Wire=std::uint64_t[4];
void Publish(Wire& word) noexcept;
void Receive(bool guest,const std::uint64_t* word) noexcept;
void Pack(const CampaignState& state,Wire& out) noexcept;
bool Unpack(const std::uint64_t* word,CampaignState& out) noexcept;
}
