#pragma once
#include <cstdint>
namespace crew::jetscan {
struct Turn { bool close; int reach,envelope; };   // -1: not this step
constexpr unsigned kRound=12;
constexpr Turn kOrder[6]={{false,0,-1},{false,-1,0},{false,1,-1},{false,-1,1},{false,-1,2},{false,-1,3}};
constexpr Turn Next(std::uint8_t& sweep,std::uint8_t& cursor,bool tracked,bool spread) noexcept {
    const unsigned step=sweep++;
    if(!spread)return {true,static_cast<int>(step%2),static_cast<int>(step%4)};
    // Keep the old phase for switching spread off. Only parity sets the close cadence.
    sweep=static_cast<std::uint8_t>((step+1)%kRound);
    if(!tracked && !(step&1))return {true,-1,-1};
    Turn t=kOrder[cursor];
    cursor=static_cast<std::uint8_t>((cursor+1)%6);
    t.close=tracked;
    return t;
}
}
