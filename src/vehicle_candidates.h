#pragma once
#include <cstddef>
#include <cstdint>

namespace tactic {
// Keep the same slot order as an unsorted list replacing its first
// maximum. In particular, admitting a new point never reorders ties.
// Only a walk exceeding N finite candidates needs the tournament tree.
template<std::size_t N> struct VehicleCandidates {
    static_assert(N>=2 && N<=256 && (N&(N-1))==0);
    struct Item { const unsigned char* obj;float score; };
    Item items[N];
    std::size_t count=0;
    std::uint8_t winner[2*N];
    bool fullIndex=false;

    void Join(std::size_t i) noexcept {
        const auto left=winner[2*i],right=winner[2*i+1];
        winner[i]=items[left].score<items[right].score ? right : left;
    }
    void Consider(const unsigned char* obj,float score) noexcept {
        if(count<N){items[count++]={obj,score};return;}
        if(!fullIndex) {
            for(std::size_t i=0;i<N;++i)winner[N+i]=static_cast<std::uint8_t>(i);
            for(std::size_t i=N-1;i;--i)Join(i);
            fullIndex=true;
        }
        const auto slot=winner[1];
        if(score>=items[slot].score)return;
        items[slot]={obj,score};
        for(std::size_t i=(N+slot)/2;i;i/=2)Join(i);
    }
};
} // namespace tactic
