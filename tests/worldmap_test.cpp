// src/worldmap_logic.h: the world map's table, projection, view, routes, marker fan and picking (offline).
#include "../src/worldmap.h"
#include "../src/focus_nav.h"
#include "../src/mission_list_logic.h"

#include <string>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <iterator>

using namespace worldmap;

namespace {
int checks=0,failures=0;
void Expect(bool ok,const char* what) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL: %s\n",what);}
}
bool Near(float a,float b,float eps=1e-3f) { return std::fabs(a-b)<=eps; }

void Table() {
    Expect(kPlaceCount==45 && kMissionCount==537,"45 places, 537 missions (EDF6 206, EDF5 139, EDF4.1 147, a big-world one a place)");
    bool ranges=true,names=true;
    for(const Place& p:kPlaces) {
        const bool japan=p.region!=Region::europe && p.region!=Region::africa;
        ranges=ranges && (!japan || (p.lat>=24.f && p.lat<=46.f && p.lon>=122.f && p.lon<=146.f));
        for(const wchar_t* n:p.name)names=names && n && *n;
    }
    Expect(ranges,"every Japanese region's place in Japan");
    Expect(names,"every place named in the four HUD languages");
    bool inRange=true;
    for(const Mission& m:kMissions)inRange=inRange && m.place>=0 && m.place<kPlaceCount;
    Expect(inRange,"every mission's place an index");
    Expect(PlaceOfKey(L"EDF6/M000B")>=0 && !std::wcscmp(kPlaces[PlaceOfKey(L"EDF6/M000B")].id,L"gotemba"),
           "M000B (the EDF basement) at the HQ");
    Expect(PlaceOfKey(L"edf6/m000b")==PlaceOfKey(L"EDF6/M000B") && PlaceOfKey(L"EDF6\\M000B")==PlaceOfKey(L"EDF6/M000B"),
           "keys case and slash blind");
    Expect(PlaceOfKey(L"EDF5_OLD_SCRIPT/M001")>=0 && PlaceOfKey(L"EDF41/M190")>=0 && PlaceOfKey(L"EDF6_DLC/M203")>=0,
           "EDF5, EDF4.1 and mission pack keys");
    Expect(PlaceOfKey(L"EDF6/EDF6TR_RANGE")==kRangePlace && PlaceOfKey(L"EDF6/EDF6TR_PVP_X")==kRangePlace,
           "the test range rows at the training ground");
    bool own=true;
    for(int i=0;i<kPlaceCount;++i)own=own && PlaceOfKey((std::wstring(L"EDF6/AF_PLACE_")+kPlaces[i].id).c_str())==i;
    Expect(own,"every place's big-world mission at the place itself");
    Expect(PlaceOfKey(L"EDF6/NOPE")==-1 && PlaceOfKey(nullptr)==-1 && PlaceOfKey(L"")==-1,"unknown: -1");
}

void Projection() {
    const MapPoint a=Project(0.f,0.f),b=Project(90.f,-180.f),c=Project(-90.f,180.f);
    Expect(Near(a.u,0.5f) && Near(a.v,0.5f),"0,0 at the centre");
    Expect(Near(b.u,0.f) && Near(b.v,0.f),"90N 180W at the top left");
    Expect(Near(c.u,0.f) && Near(c.v,1.f),"180E wraps to u 0");
    const MapPoint t=Project(35.69f,139.75f);
    Expect(Near(t.u,(139.75f+180.f)/360.f) && Near(t.v,(90.f-35.69f)/180.f),"Tokyo");
}

void Tiles() {
    Expect(kTile==1350 && kTileLevels==7,"the pyramid of pylib/worldmap.py");
    Expect(Near(kDeepestWidth,86400.f),"the deepest level: Blue Marble's 240 px / degree");
    Expect(TileColumns(0)==1 && TileRows(0)==1 && TileColumns(6)==64 && TileRows(6)==32,"the grid");
    Expect(kTileCount==2731,"every level's tiles");
    Expect(TileIndex(0,0,0)==0 && TileIndex(1,0,0)==1 && TileIndex(1,1,0)==2 && TileIndex(2,0,0)==3,"table order");
    Expect(TileIndex(6,63,31)==kTileCount-1,"the last tile");
    Expect(LevelOfIndex(0)==0 && LevelOfIndex(1)==1 && LevelOfIndex(2)==1 && LevelOfIndex(3)==2 &&
           LevelOfIndex(kTileCount-1)==6 && LevelOfIndex(kTileCount)==-1 && LevelOfIndex(-1)==-1,"an entry's level");
    Expect(TileIndex(6,64,0)==-1 && TileIndex(7,0,0)==-1 && TileIndex(2,0,2)==-1,"outside");
    const Screen s{1920.f,1080.f};
    View v;Clamp(v,s);
    Expect(LevelFor(v,s)==1,"the whole world on 1920 px: level 1 (2700 px wide)");
    v.zoom=MostZoom(s);
    Expect(LevelFor(v,s)==kTileLevels-1,"fully zoomed in: the deepest level");
    v.zoom=1350.f*8.f/1920.f;
    Expect(LevelFor(v,s)==3,"exactly one level's width: that level");
    v.zoom=1350.f*8.f/1920.f+0.01f;
    Expect(LevelFor(v,s)==4,"a little more: the next");
    // Tokyo at the deepest level: one screen spans 1920 / 1350 tiles, rows within the grid.
    v.zoom=MostZoom(s);
    const MapPoint t=Project(35.69f,139.75f);
    v.cu=t.u;v.cv=t.v;Clamp(v,s);
    const TileSpan a=Visible(v,s,kTileLevels-1);
    const int tx=static_cast<int>(t.u*64.f),ty=static_cast<int>(t.v*32.f);
    Expect(a.x0<=tx && tx<=a.x1 && a.y0<=ty && ty<=a.y1,"the centre's tile shown");
    Expect(a.x1-a.x0<=2 && a.y1-a.y0<=1,"one screen: at most 3 x 2 tiles");
    // Across the antimeridian columns run past the grid (the caller wraps them).
    v.zoom=4.f;v.cu=0.999f;v.cv=0.5f;Clamp(v,s);
    const TileSpan b=Visible(v,s,LevelFor(v,s));
    Expect(b.x1>=TileColumns(b.level),"east of 180: past the last column");
    v.cu=0.001f;Clamp(v,s);
    Expect(Visible(v,s,LevelFor(v,s)).x0<0,"west of 180 W: below column 0");
}

void Views() {
    const Screen s{1920.f,1080.f};
    View v;v.zoom=0.1f;
    Clamp(v,s);
    Expect(Near(v.zoom,LeastZoom(s)) && v.zoom>=1.f,"zoom never below filling the height");
    v.zoom=1000.f;Clamp(v,s);
    Expect(Near(v.zoom,MostZoom(s)) && Near(v.zoom,45.f),"zoom capped at the deepest level's pixels");
    v=View{};v.zoom=4.f;v.cv=0.f;Clamp(v,s);
    const float halfV=s.h/(s.w*4.f);
    Expect(Near(v.cv,halfV),"no sky above the north pole");
    // Round trip.
    v=View{};v.zoom=8.f;v.cu=0.3f;v.cv=0.4f;Clamp(v,s);
    const MapPoint p{0.31f,0.41f};
    const Pixel px=ToScreen(v,s,p);
    const MapPoint q=FromScreen(v,s,px);
    Expect(Near(q.u,p.u) && Near(q.v,p.v),"screen round trip");
    // u wraps to the nearest copy.
    v.cu=0.99f;Clamp(v,s);
    const Pixel w=ToScreen(v,s,MapPoint{0.01f,v.cv});
    Expect(Near(w.x,s.w*0.5f+0.02f*s.w*v.zoom,0.5f),"across the seam: the near copy");
    // Zoom about the cursor keeps the point under it.
    v=View{};v.zoom=2.f;v.cu=0.8f;v.cv=0.3f;Clamp(v,s);
    const Pixel at{1500.f,300.f};
    const MapPoint under=FromScreen(v,s,at);
    ZoomAt(v,s,at,2.f);
    const MapPoint still=FromScreen(v,s,at);
    Expect(Near(still.u,under.u,1e-4f) && Near(still.v,under.v,1e-4f) && Near(v.zoom,4.f),"zoom about the cursor");
    // Pan moves the map with the drag.
    const Pixel before=ToScreen(v,s,under);
    Pan(v,s,100.f,0.f);
    const Pixel after=ToScreen(v,s,under);
    Expect(Near(after.x-before.x,100.f,0.05f),"pan by the drag");
    // Framing every place: all on screen.
    MapPoint pts[kPlaceCount];
    for(int i=0;i<kPlaceCount;++i)pts[i]=Project(kPlaces[i].lat,kPlaces[i].lon);
    const View f=Frame(pts,kPlaceCount,s);
    bool inside=true;
    for(int i=0;i<kPlaceCount;++i){const Pixel x=ToScreen(f,s,pts[i]);inside=inside && x.x>=0 && x.x<=s.w && x.y>=0 && x.y<=s.h;}
    Expect(inside && f.zoom>1.f,"the framed view shows every place, Prague to Sapporo");
    // Framing only the Japanese places zooms in on Japan.
    int n=0;
    for(int i=0;i<kPlaceCount;++i)if(kPlaces[i].region!=Region::europe && kPlaces[i].region!=Region::africa)pts[n++]=Project(kPlaces[i].lat,kPlaces[i].lon);
    Expect(n>=40 && Frame(pts,n,s).zoom>8.f,"framing Japan: zoomed in");
}

