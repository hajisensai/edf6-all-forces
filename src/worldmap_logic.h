// The world map mission select (docs/plans/plan-2026-11-10-worldmap.md; test site #46): pure logic, no game memory, so it is
// checked offline (tests/worldmap_test.cpp). The data (src/worldmap.inc, tools/gen_worldmap.py): every mission key ->
// one real place (pylib/worldmap.py: the map the mission loads -> a real location of that kind).
//  - The base map is equirectangular (NASA Blue Marble, tools/worldmap_basemap.py): a place's (u, v) is linear in its
//    longitude / latitude, u east from 180 W, v south from 90 N.
//  - The view: a centre (u, v) and a zoom (map widths per screen width); panned and zoomed about the cursor, clamped so
//    the map always covers the screen vertically and wraps east-west.
//  - The route to the next mission: the shorter great circle between the two places, as a polyline split where it
//    crosses the antimeridian.
//  - Markers: one a mission. Zoomed out, the ones near each other on screen are one marker with their count (Gather);
//    from ExpandZoom on each is its own, a place's several (and places too near to tell apart) fanned out on a
//    golden-angle spiral in screen pixels.
//  - The base map is a JPEG tile pyramid of the whole Earth (pylib/worldmap.py TILE*, kTile / kTileLevels): the view
//    draws the coarsest level that is at least as sharp as the screen, never zooming past the deepest level's pixels.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <utility>

