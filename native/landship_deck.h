#pragma once
#include <array>
#include <cmath>
#include <cstddef>

namespace landship {
// Local coordinates on the supplied UV3 deck, before recentering the hull.
// The service panels replace three adjacent apertures on each deck.
constexpr float columns[3][8]={
    {-2.880f,-2.147f,-1.397f,-.662f,.638f,1.371f,2.121f,2.856f},
    {-7.600f,-6.865f,-6.115f,-5.382f,-4.082f,-3.347f,-2.597f,-1.864f},
    {1.874f,2.606f,3.357f,4.092f,5.392f,6.124f,6.874f,7.610f}};
constexpr float fore[]={168.025f,169.040f,170.170f,171.185f,172.452f,173.468f,174.595f,175.611f,
                        176.773f,177.789f,178.912f,179.927f,181.239f,182.254f,183.382f,184.398f};
constexpr float aft[]={-154.342f,-153.326f,-152.203f,-151.188f,-149.876f,-148.861f,-147.733f,-146.718f};
constexpr float bowY[]={29.431f,29.428f,29.424f,29.422f,29.414f,29.411f,29.406f,29.404f,
                        29.396f,29.394f,29.387f,29.385f,29.382f,29.380f,29.369f,29.367f};
constexpr float aftY[]={29.112f,29.109f,29.103f,29.101f,29.098f,29.095f,29.085f,29.082f};
constexpr float deckZ(int row) noexcept { return (row<16?fore[row]:aft[row%8])-28.28719f; }
constexpr float deckY(int row) noexcept { return (row<16?bowY[row]:aftY[row%8])+.048125f-152.965f; }
struct Port { int row; float x; };
constexpr auto Ports() noexcept {
    std::array<Port,247> out{};
    int n=0;
    for(int row=0;row<32;++row)for(int j=0;j<8;++j) {
        if(((row==13 || row==29) && j>=1 && j<=3) || (row==21 && j>=4 && j<=6))continue;
        out[n++]={row,columns[row<16?0:row<24?1:2][j]};
    }
    return out;
}
inline constexpr auto ports=Ports();
static_assert(ports[246].row==31);
struct Deck {
    unsigned at[ports.size()]{};
    bool used[ports.size()]{};
    unsigned next=0,shots=0;
    int Take(unsigned tick) noexcept {
        for(unsigned n=0;n<ports.size();++n) {
            const unsigned i=next;
            next=(next+63u)%247u; // coprime stride, alternate ends of the hull
            if(used[i] && tick-at[i]<10800u+(i%9u)*60u)continue;
            used[i]=true;at[i]=tick;++shots;
            return static_cast<int>(i);
        }
        return -1;
    }
};
}