void Routes() {
    LatLon out[16];
    const LatLon tokyo{35.69f,139.75f},sapporo{43.06f,141.35f};
    Expect(GreatCircle(tokyo,sapporo,out,16)==16,"16 points");
    Expect(Near(out[0].lat,tokyo.lat) && Near(out[15].lon,sapporo.lon),"ends exact");
    bool monotone=true;
    for(int i=1;i<16;++i)monotone=monotone && out[i].lat>out[i-1].lat-1e-4f;
    Expect(monotone,"northwards all the way");
    Expect(GreatCircle(tokyo,tokyo,out,4)==4 && Near(out[2].lat,tokyo.lat),"same place: a point");
    Expect(GreatCircle(tokyo,sapporo,out,1)==0,"fewer than 2: none");
    // Across the antimeridian: Tokyo -> Honolulu goes east over 180, not west round the world.
    const LatLon honolulu{21.31f,-157.86f};
    GreatCircle(tokyo,honolulu,out,16);
    MapPoint mp[16];
    for(int i=0;i<16;++i)mp[i]=Project(out[i].lat,out[i].lon);
    bool breaks[16];
    Expect(SeamBreaks(mp,16,breaks)==1,"one break at the seam");
    bool east=true;
    for(int i=1;i<16;++i)east=east && (breaks[i] || mp[i].u>mp[i-1].u);
    Expect(east,"eastwards the short way");
}

void Markers() {
    const Pixel p[3]={{0,0},{10,0},{100,100}};
    Expect(Pick(p,3,Pixel{8,1},20.f)==1,"the nearest");
    Expect(Pick(p,3,Pixel{50,50},20.f)==-1,"none within the radius");
    Expect(Pick(p,3,Pixel{5,0},20.f)==0,"a tie: the lower index");
}

void Rows() {
    const int state[6]={0,1,2,3,4,1};
    const int succ[5]={1,2,3,9,1};
    int out[4];
    Expect(RouteTargets(0,succ,5,state,6,out,4)==2 && out[0]==1 && out[1]==2,"open successors only, once each");
    Expect(RouteTargets(7,succ,5,state,6,out,4)==0,"from outside the list: none");
    Expect(RouteTargets(0,succ,5,state,6,out,1)==1,"capacity kept");
    Expect(RouteTargets(0,succ,5,state,6,out,4,false)==3,"shown successors: open, cleared and locked; hidden and outside not");
    Expect(Shown(0) && Shown(3) && !Shown(4) && Open(2) && !Open(0),"states");
}

// The select's draw: which texture covers a tile, the edges, the fetch order, the cache's eviction.
void Drawing() {
    const MapRect r=TileRect(2,3,1);
    Expect(Near(r.u0,0.75f) && Near(r.u1,1.f) && Near(r.v0,0.5f) && Near(r.v1,1.f),"a tile's area");
    Expect(Near(TileRect(0,0,0).v1,1.f) && Near(TileRect(1,1,0).u0,0.5f) && Near(TileRect(1,1,0).v1,1.f),
           "level 0 the whole map, level 1 its halves");
    Expect(WrapColumn(3,-1)==7 && WrapColumn(3,8)==0 && WrapColumn(3,5)==5,"columns wrap across the antimeridian");
    // Only level 0 there: a level 3 tile is its part of level 0's one tile.
    auto only0=[](int i) { return i==0; };
    int ax=-1,ay=-1;
    MapRect uv{};
    Expect(Cover(3,5,2,only0,&ax,&ay,&uv)==0 && ax==0 && ay==0,"nothing finer: level 0");
    Expect(Near(uv.u0,5.f/8.f) && Near(uv.u1,6.f/8.f) && Near(uv.v0,0.5f) && Near(uv.v1,0.75f),"...its part of level 0");
    // Its level 2 parent there: the parent's quarter.
    const int parent=TileIndex(2,2,1);
    auto upTo2=[parent](int i) { return i==0 || i==parent; };
    Expect(Cover(3,5,2,upTo2,&ax,&ay,&uv)==2 && ax==2 && ay==1,"the finest ancestor there");
    Expect(Near(uv.u0,0.5f) && Near(uv.u1,1.f) && Near(uv.v0,0.f) && Near(uv.v1,0.5f),"...the right quarter");
    auto all=[](int i) { return i>=0; };
    Expect(Cover(3,5,2,all,&ax,&ay,&uv)==3 && Near(uv.u0,0.f) && Near(uv.v1,1.f),"the tile itself: all of it");
    auto none=[](int) { return false; };
    Expect(Cover(3,5,2,none,&ax,&ay,&uv)==-1,"nothing at all: -1");
    // Neighbours share their edge exactly, also across the antimeridian (unwrapped columns).
    const Screen s{1920.f,1080.f};
    View v;v.zoom=6.f;v.cu=0.999f;v.cv=0.5f;Clamp(v,s);
    const int level=LevelFor(v,s);
    const TileSpan span=Visible(v,s,level);
    bool shared=true;
    for(int x=span.x0;x<span.x1;++x) {
        const MapRect a=TileRect(level,x,span.y0),b=TileRect(level,x+1,span.y0);
        shared=shared && ToScreenUnwrapped(v,s,a.u1,a.v0).x==ToScreenUnwrapped(v,s,b.u0,b.v0).x;
    }
    Expect(shared && span.x1>=TileColumns(level),"edges shared bit for bit, across 180");
    // The covered tiles fill the screen.
    const MapRect first=TileRect(level,span.x0,span.y0),last=TileRect(level,span.x1,span.y1);
    const Pixel tl=ToScreenUnwrapped(v,s,first.u0,first.v0),br=ToScreenUnwrapped(v,s,last.u1,last.v1);
    Expect(tl.x<=0.f && tl.y<=0.f && br.x>=s.w && br.y>=s.h,"the visible span covers the screen");
    // Fetch order: the centre's tile first.
    int xy[64];
    const int n=CentreFirst(v,s,span,xy,32);
    Expect(n==(span.x1-span.x0+1)*(span.y1-span.y0+1),"every visible tile listed");
    const MapRect c=TileRect(level,xy[0],xy[1]);
    const Pixel c0=ToScreenUnwrapped(v,s,c.u0,c.v0),c1=ToScreenUnwrapped(v,s,c.u1,c.v1);
    Expect(c0.x<=s.w*0.5f && c1.x>=s.w*0.5f && c0.y<=s.h*0.5f && c1.y>=s.h*0.5f,"the first holds the centre");
    Expect(CentreFirst(v,s,span,xy,1)==1,"capacity kept");
    // At most a dozen tiles a screen at any zoom (the cache of 48 holds a screen's worth and their ancestors).
    bool few=true;
    for(float z=LeastZoom(s);z<=MostZoom(s);z*=1.07f) {
        View w;w.zoom=z;w.cu=0.3f;w.cv=0.4f;Clamp(w,s);
        const TileSpan t=Visible(w,s,LevelFor(w,s));
        few=few && (t.x1-t.x0+1)*(t.y1-t.y0+1)<=12;
    }
    Expect(few,"at most 12 tiles on a 1920 x 1080 screen");
    // A 2560 px wide viewport: sharpness by real pixels (one level finer sooner, the deepest zoom less far).
    const Screen wide{1920.f,1080.f,2560.f};
    Expect(Near(MostZoom(wide),86400.f/2560.f) && Near(MostZoom(s),45.f),"the most zoom by real pixels");
    View z;z.zoom=1350.f*8.f/2560.f+0.01f;
    Expect(LevelFor(z,wide)==4 && LevelFor(z,s)==3,"the level by real pixels");
    // Eviction: resident levels and this frame's tiles stay; else the least recently drawn, a tie the deeper.
    const int lv[5]={0,1,4,5,3};
    const unsigned used[5]={1,1,7,7,9};
    Expect(Victim(lv,used,5,9)==3,"oldest, then deeper");
    const unsigned now[5]={1,1,9,9,9};
    Expect(Victim(lv,now,5,9)==-1,"all drawn now or resident: none");
    const unsigned old[5]={0,0,5,5,5};
    Expect(Victim(lv,old,2,9)==-1,"levels 0 and 1 never go");
}

