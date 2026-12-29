#pragma once
// The plugin screens' stock-style skin (2026-11-29 「ui风格换成原版风格吧。并且支持根据任务调整颜色，bgm之类的」;
// docs/re/armory-re.md §7, docs/re/worldmap-select-re.md §12.2): one table for the 整备 screen (armory_skin.h), the
// shared bars (ui_chrome_logic.h) and the world map select (worldmap.cpp), indexed by the stock's colour set 0 / 1 / 2
// and its background layer 0..3, both from the mission's MissionList column 7 (ThemeOf). Pure (no D3D, no game memory):
// tests/ui_skin_logic_test.cpp checks the mapping, the palette, the texture table and the slicing.
//  - The pieces (Piece) are the stock UI's own textures, read from the player's Root.cpk by the installer
//    (tools/ui_skin.py: kTextures, the same list) into Mods/Plugins/EDF6VehicleCrew.uiskin.bin and drawn by src/ui_skin.cpp
//    as 9-slice (window, cell) or 3-slice (button, cursor) quads (Slice). No hand-drawn stand-in: a missing file is logged
//    once and the pieces are not drawn (an installation without it is broken, CLAUDE.md 「不做兼容层」).
//  - Geometry (Geometry) is measured from the textures' alpha (docs/re/armory-re.md §7: the bounding boxes); the stock
//    builds its buttons from a mesh over these textures, so the 3-slice of a whole row is this plugin's approximation.
#include <cstdint>

