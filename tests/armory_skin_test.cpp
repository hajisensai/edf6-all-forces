// 整备 screen skin (src/armory_skin.h), offline: the stock pieces as textured slices of the current colour set (a window,
// a button per state, the cursor, a cell), inside their rectangles; a window round the 3D view's hole never over it;
// the polygon clip the hole uses; flat quads well formed (a strip's two triangles on opposite sides of their shared
// edge, so no bow-tie).
#include "../src/armory_skin.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
int checks=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}
}
using namespace crew::armory::skin;
namespace us=crew::uiskin;

double Side(const float* a,const float* b,const float* p) {
    return (static_cast<double>(b[0])-a[0])*(static_cast<double>(p[1])-a[1])-
           (static_cast<double>(b[1])-a[1])*(static_cast<double>(p[0])-a[0]);
}
bool WellFormed(const Quad& q) {
    const double s0=Side(q.xy[1],q.xy[2],q.xy[0]), s3=Side(q.xy[1],q.xy[2],q.xy[3]);
    return s0*s3<=0.0;
}
bool Inside(const Quad& q,const Rect& r) {
    for(const auto& p:q.xy)
        if(p[0]<r.x0-0.01f || p[0]>r.x1+0.01f || p[1]<r.y0-0.01f || p[1]>r.y1+0.01f)return false;
    return true;
}
float Area(const Quad& q) { return (q.xy[3][0]-q.xy[0][0])*(q.xy[3][1]-q.xy[0][1]); }
bool Covers(const Quad& q,float x,float y) {
    return x>q.xy[0][0] && x<q.xy[3][0] && y>q.xy[0][1] && y<q.xy[3][1];
}
}  // namespace

int main() {
    Check(kCursor==us::kCursorBar,"the cursor's orange is the stock bar's");
    Check(TextOn(true)==kText && TextOn(false)==kText,"the stock buttons take light text in every state");

    for(int set=0;set<us::kSets;++set) {
        us::Current()=us::Theme{set,set};
        Check(CellFill()==us::PaletteOf(set).row && CellEdge()==us::PaletteOf(set).rowEdge,"cells in the set's colours");
        // a window: its nine slices, of the set's window texture, tiling it
        {
            static Quads q;
            q.n=0;q.dropped=0;
            const Rect r{100,100,700,600};
            Panel(&q,r);
            Check(q.n==9 && q.dropped==0,"a window: nine slices");
            float a=0;
            for(int i=0;i<q.n;++i) {
                Check(q.q[i].piece==us::Piece::window && q.q[i].set==set,"window: its set's texture");
                Check(Inside(q.q[i],r) && WellFormed(q.q[i]),"window slices inside, well formed");
                Check(q.q[i].argb[0]==0xFFFFFFFFu,"stock pieces drawn as they are");
                a+=Area(q.q[i]);
            }
            Check(std::fabs(a-600.f*500.f)<1.f,"window tiled");
        }
        // a button in each state: three slices of the state's row
        {
            const Rect r{200,200,600,254};
            const us::State states[]={us::State::normal,us::State::focus,us::State::press,us::State::disable};
            float v[4]{};
            for(int s=0;s<4;++s) {
                static Quads q;
                q.n=0;
                Button(&q,r,states[s]);
                Check(q.n==3,"a button: three slices");
                for(int i=0;i<q.n;++i)Check(q.q[i].piece==us::Piece::button && Inside(q.q[i],r),"button slices inside");
                v[s]=q.q[0].uv[1];
            }
            Check(v[0]<v[1] && v[1]<v[2] && v[2]<v[3],"each state its own row, down the texture");
            static Quads sel, plain;
            sel.n=plain.n=0;
            Button(&sel,r,true);Button(&plain,r,false);
            Check(sel.q[0].uv[1]==v[1] && plain.q[0].uv[1]==v[0],"selected: the focus row");
        }
        // the cursor, a cell, a chip
        {
            static Quads q;
            q.n=0;
            const Rect r{48,300,568,352};
            Cursor(&q,r);
            Check(q.n==3 && q.q[0].piece==us::Piece::cursor,"cursor: three slices of Cursor01");
            q.n=0;
            Cell(&q,r);
            Check(q.n==9 && q.q[0].piece==us::Piece::cell,"cell: nine slices of the cell base");
            q.n=0;
            Chip(&q,Rect{0,0,200,40},true,true);
            bool line=false;
            for(int i=0;i<q.n;++i)line|=q.q[i].piece==us::Piece::none && q.q[i].argb[0]==kCursor;
            Check(line,"a focused chip underlined orange");
            q.n=0;
            Chip(&q,Rect{0,0,200,40},false,false);
            for(int i=0;i<q.n;++i)Check(q.q[i].piece==us::Piece::button,"an unfocused chip: the button alone");
        }
    }
    us::Current()=us::Theme{};

    // the hole for the 3D view: the clip, and a window round it never over it
    {
        const float poly[4][2]={{100,0},{200,100},{100,200},{0,100}};
        float cut[12][2];
        Check(ClipToRect(poly,4,Rect{100,0,300,300},cut)==3,"clip: a diamond halved is a triangle");
        Check(ClipToRect(poly,4,Rect{300,300,400,400},cut)==0,"clip: outside is nothing");
        Check(ClipToRect(poly,4,Rect{50,50,150,150},cut)==4,"clip: inside a diamond is the rect");
        Check(ClipToRect(poly,4,Rect{0,0,150,200},cut)==5,"clip: a corner cut off is a pentagon");

        const Rect panel{0,0,800,600}, hole{200,150,600,450};
        static Quads q;
        q.n=0;
        PanelAround(&q,panel,hole);
        Check(q.n>4 && q.dropped==0,"a window round the hole");
        for(int i=0;i<q.n;++i) {
            Check(Inside(q.q[i],Rect{panel.x0-2,panel.y0-2,panel.x1+2,panel.y1+2}),"inside the window");
            Check(!Overlap(Rect{q.q[i].xy[0][0],q.q[i].xy[0][1],q.q[i].xy[3][0],q.q[i].xy[3][1]},hole),
                  "nothing over the hole");
            const Quad& s=q.q[i];
            if(s.piece!=us::Piece::none)
                Check(s.uv[0]>=-0.001f && s.uv[2]<=1.001f && s.uv[1]>=-0.001f && s.uv[3]<=1.001f && s.uv[0]<s.uv[2],
                      "a cut slice keeps its texture coordinates inside the texture");
        }
        for(float y=13;y<600;y+=40)
            for(float x=13;x<800;x+=40) {
                bool any=false;
                for(int i=0;i<q.n;++i)any|=q.q[i].piece!=us::Piece::none && Covers(q.q[i],x,y);
                const bool in=x>hole.x0-2 && x<hole.x1+2 && y>hole.y0-2 && y<hole.y1+2;
                if(!in)Check(any,"round the hole covered by the window");
            }
        q.n=0;
        PanelAround(&q,Rect{0,0,100,100},hole);
        Check(q.n==9,"a window clear of the hole: the plain window");
    }

    std::printf("armory_skin: %d checks passed\n",checks);
    return 0;
}
