// The Vehicler's V4..V9 (docs/newclass-re/vehicler-v4v9-plan.md): the unlock stages and capture (src/zw_unlock_logic.h),
// V7's heat and V8's zone (src/zw_heat_logic.h), the table's new columns (src/zw_vehicles.inc), V9's saucer flight and V5's
// skim (src/zw_hover_logic.h), V9's gun ring and its ZWRG wire (src/zw_ringgun_logic.h).
#include "zw_heat_logic.h"
#include "zw_hover_logic.h"
#include "zw_ringgun_logic.h"
#include "zw_unlock_logic.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace {
int failures=0,checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}
int KindOf(const wchar_t* row) { return crew::ZwVehicleKindOfRow(std::wstring_view(row)); }
}  // namespace

int main() {
    using namespace crew;
    // the table: nine vehicles, V1..V3 at the start, the rest by the plan
    Check(kZwVehicleCount==9 && kZwVehicleCount<=kZwVehicleMost,"nine vehicles, within the reserved items");
    const int v4=KindOf(L"ZW_V4_OBJ279"),v5=KindOf(L"ZW_V5_OBJ760"),v6=KindOf(L"ZW_V6_AH56"),v7=KindOf(L"ZW_V7_1K17"),
              v8=KindOf(L"ZW_V8_TV8"),v9=KindOf(L"ZW_V9_VZ9");
    Check(v4==3 && v5==4 && v6==5 && v7==6 && v8==7 && v9==8,"V4..V9 after V1..V3, in order");
    for(int k=0;k<3;++k)Check(kZwVehicles[k].unlock==ZwUnlock::start && !kZwVehicles[k].capture,"V1..V3 at the start");
    Check(kZwVehicles[v4].unlock==ZwUnlock::mid && kZwVehicles[v5].unlock==ZwUnlock::mid && kZwVehicles[v6].unlock==ZwUnlock::mid,
          "V4 / V5 / V6 mid");
    Check(kZwVehicles[v7].unlock==ZwUnlock::late && kZwVehicles[v8].unlock==ZwUnlock::late,"V7 / V8 late");
    Check(kZwVehicles[v9].unlock==ZwUnlock::final,"V9 final");
    Check(kZwVehicles[v4].capture,"V4 can be captured");
    Check(kZwVehicles[v7].behavior==ZwBehavior::heat && kZwVehicles[v8].behavior==ZwBehavior::fallout &&
          ZwVehicleKindOfBehavior(ZwBehavior::heat)==v7 && ZwVehicleKindOfBehavior(ZwBehavior::fallout)==v8,"behaviours");
    Check(kZwVehicles[v5].behavior==ZwBehavior::skim && kZwVehicles[v9].behavior==ZwBehavior::saucer &&
          ZwVehicleKindOfBehavior(ZwBehavior::skim)==v5 && ZwVehicleKindOfBehavior(ZwBehavior::saucer)==v9,"V5 skims, V9 a saucer");
    Check(kZwVehicles[v5].vtable==0x17DADB0u && kZwVehicles[v8].vtable==0x17DADB0u,"V5 / V8 tank hulls");
    Check(kZwVehicles[v6].vtable==0x17DB238u && kZwVehicles[v9].vtable==0x17DB238u && kZwVehicles[v7].vtable==0x17DB9D8u,
          "V6 / V9 helicopters, V7 the Maser hull");

    // progress
    using namespace zwunlock;
    const int rows=kStoryMissions;
    Check(ProgressKinds(0,rows,false)==0,"nothing at the start");
    Check(ProgressKinds(48,rows,false)==0,"48 of 147: not a third");
    const std::uint32_t mid=(1u<<v4)|(1u<<v5)|(1u<<v6),late=(1u<<v7)|(1u<<v8);
    Check(ProgressKinds(49,rows,false)==mid,"49 of 147: the mid ones");
    Check(ProgressKinds(97,rows,false)==mid,"97: still mid");
    Check(ProgressKinds(98,rows,false)==(mid|late),"98: the late ones too");
    Check(ProgressKinds(146,rows,false)==(mid|late),"all but the last: no V9");
    Check(ProgressKinds(147,rows,true)==(mid|late|(1u<<v9)),"the last cleared: V9");
    Check(ProgressKinds(1,rows,true)==(1u<<v9),"the last alone (a save that skipped): V9 alone");
    Check(ProgressKinds(100,0,false)==0,"no rows: no stage");

    // the clear count: any class, any difficulty bit
    static std::uint8_t clear[3][16]{};
    clear[0][0]=1;clear[1][0]=4;clear[2][3]=2;clear[1][15]=1;
    Check(Cleared(&clear[0][0],3,16,16)==3,"rows cleared by any class counted once");
    Check(Cleared(&clear[0][0],3,16,4)==2,"only the first rows");
    Check(Cleared(nullptr,3,16,16)==0,"no save");

    // the progress with this mission's row counted (the grant at its CLEAR)
    static std::uint8_t story[2][kStoryMissions]{};
    for(int r=0;r<48;++r)story[r&1][r]=1;
    Check(ProgressOf(&story[0][0],2,kStoryMissions,rows).cleared==48,"48 rows cleared");
    Check(ProgressOf(&story[0][0],2,kStoryMissions,rows,48).cleared==49 &&
          ProgressKinds(ProgressOf(&story[0][0],2,kStoryMissions,rows,48).cleared,rows,false)==mid,"clearing the 49th: mid at once");
    Check(ProgressOf(&story[0][0],2,kStoryMissions,rows,3).cleared==48,"a row cleared before is not counted twice");
    Check(ProgressOf(&story[0][0],2,kStoryMissions,rows,-1).cleared==48 && ProgressOf(&story[0][0],2,kStoryMissions,rows,rows).cleared==48,
          "no row / a row past the story: nothing added");
    Check(ProgressOf(&story[0][0],2,kStoryMissions,rows,rows-1).last && !ProgressOf(&story[0][0],2,kStoryMissions,rows,rows-2).last,
          "clearing the last row: last");
    story[1][rows-1]=4;
    Check(ProgressOf(&story[0][0],2,kStoryMissions,rows).last,"the last row cleared by any class on any difficulty");
    Check(RowCleared(&story[0][0],2,kStoryMissions,0) && !RowCleared(&story[0][0],2,kStoryMissions,60) && !RowCleared(nullptr,2,1,0),
          "a row cleared");

    // the ruin mission: the story's, its row
    Check(RuinMission(kStoryContent,kRuinRow) && !RuinMission(1,kRuinRow) && !RuinMission(kStoryContent,kRuinRow+1),"the ruin mission");
    Check(kRuinRow>0 && kRuinRow*3<rows,"the ruin mission comes before the 279's stage");
    Check(CaptureKind()==v4,"the 279 is the capture kind");
    Check(kExtractRadius<kRuinAhead[2] && kRuinReach>kRuinAhead[0],"placed out of the extraction point's reach, within Validate's");

    // capture: boarded, then back at the extraction point aboard, or the mission cleared with the hull intact
    CaptureFacts f;f.kind=v4;f.vehicler=true;f.alive=true;f.boarded=true;f.aboard=true;f.extract=kExtractRadius;
    Check(Captures(f)==CaptureWay::extracted,"driven back to the extraction point");
    f.extract=kExtractRadius+1.0f;Check(Captures(f)==CaptureWay::none,"aboard short of the extraction point: not yet");
    f.cleared=true;Check(Captures(f)==CaptureWay::cleared,"the mission cleared with it intact");
    f.aboard=false;Check(Captures(f)==CaptureWay::cleared,"cleared: the Vehicler need not be aboard at the end");
    f.extract=0.0f;Check(Captures(f)==CaptureWay::cleared,"at the extraction point on foot: only the clear counts");
    f.cleared=false;Check(Captures(f)==CaptureWay::none,"on foot beside it at the extraction point: no capture");
    f.cleared=true;f.boarded=false;Check(Captures(f)==CaptureWay::none,"never boarded: no capture, even cleared");
    f.boarded=true;f.alive=false;Check(Captures(f)==CaptureWay::none,"a wreck is no capture");
    f.alive=true;f.owned=1u<<v4;Check(Captures(f)==CaptureWay::none,"owned already");
    f.owned=0;f.vehicler=false;Check(Captures(f)==CaptureWay::none,"only the Vehicler");
    f.vehicler=true;f.kind=v5;Check(Captures(f)==CaptureWay::none,"V5 is not a capture kind");
    f.kind=-1;Check(Captures(f)==CaptureWay::none,"not a Vehicler's vehicle");

    // heat: firing from cold overheats in kFireFrames, then the forced cool-down, then it fires again
    using namespace zwheat;
    Heat h;
    Check(Damage(h)==1.0f,"cold: x1");
    int frames=0;
    while(Step(h,true) && frames<10000)++frames;
    Check(frames>=kFireFrames-2 && frames<=kFireFrames+1 && h.overheated && h.heat==1.0f,"overheats after ~kFireFrames of firing");
    Check(Damage(h)==1.0f+kGain,"hot: x3");
    int cool=0;
    while(!Step(h,false) && cool<10000)++cool;
    Check(!h.overheated && h.heat==kResume && cool>=295 && cool<=301,"the forced cool-down takes ~5 s");
    Heat w;
    for(int i=0;i<120;++i)Step(w,true);
    const float warm=w.heat;
    for(int i=0;i<60;++i)Step(w,false);
    Check(w.heat<warm && w.heat>0.0f && !w.overheated,"idling cools, not overheated");
    for(int i=0;i<1000;++i)Step(w,false);
    Check(w.heat==0.0f,"cools to cold, not below");

    // the zone: pulses every kZonePeriod frames for kZoneFrames
    const float at[3]={1.0f,2.0f,3.0f};
    Zone z=StartZone(at);
    int pulses=0,ticks=0;
    while(z.left>0){if(Tick(z))++pulses;++ticks;}
    Check(ticks==kZoneFrames && pulses==kZoneFrames/kZonePeriod,"a pulse a period over the zone's life");
    Check(!Tick(z),"over: no more pulses");
    Check(z.pos[0]==1.0f && z.pos[2]==3.0f,"the zone stays where the tank died");
    // its haze: every ball inside the zone's radius, the centre one the biggest
    {
        bool inside=true;
        for(int i=0;i<kHazeSpheres;++i) {
            const HazeBall b=HazeAt(i);
            const float off=std::sqrt(b.dx*b.dx+b.dz*b.dz);
            inside=inside && b.radius>0.0f && off+b.radius<=kZoneRadius*1.01f;
        }
        Check(inside,"the haze inside the zone");
        Check(HazeAt(0).radius>HazeAt(1).radius && HazeAt(0).radius>HazeAt(kHazeSpheres-1).radius,"the centre ball the biggest");
        Check(ZoneSeconds()==kZoneFrames/60.0f,"the picture lasts the zone");
    }

    // V9's saucer flight: from a stock heli's block (lift 0.3, mass 1.5, damping 0.95, ground 1, rotor 0.001 / 0.0007)
    {
        using namespace zwhover;
        Flight own{0.35f,0.95f,0.3f,1.5f,1.0f,0.001f,0.0007f};
        Check(Sane(own),"a heli's block is sane");
        Check(!Sane(Flight{}),"an unset block is not");
        const Flight sky=Saucer(own);
        Check(Sane(sky),"the saucer's block sane");
        Check(std::fabs(sky.tilt-0.0523599f)<1e-6f,"tilt 3 degrees");
        Check(std::fabs(HoverRotor(sky)-HoverRotor(own))<1e-6f,"the hover rotor speed kept");
        Check(TopClimb(sky)>1.2f*TopClimb(own),"climbs quicker");
        Check(sky.vertDamp<=own.vertDamp && sky.ground>=3.0f && sky.rotorUp>=0.004f && sky.rotorDown>=0.004f,"settles, rises, spins up");
        Flight quick=own;quick.vertDamp=0.5f;quick.rotorUp=0.01f;
        const Flight q=Saucer(quick);
        Check(q.vertDamp==0.5f && q.rotorUp==0.01f,"never slower than its own");
    }
    // V5's skim
    {
        using namespace zwhover;
        Skim s{};
        Check(SkimStep(s,3.0f,10.0f)==3.0f && s.primed,"the first frame takes the chassis'");
        const float next=SkimStep(s,0.0f,10.0f);
        Check(std::fabs(next-3.0f*kSlideKeep)<1e-5f,"the slide decays, not cut");
        float v=0.0f;
        for(int i=0;i<200;++i)v=SkimStep(s,0.0f,10.0f);
        Check(std::fabs(v)<0.01f,"and settles");
        Skim big{};SkimStep(big,1000.0f,10.0f);
        Check(SkimStep(big,1000.0f,10.0f)==kMostSlide,"a slide clamped");
        Skim slow{};SkimStep(slow,5.0f,10.0f);
        Check(SkimStep(slow,0.5f,1.0f)==0.5f && slow.slide==0.5f,"slow: the chassis'");
    }
    // V5 over water: held at its ride height, driven by the stick, turned by the learnt sign
    {
        using namespace zwhover;
        Check(Afloat(10.0f,10.0f) && Afloat(-1.0f,10.0f) && !Afloat(10.0f+kWaterRide+kWaterCatch+0.1f,10.0f),"afloat near the surface, not in a jump");
        // a hull dropped in at speed, the stick held forward: it settles at the ride height and crosses at speed
        WaterIn in;
        in.y=10.0f;in.surface=10.0f;in.vel[0]=0.0f;in.vel[1]=-4.0f;in.vel[2]=20.0f;in.throttle=1.0f;
        float lowest=in.y;
        for(int n=0;n<600;++n) {
            const WaterOut o=WaterStep(in);
            for(int i=0;i<3;++i){in.vel[i]=o.vel[i];in.spin[i]=o.spin[i];}
            in.vel[1]-=9.8f/60.0f;   // the frame's gravity, as the solver adds it
            in.y+=in.vel[1]/60.0f;
            if(in.y<lowest)lowest=in.y;
        }
        Check(std::fabs(in.y-(in.surface+kWaterRide))<0.6f,"held near its ride height against gravity");
        Check(lowest>in.surface-1.4f,"never down to the 505's drowning depth (car_base_submerge_height 1.4)");
        Check(std::fabs(in.vel[2]-kWaterTop)<1e-3f,"full stick: its top speed over water");
        in.throttle=0.0f;
        for(int n=0;n<60;++n){const WaterOut o=WaterStep(in);in.vel[2]=o.vel[2];}
        Check(in.vel[2]>0.7f*kWaterTop && in.vel[2]<kWaterTop,"off the stick it glides on, slowing");
        // sideways settles, the heading's frame kept
        WaterIn side;side.fwd[0]=1.0f;side.fwd[1]=0.0f;side.vel[2]=-10.0f;   // heading +x: -z is its right side
        WaterOut so=WaterStep(side);
        Check(std::fabs(so.vel[2]+10.0f*kWaterGrip)<1e-4f && std::fabs(so.vel[0])<1e-4f,"a slide kept kWaterGrip a frame");
        // the turn: toward the stick x the sign, roll / pitch damped
        WaterIn t;t.steer=1.0f;t.turnSign=-1.0f;t.spin[0]=1.0f;
        float spin=0.0f;
        for(int n=0;n<120;++n){const WaterOut o=WaterStep(t);for(int i=0;i<3;++i)t.spin[i]=o.spin[i];spin=o.spin[1];}
        Check(std::fabs(spin+kWaterTurn)<1e-3f && std::fabs(t.spin[0])<1e-3f,"turns at kWaterTurn the learnt way, level");
        TurnSign ts{};
        Check(SignOf(ts)==1.0f,"unknown: +1");
        LearnTurn(ts,0.2f,1.0f);LearnTurn(ts,1.0f,0.01f);
        Check(ts.sum==0.0f,"a small stick or no spin teaches nothing");
        for(int n=0;n<1000;++n)LearnTurn(ts,1.0f,-0.8f);
        Check(SignOf(ts)==-1.0f && ts.sum>=-kTurnLearnMost,"right stick, negative spin: -1, bounded");
        for(int n=0;n<10;++n)LearnTurn(ts,-1.0f,-0.8f);
        Check(SignOf(ts)==-1.0f,"a few odd frames do not flip it");
    }

    // V9's gun ring: the muzzles on the rim, either side of the aim, any azimuth
    {
        using namespace zwring;
        const float pos[3]{100.0f,50.0f,-20.0f},right[3]{1,0,0},up[3]{0,1,0},fwd[3]{0,0,1};
        const float aims[4][3]{{100,40,500},{100,40,-500},{-400,60,-20},{600,0,-20}};
        bool rim=true,sides=true,toward=true;
        for(const auto& t:aims) {
            float m[2][3];
            Muzzles(pos,right,up,fwd,t,m);
            float half[3],dir[3],to[3];
            for(int k=0;k<2;++k) {
                const float dx=m[k][0]-pos[0],dz=m[k][2]-pos[2];
                rim=rim && std::fabs(std::sqrt(dx*dx+dz*dz)-kRimRadius)<1e-3f && std::fabs(m[k][1]-pos[1]-kRimHeight)<1e-4f;
            }
            for(int i=0;i<3;++i){half[i]=(m[0][i]+m[1][i])*0.5f-pos[i];to[i]=t[i]-pos[i];}
            half[1]=0.0f;to[1]=0.0f;
            Unit(half,dir);Unit(to,to);
            toward=toward && Dot(dir,to)>0.999f;
            const float dx=m[0][0]-m[1][0],dz=m[0][2]-m[1][2];
            sides=sides && std::fabs(std::sqrt(dx*dx+dz*dz)-2.0f*kRimRadius*std::sin(kSpread))<1e-3f;
        }
        Check(rim,"the muzzles on the rim");
        Check(toward,"the pair faces the aim, all round");
        Check(sides,"either side of it");
        float m[2][3];
        const float over[3]{100.0f,300.0f,-20.0f};
        Muzzles(pos,right,up,fwd,over,m);
        Check(m[0][2]>pos[2] && m[1][2]>pos[2],"straight over: ahead");

        Clock c{};
        int shots=0;
        Check(Fire(c,true),"the first held frame fires");
        for(int i=0;i<30;++i)shots+=Fire(c,true) ? 1 : 0;
        Check(shots==10,"then every 3 frames");
        Check(!Fire(c,false),"released: none");
        Clock idle{};idle.wait=0;
        for(int i=0;i<5;++i)Fire(idle,false);
        Check(Fire(idle,true),"pressed again: at once");

        // the fire sound: started on the first shot, kept while it fires, faded out kVoiceKeep frames after the last
        {
            Voice vo{};
            Check(VoiceShot(vo,kVoiceKeep),"the first shot starts the cue");
            Clock fc{};Fire(fc,true);
            int stops=0,restarts=0,frame=0;
            for(;frame<30;++frame) {
                stops+=VoiceTick(vo) ? 1 : 0;
                if(Fire(fc,true))restarts+=VoiceShot(vo,kVoiceKeep) ? 1 : 0;
            }
            Check(stops==0 && restarts==0,"held: one cue, never cut between shots");
            int after=0;
            while(!VoiceTick(vo) && after<100)++after;
            Check(after==kVoiceKeep-1,"released: faded out kVoiceKeep frames after the last shot");
            Check(!VoiceTick(vo) && vo.left==0,"and only once");
            Check(VoiceShot(vo,kVoiceKeepRemote) && vo.left==kVoiceKeepRemote,"a received shot starts it again, held longer");
            Check(!VoiceShot(vo,kVoiceKeep) && vo.left==kVoiceKeepRemote,"a shorter hold never cuts a longer one");
            Check(kVoiceKeepRemote>kVoiceKeep && kVoiceKeep>kInterval,"held over the interval, longer over the wire");
            Check(kFirePitch[0]==1.0f && kFirePitch[1]==0.8f && kFireReference==40.0f,"the gatlings' FireSe numbers");
        }

        // the wire
        Shot s{};
        Check(netref::MakePlayer(1,s.player),"a player reference");
        Muzzles(pos,right,up,fwd,aims[0],m);
        for(int i=0;i<3;++i){s.a[i]=m[0][i];s.b[i]=m[1][i];s.to[i]=aims[0][i];}
        s.burst=2.5f;
        unsigned char bytes[kWire];
        Check(Encode(s,bytes,sizeof(bytes)) && Owned(bytes,sizeof(bytes)),"a shot encodes");
        Shot back{};
        Check(Decode(bytes,sizeof(bytes),back) && std::memcmp(back.player,s.player,32)==0 && back.a[0]==s.a[0] &&
              back.b[2]==s.b[2] && back.to[1]==s.to[1] && back.burst==2.5f,"and decodes the same");
        Check(!Decode(bytes,sizeof(bytes)-1,back),"the wrong size refused");
        unsigned char bad[kWire];
        std::memcpy(bad,bytes,kWire);bad[4]=9;
        Check(!Decode(bad,kWire,back),"another version refused");
        Shot offRim=s;offRim.b[0]+=20.0f;
        Check(!Encode(offRim,bytes,sizeof(bytes)),"muzzles off one rim refused");
        Shot wild=s;wild.to[2]=5000.0f;
        Check(!Encode(wild,bytes,sizeof(bytes)),"a target out of range refused");
        Shot boom=s;boom.burst=100.0f;
        Check(!Encode(boom,bytes,sizeof(bytes)),"a burst too big refused");
        Shot nobody=s;std::memset(nobody.player,0,32);
        Check(!Encode(nobody,bytes,sizeof(bytes)),"no player refused");
    }

    std::printf("zw_v4v9: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