void Opening() {
    const Screen s{1920.f,1080.f};
    const MapPoint tokyo=Project(35.69f,139.75f);
    const View to=FramePlace(tokyo,s);
    const Pixel at=ToScreen(to,s,tokyo);
    Expect(Near(at.x,kMapFocus.x,0.05f) && Near(at.y,kMapFocus.y,0.05f) && Near(to.zoom,15.f),
           "a place's region: 24 degrees across, the place at the open area's middle");
    Expect(In(kOpenArea,kMapFocus),"the focus is inside the open area");
    const View pole=FramePlace(Project(89.f,0.f),s);
    Expect(Near(pole.cv,s.h/(s.w*pole.zoom)),"near a pole: clamped, no sky");
    const View from=Whole(tokyo.u,s);
    Expect(Near(from.zoom,LeastZoom(s)) && Near(from.cv,0.5f),"the whole Earth first");
    const View a=Blend(from,to,0.f,s),b=Blend(from,to,1.f,s),m=Blend(from,to,0.5f,s);
    Expect(Near(a.zoom,from.zoom) && Near(b.zoom,to.zoom) && Near(b.cu,to.cu) && Near(b.cv,to.cv),"ends exact");
    Expect(Near(m.zoom,std::sqrt(from.zoom*to.zoom),1e-2f),"zoom half way by its logarithm");
    Expect(Near(Blend(from,to,2.f,s).zoom,to.zoom) && Near(Blend(from,to,-1.f,s).zoom,from.zoom),"time held to 0..1");
    // Across the seam the short way: 170 E to 170 W passes 180.
    const Pixel mid{s.w*0.5f,s.h*0.5f};
    View e=FramePlace(Project(0.f,170.f),s,24.f,mid),w=FramePlace(Project(0.f,-170.f),s,24.f,mid);
    const View h=Blend(e,w,0.5f,s);
    Expect(Near(h.cu,0.f,1e-3f) || Near(h.cu,1.f,1e-3f),"the short way across 180");
    Expect(Near(Ease(0.5f),0.5f) && Ease(0.25f)<0.25f && Ease(0.75f)>0.75f,"eased");
}

void Input() {
    Expect(Stick(0)==0.f && Stick(7000)==0.f && Near(Stick(32767),1.f) && Near(Stick(-32768),-1.f),"stick dead zone, ends");
    Expect(Stick(20000)>0.f && Stick(20000)<1.f && Near(Stick(-20000),-Stick(20000)),"stick between");
    const Pixel p=StickPan(1.f,0.f,0.5f);
    Expect(Near(p.x,-450.f) && Near(p.y,0.f),"stick right: the map moves left (the view right)");
    Expect(StickPan(0.f,1.f,1.f).y>0.f,"stick up: the map moves down (the view north)");
    const Screen s{1920.f,1080.f};
    View v;v.zoom=4.f;v.cu=0.5f;v.cv=0.5f;Clamp(v,s);
    const Pixel d=StickPan(1.f,1.f,0.1f);
    Pan(v,s,d.x,d.y);
    Expect(v.cu>0.5f && v.cv<0.5f,"stick up-right: the view goes north-east");
    Expect(Near(HoldZoom(false,true,1.f),std::exp2(kHoldZoomPerSec)) && Near(HoldZoom(true,false,1.f),std::exp2(-kHoldZoomPerSec)),
           "RB in, LB out");
    Expect(HoldZoom(true,true,1.f)==1.f && HoldZoom(false,false,1.f)==1.f,"both or neither: no zoom");
    Expect(Near(WheelZoom(120),std::exp2(kWheelNotchZoom)) && Near(WheelZoom(-240),std::exp2(-2.f*kWheelNotchZoom)) &&
           WheelZoom(0)==1.f,"the wheel's notches");
    const float vp[4]={0.f,0.f,2560.f,1440.f};
    const Pixel c=ClientToDesign(1280.f,720.f,2560.f,1440.f,2560.f,1440.f,vp,s);
    Expect(Near(c.x,960.f) && Near(c.y,540.f),"client centre: design centre");
    const Pixel half=ClientToDesign(640.f,360.f,1280.f,720.f,2560.f,1440.f,vp,s);
    Expect(Near(half.x,960.f) && Near(half.y,540.f),"a client smaller than its target");
    const float box[4]={0.f,180.f,2560.f,1080.f};
    Expect(Near(ClientToDesign(0.f,180.f,2560.f,1440.f,2560.f,1440.f,box,s).y,0.f),"a letterboxed viewport");
    const float none[4]={0.f,0.f,0.f,0.f};
    Expect(!OnScreen(ClientToDesign(1.f,1.f,2560.f,1440.f,2560.f,1440.f,none,s),s),"no viewport yet: off screen");
}
}  // namespace

