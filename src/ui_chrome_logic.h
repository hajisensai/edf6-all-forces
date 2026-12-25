#pragma once
// The plugin screens' shared top / bottom bars and the stock frame's hiding (src/ui_chrome.h; docs/plans/plan-2026-11-28-
// armory-redesign.md §2 「外框重做」, docs/re/worldmap-select-re.md §11.3). Pure: no D3D, no game memory, so the offline test
// (tests/ui_chrome_logic_test.cpp) checks the geometry and the hiding rule. Design space 1920 x 1080 (the stock UI's).
#include <cstdint>
#include "ui_skin_logic.h"

namespace crew::uichrome {

constexpr float kWidth=1920.0f, kHeight=1080.0f;
constexpr float kSide=48.0f;   // the bars' left / right padding (design: padding 0 48px)

// ---- palette (0xAARRGGBB) --------------------------------------------------------------------------------------------
// The bars' colours follow the mission's colour set: uiskin::PaletteOf(set) barTop / barBottom / barInk, footBase /
// footEdge (src/ui_skin_logic.h, the one skin table). The key caps' inks are the same on every set.
constexpr std::uint32_t kPadFill=0xFFEDE6D2u, kPadInk=0xFF26221Au;   // .key: a round pad button
constexpr std::uint32_t kKbdEdge=0xFFB5AC93u, kKbdInk=0xFFEDE6D2u;   // .kbd: a keyboard key's frame
constexpr std::uint32_t kLabelInk=0xFFEDE6D2u;

// ---- top bar ----------------------------------------------------------------------------------------------------------
// hub: 出击准备 (Main board: 96 tall, the subtitle under the title); map: 选关 (Map board: 80 tall, the subtitle after it).
enum class TopKind : unsigned char { hub, map };
struct TopMetrics { float height, titleSize, subSize, rightSize, subGap; bool stacked; };
constexpr TopMetrics Top(TopKind k) noexcept {
    return k==TopKind::hub ? TopMetrics{96.0f,36.0f,16.0f,24.0f,0.0f,true}
                           : TopMetrics{80.0f,32.0f,18.0f,24.0f,20.0f,false};
}
// Where the three texts go, from their measured sizes (design units; 0 x 0: absent). Each y is the line's top.
struct TopPlaced { float titleX,titleY,subX,subY,rightX,rightY,rightMaxW; };
constexpr TopPlaced LayOutTop(TopKind k,float titleW,float titleH,float subW,float subH,float rightH) noexcept {
    const TopMetrics m=Top(k);
    TopPlaced p{};
    p.titleX=kSide;
    float leftW=titleW;
    if(m.stacked) {
        const float total=titleH+subH;
        p.titleY=(m.height-total)/2;
        p.subX=kSide;
        p.subY=p.titleY+titleH;
        if(subW>leftW)leftW=subW;
    } else {
        p.titleY=(m.height-titleH)/2;
        p.subX=kSide+titleW+(subW>0 ? m.subGap : 0.0f);
        p.subY=(m.height-subH)/2;
        leftW=titleW+(subW>0 ? m.subGap+subW : 0.0f);
    }
    p.rightX=kWidth-kSide;   // the right text's right edge
    p.rightY=(m.height-rightH)/2;
    const float room=kWidth-2*kSide-leftW-32.0f;
    p.rightMaxW=room>0 ? room : 0.0f;
    return p;
}

// ---- bottom bar (the design's footer: 64 tall, at most a handful of keys, some pushed to the right end) ------------
constexpr float kFootHeight=64.0f, kFootEdgeWidth=2.0f;
constexpr float kFootTop=kHeight-kFootHeight;
constexpr float kFootCentre=kFootTop+kFootEdgeWidth+(kFootHeight-kFootEdgeWidth)/2;
constexpr float kPadSize=34.0f, kKbdHeight=30.0f, kKbdBorder=2.0f, kPieceInset=8.0f;
constexpr float kPieceGap=10.0f, kItemGap=36.0f;
constexpr float kPadTextSize=18.0f, kKbdTextSize=16.0f, kLabelSize=20.0f;
constexpr int kMostKeys=8;

// One hint: up to two pad buttons (round), up to two keyboard keys (framed), what they do. `right`: in the group at the
// bar's right end (the design's 返回 after the spacer). Null / empty strings are absent. `ink`: the label's colour
// (0: kLabelInk; a warning's own), `bold` its weight.
struct Key {
    const wchar_t* pad[2]{};
    const wchar_t* kbd[2]{};
    const wchar_t* label=nullptr;
    bool right=false;
    std::uint32_t ink=0;
    bool bold=false;
};
// A key from its pieces (the pages' own lists: pad buttons, keyboard keys, what they do).
constexpr Key Caps(const wchar_t* label,const wchar_t* pad0,const wchar_t* pad1,const wchar_t* kbd0,const wchar_t* kbd1,
                   bool right=false) noexcept {
    return Key{{pad0,pad1},{kbd0,kbd1},label,right};
}
// The measured widths of a key's texts (design units; ignored where the Key's string is null).
struct Measured { float pad[2]{}, kbd[2]{}, label=0.0f; };
struct Span { float x0=0.0f,x1=0.0f; };
struct Placed {
    Span pad[2], kbd[2];
    float labelX=0.0f;
    Span whole;
    bool shown=false;
};

// A pad button / keyboard key: its text with the inset each side, never narrower than it is tall.
constexpr float PadWidth(float textW) noexcept { return textW+2*kPieceInset>kPadSize ? textW+2*kPieceInset : kPadSize; }
constexpr float KbdWidth(float textW) noexcept { return textW+2*kPieceInset>kPadSize ? textW+2*kPieceInset : kPadSize; }

constexpr bool Present(const wchar_t* s) noexcept { return s && *s; }

inline float ItemWidth(const Key& k,const Measured& m) noexcept {
    float w=0.0f;
    int pieces=0;
    for(int i=0;i<2;++i)if(Present(k.pad[i])){w+=PadWidth(m.pad[i]);++pieces;}
    for(int i=0;i<2;++i)if(Present(k.kbd[i])){w+=KbdWidth(m.kbd[i]);++pieces;}
    if(Present(k.label)){w+=m.label;++pieces;}
    return pieces>1 ? w+kPieceGap*static_cast<float>(pieces-1) : w;
}

// Places `n` keys (at most kMostKeys): the left group from the left padding in order, the right group ending at the
// right padding in order. When they do not fit side by side (kItemGap between groups too), keys are left out: the left
// group's last first, then the right group's first. Returns the keys shown.
inline int LayOutBottom(const Key* keys,const Measured* measured,int n,Placed* out) noexcept {
    if(n>kMostKeys)n=kMostKeys;
    if(n<0)n=0;
    float width[kMostKeys]{};
    bool shown[kMostKeys]{};
    for(int i=0;i<n;++i){width[i]=ItemWidth(keys[i],measured[i]);shown[i]=true;out[i]=Placed{};}
    const auto total=[&]() noexcept {
        float t=0.0f;
        int count=0;
        for(int i=0;i<n;++i)if(shown[i]){t+=width[i];++count;}
        return count>1 ? t+kItemGap*static_cast<float>(count-1) : t;
    };
    const float room=kWidth-2*kSide;
    while(total()>room) {
        int drop=-1;
        for(int i=n-1;i>=0;--i)if(shown[i] && !keys[i].right){drop=i;break;}
        if(drop<0)for(int i=0;i<n;++i)if(shown[i]){drop=i;break;}
        if(drop<0)break;
        shown[drop]=false;
    }
    float rightW=0.0f;
    int rightCount=0;
    for(int i=0;i<n;++i)if(shown[i] && keys[i].right){rightW+=width[i];++rightCount;}
    if(rightCount>1)rightW+=kItemGap*static_cast<float>(rightCount-1);
    float left=kSide, right=kWidth-kSide-rightW;
    int count=0;
    for(int i=0;i<n;++i) {
        if(!shown[i])continue;
        const Key& k=keys[i];
        const Measured& m=measured[i];
        float& x=k.right ? right : left;
        Placed& p=out[i];
        p.shown=true;
        p.whole.x0=x;
        bool first=true;
        const auto piece=[&](Span& s,float w) noexcept {
            if(!first)x+=kPieceGap;
            first=false;
            s.x0=x;s.x1=x+w;x+=w;
        };
        for(int j=0;j<2;++j)if(Present(k.pad[j]))piece(p.pad[j],PadWidth(m.pad[j]));
        for(int j=0;j<2;++j)if(Present(k.kbd[j]))piece(p.kbd[j],KbdWidth(m.kbd[j]));
        if(Present(k.label)) {
            Span s;
            piece(s,m.label);
            p.labelX=s.x0;
        }
        p.whole.x1=x;
        x+=kItemGap;
        ++count;
    }
    return count;
}

// ---- the stock frame's hiding (HUiMainFrame, docs/re/worldmap-select-re.md §11.3) -------------------------------------
// The frame is drawn once a frame (one object: MAINSCRIPT HQMain's g_main_frame). A plugin screen that painted the
// whole screen marks the frame's next draw as hidden; that draw is the one of this frame when the frame is drawn after
// the plugin screen, of the next frame when before (at most one frame late either way, and nothing hidden once the
// plugin screen stops painting). Render thread only (every UI Draw runs there).
struct FrameCover {
    unsigned draws=0;        // frame draws so far
    unsigned coveredFor=0;   // the draw a plugin screen covers (valid when `marked`)
    bool marked=false;
};
inline void Cover(FrameCover& c) noexcept { c.coveredFor=c.draws+1;c.marked=true; }
// The frame is about to draw: true when it must not.
inline bool DrawHidden(FrameCover& c) noexcept {
    ++c.draws;
    if(!c.marked || c.coveredFor!=c.draws)return false;
    return true;
}

}  // namespace crew::uichrome
