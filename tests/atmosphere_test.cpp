#include "../src/gpufx/atmosphere.h"
#include "../src/gpufx/gpufx_water.h"
#include <cstdio>
#include "../src/flight_wind.h"
#include "../src/gpufx/history_transition.h"

namespace {
using namespace crew::gpufx::water;
bool WaterChecks() {
    int failures=0;
    auto check=[&](bool ok,const char* name) {
        if(!ok){std::printf("FAIL hydrology: %s\n",name);++failures;}
    };
    Stores stores{};
    for(int i=0;i<120;++i)stores.Step(.1f,1.f);
    const Stores drenched=stores;
    check(stores.film>.95f && stores.pond>.8f && stores.eave>.99f,"stores fill on sustained rain");
    stores.Step(0,0);check(stores.eave==drenched.eave,"pause freezes stores");
    stores.Step(1.f,0);
    check(stores.pond>.75f && stores.eave>.7f,"puddles and drips persist after rain");
    stores.Step(18.f,0);
    check(stores.eave<.01f && stores.pond>.18f && stores.film>.6f,"drips stop before basins, then soil");
    stores.Step(400.f,0);check(!stores.SurveyRain(),"return to dry low-cost scan");
    WindWaves one{},many{};
    one.Step(1,4,-2);
    for(int i=0;i<100;++i)many.Step(.01f,4,-2);
    check(one.phase[0]>0 && one.phase[1]<0 && std::fabs(one.phase[0]-many.phase[0])<.0001f &&
          std::fabs(one.phase[1]-many.phase[1])<.0001f,"wave drift follows wind at different frame rates");
    const float crest=std::cos(.7f*8+.5f*2-one.phase[0]);
    one.Offset(100,-50);
    check(std::fabs(crest-std::cos(.7f*108+.5f*(-48)-one.phase[0]))<.00001f,"wave phase survives origin shift");
    const float start=one.phase[0];
    one.Step(0,8,4);one.Step(1,NAN,4);
    check(one.phase[0]==start,"pause or invalid wind leaves water intact");
    const auto soaked=Response(.9f,false,true),dry=Response(0.f,false),water=Response(0.f,true);
    check(soaked.dust<.02f && soaked.water>.18f && soaked.mist>.1f &&
          dry.water==0 && dry.mist==0 && dry.dust==1 && water.water==1 && !water.dust,"contact palette");
    float phase=0;
    check(!Stride(phase,.5f,.2f,false) && Stride(phase,.5f,.2f,false) &&
           !Stride(phase,.1f,.2f,false) && Stride(phase,0.f,.2f,true),"steps use distance and landing impulse");
    // Input and output cells use world heights. A moving window can never
    // reuse partially scanned cells from another floor.
    Basin<5> b{};
    for(auto& c:b.columns)c.floor=0;
    b.columns[12].floor=-.14f;b.columns[13].floor=-.12f;b.Finish(true);
    Surface deep=b.At(12,drenched),shallow=b.At(13,drenched);
    check(deep.Wet() && shallow.Wet() && deep.water==0.f && shallow.water==0.f,"connected depression fills");
    Stores draining=drenched;draining.Step(12,0);
    deep=b.At(12,draining);shallow=b.At(13,draining);
    check(deep.Wet() && shallow.Wet() && deep.water==shallow.water && deep.water<0,"flat draining water line");
    check(!b.At(12,stores).Wet(),"dry depression");
    b.columns[12].roof=4.f;b.Finish(true);
    check(!b.At(12,drenched).Wet() && b.At(12,drenched).film==0 && b.RunoffNeighbour(12)>=0,
          "covered cell is dry with eave at its boundary");
    for(auto& c:b.columns)c.roof=4.f;
    check(b.RunoffNeighbour(12)==-1,"no drips in the middle of a room");
    b.columns[12].sea=.14f;b.columns[13].sea=-4.f;
    check(b.At(12,stores).Wet() && !b.At(12,stores).exposed && !b.At(13,drenched).Wet(),"sheltered sea, dry bridge");
    float waterY=0;
    check(!LiquidAt({},true,4,4.1f,1,true,1,waterY),"bridge remains above sea");
    check(!LiquidAt({},false,0,-3,1,true,0,waterY),"no wake fully submerged");
    check(LiquidAt(deep,true,deep.floor,0.f,1.f,false,0.f,waterY) && waterY==deep.water,"pond at foot level");
    check(!LiquidAt(deep,true,-3.f,-3.f,1.f,false,0.f,waterY),"a pond on another floor is not a contact");
    Window<5> scan{};
    unsigned calls=0;
    const float viewer[]{0,0,0},offset[]{100,30,205};
    auto probe=[&](float x,float y,float z,bool wet) {
        ++calls;
        Column c{};c.floor=y+(x==0 && z==0 ? -.15f : 0.f);
        if(wet && x<-.1f)c.roof=y+4.f;
        return c;
    };
    scan.Survey(.1f,viewer,true,8,probe);
    check(calls==8 && !scan.ready && scan.cursor==8,"bounded query count, no partly updated surface");
    scan.MoveOrigin(offset);
    scan.Survey(.1f,offset,true,18,probe);
    check(calls==25 && scan.ready && scan.active.columns[12].floor>29.84f &&
          scan.active.columns[12].floor<29.86f && scan.active.Index(100,205)==12,"half-built scan follows a moving origin");
    bool seen[625]{};
    for(int i=0;i<625;++i) {
        const int cell=Window<25>::IndexOf(i);
        check(cell>=0 && cell<625 && !seen[cell],"each cell is visited exactly once");
        if(cell>=0 && cell<625)seen[cell]=true;
    }
    const float shifted[]{-2,0,0};
    scan.Clear();scan.Survey(1.f,viewer,true,25,probe);
    check(scan.Covered(shifted) && !scan.Covered(viewer),"inside/outside rain at the listener");
    const float over[]{-2,5,0};
    check(!scan.Covered(over),"listener on top of roof");
    Window<5> split[2]{scan,{}};
    const float away[]{100,0,0};
    split[1].Survey(.1f,away,true,25,probe);
    float rain=1.f,drips=0;
    RainAt(split,2,shifted,1.f,rain,drips);
    check(rain==0 && drips>.8f,"sheltered first listener hears nearby runoff");
    rain=1.f;
    RainAt(split,2,away,1.f,rain,drips);
    check(rain==1 && drips==0,"exposed second listener hears only direct rain");
    rain=0;
    RainAt(split,2,shifted,.4f,rain,drips);
    check(rain==0 && drips>.35f && drips<=.4f,"runoff remains audible as the roof drains");
    const float offStorey[]{-2,8,0};
    rain=1.f;
    RainAt(split,2,offStorey,.4f,rain,drips);
    check(rain==1 && drips==0,"listener above the roof does not inherit indoor shelter");
    const float door[]{0,0,0};
    Window<25> moving{};
    moving.Survey(.1f,door,true,25,probe);
    const float driving[]{5,0,0};
    moving.Survey(.1f,driving,true,8,probe);
    check(moving.ready && moving.cursor==8 && moving.active.origin[0]==0.f &&
          std::isnan(moving.active.columns[0].floor),"fast motion publishes only surveyed rings");
    moving.Survey(.1f,away,true,1,probe);
    check(!moving.ready && moving.cursor==1,"teleport disposes of the previous surface");
    Waves waves{};
    float a[4]{},h[4]{};
    const float remote[]{100,0,0},upstairs[]{0,4,0};
    waves.Add(viewer,1.f);waves.Add(viewer,.2f);waves.Add(upstairs,.8f);waves.Add(remote,.75f);
    waves.At(viewer,a,h);check(a[3]==1 && h[3]==0,"no unrelated ripple through a floor or across the map");
    waves.At(remote,a,h);check(a[3]==.75f,"independent second view");
    waves.MoveOrigin(offset);waves.At(offset,a,h);
    check(a[0]==offset[0] && a[1]==offset[2] && a[3]==1,"wave follows world translation");
    waves.Advance(2.f);waves.At(offset,a,h);check(a[3]==0 && h[3]==0,"waves settle");
    return !failures;
}
}

