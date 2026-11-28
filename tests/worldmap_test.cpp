// src/worldmap_logic.h: the world map's table, projection, view, routes, marker fan and picking (offline).
#include "../src/worldmap_logic.h"
#include "../src/mission_list_logic.h"

#include <cmath>
#include <cstdio>
#include <cwchar>

using namespace worldmap;

namespace {
int checks=0,failures=0;
void Expect(bool ok,const char* what) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL: %s\n",what);}
}
bool Near(float a,float b,float eps=1e-3f) { return std::fabs(a-b)<=eps; }

void Table() {
    Expect(kPlaceCount>=40 && kMissionCount==483,"45 places, 483 missions (EDF6 206, EDF5 139, EDF4.1 138)");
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
    Expect(Near(Fan(0,10.f).x,0.f) && Near(Fan(0,10.f).y,0.f),"the first centred");
    float least=1e9f;
    Pixel f[30];
    for(int i=0;i<30;++i)f[i]=Fan(i,12.f);
    for(int i=0;i<30;++i)for(int j=i+1;j<30;++j){const float dx=f[i].x-f[j].x,dy=f[i].y-f[j].y;const float d=std::sqrt(dx*dx+dy*dy);if(d<least)least=d;}
    Expect(least>=6.f,"30 markers on one place stay apart");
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
    Expect(!OverPanels(kMapFocus),"the focus is not under the kept windows");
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
    Expect(OverPanels(Pixel{1000.f,300.f}) && OverPanels(Pixel{1000.f,800.f}) && !OverPanels(Pixel{500.f,500.f}) &&
           !OverPanels(Pixel{1000.f,900.f}),"the kept windows' area");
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

// Stage 2: pins by place, left / right, the panel, the opening frame, the route over the seam.
void Stage2() {
    // Entries: place / state. Place 7: cleared, open; place 3: locked only; place 9: branch, cleared; -1: unknown.
    const int place[]={7,3,9,7,-1,9,3};
    const int state[]={0,3,2,1,1,0,3};
    Pin pins[8];
    const int n=GroupPins(place,state,7,pins,8);
    Expect(n==3 && pins[0].place==7 && pins[1].place==3 && pins[2].place==9,"a pin a place, in first-seen order, unknown left out");
    Expect(pins[0].count==2 && pins[0].state==1 && pins[0].first==0,"open beats cleared; the count; the first entry");
    Expect(pins[1].count==2 && pins[1].state==3,"a place with only locked rows still has its pin");
    Expect(pins[2].state==2,"branch beats cleared");
    Expect(GroupPins(place,state,7,pins,2)==2 && pins[0].count==2,"capacity: later places dropped, counts kept");
    Expect(StateRank(1)<StateRank(2) && StateRank(2)<StateRank(0) && StateRank(0)<StateRank(3),"open > branch > cleared > locked");
    Expect(StateColour(1)!=StateColour(2) && StateColour(0)!=StateColour(3),"each state its colour");
    Expect(FirstEnterable(place,state,7,7)==3 && FirstEnterable(place,state,7,9)==2 && FirstEnterable(place,state,7,3)==-1,
           "the first open row, else cleared; none when all locked");
    const int cleared[]={5,5};
    const int cs[]={0,0};
    Expect(FirstEnterable(cleared,cs,2,5)==0,"all cleared: the first");
    int at[4];
    Expect(EntriesAt(place,7,7,at,4)==2 && at[0]==0 && at[1]==3,"a place's entries in list order");

    // Left / right.
    const Pixel p[]={{500.f,500.f},{600.f,505.f},{560.f,300.f},{300.f,500.f},{700.f,500.f}};
    bool ok[]={true,true,true,true,false};
    Expect(Neighbour(p,ok,5,0,1)==1,"right: the near one across beats the one up");
    Expect(Neighbour(p,ok,5,0,-1)==3,"left");
    Expect(Neighbour(p,ok,5,1,1)==-1,"nothing enterable further right");
    Expect(Neighbour(p,ok,5,9,1)==-1,"no pin chosen");

    // The panel.
    Expect(ScrollFirst(5,4,18)==0 && ScrollFirst(40,0,18)==0 && ScrollFirst(40,20,18)==11 && ScrollFirst(40,39,18)==22,
           "the window follows the cursor, clamped at both ends");
    Expect(ScrollFirst(40,-1,18)==0,"no cursor: the top");
    Expect(kPanelRows>=15 && kPanelLines==kPanelRows-3,"the panel shows 本关出动, at least 12 missions and the keys");
    Expect(PanelLineAt(Pixel{kPanel.x0+10.f,kPanelFirstLine+kPanelRow*2.5f},5)==2 &&
           PanelLineAt(Pixel{kPanel.x0+10.f,kPanelFirstLine+kPanelRow*6.5f},5)==-1 &&
           PanelLineAt(Pixel{kPanel.x0+10.f,kPanel.y0+5.f},5)==-1 && PanelLineAt(Pixel{100.f,500.f},5)==-1 &&
           PanelLineAt(Pixel{kPanel.x0+10.f,kLaunchRow.y0+5.f},5)==-1,"the line under the pointer (本关出动 is no line)");
    Expect(PanelLineTop(0)==kLaunchRow.y1 && PanelLineTop(kPanelLines)+2.f*kPanelRow<=kPanel.y1,
           "the lines under 本关出动, the two key rows under the last line");
    Expect(!OverPanels(Pixel{kPanel.x0+1.f,500.f}) && OverPanel(Pixel{kPanel.x0+1.f,500.f}) && !In(kPanel,kMapFocus),
           "the panel right of the kept windows");
    wchar_t num[8];
    Expect(MissionNumber(0,0,num,8)==1 && std::wcscmp(num,L"1")==0 && MissionNumber(146,0,num,8)==3 && std::wcscmp(num,L"147")==0,
           "the number is row + 1");
    Expect(MissionNumber(12,1,num,8)==3 && std::wcscmp(num,L"???")==0,"a branch row's number is ???");
    Expect(MissionNumber(5,0,num,2)==0,"too small: nothing");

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

// Pins near each other: grouped in the all-Japan view (the real places), apart once a group is chosen.
void Groups() {
    const Screen s{1920.f,1080.f};
    // Every Japanese place, one mission each, open.
    Pin pins[64];
    MapPoint m[64];
    int n=0;
    for(int i=0;i<kPlaceCount && n<64;++i) {
        if(kPlaces[i].region==Region::europe || kPlaces[i].region==Region::africa)continue;
        pins[n]=Pin{i,1,1,n};
        m[n]=Project(kPlaces[i].lat,kPlaces[i].lon);
        ++n;
    }
    Expect(n>=30,"the Japanese places");
    const View japan=FrameIn(m,n,s);
    Pixel at[64];
    for(int i=0;i<n;++i)at[i]=ToScreen(japan,s,m[i]);
    int groupOf[64];
    Group g[64];
    const int groups=GroupNear(at,pins,n,kGroupDistance,false,groupOf,g);
    int chiyoda=-1;
    for(int i=0;i<n;++i)if(std::wcscmp(kPlaces[pins[i].place].id,L"chiyoda")==0)chiyoda=i;
    Expect(chiyoda>=0 && groups<n && g[groupOf[chiyoda]].members>=3,"all Japan: Kanto's places one group of 3 or more");
    int missions=0;
    for(int k=0;k<groups;++k)missions+=g[k].missions;
    Expect(missions==n,"every mission counted once");
    bool apart=true;
    // Kanto chosen, then the group chiyoda is in, again, until it stands alone: a few steps, every pin apart then.
    const int kantoSize=g[groupOf[chiyoda]].members;
    View v=japan;
    int steps=0;
    while(g[groupOf[chiyoda]].members>1 && steps<8) {
        MapPoint members[64];
        int k=0;
        const int mine=groupOf[chiyoda];
        for(int i=0;i<n;++i)if(groupOf[i]==mine)members[k++]=m[i];
        const View next=SplitView(v,members,k,s);
        Expect(next.zoom>v.zoom || Nearest(v,s),"a group chosen: nearer");
        v=next;
        ++steps;
        for(int i=0;i<n;++i)at[i]=ToScreen(v,s,m[i]);
        GroupNear(at,pins,n,kGroupDistance,Nearest(v,s),groupOf,g);
    }
    Expect(g[groupOf[chiyoda]].members==1,"chiyoda stands alone after choosing its groups");
    Expect(In(Area{0.f,0.f,s.w,s.h},g[groupOf[chiyoda]].at),"and on screen");
    for(int i=0;i<n;++i)at[i]=ToScreen(v,s,m[i]);
    const int after=GroupNear(at,pins,n,kGroupDistance,Nearest(v,s),groupOf,g);
    for(int a=0;a<after;++a)
        for(int b=a+1;b<after;++b) {
            const float dx=g[a].at.x-g[b].at.x,dy=g[a].at.y-g[b].at.y;
            if(dx*dx+dy*dy<0.7f*kGroupDistance*0.7f*kGroupDistance)apart=false;
        }
    Expect(apart,"then no two pins nearer than 0.7 of the group distance");
    std::printf("groups: all Japan %d of %d places, Kanto %d; chiyoda alone after %d choices at zoom %.1f (most %.1f)\n",groups,n,
                kantoSize,steps,static_cast<double>(v.zoom),static_cast<double>(MostZoom(s)));
    // Two pins on one spot at MostZoom: fanned apart.
    const Pixel same[2]={{500.f,500.f},{500.f,500.f}};
    const Pin two[2]={{1,2,0,0},{2,3,1,1}};
    Expect(GroupNear(same,two,2,kGroupDistance,false,groupOf,g)==1 && g[0].missions==5 && g[0].state==1 && g[0].members==2,
           "one spot: one group, missions summed, the best state");
    Expect(GroupNear(same,two,2,kGroupDistance,true,groupOf,g)==2 && std::fabs(g[0].at.x-g[1].at.x)+std::fabs(g[0].at.y-g[1].at.y)>20.f,
           "at the nearest view: fanned apart");
    float cut=0.f;
    Expect(!RouteClear(Pixel{0.f,0.f},Pixel{40.f,0.f},kPinRadius,&cut) && RouteClear(Pixel{0.f,0.f},Pixel{130.f,0.f},kPinRadius,&cut) &&
           Near(cut,0.1f),"a route shorter than two pin diameters: no line; else its ends cleared");
}

// Stage 6 (docs/plan-2026-11-24-ui-rewrite.md): the 整备 tab bar and chips, 本关出动, the campaign's progress.
void Stage6() {
    // The map version of the armory tabs fits between the game's title and the mission lists.
    bool tabs=true;
    for(int i=0;i<kTabCount;++i){
        const auto r=MapTab(i);
        tabs=tabs && TitleTabAt(Pixel{(r.x0+r.x1)/2,(r.y0+r.y1)/2})==i;
    }
    Expect(tabs && TitleTabAt(Pixel{100.f,50.f})==-1 && TitleTabAt(Pixel{500.f,500.f})==-1,"a tab under the pointer");
    const auto c2=MapChip(2,3);
    Expect(TitleChipAt(3,Pixel{(c2.x0+c2.x1)/2,(c2.y0+c2.y1)/2})==2 && TitleChipAt(0,Pixel{(c2.x0+c2.x1)/2,(c2.y0+c2.y1)/2})==-1,
           "a chip under the pointer (none without presets)");
    const auto last=MapChip(7,8),lastTab=MapTab(kMapTab);
    Expect(last.x1<=kMapTitle.x1 && MapChip(0,8).x0>lastTab.x1,"eight chips clear of the tabs");
    // The strip is 整备's own tab table (armory_tabs.h): 外观 shown, the map on 任务, the last.
    namespace at=crew::armory::tabs;
    Expect(kTabCount==at::kCount && kTabCount==5 && kMapTab==at::kMission && kMapTab==kTabCount-1 &&
           at::kName[at::kLook]==hudtext::Tx::armoryTabLook && at::kName[kMapTab]==hudtext::Tx::armoryTabMission,
           "the map's tab strip is 整备's, 外观 included, the map on 任务");
    Expect(OverTitle(Pixel{1000.f,150.f}) && !OverTitle(Pixel{1000.f,50.f}) && !OverTitle(Pixel{1000.f,200.f}),
           "the native title and mission region do not receive the armory tab hits");
    Expect(kProgressBar.y0>=kMapTitle.y1 && kProgressBar.y1<=kOpenArea.y0 && kProgressBar.x1<=kOpenArea.x1,
           "the progress bar between the title bar and the open area");
    // Q / E on the map step the 整备 tabs as in 整备: Q from the map (the last) to 外观, E stays; no wrap at either end.
    Expect(StepMapTab(kMapTab,-1)==at::kLook && StepMapTab(kMapTab,1)==kMapTab && StepMapTab(0,-1)==0 &&
           StepMapTab(1,1)==2 && StepMapTab(2,0)==2,"the map's tab keys stop at both ends");
    // The panel's three key lines: under the last mission line (and its more-below arrow), inside the panel.
    Expect(kPanelKeysTop>=PanelLineTop(kPanelLines) && PanelKeyTop(kPanelKeyLines)<=kPanel.y1 &&
           PanelKeyTop(1)-PanelKeyTop(0)>=24.f,"the key lines under the missions, apart, inside the panel");
    // 本关出动: the remembered preset while the book has it, else the one in force.
    Expect(LaunchPreset(2,0,3)==2 && LaunchPreset(5,1,3)==1 && LaunchPreset(-1,1,3)==1 && LaunchPreset(-1,-1,3)==-1 &&
           LaunchPreset(0,0,0)==-1,"the launch preset");
    Expect(StepPreset(0,1,3)==1 && StepPreset(2,1,3)==0 && StepPreset(0,-1,3)==2 && StepPreset(-1,1,3)==0 &&
           StepPreset(-1,-1,3)==2 && StepPreset(0,1,0)==-1,"本关出动 stepped, wrapping");
    const int states[]={0,0,1,2,3,4,0};
    const Progress p=CountProgress(states,7);
    Expect(p.cleared==3 && p.shown==6 && Near(ProgressShare(p),0.5f) && ProgressShare(Progress{})==0.f,"the campaign's progress");
}

// Who is on screen while the select slides (worldmap_logic.h Motion / SelectCover): the stock windows moving are never
// left showing; 整备 waiting under a closing select is painted over it; the hold of 整备 ends once the map is on.
void Sliding() {
    MotionTrack t;
    // the slide in: from (0, -10.2) up to rest, two draws in place before at rest
    Expect(MotionStep(t,true,0.f,-10.2f)==Motion::entering,"the first draw: entering");
    Expect(MotionStep(t,true,0.f,-6.f)==Motion::entering && MotionStep(t,true,0.f,-1.f)==Motion::entering,"moving: entering");
    Expect(MotionStep(t,true,0.f,0.f)==Motion::entering,"arrived, not yet still");
    Expect(MotionStep(t,true,0.f,0.f)==Motion::entering,"one draw in place: still entering");
    Expect(MotionStep(t,true,0.f,0.f)==Motion::rest && MotionStep(t,true,0.f,0.f)==Motion::rest,"two in place: at rest");
    // the slide out
    Expect(MotionStep(t,true,0.f,-0.5f)==Motion::leaving && MotionStep(t,true,0.f,-5.f)==Motion::leaving,"moving after rest: leaving");
    Expect(MotionStep(t,false,0.f,0.f)==Motion::rest,"an unreadable transform: at rest");
    MotionTrack fresh;
    Expect(MotionStep(fresh,true,0.f,0.f)==Motion::entering && MotionStep(fresh,true,0.f,0.f)==Motion::entering &&
           MotionStep(fresh,true,0.f,0.f)==Motion::rest,"no slide at all: at rest from the third draw");
    // what covers the stock draw
    Expect(CoverFor(true,Motion::entering,false)==SelectCover::whole && CoverFor(true,Motion::leaving,false)==SelectCover::whole,
           "moving: the whole new screen over the stock draw");
    Expect(CoverFor(true,Motion::rest,false)==SelectCover::frames,"at rest: the map over the empty frame, the kept windows shown");
    Expect(CoverFor(false,Motion::entering,false)==SelectCover::none && CoverFor(false,Motion::rest,false)==SelectCover::none,
           "the map not drawn: the stock list as it is");
    Expect(CoverFor(true,Motion::leaving,true)==SelectCover::armory && CoverFor(false,Motion::leaving,true)==SelectCover::armory &&
           CoverFor(true,Motion::entering,true)==SelectCover::armory,"整备 waiting under a moving select: 整备 over it");
    Expect(CoverFor(true,Motion::rest,true)==SelectCover::frames,"整备 waiting, the select not moving (the 返回 not taken): the map");
    // the new screen on
    Expect(MapInPlace(SelectCover::whole,true,Motion::entering) && MapInPlace(SelectCover::frames,true,Motion::rest),
           "the map drew over the stock draw: on");
    Expect(!MapInPlace(SelectCover::whole,false,Motion::entering),"the map not drawn while moving: not on");
    Expect(MapInPlace(SelectCover::frames,false,Motion::rest),"at rest whatever drew: on (as before)");
    Expect(!MapInPlace(SelectCover::none,false,Motion::entering) && MapInPlace(SelectCover::none,false,Motion::rest),
           "the stock list: on once at rest");
    Expect(!MapInPlace(SelectCover::armory,true,Motion::leaving),"整备 over a leaving select: the map is not on");
}

// The left mission list (src/mission_list_logic.h): packs, filters, search, chapters, sections, the cursor, scrolling,
// typing, the layout.
void MissionList() {
    namespace ml=worldmap::list;
    using ml::Pack;
    using ml::Filter;
    Expect(ml::PackOf(L"EDF6/M001")==Pack::main && ml::PackOf(L"edf6_dlc/M203")==Pack::main &&
           ml::PackOf(L"EDF6/EDF6TR_RANGE")==Pack::main && ml::PackOf(L"EDF5_OLD_SCRIPT/M001")==Pack::edf5 &&
           ml::PackOf(L"EDF41/M190")==Pack::edf41 && ml::PackOf(L"EDF41MP02/M1")==Pack::edf41 &&
           ml::PackOf(L"X/M1")==Pack::other && ml::PackOf(nullptr)==Pack::other,"the pack from the key");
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
        items[i]=ml::Item{state,Pack::main,names[i],i>=20 ? L"大宫" : L"港区"};
    }
    Expect(ml::ChapterCount(25)==3 && ml::ChapterCount(0)==0 && ml::ChapterOf(19)==1 && ml::ChapterOf(-1)==-1,"chapters of ten");
    ml::Line lines[64];
    int count=ml::Build(items,25,ml::Query{Filter::all,nullptr,1},lines,64);
    // chapter 1: 10-11 cleared, 12-13 next, 14-19 locked: 3 headings + 10 rows
    Expect(count==13 && lines[0].heading && lines[0].section==ml::Section::cleared && lines[1].entry==10 &&
           lines[3].heading && lines[3].section==ml::Section::next && lines[4].entry==12 && lines[6].heading &&
           lines[12].entry==19,"a chapter: its sections in order, each under its heading");
    Expect(ml::Landing(lines,count)==12 && ml::LineOf(lines,count,13)==5 && ml::LineOf(lines,count,3)==-1,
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
    Expect(ml::FilterHasAny(items,25,Filter::main) && !ml::FilterHasAny(items,25,Filter::edf5),"a pack not in the list: nothing");

    // The cursor.
    ml::Cursor c{0,9};
    c=ml::Move(items,25,Filter::all,nullptr,c,1,lines,64);
    Expect(c.chapter==1 && c.entry==10,"down past the chapter's last row: the next chapter's first");
    c=ml::Move(items,25,Filter::all,nullptr,c,-1,lines,64);
    Expect(c.chapter==0 && c.entry==9,"up past the first: the previous chapter's last");
    c=ml::Move(items,25,Filter::all,nullptr,ml::Cursor{0,0},-1,lines,64);
    Expect(c.chapter==0 && c.entry==0,"up at the very first: stays");
    c=ml::Move(items,25,Filter::all,nullptr,ml::Cursor{2,24},1,lines,64);
    Expect(c.chapter==2 && c.entry==24,"down at the very last: stays");
    c=ml::Move(items,25,Filter::all,nullptr,ml::Cursor{1,11},1,lines,64);
    Expect(c.entry==12,"down across a heading: the next row");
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
    c=ml::Settle(items,25,Filter::edf5,nullptr,ml::Cursor{0,3},lines,64);
    Expect(c.entry==-1,"nothing anywhere: no entry");
    c=ml::Move(items,25,Filter::all,L"大宫",ml::Cursor{2,24},1,lines,64);
    Expect(c.entry==24,"searching: stops at the end");
    ml::Cursor shown{};
    Expect(ml::Show(items,25,Filter::all,nullptr,17,shown) && shown.chapter==1 && shown.entry==17 &&
           !ml::Show(items,25,Filter::open,nullptr,3,shown),"an entry chosen elsewhere: its chapter shown, unless hidden");

    // Pins: named after the place's next mission, else the last cleared, else the first locked.
    const int place[6]={0,0,1,1,2,2},state[6]={0,0,0,1,3,3};
    int at[6];
    Expect(ml::PinEntry(place,state,6,0)==1 && ml::PinEntry(place,state,6,1)==3 && ml::PinEntry(place,state,6,2)==4 &&
           ml::PinEntry(place,state,6,3)==-1,"the pin's mission");
    Expect(ml::EntriesAtPlace(place,6,1,at,6)==2 && at[0]==2 && at[1]==3 && ml::EntriesAtPlace(place,6,-1,at,6)==0,
           "a place's missions in list order");

    // Typing.
    using ml::Typed;
    Expect(ml::Classify(L'w',false)==Typed::command && ml::Classify(L'Q',false)==Typed::command &&
           ml::Classify(L'r',false)==Typed::command && ml::Classify(L'm',false)==Typed::append &&
           ml::Classify(L'大',false)==Typed::append && ml::Classify(L'w',true)==Typed::append &&
           ml::Classify(L' ',false)==Typed::command && ml::Classify(L' ',true)==Typed::append,
           "nothing typed: the command letters stay; else typed");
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

    // The layout: the chips left of the search box, apart; the side column's pieces inside it, in order.
    bool chips=true;
    for(int i=0;i<ml::kFilterCount;++i) {
        const ml::Box b=ml::FilterChip(i);
        chips=chips && ml::FilterAt((b.x0+b.x1)/2,(b.y0+b.y1)/2)==i && b.x1<=ml::kSearchBox.x0 && (i==0 || ml::FilterChip(i-1).x1<b.x0);
    }
    Expect(chips && ml::FilterAt(10.f,40.f)==-1,"the filter chips");
    Expect(ml::DifficultyBox(4).y1<ml::kPresetTop && ml::PresetBox(5).y1<ml::kLaunchButton.y0 &&
           ml::DifficultyBox(2).x1<=ml::kSideX1+0.01f && ml::kLaunchButton.y1<=ml::kSidePanel.y1,"the side column in order");
    Expect(ml::DifficultyCount(false)==3 && ml::DifficultyCount(true)==5 && ml::StepDifficulty(2,1,3)==2 &&
           ml::StepDifficulty(0,-1,5)==0 && ml::StepDifficulty(1,1,5)==2 && ml::StepDifficulty(4,1,3)==0,"the difficulty steps");
    Expect(ml::kFocusX>ml::kListPanel.x1 && ml::kFocusX<ml::kSidePanel.x0,"the camera's target between the columns");

    // The expanded list beside a pin: right of it, flipped left near the side column, inside the map area.
    const ml::Box pr=ml::PopupBox(800.f,500.f,3),pl=ml::PopupBox(1500.f,500.f,3),pb=ml::PopupBox(800.f,1000.f,20);
    Expect(pr.x0>800.f && pl.x1<1500.f && pl.x0>=ml::kMapArea.x0 && pb.y1<=ml::kMapArea.y1 &&
           pb.y1-pb.y0==ml::kPopupHead+ml::kPopupRow*ml::kPopupRows+ml::kPopupPad,"the place's list beside its pin");
    Expect(ml::PopupRowAt(pr,3,pr.x0+10.f,ml::PopupRowTop(pr,1)+5.f)==1 && ml::PopupRowAt(pr,3,pr.x0+10.f,pr.y0+5.f)==-1 &&
           ml::PopupRowAt(pr,3,pr.x0+10.f,ml::PopupRowTop(pr,3)+5.f)==-1 && ml::PopupRowAt(pr,3,pr.x0-5.f,ml::PopupRowTop(pr,0)+5.f)==-1,
           "the name under the pointer");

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
    Stage2();
    Groups();
    Stage6();
    Sliding();
    MissionList();
    std::printf("%d checks, %d failed\n",checks,failures);
    return failures ? 1 : 0;
}