namespace crew::uiskin {

constexpr int kSets=3, kLayers=4;

// ---- the mission's look -----------------------------------------------------------------------------------------------
// Column 7 of the mission's MissionList row (0xE0950(GS+0x130, row, 7)): the background layer HUiBG shows (0x93F750
// indexes its four layers by it, unchecked) and, through 0x840A30, the colour set of the stock windows (3 is the
// alien-base look, which the stock draws with the B set). Out of 0..3 (an unread or a malformed row): the default look.
struct Theme {
    int set=0;   // 0 base (blue / green), 1 B (olive / amber), 2 C (green / orange)
    int bg=0;    // HUiBG layer 0..3
};
constexpr Theme ThemeOf(int column7) noexcept {
    if(column7<0 || column7>=kLayers)return Theme{};
    return Theme{column7>=3 ? 1 : column7,column7};
}
constexpr int SetOf(int set) noexcept { return set<0 || set>=kSets ? 0 : set; }

// The look the screens are built with now (UI thread: set from the cursor's / the current mission's row before a view is
// built; the render thread reads what was copied into the view, never this).
inline Theme& Current() noexcept {
    static Theme t;
    return t;
}

// ---- inks (the same on every set: the stock's text is light on its dark windows) --------------------------------------
constexpr std::uint32_t kInk=0xFFEDE6D2u, kInkDim=0xFF9A927Cu, kInkDark=0xFF26221Au, kInkLocked=0xFF7A735Fu;
constexpr std::uint32_t kCursorBar=0xFFFF8C00u;   // the stock cursor's orange bar (Cursor01: (255, 140, 0) on every set)

// ---- palette (0xAARRGGBB) per colour set: the flat parts the textures do not cover -----------------------------------
struct Palette {
    std::uint32_t panel, panelEdge;    // a window's body / its edge line (Window9_Common's)
    std::uint32_t row, rowEdge;        // a cell's body / edge (WeaponSel_CellBase01's)
    std::uint32_t accent;              // the focused button's colour (button02_main row 1)
    std::uint32_t button;              // the normal button's body (row 0)
    std::uint32_t barTop, barBottom, barInk;   // the top bar's gradient and its text
    std::uint32_t footBase, footEdge;  // the bottom bar and its top line
};
constexpr Palette PaletteOf(int set) noexcept {
    switch(SetOf(set)) {
    case 1: return Palette{0xB1000000u,0xFFB8B97Au,0x57170B00u,0xFF6E6C43u,0xFFCA884Au,0xFF888241u,
                           0xF0605A30u,0xF0302C14u,kInk,0xF0141208u,0xFF6E6C43u};
    case 2: return Palette{0xB1000B00u,0xFF60AD62u,0x6A000C00u,0xFF005925u,0xFFFF8F07u,0xFF037267u,
                           0xF0104A2Au,0xF0062012u,kInk,0xF0040C06u,0xFF005925u};
    default: return Palette{0x970F1015u,0xFFC9C9C9u,0x7941444Fu,0xFFC9C9C9u,0xFF06954Du,0xFF2C6284u,
                            0xF0203848u,0xF0101820u,kInk,0xF00C1014u,0xFF41444Fu};
    }
}
// The screen's opaque base under a plugin screen that covers HUiBG (the world map's ocean, the 整備 screen while the
// stock select under it is not to show): a dark tone of the mission's background layer.
constexpr std::uint32_t ScreenBase(int bg) noexcept {
    return bg==1 ? 0xFF1A1A12u : bg==2 ? 0xFF0A140Cu : bg==3 ? 0xFF14141Au : 0xFF0E1620u;
}

// The set's accent as the plugin pages use it: `Bright` fills the one primary action (dark words on it) and edges what is
// picked, `Picked` fills what is picked (light words). Told apart at a glance and both at least 4.5:1 with their words
// (tests/armory_walk_test.cpp).
constexpr std::uint32_t Bright(int set) noexcept {
    const std::uint32_t c=PaletteOf(set).accent;
    const std::uint32_t r=(c>>16)&0xFF,g=(c>>8)&0xFF,b=c&0xFF;
    const std::uint32_t top=r>g ? (r>b ? r : b) : (g>b ? g : b);
    constexpr std::uint32_t kTop=0xC4;
    return top>=kTop || !top ? c : 0xFF000000u|(r*kTop/top)<<16|(g*kTop/top)<<8|(b*kTop/top);
}
constexpr std::uint32_t Picked(int set,int bg) noexcept {
    const std::uint32_t a=PaletteOf(set).accent,b=ScreenBase(bg);
    std::uint32_t out=0xFF000000u;
    for(int s=0;s<24;s+=8)out|=((((a>>s)&0xFF)*42+((b>>s)&0xFF)*58)/100)<<s;
    return out;
}

// ---- the stock textures ----------------------------------------------------------------------------------------------
enum class Piece : std::uint8_t { none, window, button, cursor, cell };
constexpr int kPieces=4;   // window .. cell
enum class State : std::uint8_t { normal, focus, press, disable };

// Root.cpk UI/<rab> holding <file> (an uncompressed 32-bit DDS, mip 0 used), per piece and set: tools/ui_skin.py reads
// exactly these (tests/ui_skin_logic_test.cpp checks the two lists match).
struct TextureName { const char* rab; const char* file; };
constexpr TextureName kTextures[kPieces*kSets]={
    {"WINDOW09_COMMON.RAB","Window9_Common.dds"},{"WINDOW09_COMMON.B.RAB","Window9_Common.b.DDS"},
    {"WINDOW09_COMMON.C.RAB","Window9_Common.c.DDS"},
    {"BUTTON02_MAIN.RAB","button02_main.dds"},{"BUTTON02_MAIN.B.RAB","edf6_button02_main_b.DDS"},
    {"BUTTON02_MAIN.C.RAB","edf6_button02_main_c.DDS"},
    {"CURSOR01.RAB","Cursor01.dds"},{"CURSOR01.B.RAB","Cursor01.b.DDS"},{"CURSOR01.C.RAB","Cursor01.DDS"},
    {"WEAPONSEL_CELLBASE.RAB","WeaponSel_CellBase01.dds"},{"WEAPONSEL_CELLBASE.B.RAB","WeaponSel_CellBase01_b.DDS"},
    {"WEAPONSEL_CELLBASE.C.RAB","WeaponSel_CellBase01_c.DDS"},
};
constexpr int TextureIndex(Piece p,int set) noexcept {
    return p==Piece::none ? -1 : (static_cast<int>(p)-1)*kSets+SetOf(set);
}

// Where a piece is in its texture (pixels): the texture's size, the first state row's rectangle, the step to the next
// state (0: one state), the edges kept unscaled (9-slice) or scaled with the height (3-slice: only left / right).
struct Geometry {
    int w,h;
    float x0,y0,x1,y1;
    float rowStep;
    float left,top,right,bottom;
    bool nine;
};
constexpr Geometry GeometryOf(Piece p,int set) noexcept {
    const bool base=SetOf(set)==0;
    switch(p) {
    // 360 x 270, one framed window: the edge line at x 0 / y 0, the cut top-left corner ~35, the left gap ~24
    case Piece::window: return Geometry{360,270,0,0,360,270,0,40,20,20,20,true};
    // base 630 x 240 (4 rows of 60: bracket bars 16..80, the body fading out by ~548); B / C 662 x 216 (4 rows of 54: the
    // slanted head 48..120, the body, the hook cap ~550..576)
    case Piece::button:
        return base ? Geometry{630,240,16,3,548,57,60,64,0,120,0,false}
                    : Geometry{662,216,48,3,576,51,54,72,0,26,0,false};
    // 644 x 48: the orange bar 0..8 and the gradient body to ~388 (the thin frame to 642 is left out)
    case Piece::cursor: return Geometry{644,48,0,2,390,43,0,12,0,4,0,false};
    // 355 x 41: the cell's body 0..266 (the two squares after it are left out)
    case Piece::cell: return Geometry{355,41,0,0,266,41,0,4,4,4,4,true};
    default: return Geometry{1,1,0,0,0,0,0,0,0,0,0,false};
    }
}

struct Rect { float x0=0,y0=0,x1=0,y1=0; };
// A part of a piece over the screen (design units) and its texture coordinates (0..1).
struct Slice { float x0,y0,x1,y1,u0,v0,u1,v1; };

// `p` in state `s` over `r`: up to 9 slices (out), how many. 9-slice: the edges at their texture size (shrunk evenly
// when `r` is smaller than both together), the middle stretched; 3-slice: the whole height scaled to `r`'s, the left /
// right ends with it (shrunk evenly when they meet), the middle stretched across. A state past the piece's rows: row 0.
inline int Slices(Piece p,int set,State s,const Rect& r,Slice* out) noexcept {
    if(p==Piece::none || !(r.x1>r.x0) || !(r.y1>r.y0))return 0;
    const Geometry g=GeometryOf(p,set);
    const int row=static_cast<int>(s);
    const float dy=g.rowStep>0 && (row+1)*g.rowStep<=static_cast<float>(g.h) ? g.rowStep*static_cast<float>(row) : 0.f;
    const float sx[4]={g.x0,g.x0+g.left,g.x1-g.right,g.x1};
    float sy[4]={g.y0+dy,g.y0+dy+g.top,g.y1+dy-g.bottom,g.y1+dy};
    const float destW=r.x1-r.x0, destH=r.y1-r.y0;
    float l=g.left,rt=g.right,t=g.top,b=g.bottom;
    if(!g.nine) {
        const float k=destH/(g.y1-g.y0);
        l*=k;rt*=k;t=0;b=0;
        sy[1]=sy[0];sy[2]=sy[3];
    }
    if(l+rt>destW){const float k=destW/(l+rt);l*=k;rt*=k;}
    if(t+b>destH){const float k=destH/(t+b);t*=k;b*=k;}
    const float dx[4]={r.x0,r.x0+l,r.x1-rt,r.x1};
    const float dyy[4]={r.y0,r.y0+t,r.y1-b,r.y1};
    const float tw=static_cast<float>(g.w), th=static_cast<float>(g.h);
    int n=0;
    for(int j=0;j<3;++j)
        for(int i=0;i<3;++i) {
            if(!(dx[i+1]>dx[i]) || !(dyy[j+1]>dyy[j]))continue;
            out[n++]=Slice{dx[i],dyy[j],dx[i+1],dyy[j+1],sx[i]/tw,sy[j]/th,sx[i+1]/tw,sy[j+1]/th};
        }
    return n;
}

// ---- the installed file (tools/ui_skin.py writes it, src/ui_skin.cpp reads it) ---------------------------------------
// "EDUS", u32 format, u32 count, then per texture: char name[48] (the kTextures file name), u32 w, u32 h, u32 offset
// (from the file's start) of w * h BGRA words (0xAARRGGBB, straight alpha), in kTextures' order.
constexpr char kFile[]="EDF6VehicleCrew.uiskin.bin";
constexpr std::uint32_t kMagic=0x53554445u;   // "EDUS" little-endian
constexpr std::uint32_t kFormat=1;
constexpr int kNameBytes=48;
constexpr int kHeaderBytes=12, kEntryBytes=kNameBytes+12;

}  // namespace crew::uiskin