int main(){
    if(!WaterChecks())return 19;
    {
        using crew::fixedwing::AirMotion;
        const float runway[]{1,0,0};
        const AirMotion head{{-6,0,0}},tail{{6,0,0}},side{{0,0,8}};
        if(head.Runway(90,runway,1)!=96 || tail.Runway(90,runway,1)!=84 ||
           side.Runway(90,runway,1)!=90 || side.Runway(0,runway,1)!=0 ||
           head.Runway(90,runway,.5f)!=48 || tail.Runway(2,runway,1)!=0)return 20;
        float ground[]{123,5,6};
        for(int i=0;i<1000;++i) {
            const AirMotion& sample=i%3==0 ? head : i%3==1 ? tail : side;
            float air[3]{};
            sample.Relative(ground,air);
            sample.World(air,1.f,600.f,ground);
        }
        if(ground[0]!=123 || ground[1]!=5 || ground[2]!=6)return 21;
        float heading[3]{};
        if(AirMotion{}.Course(runway,100.f,heading)!=runway || side.Course(runway,2.f,heading)!=runway)return 23;
        const auto* airHeading=side.Course(runway,100.f,heading);
        side.World(airHeading,100.f,500.f,ground);
        if(!(airHeading[2]<0.f && std::fabs(ground[2])<1.e-5f &&
             std::fabs(crew::wind::Vector(airHeading).Speed()-1.f)<1.e-5f))return 24;
        tail.World(runway,100.f,102.f,ground);
        if(std::fabs(ground[0]-102.f)>1.e-4f)return 22;
    }
    using crew::gpufx::history::Sequence;
    Sequence seq{};
    const float pivot[]={10,20,30},hit[]={40,50,60};
    auto fog=[&]{return seq.Fade(10,14,2,2,2,1,5);};
    if(seq.Cue(L"BE013_063",9) || fog())return 10;
    seq.Track(1,pivot);
    seq.Position(2,hit);
    if(seq.frame.origin[0]!=10 || seq.Cue(L"BE013_064",9) || fog())return 11;
    seq.Position(1,hit);
    if(!seq.Cue(L"BE013_063",9) || seq.frame.origin[0]!=40)return 12;
    seq.Advance(9);
    if(seq.frame.transition>=0 || !fog() || seq.Fade(11,16,1,0,0,1,5))return 13;
    if(!seq.Fade(10,16,1,0,0,1,5) || seq.frame.transition>=0)return 14;
    if(!seq.Fade(10,13,-10,0,0,1,2) || seq.frame.transition!=0 || fog())return 15;
    seq.Advance(6);seq.Show(20,2);
    if(seq.frame.handOff>=0 || seq.frame.transition!=6)return 16;
    seq.Show(25,2);seq.Advance(2);
    if(seq.frame.age>=0 || seq.Cue(L"BE013_063",9))return 17;
    seq={};if(fog() || seq.frame.age>=0)return 18;
    float g[25]{},w[25]{};
    g[12]=-0.12f;
    atmosphere::PuddleWaterLevel<5>(g,w);
    if(w[12]!=0)return 1;
    g[13]=g[14]=-0.12f;
    atmosphere::PuddleWaterLevel<5>(g,w);
    if(w[12]!=g[12])return 2;
    g[13]=NAN;
    atmosphere::PuddleWaterLevel<5>(g,w);
    if(w[12]!=g[12])return 3;
    g[13]=g[14]=0;g[6]=g[0]=-0.12f;
    atmosphere::PuddleWaterLevel<5>(g,w);
    if(w[12]!=g[12])return 5;
    for(int i=0;i<25;++i)g[i]=float(i)*0.01f;
    atmosphere::PuddleWaterLevel<5>(g,w);
    for(int i=0;i<25;++i)if(w[i]!=g[i])return 4;
    int low=999,high=0;
    for(int i=0;i<600;++i){
        int n=0;
        atmosphere::Shower(float(i)/60,[&](float x,float y,float z,float tx,float ty,float tz,float r,float a){
            if(!(y>=20 && ty>y && r>0 && a>0 && a<=1 && std::isfinite(x+z+tx+tz)))n=-10000;
            ++n;
        });
        low=(std::min)(low,n);high=(std::max)(high,n);
    }
    std::printf("10 s shower: %d..%d simultaneous streaks\n",low,high);
    return low<4 || low==high;
}
