// The plugin screens' stock-style skin table (src/ui_skin_logic.h), offline: column 7 to the look, the palette per set,
// the texture table, and the slicing (inside the target, covering it, texture coordinates inside the piece's row).
#include "../src/ui_skin_logic.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
using namespace crew::uiskin;
bool Near(float a,float b) { return std::fabs(a-b)<0.01f; }
float Area(const Slice* s,int n) {
    float a=0;
    for(int i=0;i<n;++i)a+=(s[i].x1-s[i].x0)*(s[i].y1-s[i].y0);
    return a;
}
}  // namespace

int main() {
    // column 7: the layer as it is, the set 0 / 1 / 2 / 1 (the alien-base layer uses the B windows), out of range: default
    Check(ThemeOf(0).set==0 && ThemeOf(0).bg==0,"col7 0: base set, layer 0");
    Check(ThemeOf(1).set==1 && ThemeOf(1).bg==1,"col7 1: B set, layer 1");
    Check(ThemeOf(2).set==2 && ThemeOf(2).bg==2,"col7 2: C set, layer 2");
    Check(ThemeOf(3).set==1 && ThemeOf(3).bg==3,"col7 3: B set, layer 3");
    Check(ThemeOf(-1).set==0 && ThemeOf(-1).bg==0 && ThemeOf(4).set==0 && ThemeOf(4).bg==0 && ThemeOf(99).bg==0,
          "col7 out of 0..3: the default look (0x93F750 does not check it)");
    Check(SetOf(-1)==0 && SetOf(3)==0 && SetOf(2)==2,"a set past 0..2 is the base set");

    // palette: each set its own, opaque inks, the textures' measured colours
    Check(PaletteOf(0).accent==0xFF06954Du,"base focus green (button02_main row 1)");
    Check(PaletteOf(1).panelEdge==0xFFB8B97Au && PaletteOf(2).panelEdge==0xFF60AD62u,"B / C window edges");
    for(int a=0;a<kSets;++a) {
        Check((PaletteOf(a).barInk>>24)==0xFF && (PaletteOf(a).panelEdge>>24)==0xFF,"inks and edges opaque");
        Check((PaletteOf(a).panel>>24)<0xFF,"windows let the background through (HUiBG shows)");
        for(int b=a+1;b<kSets;++b)
            Check(PaletteOf(a).accent!=PaletteOf(b).accent && PaletteOf(a).panelEdge!=PaletteOf(b).panelEdge &&
                  PaletteOf(a).barTop!=PaletteOf(b).barTop,"every set its own colours");
    }
    Check(PaletteOf(7).accent==PaletteOf(0).accent,"an unknown set: the base palette");
    for(int a=0;a<kLayers;++a) {
        Check((ScreenBase(a)>>24)==0xFF,"screen base opaque");
        for(int b=a+1;b<kLayers;++b)Check(ScreenBase(a)!=ScreenBase(b),"every layer its own base");
    }

    // texture table: one per piece and set, distinct, in piece-major order
    for(int i=0;i<kPieces*kSets;++i) {
        Check(kTextures[i].rab && kTextures[i].file && std::strlen(kTextures[i].file)<static_cast<std::size_t>(kNameBytes),
              "texture names fit the file's name field");
        for(int j=i+1;j<kPieces*kSets;++j)Check(std::strcmp(kTextures[i].rab,kTextures[j].rab)!=0,"one RAB per texture");
    }
    Check(TextureIndex(Piece::window,0)==0 && TextureIndex(Piece::cell,2)==11 && TextureIndex(Piece::button,1)==4 &&
          TextureIndex(Piece::none,0)==-1,"texture index piece-major");
    Check(std::strcmp(kTextures[TextureIndex(Piece::cursor,2)].file,"Cursor01.DDS")==0,"set C's cursor is CURSOR01.C.RAB's");
    Check(kMagic==('E'|('D'<<8)|('U'<<16)|(static_cast<std::uint32_t>('S')<<24)),"magic reads EDUS");

    // geometry: every piece's rectangle inside its texture, its rows too, edges inside the rectangle
    const Piece pieces[kPieces]={Piece::window,Piece::button,Piece::cursor,Piece::cell};
    for(Piece p:pieces)
        for(int s=0;s<kSets;++s) {
            const Geometry g=GeometryOf(p,s);
            Check(g.x0>=0 && g.y0>=0 && g.x1<=g.w && g.y1<=g.h && g.x1>g.x0 && g.y1>g.y0,"piece inside its texture");
            Check(g.rowStep==0 || g.y1+3*g.rowStep<=g.h+0.01f,"four state rows inside the texture");
            Check(g.left+g.right<g.x1-g.x0 && g.top+g.bottom<=g.y1-g.y0,"edges leave a middle");
        }

    Slice sl[9];
    // a window: nine slices tiling the target exactly, the corners at texture size
    {
        const Rect r{100,100,700,600};
        const int n=Slices(Piece::window,1,State::normal,r,sl);
        Check(n==9,"a big window: nine slices");
        Check(Near(Area(sl,n),600.f*500.f),"the slices tile the window");
        Check(Near(sl[0].x1-sl[0].x0,40.f) && Near(sl[0].y1-sl[0].y0,20.f),"the top-left corner at texture size");
        Check(Near(sl[0].u0,0.f) && Near(sl[8].u1,1.f) && Near(sl[8].v1,1.f),"corners map the texture's corners");
        for(int i=0;i<n;++i)
            Check(sl[i].x0>=r.x0 && sl[i].x1<=r.x1 && sl[i].y0>=r.y0 && sl[i].y1<=r.y1,"slices inside the target");
    }
    // a window smaller than its edges: the edges shrink, still tiling it
    {
        const Rect r{0,0,30,20};
        const int n=Slices(Piece::window,0,State::normal,r,sl);
        Check(n>0 && Near(Area(sl,n),600.f),"a tiny window still tiled");
    }
    // a button: three slices, the ends scaled with the height, each state its own row
    {
        const Rect r{200,200,600,254};
        for(int s=0;s<kSets;++s) {
            const Geometry g=GeometryOf(Piece::button,s);
            const int n=Slices(Piece::button,s,State::normal,r,sl);
            Check(n==3,"a button: three slices");
            Check(Near(Area(sl,n),400.f*54.f),"the slices tile the button");
            const float k=54.f/(g.y1-g.y0);
            Check(Near(sl[0].x1-sl[0].x0,g.left*k),"the left end scaled with the height");
            Check(Near(sl[0].v0*g.h,g.y0) && Near(sl[0].v1*g.h,g.y1),"normal: row 0");
            Slice f[9];
            Slices(Piece::button,s,State::focus,r,f);
            Check(Near(f[0].v0*g.h,g.y0+g.rowStep),"focus: row 1");
            Slices(Piece::button,s,State::disable,r,f);
            Check(Near(f[0].v1*g.h,g.y1+3*g.rowStep),"disable: row 3");
        }
        // a narrow chip: the ends shrink to meet, no middle, still inside
        const Rect chip{0,0,60,40};
        const int n=Slices(Piece::button,0,State::normal,chip,sl);
        Check(n==2 && Near(Area(sl,n),2400.f),"a narrow button: the two ends filling it");
    }
    // the cursor and the cell
    {
        const Rect r{48,300,568,352};
        Check(Slices(Piece::cursor,2,State::normal,r,sl)==3 && Near(Area(sl,3),520.f*52.f),"cursor tiles its row");
        Check(Near(sl[0].u0,0.f) && Near(sl[2].u1*644.f,390.f),"cursor: the bar and the body, not the frame after it");
        Check(Slices(Piece::cell,0,State::focus,r,sl)==9,"cell: nine slices");
        Check(Near(sl[0].v0,0.f),"a one-state piece: any state is its only row");
    }
    // nothing for nothing
    Check(Slices(Piece::none,0,State::normal,Rect{0,0,10,10},sl)==0,"no piece: nothing");
    Check(Slices(Piece::cell,0,State::normal,Rect{10,10,10,20},sl)==0,"an empty target: nothing");

    std::printf("ui_skin_logic: %d checks passed\n",checks);
    return 0;
}