// Exercise the mission select's own transform and actual hit tests. Reference
// positions below are fixed independently of the production fit calculation.
void SelectFit() {
    namespace ml=worldmap::list;
    using crew::worldmapui::Page;
    struct Case { float w,h,x,y,scale; };
    const Case cases[]={{1920,1080,0,0,1},{2560,1440,0,0,4.f/3.f},{3440,1440,440,0,4.f/3.f},
                        {5120,1440,1280,0,4.f/3.f},{1920,1200,0,60,1},{1280,1024,0,152,2.f/3.f}};
    for(const auto& c:cases)for(const bool inset:{false,true}) {
        const float x=inset?76.f:0.f,y=inset?42.f:0.f;
        const Page page{{x,y,c.w,c.h},c.w+2*x,c.h+2*y};
        const float cw=inset?page.targetW/2.f:c.w,ch=inset?page.targetH/3.f:c.h;
        const Screen s=page.Screen();
        Expect(s.w==1920.f && s.h==1080.f && Near(s.px,1920.f*c.scale),"fitted map uses its content width");
        Expect(Near(MostZoom(s),kDeepestWidth/(1920.f*c.scale)),"deepest zoom follows fitted pixels");
        if(c.w==3440.f) {
            const View v{.5f,.5f,2.f};
            Expect(LevelFor(v,s)==2,"ultrawide margins do not request higher resolution tiles");
        }
        auto client=[&](Pixel at) {
            return Pixel{(x+c.x+c.scale*at.x)*cw/page.targetW,(y+c.y+c.scale*at.y)*ch/page.targetH};
        };
        auto hit=[&](Pixel at) {
            const Pixel p=client(at);
            return page.FromClient(p.x,p.y,cw,ch);
        };
        const Pixel ime{ml::kSearchBox.x0,ml::kSearchBox.y1};
        const Pixel want=client(ime),actual=page.ToClient(ime,cw,ch);
        Expect(Near(want.x,actual.x) && Near(want.y,actual.y),"IME below search at the fitted client pixel");
        if(!inset)std::printf("select %.0fx%.0f content %.0f IME (%d,%d)\n",double(c.w),double(c.h),double(s.px),
                              int(actual.x),int(actual.y));
        for(const auto b:{ml::kSearchBox,ml::kSearchClear,ml::kLaunchButton,ml::kChapterPrev,ml::kChapterNext}) {
            const auto inside=hit({b.x0+1.f,b.y1-1.f}),outside=hit({b.x0-1.f,b.y1-1.f});
            Expect(ml::InBox(b,inside.x,inside.y) && !ml::InBox(b,outside.x,outside.y),"button follows the fitted edge");
        }
        const ml::Line lines[2]{};
        const auto line=hit({120.f,ml::kListTop+ml::kRowH+10.f});
        Expect(ml::RowAt(lines,2,0,line.x,line.y)==1,"second mission row");
        const Marker marks[2]={{{732,409},0},{{1234,508},1}};
        const Group groups[2]={{{732,409},1,0,1,false},{{1234,508},3,1,1,false}};
        int entry=-1,group=-1;
        const Pixel at=hit(marks[0].at);
        Expect(MarkerAt(at,marks,2,groups,2,&entry,&group) && entry==0 && group==0,"pick actual mission pin");
        ml::Mouse mouse{};
        const ml::On press{ml::Spot::marker,entry};
        float dx=0.f,dy=0.f;
        mouse.Step(true,false,press,at.x,at.y,&dx,&dy);
        Expect(ml::Same(mouse.Step(false,true,press,at.x,at.y,&dx,&dy),press),"click reaches the chosen pin");
        const Pixel moved=hit({marks[0].at.x+40.f,marks[0].at.y-20.f});
        mouse.Step(true,false,press,at.x,at.y,&dx,&dy);
        mouse.Step(true,true,{ml::Spot::map,0},moved.x,moved.y,&dx,&dy);
        Expect(mouse.dragging && Near(dx,40.f) && Near(dy,-20.f),"pointer drag uses uniform axes");
        Expect(MarkerAt(hit(marks[1].at),marks,2,groups,2,&entry,&group) && entry==-1 && group==1,"pick a gathered pin");
        Expect(!MarkerAt(hit({752.f,409.f}),marks,2,groups,2,&entry,&group),"outside pin radius");
        for(const Pixel p: {Pixel{-1,540},Pixel{1921,540},Pixel{960,-1},Pixel{960,1081}})
            Expect(!OnScreen(hit(p),s),"page margins cannot accept a click");
        if(c.w==3440.f && !inset) {
            for(const float u:{439.f,3000.f,3439.f})
                Expect(!OnScreen(page.FromClient(u,720.f,cw,ch),s),"ultrawide outside half-open page");
            for(const float u:{440.f,2999.f})
                Expect(OnScreen(page.FromClient(u,720.f,cw,ch),s),"ultrawide first and last page pixels");
        }
    }
    const Page empty{};
    Expect(!OnScreen(empty.FromClient(0,0,100,100),empty.Screen()),"missing target is not a hit");
}

// Stage 2: the markers gathered by zoom, the opening frame, the route over the seam.
void Stage2() {
    // Entries: place / state, on screen. Place 7: cleared, open; place 3: locked only; place 9 (22 px from 7): branch,
    // cleared; -1: unknown.
    const int place[]={7,3,9,7,-1,9,3};
    const int state[]={0,3,2,1,1,0,3};
    const Pixel at[]={{100.f,100.f},{400.f,100.f},{120.f,110.f},{100.f,100.f},{0.f,0.f},{120.f,110.f},{400.f,100.f}};
    Marker marks[7];
    Group groups[7];
    int used[7];
    int n=Gather(place,state,at,7,false,marks,groups,7,used);
    Expect(n==2 && marks[4].group<0,"zoomed out: places 7 and 9 one marker, 3 another; no place: off the map");
    const Group& near7=groups[marks[0].group];
    Expect(marks[2].group==marks[0].group && marks[3].group==marks[0].group && marks[5].group==marks[0].group &&
           near7.count==4 && near7.lead==3 && near7.state==1 && !near7.spread,"gathered: the count; named after the open one");
    Expect(std::fabs(near7.at.x-110.f)<0.01f && std::fabs(near7.at.y-105.f)<0.01f && marks[2].at.x==near7.at.x,
           "its centre weighted by its missions; each drawn there");
    const Group& only3=groups[marks[1].group];
    Expect(marks[6].group==marks[1].group && only3.count==2 && only3.lead==1 && only3.state==3,
           "a place with only locked rows still has its marker");
    n=Gather(place,state,at,7,true,marks,groups,7,used);
    const Group& spread7=groups[marks[0].group];
    bool apart=true;
    const int four[]={0,2,3,5};
    for(int a=0;a<4;++a)
        for(int b=a+1;b<4;++b)
            apart=apart && std::hypot(marks[four[a]].at.x-marks[four[b]].at.x,marks[four[a]].at.y-marks[four[b]].at.y)>=kSpreadStep;
    Expect(n==2 && spread7.spread && spread7.count==4 && apart,"spread: each mission its own slot, apart");
    for(int i:four)apart=apart && std::hypot(marks[i].at.x-spread7.at.x,marks[i].at.y-spread7.at.y)<=SpreadReach(4);
    Expect(apart,"within the spiral's reach of the group's centre");
    n=Gather(place,state,at,7,false,marks,groups,1,used);
    Expect(n==1 && marks[1].group<0 && groups[0].count==2,"capacity: later places left off the map, their merge too");
    const Screen fullHd{1920.f,1080.f};
    Expect(ExpandZoom(fullHd)>=LeastZoom(fullHd) && ExpandZoom(fullHd)<=MostZoom(fullHd),"the spread zoom inside the zoom range");
    const Pixel pair[]={{0.f,0.f},{22.f,0.f}},apartPair[]={{0.f,0.f},{100.f,0.f}},touching[]={{0.f,0.f},{0.5f,0.f}};
    Expect(std::fabs(SplitZoom(pair,2,2.f,18.f)-4.8f)<0.01f && std::fabs(SplitZoom(apartPair,2,2.f,18.f)-2.5f)<0.01f &&
           SplitZoom(touching,2,2.f,18.f)==18.f && SplitZoom(pair,1,2.f,18.f)==18.f,
           "a gathered marker's click: in until it splits, at least a step, at most the spread zoom");
    Expect(StateRank(1)<StateRank(2) && StateRank(2)<StateRank(0) && StateRank(0)<StateRank(3),"open > branch > cleared > locked");

    // The opening frame: the points inside the open area.
    const Screen s{1920.f,1080.f};
    const MapPoint tokyo=Project(35.68f,139.77f),sapporo=Project(43.06f,141.35f),prague=Project(50.09f,14.42f);
    const MapPoint two[]={tokyo,sapporo};
    const View v=FrameIn(two,2,s);
    bool inside=true;
    for(const MapPoint& m:two){const Pixel q=ToScreen(v,s,m);inside=inside && In(kOpenArea,q);}
    Expect(inside,"both places inside the open area");
    const View one=FrameIn(&tokyo,1,s);
    Expect(Near(one.zoom,15.f) && In(kOpenArea,ToScreen(one,s,tokyo)),"one place: its region (24 degrees)");
    const MapPoint far[]={tokyo,prague};
    const View wide=FrameIn(far,2,s);
    Expect(In(kOpenArea,ToScreen(wide,s,tokyo)) && In(kOpenArea,ToScreen(wide,s,prague)) && wide.zoom<4.f,"far apart: zoomed out to both");
    const MapPoint seam[]={Project(60.f,179.f),Project(60.f,-179.f)};
    const View sv=FrameIn(seam,2,s);
    Expect(In(kOpenArea,ToScreen(sv,s,seam[0])) && In(kOpenArea,ToScreen(sv,s,seam[1])) && sv.zoom>10.f,"across the seam: the short way");
    View c=CentreOn(one,prague,s);
    const Pixel cp=ToScreen(c,s,prague);
    Expect(Near(cp.x,kMapFocus.x,0.5f) && Near(cp.y,kMapFocus.y,0.5f) && Near(c.zoom,one.zoom),"panned to a place, the zoom kept");

    // The route over the seam: continuous after Unwrap.
    LatLon line[32];
    const int k=GreatCircle(LatLon{35.f,139.f},LatLon{37.f,-122.f},line,32);
    MapPoint m[32];
    for(int i=0;i<k;++i)m[i]=Project(line[i].lat,line[i].lon);
    Expect(SeamBreaks(m,k,nullptr)==1,"Tokyo to San Francisco crosses the seam once");
    Unwrap(m,k);
    Expect(SeamBreaks(m,k,nullptr)==0 && m[k-1].u>1.f,"unwrapped: continuous, going on east past u 1");
    Expect(Near(Pulse(0.8f),0.5f) && Near(Pulse(1.6f),0.f) && Near(Pulse(2.4f),0.5f),"the ring's pulse");
}