namespace worldmap {

enum class Region : int { hokkaido, tohoku, kanto, chubu, kansai, chugoku, kyushu, europe, africa };
// Names in src/hudtext.h Lang order: en, zhCN, zhTW, ja.
struct Place { float lat; float lon; Region region; const wchar_t* id; const wchar_t* name[4]; };
struct Mission { const wchar_t* key; int place; };

#include "worldmap.inc"

inline constexpr int kPlaceCount=static_cast<int>(sizeof(kPlaces)/sizeof(kPlaces[0]));
inline constexpr int kMissionCount=static_cast<int>(sizeof(kMissions)/sizeof(kMissions[0]));

inline bool SameKey(const wchar_t* a,const wchar_t* b) noexcept {
    if(!a || !b)return false;
    for(;;++a,++b) {
        wchar_t x=*a,y=*b;
        if(x>=L'a' && x<=L'z')x=static_cast<wchar_t>(x-L'a'+L'A');
        if(y>=L'a' && y<=L'z')y=static_cast<wchar_t>(y-L'a'+L'A');
        if(x==L'\\')x=L'/';
        if(y==L'\\')y=L'/';
        if(x!=y)return false;
        if(!x)return true;
    }
}
inline bool StartsWith(const wchar_t* s,const wchar_t* prefix) noexcept {
    if(!s)return false;
    for(;*prefix;++s,++prefix) {
        wchar_t x=*s,y=*prefix;
        if(x>=L'a' && x<=L'z')x=static_cast<wchar_t>(x-L'a'+L'A');
        if(x!=y)return false;
    }
    return true;
}
// The place of a list row's key (MISSIONLIST field 2, e.g. L"EDF6/M000B"); -1: a key the table does not know (a list
// the plugin did not make: that row gets no marker and the log says so once).
inline int PlaceOfKey(const wchar_t* key) noexcept {
    if(StartsWith(key,kRangeKeyPrefix))return kRangePlace;
    for(const Mission& m:kMissions)if(SameKey(m.key,key))return m.place;
    return -1;
}

// --- Projection ---
struct MapPoint { float u; float v; };
inline constexpr float kPi=3.14159265f;
inline MapPoint Project(float lat,float lon) noexcept {
    float u=(lon+180.f)/360.f;
    u-=std::floor(u);
    return MapPoint{u,(90.f-lat)/180.f};
}

// --- The tile pyramid (pylib/worldmap.py tile_grid / tile_table) ---
// Level z: 2^z columns, max(1, 2^(z-1)) rows; the whole map is kTile * 2^z px wide.
inline int TileColumns(int level) noexcept { return 1<<level; }
inline int TileRows(int level) noexcept { return level>0 ? 1<<(level-1) : 1; }
// The tile's entry in the file's table (levels in order, rows top down, columns west to east); -1 outside the level.
inline int TileIndex(int level,int x,int y) noexcept {
    if(level<0 || level>=kTileLevels || x<0 || y<0 || x>=TileColumns(level) || y>=TileRows(level))return -1;
    int base=0;
    for(int z=0;z<level;++z)base+=TileColumns(z)*TileRows(z);
    return base+y*TileColumns(level)+x;
}
// The level of a table entry (-1: outside the table).
inline int LevelOfIndex(int index) noexcept {
    if(index<0)return -1;
    int base=0;
    for(int z=0;z<kTileLevels;++z) {
        base+=TileColumns(z)*TileRows(z);
        if(index<base)return z;
    }
    return -1;
}
inline constexpr int kTileCount=[] {
    int n=0;
    for(int z=0;z<kTileLevels;++z)n+=(1<<z)*(z>0 ? 1<<(z-1) : 1);
    return n;
}();
inline constexpr float kDeepestWidth=static_cast<float>(kTile)*static_cast<float>(1<<(kTileLevels-1));   // px

// --- The view ---
struct View {
    float cu=0.5f,cv=0.5f;   // the map point at the screen's centre
    float zoom=1.f;          // map widths across the screen: 1 the whole world, more nearer
};
// The layout the map is drawn on (1920 x 1080 design units, src/hudscale.h); `px`: the width it is drawn at in real
// pixels (the fitted page, docs/re/worldmap-select-re.md §6), 0 when not known yet (then taken as `w`). Only the sharpness
// (MostZoom, LevelFor) depends on it: positions are in design units.
struct Screen { float w; float h; float px=0.f; };
inline float PixelWidth(const Screen& s) noexcept { return s.px>0.f ? s.px : s.w; }
// The deepest level's pixels one to one on the screen: zooming further would only show them bigger (blurred).
inline float MostZoom(const Screen& s) noexcept { return kDeepestWidth/PixelWidth(s); }
// The map is twice as wide as tall: zoom 1 shows the world's width; the least zoom keeps it filling the screen's height.
inline float LeastZoom(const Screen& s) noexcept { return s.h*2.f/s.w>1.f ? s.h*2.f/s.w : 1.f; }
inline void Clamp(View& v,const Screen& s) noexcept {
    const float least=LeastZoom(s);
    if(!(v.zoom>=least))v.zoom=least;
    if(v.zoom>MostZoom(s))v.zoom=MostZoom(s);
    v.cu-=std::floor(v.cu);
    const float halfV=s.h/(s.w*v.zoom);   // half the screen's height in v (the map's v spans half its u)
    if(v.cv<halfV)v.cv=halfV;
    if(v.cv>1.f-halfV)v.cv=1.f-halfV;
}
// Screen pixels of a map point (u wrapped to the copy nearest the centre).
struct Pixel { float x; float y; };
inline Pixel ToScreen(const View& v,const Screen& s,MapPoint p) noexcept {
    float du=p.u-v.cu;
    du-=std::floor(du+0.5f);
    const float scale=s.w*v.zoom;   // pixels per map width
    return Pixel{s.w*0.5f+du*scale,s.h*0.5f+(p.v-v.cv)*scale*0.5f};
}
inline MapPoint FromScreen(const View& v,const Screen& s,Pixel px) noexcept {
    const float scale=s.w*v.zoom;
    float u=v.cu+(px.x-s.w*0.5f)/scale;
    u-=std::floor(u);
    return MapPoint{u,v.cv+(px.y-s.h*0.5f)/(scale*0.5f)};
}
// Zooms by `factor` keeping the map point under `at` where it is.
inline void ZoomAt(View& v,const Screen& s,Pixel at,float factor) noexcept {
    const MapPoint before=FromScreen(v,s,at);
    v.zoom*=factor;
    Clamp(v,s);
    const MapPoint after=FromScreen(v,s,at);
    float du=before.u-after.u;
    du-=std::floor(du+0.5f);
    v.cu+=du;v.cv+=before.v-after.v;
    Clamp(v,s);
}
inline void Pan(View& v,const Screen& s,float dx,float dy) noexcept {
    const float scale=s.w*v.zoom;
    v.cu-=dx/scale;v.cv-=dy/(scale*0.5f);
    Clamp(v,s);
}
// The level to draw: the coarsest whose pixels are no larger than the screen's (the map's on-screen width in real
// pixels, PixelWidth * zoom).
inline int LevelFor(const View& v,const Screen& s) noexcept {
    const float want=PixelWidth(s)*v.zoom;
    int z=0;
    while(z<kTileLevels-1 && static_cast<float>(kTile)*static_cast<float>(1<<z)<want)++z;
    return z;
}
// The tiles the view shows at `level`: columns x0..x1 (unwrapped: may run below 0 or past the last column across the
// antimeridian; the tile is column x mod TileColumns), rows y0..y1 (clamped).
struct TileSpan { int level,x0,x1,y0,y1; };
inline TileSpan Visible(const View& v,const Screen& s,int level) noexcept {
    const float scale=s.w*v.zoom;
    const float cols=static_cast<float>(TileColumns(level)),rows=static_cast<float>(TileRows(level));
    const float u0=v.cu-s.w*0.5f/scale,u1=v.cu+s.w*0.5f/scale;
    const float v0=v.cv-s.h*0.5f/(scale*0.5f),v1=v.cv+s.h*0.5f/(scale*0.5f);
    auto row=[&](float vv) {
        const int y=static_cast<int>(std::floor(vv*rows));
        return y<0 ? 0 : (y>=TileRows(level) ? TileRows(level)-1 : y);
    };
    return TileSpan{level,static_cast<int>(std::floor(u0*cols)),static_cast<int>(std::floor(u1*cols)),row(v0),row(v1)};
}
// The view framing every point in `p` (n >= 1) with `margin` (a share of the screen) on each side; u spread taken the
// short way round.
inline View Frame(const MapPoint* p,int n,const Screen& s,float margin=0.15f) noexcept {
    View v;
    if(n<=0 || !p){Clamp(v,s);return v;}
    float lo=0.f,hi=0.f,top=p[0].v,bottom=p[0].v;
    for(int i=1;i<n;++i) {
        float du=p[i].u-p[0].u;
        du-=std::floor(du+0.5f);
        if(du<lo)lo=du;
        if(du>hi)hi=du;
        if(p[i].v<top)top=p[i].v;
        if(p[i].v>bottom)bottom=p[i].v;
    }
    v.cu=p[0].u+(lo+hi)*0.5f;v.cv=(top+bottom)*0.5f;
    const float spanU=hi-lo,spanV=bottom-top;
    const float fit=1.f-2.f*margin;
    float zoom=MostZoom(s);
    if(spanU>0.f && fit/spanU<zoom)zoom=fit/spanU;
    if(spanV>0.f && fit*s.h*2.f/(s.w*spanV)<zoom)zoom=fit*s.h*2.f/(s.w*spanV);
    v.zoom=zoom;
    Clamp(v,s);
    return v;
}

// --- The route ---
struct LatLon { float lat; float lon; };
// `n` >= 2 points along the shorter great circle a -> b, both ends included; the count written (0 when n < 2).
inline int GreatCircle(LatLon a,LatLon b,LatLon* out,int n) noexcept {
    if(!out || n<2)return 0;
    const float d2r=kPi/180.f;
    auto vec=[&](LatLon p,float* x) {
        const float la=p.lat*d2r,lo=p.lon*d2r;
        x[0]=std::cos(la)*std::cos(lo);x[1]=std::cos(la)*std::sin(lo);x[2]=std::sin(la);
    };
    float va[3],vb[3];
    vec(a,va);vec(b,vb);
    float dot=va[0]*vb[0]+va[1]*vb[1]+va[2]*vb[2];
    dot=dot>1.f ? 1.f : dot<-1.f ? -1.f : dot;
    const float w=std::acos(dot);
    for(int i=0;i<n;++i) {
        const float t=static_cast<float>(i)/static_cast<float>(n-1);
        float x[3];
        if(w<1e-6f){x[0]=va[0];x[1]=va[1];x[2]=va[2];}
        else {
            const float s0=std::sin((1.f-t)*w)/std::sin(w),s1=std::sin(t*w)/std::sin(w);
            for(int c=0;c<3;++c)x[c]=s0*va[c]+s1*vb[c];
        }
        out[i]=LatLon{std::atan2(x[2],std::sqrt(x[0]*x[0]+x[1]*x[1]))/d2r,std::atan2(x[1],x[0])/d2r};
    }
    out[0]=a;out[n-1]=b;
    return n;
}
// Splits a projected polyline where it jumps across the map's east-west seam: `breakBefore[i]` is true when segment
// i-1 -> i crosses it (draw no line there). Returns how many breaks.
inline int SeamBreaks(const MapPoint* p,int n,bool* breakBefore) noexcept {
    int k=0;
    for(int i=0;i<n;++i) {
        const bool b=i>0 && std::fabs(p[i].u-p[i-1].u)>0.5f;
        if(breakBefore)breakBefore[i]=b;
        k+=b ? 1 : 0;
    }
    return k;
}

// --- Choosing a pin ---
// The nearest of `n` screen points to `at` within `radius` pixels, else -1 (ties: the lower index).
inline int Pick(const Pixel* p,int n,Pixel at,float radius) noexcept {
    int best=-1;
    float bestD=radius*radius;
    for(int i=0;i<n;++i) {
        const float dx=p[i].x-at.x,dy=p[i].y-at.y,d=dx*dx+dy*dy;
        if(d<=bestD && (best<0 || d<bestD)){best=i;bestD=d;}
    }
    return best;
}

// --- Which rows show, which routes ---
// The stock select builds one entry per row with a state (docs/re/mission-list-re.md, 0x8A1530: 0 cleared, 1 open, 2 open
// branch, 3 shown locked, 4 hidden). The map shows 0..3 and routes from `from` (the current mission) to each of its
// successors (MISSIONLIST field 3) that is open (1 / 2), or with `openOnly` false that is shown at all (0..3: the
// select's draw; in a linear run the current mission is the newest open one, so its successors are still locked and
// an open-only route would almost never show). Returns how many written to `out` (at most `capacity`).
inline bool Shown(int state) noexcept { return state>=0 && state<=3; }
inline bool Open(int state) noexcept { return state==1 || state==2; }
inline int RouteTargets(int from,const int* successors,int count,const int* state,int rows,int* out,int capacity,
                        bool openOnly=true) noexcept {
    if(from<0 || from>=rows || !successors || !state || !out)return 0;
    int n=0;
    for(int i=0;i<count && n<capacity;++i) {
        const int to=successors[i];
        if(to<0 || to>=rows || to==from || !(openOnly ? Open(state[to]) : Shown(state[to])))continue;
        bool dup=false;
        for(int j=0;j<n;++j)dup=dup || out[j]==to;
        if(!dup)out[n++]=to;
    }
    return n;
}

// --- Drawing the pyramid (src/worldmap.cpp, the select's draw) ---
// A tile's part of the map: u0..u1 east (x may be unwrapped: past the grid across the antimeridian), v0..v1 south.
struct MapRect { float u0,v0,u1,v1; };
inline MapRect TileRect(int level,int x,int y) noexcept {
    const float cols=static_cast<float>(TileColumns(level)),rows=static_cast<float>(TileRows(level));
    return MapRect{static_cast<float>(x)/cols,static_cast<float>(y)/rows,
                   static_cast<float>(x+1)/cols,static_cast<float>(y+1)/rows};
}
inline int WrapColumn(int level,int x) noexcept {
    const int cols=TileColumns(level);
    return ((x%cols)+cols)%cols;
}
// The tile (level, x, y) (x wrapped) drawn from the deepest of it and its ancestors whose table entry `has(index)`:
// that level (-1: none, not even level 0), its tile in *ax / *ay, and the part of that tile's texture (0..1) that is
// the wanted tile's area in *uv. A level's tile holds exactly 2 x 2 of the next one's (level 0's one tile: level 1's
// two), so the ancestor d levels up is (x >> d, y >> d). This is the pyramid's normal coarse-to-fine: a deep tile
// not decoded yet shows its area from the finest of what is there.
template<class Has> int Cover(int level,int x,int y,Has has,int* ax,int* ay,MapRect* uv) noexcept {
    for(int z=level;z>=0;--z) {
        const int d=level-z,px=x>>d,py=y>>d;
        if(!has(TileIndex(z,px,py)))continue;
        if(ax)*ax=px;
        if(ay)*ay=py;
        if(uv) {
            const MapRect t=TileRect(level,x,y),a=TileRect(z,px,py);
            const float w=a.u1-a.u0,h=a.v1-a.v0;
            *uv=MapRect{(t.u0-a.u0)/w,(t.v0-a.v0)/h,(t.u1-a.u0)/w,(t.v1-a.v0)/h};
        }
        return z;
    }
    return -1;
}
// A map u (unwrapped: the copy near the view's centre) and v to design pixels. The tiles' edges all come from this
// one formula, so neighbours share their edge bit for bit (no gap, no overlap).
inline Pixel ToScreenUnwrapped(const View& v,const Screen& s,float u,float vv) noexcept {
    const float scale=s.w*v.zoom;
    return Pixel{s.w*0.5f+(u-v.cu)*scale,s.h*0.5f+(vv-v.cv)*scale*0.5f};
}
// The tiles of `span` in the order to fetch them: nearest the screen's centre first. Writes at most `capacity`
// {x (unwrapped), y} pairs into `xy`; returns how many.
inline int CentreFirst(const View& v,const Screen& s,const TileSpan& span,int* xy,int capacity) noexcept {
    int n=0;
    for(int y=span.y0;y<=span.y1;++y)for(int x=span.x0;x<=span.x1 && n<capacity;++x){xy[2*n]=x;xy[2*n+1]=y;++n;}
    auto dist=[&](int i) {
        const MapRect r=TileRect(span.level,xy[2*i],xy[2*i+1]);
        const Pixel c=ToScreenUnwrapped(v,s,(r.u0+r.u1)*0.5f,(r.v0+r.v1)*0.5f);
        const float dx=c.x-s.w*0.5f,dy=c.y-s.h*0.5f;
        return dx*dx+dy*dy;
    };
    for(int i=1;i<n;++i)   // insertion sort: a dozen tiles
        for(int j=i;j>0 && dist(j)<dist(j-1);--j){std::swap(xy[2*j],xy[2*j-2]);std::swap(xy[2*j+1],xy[2*j-1]);}
    return n;
}

// --- The texture cache's eviction ---
// The cached tile to drop for a new one: never a resident one (levels below `resident`: 0 and 1, the three tiles
// under everything) nor one drawn in frame `now`; of the rest the least recently drawn, a tie the deeper level (the
// cheapest to be without: its parent shows its area). -1: none may go (the new tile waits).
inline int Victim(const int* level,const unsigned* used,int n,unsigned now,int resident=2) noexcept {
    int best=-1;
    for(int i=0;i<n;++i) {
        if(level[i]<resident || used[i]==now)continue;
        if(best<0 || used[i]<used[best] || (used[i]==used[best] && level[i]>level[best]))best=i;
    }
    return best;
}

// --- The opening animation ---
// Where the map shows what it is about (a place framed, LT / RT's zoom): between the left list and the right column
// (mission_list_logic.h kFocusX / kFocusY).
inline constexpr Pixel kMapFocus{1060.f,528.f};
// A view of one place: `spanDeg` degrees of longitude across the screen (the region round it), the place at `at`
// (as far as the clamp lets it: not past a pole), not past MostZoom.
inline View FramePlace(MapPoint p,const Screen& s,float spanDeg=24.f,Pixel at=kMapFocus) noexcept {
    View v;
    v.zoom=360.f/spanDeg;
    Clamp(v,s);
    const float scale=s.w*v.zoom;
    v.cu=p.u-(at.x-s.w*0.5f)/scale;
    v.cv=p.v-(at.y-s.h*0.5f)/(scale*0.5f);
    Clamp(v,s);
    return v;
}
// The whole Earth as far as it fits (LeastZoom: the map's full height), centred on longitude `u`.
inline View Whole(float u,const Screen& s) noexcept {
    View v;
    v.cu=u;v.cv=0.5f;v.zoom=LeastZoom(s);
    Clamp(v,s);
    return v;
}
inline float Ease(float t) noexcept {
    t=t<0.f ? 0.f : t>1.f ? 1.f : t;
    return t*t*(3.f-2.f*t);
}
// `a` to `b` at time t (0..1, eased): the centre the short way round, the zoom by its logarithm (a steady approach).
inline View Blend(const View& a,const View& b,float t,const Screen& s) noexcept {
    const float e=Ease(t);
    float du=b.cu-a.cu;
    du-=std::floor(du+0.5f);
    View v;
    v.cu=a.cu+du*e;
    v.cv=a.cv+(b.cv-a.cv)*e;
    v.zoom=a.zoom*std::pow(b.zoom/a.zoom,e);
    Clamp(v,s);
    return v;
}

// --- Input ---
// What the map takes (src/worldmap.cpp reads the devices): a mouse drag pans, the wheel over the map zooms about the
// pointer, the right stick pans, LT / RT zoom out / in about the focus (LB / RB and Q / E are the list's chapters).
inline constexpr float kStickDead=0.24f;
inline constexpr float kStickPanPerSec=900.f;    // design pixels a second at full deflection
inline constexpr float kHoldZoomPerSec=1.5f;     // octaves (x2) a second with LB / LT held
inline constexpr float kWheelNotchZoom=0.5f;     // octaves a wheel notch (120)
inline float Stick(short raw) noexcept {
    const float f=static_cast<float>(raw)/32767.f;
    const float a=f<0.f ? -f : f;
    if(a<kStickDead)return 0.f;
    float r=(a-kStickDead)/(1.f-kStickDead);
    if(r>1.f)r=1.f;
    return f<0.f ? -r : r;
}
// The drag to Pan for a stick (x right, y up as XInput gives it): the view moves the way it is pushed, so the map
// goes the other way.
inline Pixel StickPan(float x,float y,float dt) noexcept {
    return Pixel{-x*kStickPanPerSec*dt,y*kStickPanPerSec*dt};
}
// The zoom factor for LB (out) / LT (in) held `dt` s; 1 with both or neither.
inline float HoldZoom(bool out,bool in,float dt) noexcept {
    const float dir=(in ? 1.f : 0.f)-(out ? 1.f : 0.f);
    return std::exp2(dir*kHoldZoomPerSec*dt);
}
// The zoom factor for a wheel delta (WM_MOUSEWHEEL units: 120 a notch, forward positive: nearer).
inline float WheelZoom(int delta) noexcept {
    return std::exp2(static_cast<float>(delta)/120.f*kWheelNotchZoom);
}
inline bool OnScreen(Pixel p,const Screen& s) noexcept { return p.x>=0.f && p.y>=0.f && p.x<s.w && p.y<s.h; }
// A client pixel (cx, cy) of a cw x ch client area to design units, through the render target (rw x rh: the client
// scaled to it) and the viewport the select is drawn in (vp: x, y, w, h in target pixels). Off screen when unknown.
inline Pixel ClientToDesign(float cx,float cy,float cw,float ch,float rw,float rh,const float* vp,const Screen& s) noexcept {
    if(!(cw>0.f) || !(ch>0.f) || !(vp[2]>0.f) || !(vp[3]>0.f))return Pixel{-1.f,-1.f};
    const float rx=cx*rw/cw,ry=cy*rh/ch;
    return Pixel{(rx-vp[0])*s.w/vp[2],(ry-vp[1])*s.h/vp[3]};
}


// --- The pins, the routes, choosing (src/worldmap.cpp) ---
struct Area { float x0,y0,x1,y1; };
// Where the map is seen whole: between the left list and the right column, under the top bar, over the key bar
// (mission_list_logic.h kMapArea, kept clear of the pins' labels).
inline constexpr Area kOpenArea{600.f,140.f,1520.f,930.f};
inline bool In(Area a,Pixel p) noexcept { return p.x>=a.x0 && p.x<a.x1 && p.y>=a.y0 && p.y<a.y1; }
// A state's worth for a place's pin (the one it shows): open 1 > branch 2 > cleared 0 > locked 3 (lower is better).
inline int StateRank(int state) noexcept {
    switch(state) { case 1: return 0; case 2: return 1; case 0: return 2; case 3: return 3; default: return 4; }
}
// May be chosen (the stock confirm takes it; a cleared one is played again); a locked one only says it is not open.
inline bool Enterable(int state) noexcept { return state>=0 && state<=2; }

// A view framing the points `p` (n >= 1) inside `area` (design units) `margin` px in from its edges, no nearer than
// `spanDeg` degrees of longitude across the screen (one place alone shows its region), not past MostZoom.
inline View FrameIn(const MapPoint* p,int n,const Screen& s,Area area=kOpenArea,float margin=60.f,float spanDeg=24.f) noexcept {
    if(n<=0 || !p)return Whole(0.5f,s);
    float lo=0.f,hi=0.f,top=p[0].v,bottom=p[0].v;
    for(int i=1;i<n;++i) {
        float du=p[i].u-p[0].u;
        du-=std::floor(du+0.5f);
        if(du<lo)lo=du;
        if(du>hi)hi=du;
        if(p[i].v<top)top=p[i].v;
        if(p[i].v>bottom)bottom=p[i].v;
    }
    const float w=area.x1-area.x0-2.f*margin,h=area.y1-area.y0-2.f*margin;
    float zoom=360.f/spanDeg;
    // On screen a map width is s.w * zoom px, the map's height (v 0..1) half that.
    if(hi-lo>0.f && w/(s.w*(hi-lo))<zoom)zoom=w/(s.w*(hi-lo));
    if(bottom-top>0.f && h/(s.w*0.5f*(bottom-top))<zoom)zoom=h/(s.w*0.5f*(bottom-top));
    View v;
    v.zoom=zoom;
    Clamp(v,s);
    const float scale=s.w*v.zoom;
    const Pixel at{(area.x0+area.x1)*0.5f,(area.y0+area.y1)*0.5f};
    v.cu=p[0].u+(lo+hi)*0.5f-(at.x-s.w*0.5f)/scale;
    v.cv=(top+bottom)*0.5f-(at.y-s.h*0.5f)/(scale*0.5f);
    Clamp(v,s);
    return v;
}
// `v` panned (its zoom kept) so `p` sits at `at`.
inline View CentreOn(View v,MapPoint p,const Screen& s,Pixel at=kMapFocus) noexcept {
    Clamp(v,s);
    const float scale=s.w*v.zoom;
    v.cu=p.u-(at.x-s.w*0.5f)/scale;
    v.cv=p.v-(at.y-s.h*0.5f)/(scale*0.5f);
    Clamp(v,s);
    return v;
}

// A route's projected polyline made continuous across the antimeridian: where SeamBreaks finds a jump the points after
// it shift a map width. The map wraps, so the line goes on over the seam (drawn at its copies u - 1, u, u + 1).
inline void Unwrap(MapPoint* p,int n) noexcept {
    bool breaks[128];
    if(n>128)n=128;
    if(n<2 || SeamBreaks(p,n,breaks)==0)return;
    float shift=0.f;
    float last=p[0].u;
    for(int i=1;i<n;++i) {
        const float raw=p[i].u;
        if(breaks[i])shift+=raw<last ? 1.f : -1.f;
        last=raw;
        p[i].u=raw+shift;
    }
}
// The current mission's ring: 0..1 over `period` seconds, then again.
inline float Pulse(float seconds,float period=1.6f) noexcept {
    const float t=seconds/period;
    return t-std::floor(t);
}


// A pin's radius on screen (design px; the chosen one drawn larger).
inline constexpr float kPinRadius=13.f;

// --- The markers: one a mission, gathered by zoom (src/worldmap.cpp Layout) ---
// Zoomed out, missions whose places are nearer on screen than kGatherGap are one marker showing their count (a place's
// several always are); clicking it zooms in until it splits (SplitZoom). From ExpandZoom on every mission is its own
// marker: a group (a place's missions, and places too near to tell apart: Tokyo's are a few px apart even at the deepest
// zoom) laid out on a golden-angle spiral round its centre in screen pixels, each mission on the free slot nearest its
// own place, groups whose spirals would touch laid out as one. A gathered marker also opens its list (the stacked list
// below: its missions as rows beside it, docs/re/worldmap-select-re.md §12.4); zooming in still splits it.
inline constexpr float kGatherGap=44.f;    // gathered markers' centres nearer than this: one marker
inline constexpr float kSpreadStep=16.f;   // spiral slot k at kSpreadStep * sqrt(k + 0.5) px from the centre
inline constexpr float kSpreadPin=11.f;    // a spread marker's radius with its border
inline constexpr float kGoldenAngle=2.39996323f;
inline constexpr float kGroupRadius=19.f;  // a gathered marker's disc (its count inside)
// The zoom from which every mission is its own marker: short of the deepest (a level that still shows the place's
// surroundings), at least the least zoom.
inline float ExpandZoom(const Screen& s) noexcept {
    float z=MostZoom(s)*0.9f;
    if(z>20.f)z=20.f;
    return z>LeastZoom(s) ? z : LeastZoom(s);
}
inline Pixel SpreadSlot(int k) noexcept {
    const float r=kSpreadStep*std::sqrt(static_cast<float>(k)+0.5f),a=static_cast<float>(k)*kGoldenAngle;
    return Pixel{r*std::cos(a),r*std::sin(a)};
}
// How far a group's markers reach from its centre (spread: its spiral's outer slot and a marker).
inline float SpreadReach(int count) noexcept {
    return count>1 ? kSpreadStep*std::sqrt(static_cast<float>(count)-0.5f)+kSpreadPin : kSpreadPin;
}
// A group of missions on screen: its centre, how many, the mission it is named after (the best state: open, branch,
// cleared (the latest), locked), that one's state, whether its missions are drawn each on its own.
struct Group { Pixel at; int count; int lead; int state; bool spread; };
// Each mission's marker: where it is drawn (spread: its own slot; gathered: its group's centre), its group (-1: not
// on the map: no place, or a hidden row).
struct Marker { Pixel at; int group; };
inline float PinRadiusOf(int count,int state,bool spread) noexcept {
    const bool next=state==1 || state==2;
    if(count>=100)return 22.f;
    if(count>=10)return 19.f;
    if(count>1)return 16.f;
    if(spread)return next ? kSpreadPin-3.f : kSpreadPin-4.f;
    return next ? 11.f : 9.f;
}
// The marker under `p` (the nearest): its group; *entry its mission (a lone or spread one's), -1 a gathered group's.
inline bool MarkerAt(Pixel p,const Marker* marks,int entries,const Group* groups,int count,int* entry,int* group) noexcept {
    *entry=-1;*group=-1;
    float best=0.f;
    for(int i=0;i<entries;++i) {
        const int g=marks[i].group;
        if(g<0 || g>=count)continue;
        const Group& gr=groups[g];
        const float r=PinRadiusOf(gr.count,gr.state,gr.spread)+4.f;
        const float dx=marks[i].at.x-p.x,dy=marks[i].at.y-p.y,d=dx*dx+dy*dy;
        if(d>r*r || (*group>=0 && d>=best))continue;
        best=d;
        *group=g;
        *entry=gr.spread || gr.count==1 ? i : -1;
    }
    return *group>=0;
}

inline bool BetterLead(int a,int b,const int* state) noexcept {   // a before b as a group's name
    const int ra=StateRank(state[a]),rb=StateRank(state[b]);
    if(ra!=rb)return ra<rb;
    return state[a]==0 ? a>b : a<b;
}
// The groups of a display list's `n` entries (entry i: place[i], -1 none; state[i]; at[i]: its place on screen) at
// a zoom spread (>= ExpandZoom) or not; `used` n ints of scratch. Returns the group count (at most `capacity`: entries
// past it are left off the map).
inline int Gather(const int* place,const int* state,const Pixel* at,int n,bool spread,Marker* marks,Group* groups,
                  int capacity,int* used) noexcept {
    int count=0;
    for(int i=0;i<n;++i) {
        marks[i]=Marker{at[i],-1};
        if(place[i]<0 || !Shown(state[i]))continue;
        int g=0;
        while(g<count && place[groups[g].lead]!=place[i])++g;   // (before merging every group is one place)
        if(g==count) {
            if(count>=capacity)continue;
            groups[count++]=Group{at[i],0,i,state[i],false};
        }
        ++groups[g].count;
        marks[i].group=g;
        if(BetterLead(i,groups[g].lead,state)){groups[g].lead=i;groups[g].state=state[i];}
    }
    // Near groups made one (their centre weighted by their missions) until none are left that near.
    for(bool merged=true;merged;) {
        merged=false;
        for(int a=0;a<count && !merged;++a)
            for(int b=a+1;b<count && !merged;++b) {
                const float dx=groups[b].at.x-groups[a].at.x,dy=groups[b].at.y-groups[a].at.y;
                const float reach=spread ? SpreadReach(groups[a].count)+SpreadReach(groups[b].count) : kGatherGap;
                if(dx*dx+dy*dy>=reach*reach)continue;
                Group& ga=groups[a];
                const Group& gb=groups[b];
                const float w=static_cast<float>(gb.count)/static_cast<float>(ga.count+gb.count);
                ga.at=Pixel{ga.at.x+dx*w,ga.at.y+dy*w};
                ga.count+=gb.count;
                if(BetterLead(gb.lead,ga.lead,state)){ga.lead=gb.lead;ga.state=gb.state;}
                for(int i=0;i<n;++i)if(marks[i].group==b)marks[i].group=a;
                --count;
                if(b!=count) {
                    groups[b]=groups[count];
                    for(int i=0;i<n;++i)if(marks[i].group==count)marks[i].group=b;
                }
                merged=true;
            }
    }
    // Where each mission is drawn: gathered at its group's centre; spread on the free slot nearest its place.
    for(int g=0;g<count;++g) {
        Group& gr=groups[g];
        gr.spread=spread && gr.count>1;
        for(int k=0;k<gr.count && k<n;++k)used[k]=0;
        for(int i=0;i<n;++i) {
            if(marks[i].group!=g)continue;
            if(!gr.spread){marks[i].at=gr.at;continue;}
            int best=-1;
            float bestD=0.f;
            for(int k=0;k<gr.count && k<n;++k) {
                if(used[k])continue;
                const Pixel o=SpreadSlot(k);
                const float dx=gr.at.x+o.x-at[i].x,dy=gr.at.y+o.y-at[i].y,d=dx*dx+dy*dy;
                if(best<0 || d<bestD){best=k;bestD=d;}
            }
            if(best<0){marks[i].at=gr.at;continue;}
            used[best]=1;
            const Pixel o=SpreadSlot(best);
            marks[i].at=Pixel{gr.at.x+o.x,gr.at.y+o.y};
        }
    }
    return count;
}
// The zoom a gathered group's click goes to: where it splits (the widest gap in the shortest tree joining its places
// reaches kGatherGap, with room to spare), at least a step in, at most `expand` (ExpandZoom: a place's own missions,
// and places that stay closer than that, spread there). `p`: the group's distinct places on screen at `zoom`.
inline float SplitZoom(const Pixel* p,int n,float zoom,float expand) noexcept {
    float widest=0.f;
    if(n>1 && n<=64) {
        float best[64]{};
        bool in[64]{};
        in[0]=true;
        for(int i=1;i<n;++i){const float dx=p[i].x-p[0].x,dy=p[i].y-p[0].y;best[i]=std::sqrt(dx*dx+dy*dy);}
        for(int added=1;added<n;++added) {
            int next=-1;
            for(int i=1;i<n;++i)if(!in[i] && (next<0 || best[i]<best[next]))next=i;
            in[next]=true;
            if(best[next]>widest)widest=best[next];
            for(int i=1;i<n;++i) {
                if(in[i])continue;
                const float dx=p[i].x-p[next].x,dy=p[i].y-p[next].y,d=std::sqrt(dx*dx+dy*dy);
                if(d<best[i])best[i]=d;
            }
        }
    }
    float z=widest>0.f ? zoom*kGatherGap*1.2f/widest : expand;
    if(z<zoom*1.25f)z=zoom*1.25f;
    return z>expand ? expand : z;
}
// A route on screen from a to b, its ends kept clear of the pins (`radius`): the share of the line to leave out at
// each end; false when the line is shorter than two pin diameters (no line: its end pin is marked instead).
inline bool RouteClear(Pixel a,Pixel b,float radius,float* cut) noexcept {
    const float dx=b.x-a.x,dy=b.y-a.y,len=std::sqrt(dx*dx+dy*dy);
    if(!(len>=4.f*radius)){*cut=0.f;return false;}
    *cut=radius/len;
    return true;
}

// --- The stacked list: a gathered marker's missions as rows beside it (src/worldmap.cpp Stack; docs/re/worldmap-select-re.md §12.4) ---
// Opened on a gathered marker (a click, Space / L3 on the cursor's), it lists the group's missions in StackEntries'
// order in the stock window skin, beside the marker: to its right, else left, below, above, kept inside the map area
// and never over the marker it belongs to nor the chosen one (StackPlace). Its rows are the cursor's own: a row picked
// moves the left list and the right column; the left list's cursor moved off its missions closes it. It follows its
// group as the view moves and zooms (StackGroup: the group holding its anchor mission), and goes when that group is
// no longer a gathered one (split to one, spread at ExpandZoom) or is off the map area.
inline constexpr int kStackRows=7;   // rows shown at once (more: scrolled to keep the cursor's in view)
inline constexpr float kStackW=396.f,kStackHead=52.f,kStackRowH=44.f,kStackPad=24.f,kStackGap=10.f;
inline constexpr float kStackLeft=40.f,kStackRight=20.f;   // the rows' inset (the window skin's edges)
struct StackBox { float x0,y0,x1,y1; };
inline bool InStack(const StackBox& b,float x,float y) noexcept { return x>=b.x0 && x<b.x1 && y>=b.y0 && y<b.y1; }
// Whether a disc (centre c, radius r) and the box share any point.
inline bool DiscMeets(const StackBox& b,Pixel c,float r) noexcept {
    const float x=c.x<b.x0 ? b.x0 : c.x>b.x1 ? b.x1 : c.x,y=c.y<b.y0 ? b.y0 : c.y>b.y1 ? b.y1 : c.y;
    const float dx=c.x-x,dy=c.y-y;
    return dx*dx+dy*dy<r*r;
}
// Group `group`'s missions (of the `n` entries' markers) in list order: by StateRank (open / branch, cleared, locked),
// the latest cleared first, else the list's order (BetterLead); how many (at most `capacity`).
inline int StackEntries(const Marker* marks,const int* state,int n,int group,int* out,int capacity) noexcept {
    int count=0;
    for(int i=0;i<n && count<capacity;++i) {
        if(group<0 || marks[i].group!=group)continue;
        int k=count++;
        while(k>0 && BetterLead(i,out[k-1],state)){out[k]=out[k-1];--k;}
        out[k]=i;
    }
    return count;
}
inline int StackShown(int count) noexcept { return count<kStackRows ? (count>0 ? count : 0) : kStackRows; }
inline float StackHeight(int count) noexcept { return kStackHead+kStackRowH*static_cast<float>(StackShown(count))+kStackPad; }
// Where the list of `count` rows goes for the marker at `at` (radius `radius`) inside `area`: the first of right, left,
// below, above (each kStackGap off the marker, then moved inside the area) that leaves the marker and the chosen one
// (`avoid`, radius `avoidR`; avoidR <= 0: none) uncovered; none does: the one covering the least of them (right first).
inline StackBox StackPlace(Pixel at,float radius,int count,const StackBox& area,Pixel avoid,float avoidR) noexcept {
    const float w=kStackW,h=StackHeight(count),off=radius+kStackGap;
    const StackBox tries[4]={{at.x+off,at.y-h*0.5f,at.x+off+w,at.y+h*0.5f},
                             {at.x-off-w,at.y-h*0.5f,at.x-off,at.y+h*0.5f},
                             {at.x-w*0.5f,at.y+off,at.x+w*0.5f,at.y+off+h},
                             {at.x-w*0.5f,at.y-off-h,at.x+w*0.5f,at.y-off}};
    StackBox best{};
    int bestHits=4;
    for(StackBox b:tries) {
        auto shift=[](float& lo,float& hi,float min,float max) {
            if(hi>max){lo-=hi-max;hi=max;}
            if(lo<min){hi+=min-lo;lo=min;}
        };
        shift(b.x0,b.x1,area.x0,area.x1);
        shift(b.y0,b.y1,area.y0,area.y1);
        const int hits=(DiscMeets(b,at,radius) ? 2 : 0)+(avoidR>0.f && DiscMeets(b,avoid,avoidR) ? 1 : 0);
        if(hits==0)return b;
        if(hits<bestHits){bestHits=hits;best=b;}
    }
    return best;
}
// The first row shown so that row `cursor` (-1: none) is (from `first`, kept inside 0..count - shown).
inline int StackFirst(int cursor,int count,int first) noexcept {
    const int shown=StackShown(count);
    if(cursor>=0 && cursor<first)first=cursor;
    if(cursor>=0 && cursor>=first+shown)first=cursor-shown+1;
    if(first>count-shown)first=count-shown;
    return first>0 ? first : 0;
}
// Row `shown` (from the top) of the list at `b`: what is drawn and what is clicked.
inline StackBox StackRowBox(const StackBox& b,int shown) noexcept {
    const float y=b.y0+kStackHead+kStackRowH*static_cast<float>(shown);
    return StackBox{b.x0+kStackLeft,y+2.f,b.x1-kStackRight,y+kStackRowH-2.f};
}
// The row (0..count - 1) at (x, y) of the list at `b` scrolled to `first`; -1 none (its head, its foot, outside).
inline int StackRowAt(const StackBox& b,int count,int first,float x,float y) noexcept {
    for(int r=0;r<StackShown(count) && first+r<count;++r)if(InStack(StackRowBox(b,r),x,y))return first+r;
    return -1;
}
// Row `cursor` stepped by `step` (no wrap); from none (-1): down to the first, up to the last.
inline int StackStep(int cursor,int step,int count) noexcept {
    if(count<=0)return -1;
    if(cursor<0)return step<0 ? count-1 : 0;
    const int c=cursor+step;
    return c<0 ? 0 : c>=count ? count-1 : c;
}
// The list's group after a layout: the gathered group (more than one, not spread) holding its anchor mission, its
// centre inside `area`; -1: the list goes.
inline int StackGroup(const Marker* marks,const Group* groups,int groupCount,int n,int anchor,const StackBox& area) noexcept {
    if(anchor<0 || anchor>=n)return -1;
    const int g=marks[anchor].group;
    if(g<0 || g>=groupCount || groups[g].spread || groups[g].count<2)return -1;
    return InStack(area,groups[g].at.x,groups[g].at.y) ? g : -1;
}

// --- 出击 with a preset (src/worldmap.cpp) ---
// The preset mission `remembered` (loadout_preset.h MissionPreset, -1 none) starts with, of `count`: the remembered
// one while the book has it, else the one in force (`current`, -1 none): what 本关出动 shows and what starting it
// switches to.
inline int LaunchPreset(int remembered,int current,int count) noexcept {
    if(remembered>=0 && remembered<count)return remembered;
    return current>=0 && current<count ? current : -1;
}
// --- Who is on screen while the select's windows slide (worldmap.cpp DrawHook; docs/re/worldmap-select-re.md §11) ---
// The stock select opens and closes by sliding its layout 0.3 s (transition_slide, read through its transform 0x7F9E90
// at each draw). Its windows move with it; the new screen does not, and covers all of what the stock draw put on screen
// (moving or at rest); the motion only tells when 整备 waiting under a closing select is drawn. One translation per draw
// and the seconds since the last draw: entering until it has stayed put kRestFor seconds (two draws at 60 Hz: the rule
// the stock frame rate had; by time, not by draws, so frames above 60 Hz, docs/re/unlimited-fps-re.md, neither call a
// slide's slow end at rest early nor a slide updated per tick at rest between its ticks), leaving once it moves after
// that. Put means moving under kRestSpeed (0.01 a draw at 60 Hz). An unreadable transform counts as at rest (nothing
// known to move).
enum class Motion : std::uint8_t { entering, rest, leaving };
struct MotionTrack { bool seen=false; bool rested=false; float stillFor=0.f; float x=0.f,y=0.f; };
constexpr float kRestSpeed=0.01f*60.f;     // layout units a second
constexpr float kRestFor=1.5f/60.f;        // seconds: two 60 Hz draws reach it, one does not
constexpr float kMostDrawGap=0.1f;         // seconds one draw counts for at most (a hitch is not time spent still)
inline Motion MotionStep(MotionTrack& t,bool readable,float x,float y,float seconds) noexcept {
    if(!readable)return Motion::rest;
    if(!t.seen){t=MotionTrack{};t.seen=true;t.x=x;t.y=y;return Motion::entering;}
    const float dt=seconds>0.f ? std::fmin(seconds,kMostDrawGap) : 0.f;
    const float most=kRestSpeed*dt;
    const bool same=std::fabs(x-t.x)<=most && std::fabs(y-t.y)<=most;
    t.x=x;t.y=y;
    t.stillFor=same ? t.stillFor+dt : 0.f;
    if(t.stillFor>=kRestFor){t.rested=true;return Motion::rest;}
    return t.rested ? Motion::leaving : Motion::entering;
}
// What the select's draw puts over the stock draw: nothing (the map is not drawn: the stock list as it is), the whole
// new screen (the map, the list, the right column, the bars: always the whole screen, at rest too: none of the stock
// select's windows is kept), or 整备 (出击准备 opened from the map, its screen still under this closing select: armory.h
// PaintOverSelect).
enum class SelectCover : std::uint8_t { none, whole, armory };
inline SelectCover CoverFor(bool mapped,Motion m,bool armoryWaiting) noexcept {
    if(armoryWaiting && m!=Motion::rest)return SelectCover::armory;
    return mapped ? SelectCover::whole : SelectCover::none;
}
// The new screen is on (整备 held for the map may stop drawing, armory.h MapShown): the map drew over the stock draw, or,
// the map not drawn, the stock select is at rest.
inline bool MapInPlace(SelectCover c,bool coverDrawn,Motion m) noexcept {
    if(c==SelectCover::whole)return coverDrawn || m==Motion::rest;
    return c==SelectCover::none && m==Motion::rest;
}

}  // namespace worldmap

