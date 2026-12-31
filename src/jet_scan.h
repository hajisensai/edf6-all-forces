#pragma once
#include <cstdint>
namespace crew::jetscan {
struct Turn { bool close; int reach,envelope; };   // -1: not this step
constexpr unsigned kRound=12;
constexpr Turn kOrder[6]={{false,0,-1},{false,-1,0},{false,1,-1},{false,-1,1},{false,-1,2},{false,-1,3}};
constexpr Turn TurnAt(unsigned sweep,bool tracked,bool spread) noexcept {
    if(!spread)return {true,static_cast<int>(sweep%2),static_cast<int>(sweep%4)};
    if(tracked){Turn t=kOrder[sweep%6];t.close=true;return t;}
    const unsigned at=sweep%kRound;
    return at&1 ? kOrder[at/2] : Turn{true,-1,-1};
}
constexpr std::uint8_t Next(unsigned sweep,bool spread) noexcept {
    return static_cast<std::uint8_t>(spread ? (sweep+1)%kRound : sweep+1);
}
}