// A route's ends kept clear of its pins; 出击's preset.
void Routes2() {
    float cut=0.f;
    Expect(!RouteClear(Pixel{0.f,0.f},Pixel{40.f,0.f},kPinRadius,&cut) && RouteClear(Pixel{0.f,0.f},Pixel{130.f,0.f},kPinRadius,&cut) &&
           Near(cut,0.1f),"a route shorter than two pin diameters: no line; else its ends cleared");
    // 出击: the remembered preset while the book has it, else the one in force.
    Expect(LaunchPreset(2,0,3)==2 && LaunchPreset(5,1,3)==1 && LaunchPreset(-1,1,3)==1 && LaunchPreset(-1,-1,3)==-1 &&
           LaunchPreset(0,0,0)==-1,"the launch preset");
}

// Who is on screen while the select slides (worldmap_logic.h Motion / SelectCover): the stock windows moving are never
// left showing; 整备 waiting under a closing select is painted over it; the hold of 整备 ends once the map is on.
void Sliding() {
    constexpr float k60=1.f/60.f;
    MotionTrack t;
    // the slide in at 60 Hz: from (0, -10.2) up to rest, two draws in place before at rest
    Expect(MotionStep(t,true,0.f,-10.2f,k60)==Motion::entering,"the first draw: entering");
    Expect(MotionStep(t,true,0.f,-6.f,k60)==Motion::entering && MotionStep(t,true,0.f,-1.f,k60)==Motion::entering,"moving: entering");
    Expect(MotionStep(t,true,0.f,0.f,k60)==Motion::entering,"arrived, not yet still");
    Expect(MotionStep(t,true,0.f,0.f,k60)==Motion::entering,"one draw in place: still entering");
    Expect(MotionStep(t,true,0.f,0.f,k60)==Motion::rest && MotionStep(t,true,0.f,0.f,k60)==Motion::rest,"two in place: at rest");
    // the slide out
    Expect(MotionStep(t,true,0.f,-0.5f,k60)==Motion::leaving && MotionStep(t,true,0.f,-5.f,k60)==Motion::leaving,"moving after rest: leaving");
    Expect(MotionStep(t,false,0.f,0.f,k60)==Motion::rest,"an unreadable transform: at rest");
    MotionTrack fresh;
    Expect(MotionStep(fresh,true,0.f,0.f,k60)==Motion::entering && MotionStep(fresh,true,0.f,0.f,k60)==Motion::entering &&
           MotionStep(fresh,true,0.f,0.f,k60)==Motion::rest,"no slide at all: at rest from the third draw");
    // Above 60 Hz the rule is by time. At 240 Hz a slide's slow end (0.004 a draw: 0.96 a second, moving at 60 Hz's
    // 0.016 a draw) is not at rest; in place, rest takes the same 1/40 s (6 draws), not two draws.
    constexpr float k240=1.f/240.f;
    MotionTrack fast;
    float y=-10.2f;
    Expect(MotionStep(fast,true,0.f,y,k240)==Motion::entering,"240 Hz: the first draw");
    bool early=false;
    for(int i=0;i<12;++i){y+=0.004f;early=early || MotionStep(fast,true,0.f,y,k240)!=Motion::entering;}
    Expect(!early,"240 Hz: a slow end of the slide (still moving at 60 Hz's measure) never at rest");
    int draws=0;
    while(MotionStep(fast,true,0.f,y,k240)!=Motion::rest && draws<20)++draws;
    Expect(draws>=5 && draws<=6,"240 Hz in place: at rest after about 1/40 s (6 or 7 draws), not the second");
    // A slide the game moves once a tick, drawn at 240 Hz: three draws in place between its ticks are not at rest.
    MotionTrack ticked;
    y=-10.2f;
    MotionStep(ticked,true,0.f,y,k240);
    bool rested=false;
    for(int tick=0;tick<10;++tick) {
        y+=1.f;rested=rested || MotionStep(ticked,true,0.f,y,k240)!=Motion::entering;
        for(int i=0;i<3;++i)rested=rested || MotionStep(ticked,true,0.f,y,k240)!=Motion::entering;
    }
    Expect(!rested,"240 Hz, moved once a tick: never at rest between its ticks");
    // A hitch counts for kMostDrawGap at most, and a draw without a time (the first, a clock not read) none.
    MotionTrack hitch;
    MotionStep(hitch,true,0.f,0.f,k60);
    Expect(MotionStep(hitch,true,0.f,0.f,0.f)==Motion::entering && MotionStep(hitch,true,0.f,0.05f,5.f)==Motion::rest,
           "no time: not still yet; a 5 s hitch moved by 0.05: counted as 0.1 s, at rest");
    // what covers the stock draw
    Expect(CoverFor(true,Motion::entering,false)==SelectCover::whole && CoverFor(true,Motion::leaving,false)==SelectCover::whole,
           "moving: the whole new screen over the stock draw");
    Expect(CoverFor(true,Motion::rest,false)==SelectCover::whole,"at rest: still the whole new screen (no stock window kept)");
    Expect(CoverFor(false,Motion::entering,false)==SelectCover::none && CoverFor(false,Motion::rest,false)==SelectCover::none,
           "the map not drawn: the stock list as it is");
    Expect(CoverFor(true,Motion::leaving,true)==SelectCover::armory && CoverFor(false,Motion::leaving,true)==SelectCover::armory &&
           CoverFor(true,Motion::entering,true)==SelectCover::armory,"整备 waiting under a moving select: 整备 over it");
    Expect(CoverFor(true,Motion::rest,true)==SelectCover::whole,"整备 waiting, the select not moving (the 返回 not taken): the map");
    // the new screen on
    Expect(MapInPlace(SelectCover::whole,true,Motion::entering) && MapInPlace(SelectCover::whole,true,Motion::rest),
           "the map drew over the stock draw: on");
    Expect(!MapInPlace(SelectCover::whole,false,Motion::entering),"the map not drawn while moving: not on");
    Expect(MapInPlace(SelectCover::whole,false,Motion::rest),"at rest whatever drew: on (as before)");
    Expect(!MapInPlace(SelectCover::none,false,Motion::entering) && MapInPlace(SelectCover::none,false,Motion::rest),
           "the stock list: on once at rest");
    Expect(!MapInPlace(SelectCover::armory,true,Motion::leaving),"整备 over a leaving select: the map is not on");
}

