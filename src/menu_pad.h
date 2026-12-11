// Menu directions share the low four bits in XInput and ui::Input. A menu gesture has one axis.
#pragma once

namespace crew::menupad {
inline constexpr unsigned kUp=1,kDown=2,kLeft=4,kRight=8;

constexpr unsigned Direction(unsigned mask) noexcept {
    const unsigned vertical=mask&(kUp|kDown),horizontal=mask&(kLeft|kRight);
    if(vertical==kUp || vertical==kDown)return vertical;
    if(horizontal==kLeft || horizontal==kRight)return horizontal;
    return 0;
}

// Latch the dominant axis until it drops below the release threshold. In particular, crossing
// the diagonal or wobbling around the press threshold must not produce another key-down.
struct Stick {
    unsigned held=0;
    constexpr unsigned Read(int x,int y) noexcept {
        constexpr int press=16000,release=10000;
        if((held==kUp && y>release) || (held==kDown && y<-release) ||
           (held==kLeft && x<-release) || (held==kRight && x>release))return held;
        const int ax=x<0 ? -x : x,ay=y<0 ? -y : y;
        if(ax<=press && ay<=press)held=0;
        else if(ay>=ax)held=y>0 ? kUp : kDown;
        else held=x>0 ? kRight : kLeft;
        return held;
    }
};
}  // namespace crew::menupad