// The left mission list (src/mission_list_logic.h): packs, filters, search, chapters, sections, the cursor, scrolling,
// typing, the layout.
void MissionList() {
    namespace ml=worldmap::list;
    using ml::Filter;
    Expect(ml::SectionOf(0)==ml::Section::cleared && ml::SectionOf(1)==ml::Section::next && ml::SectionOf(2)==ml::Section::next &&
           ml::SectionOf(3)==ml::Section::locked,"the sections from the stock state");
    Expect(ml::Contains(L"Operation ALPHA",L"alpha") && ml::Contains(L"大宫攻防",L"大宫") && ml::Contains(L"ＡＢＣ",L"abc") &&
           !ml::Contains(L"abc",L"abd") && ml::Contains(nullptr,L"") && !ml::Contains(nullptr,L"a"),"search: Latin case blind");

    // 25 missions: 0-11 cleared, 12 open, 13 branch, 14-24 locked; 20-24 at 大宫, the rest at 港区.
    ml::Item items[25];
    static wchar_t names[25][16];
    for(int i=0;i<25;++i) {
        std::swprintf(names[i],16,L"Mission %d",i);
        const int state=i<12 ? 0 : i==12 ? 1 : i==13 ? 2 : 3;
        items[i]=ml::Item{state,names[i],i>=20 ? L"大宫" : L"港区"};
    }
    Expect(ml::ChapterCount(25)==3 && ml::ChapterCount(0)==0 && ml::ChapterOf(19)==1 && ml::ChapterOf(-1)==-1,"chapters of ten");
    ml::Line lines[64];
    int count=ml::Build(items,25,ml::Query{Filter::all,nullptr,1},lines,64);
    // chapter 1: 12-13 next (FIRST!), 10-11 cleared, 14-19 locked: 3 headings + 10 rows
    Expect(count==13 && lines[0].heading && lines[0].section==ml::Section::next && lines[1].entry==12 &&
           lines[3].heading && lines[3].section==ml::Section::cleared && lines[4].entry==10 && lines[6].heading &&
           lines[6].section==ml::Section::locked && lines[12].entry==19,
           "a chapter: its sections in order (next first), each under its heading");
    Expect(ml::Landing(lines,count)==12 && ml::LineOf(lines,count,13)==2 && ml::LineOf(lines,count,3)==-1,
           "a chapter entered at its first 接下来");
    count=ml::Build(items,25,ml::Query{Filter::all,nullptr,0},lines,64);
    Expect(count==11 && ml::Landing(lines,count)==0,"no 接下来 in the chapter: its first row");
    count=ml::Build(items,25,ml::Query{Filter::all,L"大宫",0},lines,64);
    Expect(count==6 && lines[1].entry==20 && lines[5].entry==24,"searching: every chapter's matches, the place name too");
    count=ml::Build(items,25,ml::Query{Filter::all,L"mission 1",0},lines,64);
    Expect(count==14,"searching titles (1, 10-19) in their sections");
    count=ml::Build(items,25,ml::Query{Filter::open,nullptr,0},lines,64);
    Expect(count==0 && !ml::ChapterHasRows(items,25,Filter::open,0) && ml::ChapterHasRows(items,25,Filter::open,1),
           "未通关: chapter 0 (all cleared) empty");
    Expect(ml::FilterHasAny(items,25,Filter::all) && ml::FilterHasAny(items,25,Filter::open) &&
           !ml::FilterHasAny(items,12,Filter::open),"未通关 with every mission cleared: nothing");

    // The cursor.
    ml::Cursor c{0,9};
    c=ml::Move(items,25,Filter::all,nullptr,c,1,lines,64);
    Expect(c.chapter==1 && c.entry==12,"down past the chapter's last row: the next chapter's first (next section first)");
    c=ml::Move(items,25,Filter::all,nullptr,c,-1,lines,64);
    Expect(c.chapter==0 && c.entry==9,"up past the first: the previous chapter's last");
    c=ml::Move(items,25,Filter::all,nullptr,ml::Cursor{0,0},-1,lines,64);
    Expect(c.chapter==0 && c.entry==0,"up at the very first: stays");
    c=ml::Move(items,25,Filter::all,nullptr,ml::Cursor{2,24},1,lines,64);
    Expect(c.chapter==2 && c.entry==24,"down at the very last: stays");
    c=ml::Move(items,25,Filter::all,nullptr,ml::Cursor{1,13},1,lines,64);
    Expect(c.entry==10,"down across a heading (next -> cleared): the next row");
    c=ml::Chapter(items,25,Filter::all,ml::Cursor{0,3},1,lines,64);
    Expect(c.chapter==1 && c.entry==12,"RB: the next chapter, on its 接下来");
    c=ml::Chapter(items,25,Filter::all,ml::Cursor{2,22},1,lines,64);
    Expect(c.chapter==2 && c.entry==22,"RB at the last chapter: stays");
    c=ml::Chapter(items,25,Filter::open,ml::Cursor{1,12},-1,lines,64);
    Expect(c.chapter==1 && c.entry==12,"LB with the filter: an empty chapter skipped (none before)");
    c=ml::Settle(items,25,Filter::open,nullptr,ml::Cursor{0,3},lines,64);
    Expect(c.chapter==1 && c.entry==12,"a filter hiding the cursor: the nearest chapter with rows");
    c=ml::Settle(items,25,Filter::all,L"大宫",ml::Cursor{0,3},lines,64);
    Expect(c.entry==20 && c.chapter==2,"a search hiding the cursor: the first match");
    c=ml::Settle(items,12,Filter::open,nullptr,ml::Cursor{0,3},lines,64);
    Expect(c.entry==-1,"nothing anywhere: no entry");
    c=ml::Move(items,25,Filter::all,L"大宫",ml::Cursor{2,24},1,lines,64);
    Expect(c.entry==24,"searching: stops at the end");
    ml::Cursor shown{};
    Expect(ml::Show(items,25,Filter::all,nullptr,17,shown) && shown.chapter==1 && shown.entry==17 &&
           !ml::Show(items,25,Filter::open,nullptr,3,shown),"an entry chosen elsewhere: its chapter shown, unless hidden");

    // Typing.
    using ml::Typed;
    Expect(ml::Classify(L'w',false)==Typed::command && ml::Classify(L'Q',false)==Typed::command &&
           ml::Classify(L'r',false)==Typed::command && ml::Classify(L'm',false)==Typed::append &&
           ml::Classify(L'大',false)==Typed::append && ml::Classify(L'w',true)==Typed::append &&
           ml::Classify(L' ',false)==Typed::command && ml::Classify(L' ',true)==Typed::append,
           "nothing typed: the command letters stay; else typed");
    Expect(ml::Classify(L'y',false)==Typed::command && ml::Classify(L'F',false)==Typed::command &&
           ml::Classify(L'[',false)==Typed::command && ml::Classify(L']',false)==Typed::command,
           "every key with a job of its own starts no search");
    Expect(ml::Classify(0x08,true)==Typed::erase && ml::Classify(0x08,false)==Typed::ignore && ml::Classify(0x0D,true)==Typed::ignore &&
           ml::Classify(0x1B,true)==Typed::ignore,"Backspace erases; Enter / Esc are no characters");
    wchar_t s[32]{};
    Expect(ml::Apply(s,32,L'大',Typed::append) && ml::Apply(s,32,L'宫',Typed::append) && std::wcscmp(s,L"大宫")==0 &&
           ml::Apply(s,32,0,Typed::erase) && std::wcscmp(s,L"大")==0 && ml::Apply(s,32,0,Typed::erase) &&
           !ml::Apply(s,32,0,Typed::erase) && !ml::Apply(s,32,L'a',Typed::command),"typing and erasing");
    for(int i=0;i<40;++i)ml::Apply(s,32,L'a',Typed::append);
    Expect(static_cast<int>(std::wcslen(s))==ml::kSearchMost,"the search kept to the box");

    // Scrolling: a window of 300 px over 13 lines (34 / 62 px).
    count=ml::Build(items,25,ml::Query{Filter::all,nullptr,1},lines,64);
    Expect(ml::Scroll(lines,count,1,0,300.f)==0,"the cursor in the window: kept");
    const int first=ml::Scroll(lines,count,12,0,300.f);
    float y=0.f;
    for(int i=first;i<=12;++i)y+=ml::LineHeight(lines[i]);
    Expect(first>0 && y<=300.f,"the cursor below: scrolled just enough");
    Expect(ml::Scroll(lines,count,4,first,300.f)==3,"a section's first row brings its heading");
    Expect(ml::Scroll(lines,count,1,10,2000.f)==0,"everything fits: from the top");
    const float rowY=ml::LineTop(lines,0,1)+10.f;
    Expect(ml::RowAt(lines,count,0,100.f,rowY)==1 && ml::RowAt(lines,count,0,100.f,ml::kListTop+5.f)==-1 &&
           ml::RowAt(lines,count,0,700.f,rowY)==-1,"the row under the pointer (a heading is none)");

    const ml::Box row=ml::RowBox(ml::LineTop(lines,0,1));
    Expect(ml::RowAt(lines,count,0,row.x0+1.f,row.y0+1.f)==1 && ml::RowAt(lines,count,0,row.x1-1.f,row.y1-1.f)==1 &&
           ml::RowAt(lines,count,0,row.x0-1.f,row.y0+1.f)==-1 && ml::RowAt(lines,count,0,row.x0+1.f,row.y1+1.f)==-1,
           "a row is clicked on exactly its drawn box");

    // Every button at least 40 px high, none over another.
    const ml::Box buttons[]={ml::ShellTab(0),ml::ShellTab(3),ml::kMedalToggle,ml::kPackChip,ml::FilterChip(0),ml::FilterChip(1),
        ml::kSearchBox,ml::kSearchClear,ml::kChapterPrev,ml::kChapterNext,row,ml::DifficultyBox(0),ml::DifficultyBox(1),
        ml::DifficultyBox(3),ml::DifficultyBox(4),ml::kUnbindPreset,ml::PresetBox(0),ml::PresetBox(2),ml::PresetBox(3),
        ml::PresetBox(7),ml::kLaunchButton};
    constexpr int kButtons=static_cast<int>(std::size(buttons));
    bool high=true,apart=true;
    for(int i=0;i<kButtons;++i) {
        high=high && buttons[i].y1-buttons[i].y0>=40.f;
        for(int j=0;j<i;++j)
            apart=apart && (buttons[i].x1<=buttons[j].x0 || buttons[j].x1<=buttons[i].x0 || buttons[i].y1<=buttons[j].y0 ||
                            buttons[j].y1<=buttons[i].y0);
    }
    Expect(high,"every button 40 px high");
    Expect(apart,"no button over another");
    // The focus walks them by where they lie.
    using crew::focusnav::Dir;
    const auto next=[&](int from,Dir d){return crew::focusnav::Next(buttons,kButtons,from,d);};
    Expect(next(20,Dir::up)==19 && next(16,Dir::right)==17 && next(11,Dir::down)==13 && next(8,Dir::right)==9 && next(4,Dir::right)==5 &&
           next(0,Dir::left)==0 && next(20,Dir::down)==20 && next(-1,Dir::up)==0 && crew::focusnav::Next(buttons,0,0,Dir::up)==-1,
           "the focus moves to the next button that way, stops at the ends");
    bool reached=true;
    for(int want=0;want<kButtons;++want) {
        bool seen[kButtons]{};
        seen[20]=true;
        for(int pass=0;pass<kButtons;++pass)
            for(int i=0;i<kButtons;++i)
                if(seen[i])for(Dir d:{Dir::up,Dir::down,Dir::left,Dir::right})seen[next(i,d)]=true;
        reached=reached && seen[want];
    }
    Expect(reached,"every button reached from 出击");
    Expect(crew::focusnav::Nearest(buttons,kButtons,ml::PresetBox(7))==19 && crew::focusnav::Nearest(buttons,0,buttons[0])==-1,"the nearest button");

    // The mouse: a click is let go where it was pressed; the map drags, from a marker too.
    {
        using ml::Spot;
        ml::Mouse m;
        float dx=0.f,dy=0.f;
        const ml::On go{Spot::launch,0},chip{Spot::chip,1},pin{Spot::marker,7};
        const auto step=[&](bool down,bool was,ml::On at,float x,float y){return m.Step(down,was,at,x,y,&dx,&dy).spot;};
        Expect(step(true,false,go,5.f,5.f)==Spot::none && step(true,true,go,6.f,5.f)==Spot::none && step(false,true,go,50.f,5.f)==Spot::launch,
               "clicked at the release, however far on the same button");
        Expect(step(true,false,go,5.f,5.f)==Spot::none && step(false,true,chip,9.f,5.f)==Spot::none,"let go on another button: nothing");
        Expect(step(true,true,go,5.f,5.f)==Spot::none && step(false,true,go,5.f,5.f)==Spot::none,"held since before: nothing");
        Expect(step(true,false,pin,5.f,5.f)==Spot::none && step(true,true,pin,8.f,5.f)==Spot::none && dx==0.f &&
               step(false,true,pin,8.f,5.f)==Spot::marker,"a marker clicked with a shaky hand");
        step(true,false,pin,5.f,5.f);
        step(true,true,ml::On{Spot::map,0},25.f,5.f);
        Expect(dx==20.f && dy==0.f && m.dragging,"past the threshold the map goes along, from the press on");
        step(true,true,pin,20.f,5.f);
        Expect(dx==-5.f && step(false,true,pin,20.f,5.f)==Spot::none && !m.dragging,"a drag ending on a marker chooses nothing");
        step(true,false,go,5.f,5.f);
        step(true,true,ml::On{Spot::map,0},90.f,90.f);
        Expect(dx==0.f && !m.dragging,"a button pressed does not drag the map");
    }

    // The layout: the chips left of the search box, apart; the side column's pieces inside it, in order.
    bool chips=true;
    for(int i=0;i<ml::kFilterCount;++i) {
        const ml::Box b=ml::FilterChip(i);
        chips=chips && ml::FilterAt((b.x0+b.x1)/2,(b.y0+b.y1)/2)==i && b.x1<=ml::kSearchBox.x0 && (i==0 || ml::FilterChip(i-1).x1<b.x0);
    }
    Expect(chips && ml::FilterAt(10.f,40.f)==-1,"the filter chips");
    Expect(ml::DifficultyBox(4).y1<ml::kPresetTop && ml::PresetBox(7).y1<ml::kLaunchButton.y0-66.f &&
           ml::DifficultyBox(2).x1<=ml::kSideX1+0.01f && ml::kLaunchButton.y1<=ml::kSidePanel.y1,"the side column in order");
    Expect(ml::DifficultyCount(false)==3 && ml::DifficultyCount(true)==5 && ml::StepDifficulty(2,1,3)==2 &&
           ml::StepDifficulty(0,-1,5)==0 && ml::StepDifficulty(1,1,5)==2 && ml::StepDifficulty(4,1,3)==0,"the difficulty steps");
    Expect(ml::kFocusX>ml::kListPanel.x1 && ml::kFocusX<ml::kSidePanel.x0,"the camera's target between the columns");

    // The 任务包 chip left of the filters, its menu under it (right edges lined up), at most kPackRows rows.
    const ml::Box pm=ml::PackMenuBox(3),pmax=ml::PackMenuBox(40);
    Expect(ml::kPackChip.x1<ml::FilterChip(0).x0 && ml::kPackChip.x0>0.f && pm.y0>ml::kPackChip.y1 && pm.x1==ml::kPackChip.x1 &&
           pmax.y1-pmax.y0==2.f*ml::kPackMenuPad+ml::kPackRowH*static_cast<float>(ml::kPackRows) && pmax.y1<=ml::kMapArea.y1,
           "the pack chip and its menu");
    Expect(ml::PackRowAt(pm,3,pm.x0+10.f,ml::PackRowTop(pm,1)+5.f)==1 && ml::PackRowAt(pm,3,pm.x0+10.f,pm.y0+2.f)==-1 &&
           ml::PackRowAt(pm,3,pm.x0+10.f,ml::PackRowTop(pm,3)+5.f)==-1 && ml::PackRowAt(pm,3,pm.x0-5.f,ml::PackRowTop(pm,0)+5.f)==-1,
           "the pack under the pointer");
    const ml::Box packRow=ml::PackRowBox(pm,1);
    Expect(packRow.y1-packRow.y0>=40.f && ml::PackRowAt(pm,3,packRow.x0+1.f,packRow.y1-1.f)==1 &&
           ml::PackRowAt(pm,3,packRow.x0+1.f,packRow.y1+1.f)==-1,"a pack row is clicked on exactly its drawn box");
    Expect(ml::PackFirst(3,5)==0 && ml::PackFirst(11,20)==0 && ml::PackFirst(12,20)==1 && ml::PackFirst(19,20)==8,
           "the cursor's pack in view");
    Expect(ml::StepPack(0,-1,4)==0 && ml::StepPack(3,1,4)==3 && ml::StepPack(1,1,4)==2 && ml::StepPack(0,1,0)==-1,
           "up / down stop at the ends");
    Expect(ml::Classify(0x09,false)==Typed::ignore && ml::Classify(0x09,true)==Typed::ignore,"Tab (the pack menu) is no character");

    // The briefing wrapped: at its own breaks, before the character past the width, Latin at a space.
    int ws[8],wl[8];
    bool more=false;
    int wn=ml::Wrap(L"一二三四五六七",3*20.f,20.f,ws,wl,8,&more);
    Expect(wn==3 && wl[0]==3 && ws[1]==3 && wl[2]==1 && !more,"CJK broken by width");
    wn=ml::Wrap(L"甲\n乙丙",200.f,20.f,ws,wl,8,&more);
    Expect(wn==2 && wl[0]==1 && ws[1]==2 && wl[1]==2,"its own line break");
    wn=ml::Wrap(L"alpha beta gamma",8*20.f*ml::kLatinEm+1.f,20.f,ws,wl,8,&more);
    Expect(wn==3 && wl[0]==5 && ws[1]==6 && wl[1]==4 && ws[2]==11,"Latin at its spaces");
    wn=ml::Wrap(L"一二三四五六七",20.f,20.f,ws,wl,2,&more);
    Expect(wn==2 && more,"cut at the most lines, the rest flagged");
    Expect(ml::Wrap(nullptr,100.f,20.f,ws,wl,8,&more)==0 && ml::Wrap(L"",100.f,20.f,ws,wl,8,&more)==0,"no text: no lines");
}

// The stacked list (worldmap_logic.h §12.4): a gathered marker's missions in order, beside it inside the map area, never
// over it nor the chosen marker, its rows hit and stepped, following its group and going when the group splits.
void Stacked() {
    const int place[]={7,3,9,7,-1,9,3};
    const int state[]={0,3,2,1,1,0,3};
    const Pixel at[]={{300.f,300.f},{900.f,300.f},{320.f,310.f},{300.f,300.f},{0.f,0.f},{320.f,310.f},{900.f,300.f}};
    Marker marks[7];
    Group groups[7];
    int used[7];
    const int n=Gather(place,state,at,7,false,marks,groups,7,used);
    int rows[7];
    const int g=marks[0].group;
    const int count=StackEntries(marks,state,7,g,rows,7);
    Expect(count==4 && rows[0]==3 && rows[1]==2 && rows[2]==5 && rows[3]==0,
           "a stack's rows: open, branch, then cleared (the latest first)");
    Expect(StackEntries(marks,state,7,-1,rows,7)==0 && StackEntries(marks,state,7,g,rows,2)==2,"no group: none; capacity kept");
    const StackBox area{0.f,0.f,1200.f,800.f};
    const Pixel none{-1.f,-1.f};
    // Beside the marker (right first), inside the area, not over it.
    StackBox b=StackPlace(Pixel{300.f,300.f},kGroupRadius,4,area,none,0.f);
    Expect(b.x0>=300.f+kGroupRadius && Near(b.x1-b.x0,kStackW) && Near(b.y1-b.y0,StackHeight(4)) &&
           Near((b.y0+b.y1)*0.5f,300.f),"right of the marker, centred on it");
    b=StackPlace(Pixel{1180.f,300.f},kGroupRadius,4,area,none,0.f);
    Expect(b.x1<=1180.f-kGroupRadius && b.x0>=area.x0,"at the right edge: on the left");
    b=StackPlace(Pixel{600.f,10.f},kGroupRadius,4,area,none,0.f);
    Expect(b.y0>=area.y0 && b.y1<=area.y1 && !DiscMeets(b,Pixel{600.f,10.f},kGroupRadius),"at the top edge: moved inside, clear of it");
    // The chosen marker to its right: the list goes elsewhere.
    b=StackPlace(Pixel{300.f,300.f},kGroupRadius,4,area,Pixel{500.f,300.f},kPinRadius);
    Expect(!DiscMeets(b,Pixel{300.f,300.f},kGroupRadius) && !DiscMeets(b,Pixel{500.f,300.f},kPinRadius),
           "neither its marker nor the chosen one covered");
    bool inside=true,clear=true;
    for(float y=20.f;y<800.f;y+=37.f)
        for(float x=20.f;x<1200.f;x+=41.f) {
            const StackBox s=StackPlace(Pixel{x,y},kGroupRadius,9,area,none,0.f);
            inside=inside && s.x0>=area.x0 && s.x1<=area.x1 && s.y0>=area.y0 && s.y1<=area.y1;
            clear=clear && !DiscMeets(s,Pixel{x,y},kGroupRadius);
        }
    Expect(inside && clear,"anywhere on the map: inside the area, never over its marker");
    // Rows: shown at most kStackRows, scrolled to the cursor; hit; stepped.
    Expect(StackShown(3)==3 && StackShown(20)==kStackRows && StackShown(0)==0,"rows shown");
    Expect(StackFirst(0,20,5)==0 && StackFirst(12,20,0)==12-kStackRows+1 && StackFirst(-1,20,30)==20-kStackRows &&
           StackFirst(2,3,1)==0,"scrolled to keep the cursor's row in view");
    b=StackBox{100.f,100.f,100.f+kStackW,100.f+StackHeight(4)};
    Expect(StackRowAt(b,4,0,150.f,100.f+kStackHead+kStackRowH*1.5f)==1 && StackRowAt(b,4,0,150.f,110.f)==-1 &&
           StackRowAt(b,4,0,50.f,200.f)==-1 && StackRowAt(b,4,0,150.f,b.y1-2.f)==-1,"a row hit; the head, outside, the foot: none");
    Expect(StackRowAt(b,20,5,150.f,100.f+kStackHead+2.f)==5,"a scrolled list's first row");
    const StackBox stackRow=StackRowBox(b,1);
    Expect(stackRow.y1-stackRow.y0>=40.f && StackRowAt(b,4,0,stackRow.x0+1.f,stackRow.y1-1.f)==1 &&
           StackRowAt(b,4,0,stackRow.x0+1.f,stackRow.y1+1.f)==-1 && StackRowAt(b,4,0,stackRow.x0-1.f,stackRow.y0+5.f)==-1,
           "a stacked row is clicked on exactly its drawn box");
    Expect(StackStep(-1,1,4)==0 && StackStep(-1,-1,4)==3 && StackStep(3,1,4)==3 && StackStep(0,-1,4)==0 &&
           StackStep(1,1,4)==2 && StackStep(0,1,0)==-1,"stepped without wrapping");
    // Following its group: kept while gathered and on the map; gone split, spread, off the map.
    Expect(StackGroup(marks,groups,n,7,3,area)==g,"its anchor's gathered group");
    Expect(StackGroup(marks,groups,n,7,4,area)<0 && StackGroup(marks,groups,n,7,-1,area)<0,"an anchor off the map: none");
    Expect(StackGroup(marks,groups,n,7,3,StackBox{500.f,0.f,1200.f,800.f})<0,"its group off the map area: gone");
    Group other[7];
    Marker otherMarks[7];
    const int m=Gather(place,state,at,7,true,otherMarks,other,7,used);
    Expect(StackGroup(otherMarks,other,m,7,3,area)<0,"spread (zoomed in at ExpandZoom): gone");
    const Pixel apart[]={{300.f,300.f},{900.f,300.f},{600.f,310.f},{300.f,300.f},{0.f,0.f},{600.f,310.f},{900.f,300.f}};
    const int k=Gather(place,state,apart,7,false,otherMarks,other,7,used);
    const int gk=StackGroup(otherMarks,other,k,7,3,area);
    Expect(gk>=0 && other[gk].count==2 && StackEntries(otherMarks,state,7,gk,rows,7)==2,
           "split in two: it follows its anchor's half, its rows re-read");
}

int main() {
    Table();
    Projection();
    Tiles();
    Views();
    Routes();
    Markers();
    Rows();
    Drawing();
    Opening();
    Input();
    SelectFit();
    Stage2();
    Routes2();
    Sliding();
    MissionList();
    Stacked();
    std::printf("%d checks, %d failed\n",checks,failures);
    return failures ? 1 : 0;
}
